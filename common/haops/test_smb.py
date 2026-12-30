import unittest
from unittest.mock import patch
from pathlib import Path
import tempfile
import smb_core as core
TEXT="[global]\n# preserve\nworkgroup = TEST\n[files]\npath = /srv/files\nread only = no\n[other]\npath = /srv/other\n"
class Tests(unittest.TestCase):
    def test_edit(self):
        s=core.edit(TEXT,{"global":{"server multi channel support":"yes"},"files":{"server smb encrypt":"required"}})
        self.assertIn("# preserve",s);self.assertIn("[other]\npath = /srv/other",s)
        sec=core.read_sections(s);self.assertEqual(sec["files"]["params"]["server smb encrypt"][1],"required")
        self.assertEqual(sec["global"]["params"]["server multi channel support"][1],"yes")
    def test_complex_refused(self):
        for text in (TEXT+"include = /tmp/a\n",TEXT+"path = /other\n",TEXT+"[files]\n",TEXT+"copy = files\n"):
            with self.assertRaises(core.Error):core.read_sections(text)
    def test_policy_does_not_change_minimum(self):
        with patch("smb_core.ensure_file_server"):
            self.assertEqual(core.policy_changes({"multichannel":"yes"}),{"global":{"server multi channel support":"yes"}})
    def test_ca_options(self):
        self.assertEqual(core.CA_OPTIONS["continuous availability"],"yes")
        for key in ("kernel oplocks","kernel share modes","posix locking"):self.assertEqual(core.CA_OPTIONS[key],"no")
        with patch("smb_core.ensure_file_server"),patch("smb_core.samba_version",return_value=(4,24,0)):
            with patch("smb_core.lock_stack",return_value="pcmk"):
                with self.assertRaisesRegex(core.Error,"4.25"):core.ca_changes({})
    def test_o2cb_blocked(self):
        # Kein Schreibzugriff, bevor die Sperre greift; Stoppen bleibt möglich
        for stack in ("o2cb",None):
            with patch("smb_core.lock_stack",return_value=stack),patch("smb_core.run") as run,patch("smb_core.write_new") as new,patch("smb_core.atomic_replace") as rep:
                for f in (core.configure_ctdb,core.write_o2cb,core.register_o2cb,core.ca_changes):
                    with self.assertRaisesRegex(core.Error,"Split-Brain"):f({})
                run.assert_not_called();new.assert_not_called();rep.assert_not_called()
    def test_managed_ctdb_start_blocked_stop_allowed(self):
        with tempfile.TemporaryDirectory() as d:
            st=Path(d)/"s.json";st.write_text('{"mount":"/m","uuid":"x"}')
            with patch("smb_core.ensure_file_server"),patch("smb_core.trusted_file"),patch("smb_core.STATE",st),patch("smb_core.lock_stack",return_value="o2cb"),patch("smb_core.status",return_value={}),patch("smb_core.run") as run:
                for a in ("start","samba"):
                    with self.assertRaisesRegex(core.Error,"Split-Brain"):core.ctdb_action(a,{"confirm":True,"cluster_verified":True})
                run.assert_not_called()
                core.ctdb_action("stop",{"confirm":True});self.assertEqual(run.call_count,2)
    def test_mount_guard(self):
        with tempfile.TemporaryDirectory() as d:
            with patch("smb_core.run",return_value=type("P",(),{"returncode":0,"stdout":'{"filesystems":[{"target":"/","fstype":"ext4","uuid":"abc"}]}'})()):
                with self.assertRaises(core.Error):core.exact_mount(d,"a"*32)
    def plan(self,**changes):
        return core.cluster_plan({"cluster":"filesha","nodes":"a,192.168.10.1 b,192.168.10.2","public":"192.168.20.11/24 192.168.20.12/24","interface":"eth1","mount":"/srv/cluster","uuid":"a"*32}|changes)
    def test_cluster_plan(self):
        p=self.plan();self.assertIn("heartbeat_mode = local",p["cluster.conf"])
        self.assertIn("cluster lock = /srv/cluster/.ice2k-ctdb-lock",p["ctdb.conf"])
        self.assertEqual(p["nodes"],"192.168.10.1\n192.168.10.2\n")
        for kw in ({"public":"192.168.10.5/24"},{"nodes":"a,192.168.10.1 b,192.168.10.1"},{"mount":"/srv/../etc"},{"interface":"eth1;sh"}):
            with self.assertRaises(core.Error):self.plan(**kw)
    def test_dc_guard(self):
        with patch("smb_core.installed",return_value=False),patch("smb_core.testparam",return_value="active directory domain controller"):
            with patch("smb_core.SMB") as f:
                f.exists.return_value=True
                with self.assertRaises(core.Error):core.ensure_file_server()
if __name__=="__main__":unittest.main()
