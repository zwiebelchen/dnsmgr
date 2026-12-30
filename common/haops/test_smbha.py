import fcntl
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import unittest
from unittest.mock import patch
import smbha as ha
import smb_core as core

GOOD = {"cluster": "dateien", "netbios": "DATEIEN", "nodes": [{"name": "files1", "address": "192.168.10.11"}, {"name": "files2", "address": "192.168.10.12"}],
        "public": ["192.168.10.21/24", "192.168.10.22/24"], "interface": "ens18", "device": "/dev/disk/by-id/wwn-0x6", "mount": "/srv/cluster", "speed": "normal"}

class Plan(unittest.TestCase):
    def test_files(self):
        f = ha.files(ha.make_plan(GOOD))
        self.assertIn("ip_address = 192.168.10.12\n\tnumber = 1\n\tname = files2", f["/etc/ocfs2/cluster.conf"])
        self.assertIn("O2CB_HEARTBEAT_THRESHOLD=16", f["/etc/default/o2cb"])
        self.assertEqual(f["/etc/ctdb/nodes"], "192.168.10.11\n192.168.10.12\n")
        self.assertIn("cluster lock = !/usr/lib/ice2k/haops/ctdb_lock.py /srv/cluster/.ice2k/ctdb.lock 45", f["/etc/ctdb/ctdb.conf"])
        self.assertIn("BindsTo=srv-cluster.mount", f["/etc/systemd/system/smbd.service.d/90-ice2k.conf"])
    def test_same_on_every_node(self):
        self.assertEqual(ha.files(ha.make_plan(GOOD)), ha.files(ha.make_plan(json.loads(json.dumps(GOOD)))))
    def test_times(self):
        for s in ha.SPEED.values():
            self.assertEqual((s["threshold"] - 1) * 2, s["seconds"])
            self.assertLessEqual(s["seconds"], 60)            # länger halten Clients die Dateien nicht
            self.assertLess(s["seconds"] + 15, 120)           # CTDB bricht den Sperrhelfer nach 120 s ab
            self.assertLess(s["keepalive"] * s["limit"], s["seconds"])
    def test_refused(self):
        bad = ({"cluster": "a b"}, {"nodes": GOOD["nodes"][:1]}, {"nodes": [GOOD["nodes"][0]] * 2}, {"public": ["192.168.10.11/24"]}, {"public": ["192.168.10.255/24"]}, {"public": []},
               {"interface": "eth0;sh"}, {"device": "/dev/../etc/passwd"}, {"mount": "/srv"}, {"mount": "/etc/x"}, {"netbios": "files1"}, {"netbios": "X" * 16}, {"speed": "x"})
        for b in bad:
            with self.subTest(b), self.assertRaises(ha.Error): ha.make_plan(GOOD | b)
    def test_mount_unit(self):
        self.assertEqual(ha.mount_unit("/srv/my-disk"), "srv-my\\x2ddisk.mount")

class Boot(unittest.TestCase):
    """Startreihenfolge: Netz, O2CB, Datenträger, CTDB"""
    def test_order(self):
        f = ha.files(ha.make_plan(GOOD))
        self.assertIn("After=network-online.target", f["/etc/systemd/system/o2cb.service.d/90-ice2k.conf"])
        self.assertIn("x-systemd.requires=o2cb.service", ha.fstab_line(GOOD, "u"))
        stop = f["/etc/systemd/system/ctdb.service.d/90-ice2k.conf"]
        self.assertEqual(stop.count("[Service]"), 1); self.assertIn("ExecStop=\nExecStop=-/bin/sh -c '", stop)
        self.assertIn("After=srv-cluster.mount o2cb.service", f["/etc/systemd/system/ctdb.service.d/90-ice2k.conf"])
    def test_hotplug(self):
        with tempfile.TemporaryDirectory() as d:
            i = Path(d) / "interfaces"; i.write_text("auto lo\nallow-hotplug ens18\nallow-hotplug ens19\niface ens18 inet dhcp\n")
            with patch("smbha.INTERFACES", i), patch("smbha.links", return_value=[{"name": "ens18", "addresses": ["10.0.0.1/24"]}]), patch("smbha.unit", return_value="inactive"), patch("smbha.put", lambda p, t: p.write_text(t)): ha.wait_for_network("10.0.0.1")
            self.assertEqual(i.read_text(), "auto lo\nauto ens18\nallow-hotplug ens19\niface ens18 inet dhcp\n")
    def test_pidfile(self):
        def run(a, **k): return subprocess.CompletedProcess(a, 0, "/run/samba/ctdb/ctdbd.pid\n" if a[1] == "pidfile" else "[Service]\nPIDFile=" + self.unit + "\n", "")
        with patch("smbha.run", run), patch("smbha.os.access", return_value=True):
            self.unit = "/run/ctdb/ctdbd.pid"; self.assertIn("PIDFile=/run/samba/ctdb/ctdbd.pid\nRuntimeDirectory=samba/ctdb", ha.pidfile())
            self.unit = "/run/samba/ctdb/ctdbd.pid"; self.assertEqual(ha.pidfile(), "")
    def test_existing(self):
        with tempfile.TemporaryDirectory() as d:
            d = Path(d); (d / "cluster.conf").write_text("cluster:\n\theartbeat_mode = local\n\tnode_count = 2\n\tname = smbcluster\n\nnode:\n\tnumber = 0\n\tname = fileserver-node01\n"); (d / "public_addresses").write_text("192.168.40.249/24 ens18\n")
            with patch("smbha.O2CB", d / "cluster.conf"), patch("smbha.CTDB", d), patch("smbha.SMB", d / "none"), patch("smbha.run", return_value=subprocess.CompletedProcess([], 0, "/srv/smb-cluster\n", "")):
                self.assertEqual(ha.existing(), {"cluster": "smbcluster", "public": ["192.168.40.249/24"], "interface": "ens18", "mount": "/srv/smb-cluster"})

class Disk(unittest.TestCase):
    def test_format_needs_confirmation(self):
        for found, extra, ok in (({}, {}, False), ({}, {"format": GOOD["device"]}, True), ({"TYPE": "ext4"}, {"format": GOOD["device"]}, False), ({"PTTYPE": "gpt"}, {"format": GOOD["device"]}, False), ({"TYPE": "ext4"}, {"erase": GOOD["device"]}, True)):
            calls = []
            def run(a, **k): calls.append(a[0]); return subprocess.CompletedProcess(a, 0, "", "")
            sig = iter([found, {"TYPE": "ocfs2", "UUID": "u"}])
            with self.subTest(found=found, extra=extra), patch("smbha.signature", lambda d: next(sig)), patch("smbha.run", run):
                if ok: ha.format_disk(GOOD | extra); self.assertIn("mkfs.ocfs2", calls)
                else:
                    with self.assertRaises(ha.Error): ha.format_disk(GOOD | extra)
                    self.assertNotIn("mkfs.ocfs2", calls)
    def test_existing_kept(self):
        with patch("smbha.signature", return_value={"TYPE": "ocfs2", "UUID": "u"}), patch("smbha.run") as run:
            self.assertTrue(ha.format_disk(GOOD)["kept"]); run.assert_not_called()

class Upgrade(unittest.TestCase):
    def test_migration(self):
        with tempfile.TemporaryDirectory() as d:
            conf = Path(d) / "smb.conf"; conf.write_text("[global]\n\tworkgroup = X\n\tgetwd  cache = yes\n\told thing = 1\n[a]\n\tpath = /a\n")
            out = subprocess.CompletedProcess([], 0, "", 'Unknown parameter encountered: "old thing"\nIgnoring unknown parameter "old thing"\n')
            def replace(p, text, h): p.write_text(text)
            with patch("smbha.SMB", conf), patch("smbha.run", return_value=out), patch("smbha.atomic_replace", replace): changed = ha.migrate_config()
            self.assertEqual(changed, ["getwd cache", "old thing"])
            self.assertIn("# ice2k: in Samba 4.25 entfernt: getwd  cache = yes", conf.read_text()); self.assertIn("\tworkgroup = X", conf.read_text())
    def test_failure_restarts_and_names_backup(self):
        calls = []
        def run(a, **k):
            calls.append(" ".join(a))
            if a[0] == "apt-get": raise ha.Error("apt")
            return subprocess.CompletedProcess(a, 0, "", "")
        with patch("smbha.upgrade_plan", return_value={"hash": "h", "packages": ["samba"]}), patch("smbha.stop_services", return_value=["smbd"]), patch("smbha.save_everything", return_value="/b.tar.gz"), patch("smbha.run", run), patch("smbha.unit", return_value="inactive"), patch("smbha.STATE", Path("/nonexistent")):
            with self.assertRaisesRegex(ha.Error, "/b.tar.gz"): ha.upgrade({"hash": "h"})
        self.assertIn("systemctl start smbd.service", calls)
    def test_changed_plan(self):
        with patch("smbha.upgrade_plan", return_value={"hash": "h", "packages": []}), patch("smbha.stop_services") as s:
            with self.assertRaises(ha.Error): ha.upgrade({"hash": "x"})
            s.assert_not_called()

class Sync(unittest.TestCase):
    """Zwei Knoten, ein gemeinsamer Ordner"""
    def test_both_ways(self):
        with tempfile.TemporaryDirectory() as d:
            d = Path(d); shared = d / "m/.ice2k"; shared.mkdir(parents=True)
            def node(n):
                conf = d / (n + ".conf")
                def install(text): conf.write_text(text); return True
                return [patch("smbha.SMB", conf), patch("smbha.LAST", d / (n + ".last")), patch("smbha.hostname", return_value=n), patch("smbha.shared_dir", return_value=shared), patch("smbha.install_conf", install),
                        patch("smbha.run", return_value=subprocess.CompletedProcess([], 0, "", "")), patch("smb_core.version_package", return_value="1")]
            def sync(n):
                ps = node(n); [p.start() for p in ps]
                try: return ha.sync()["result"]
                finally: [p.stop() for p in ps]
            a, b = d / "a.conf", d / "b.conf"; a.write_text("1"); b.write_text("1")
            self.assertEqual([sync("a"), sync("b")], ["verteilt", "gleich"])
            b.write_text("2"); self.assertEqual([sync("a"), sync("b"), sync("a")], ["gleich", "verteilt", "übernommen"]); self.assertEqual(a.read_text(), "2")
            a.write_text("3"); b.write_text("4"); self.assertEqual([sync("a"), sync("b")], ["verteilt", "übernommen"]); self.assertEqual(b.read_text(), "3")

class Lock(unittest.TestCase):
    """Protokoll des Sperrhelfers. OCFS2 wird vorgetäuscht, die Sperren sind echt."""
    def helper(self, path, seconds, caller="ctdb_recoverd"):
        code = "import sys; sys.path.insert(0, %r); import ctdb_lock as l; l.mounted = lambda p: ('/', 'ocfs2', 'rw'); l.caller = lambda p: %r; l.main()" % (str(Path(ha.__file__).parent), caller)
        return subprocess.Popen([sys.executable, "-c", code, str(path), str(seconds)], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    def test_take_wait_release(self):
        with tempfile.TemporaryDirectory() as d:
            f = Path(d) / "lock"; one = self.helper(f, 5); self.assertEqual(one.stdout.read(1), b"0")
            two = self.helper(f, 0); self.assertEqual(two.communicate(timeout=10)[0], b"1")
            check = self.helper(f, 20, "ctdbd"); t = time.monotonic(); self.assertEqual(check.communicate(timeout=10)[0], b"1"); self.assertLess(time.monotonic() - t, 3)
            three = self.helper(f, 20); time.sleep(1); one.kill(); one.wait()      # Knoten fällt aus: der nächste bekommt sie
            self.assertEqual(three.stdout.read(1), b"0"); three.terminate(); three.wait(timeout=5)
            for p in (one, two, three): p.stdout.close(); p.stderr.close()
    def test_other_filesystem(self):
        with tempfile.TemporaryDirectory() as d:
            r = subprocess.run([sys.executable, str(Path(ha.__file__).with_name("ctdb_lock.py")), d + "/lock", "0"], capture_output=True)
            self.assertEqual(r.stdout, b"3"); self.assertFalse(Path(d + "/lock").exists())

class Shares(unittest.TestCase):
    def test_options(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d).resolve(); (root / "a").mkdir()
            values = {"path": str(root / "a"), "vfs objects": "acl_xattr"}
            with patch("smbha.state", return_value={"plan": {"mount": str(root)}}), patch("smb_core.testparam", lambda k, s=None: values.get(k)):
                c = ha.share_changes("Daten")["daten"]
                self.assertEqual(c["vfs objects"], "fileid acl_xattr"); self.assertEqual(c["fileid:algorithm"], "fsid"); self.assertEqual(c["strict sync"], "yes")
                for p in (str(root), "/tmp"):
                    values["path"] = p
                    with self.assertRaises(ha.Error): ha.share_changes("daten")

if __name__ == "__main__": unittest.main()
