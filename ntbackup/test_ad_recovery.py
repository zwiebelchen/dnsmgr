import importlib.util
import io
import json
import pathlib
import tarfile
import tempfile
import unittest
from unittest.mock import Mock, patch

spec = importlib.util.spec_from_file_location("backup_worker", pathlib.Path(__file__).with_name("ice2k-backup.py"))
b = importlib.util.module_from_spec(spec)
spec.loader.exec_module(b)


class DomainRecoveryTests(unittest.TestCase):
    def test_name_and_ip(self):
        self.assertEqual(b.ad_parameters("dc-recovery", "192.0.2.15"),
                         ("DC-RECOVERY", "192.0.2.15"))
        for name, ip in (("../dc", "192.0.2.1"), ("dc-", "192.0.2.1"), ("dc", "::1"),
                         ("dc", "127.0.0.1"), ("dc", "224.1.1.1"), ("dc", "0.0.0.0")):
            with self.assertRaises(b.Problem):
                b.ad_parameters(name, ip)

    def test_archive_names_and_snapshot_pin(self):
        full = "a" * 64
        good = "samba-backup-EXAMPLE-2026-12-29T22:00:00.tar.bz2"
        rows = [{"struct_type": "node", "type": typ, "name": name, "size": 20,
                 "path": b.AD_ARCHIVE_DIR + "/" + name}
                for typ, name in (("file",good), ("symlink",good), ("file","other.tar.bz2"),
                                  ("file","../" + good))]
        repo = Mock()
        repo.call.side_effect = [json.dumps([{"id":full}]), "\n".join(map(json.dumps,rows))]
        pinned, files = b.ad_archives(repo, full[:8])
        self.assertEqual(pinned, full)
        self.assertEqual(len(files), 1)
        self.assertEqual(files[0]["name"],good)
        repo.call.assert_called_with("ls","--json",full,b.AD_ARCHIVE_DIR)

    def test_ambiguous_snapshot(self):
        repo = Mock()
        repo.call.return_value = json.dumps([{"id":"a"*64},{"id":"a"*63+"b"}])
        with self.assertRaises(b.Problem):
            b.ad_archives(repo,"a"*8)

    def make_archive(self, path, extra=None):
        with tarfile.open(path, "w:bz2") as f:
            for n in ("private/sam.ldb", "etc/smb.conf"):
                entry = tarfile.TarInfo(n)
                entry.size = 3
                f.addfile(entry, io.BytesIO(b"abc"))
            if extra:
                f.addfile(extra)

    def test_tar_safety(self):
        with tempfile.TemporaryDirectory() as d:
            p = pathlib.Path(d) / "backup.tar.bz2"
            self.make_archive(p)
            b.ad_verify_tar(p, 100000)
            for entry in ("../escape", "/etc/shadow", "link"):
                t = tarfile.TarInfo(entry)
                if entry == "link":
                    t.type, t.linkname = tarfile.SYMTYPE, "/etc"
                self.make_archive(p, t)
                with self.assertRaises(b.Problem):
                    b.ad_verify_tar(p, 100000)
            self.make_archive(p)
            with self.assertRaises(b.Problem):
                b.ad_verify_tar(p, 1)

    def test_refuses_existing_dc_or_member(self):
        for role in ("active directory domain controller", "member server"):
            with patch.object(b.shutil, "which", return_value="/usr/bin/test"), patch.object(b, "run", return_value=role):
                with self.assertRaises(b.Problem):
                    b.ad_clean_host()

    def test_refuses_running_samba(self):
        with patch.object(b.shutil,"which",return_value="/usr/bin/test"), patch.object(b,"run",return_value="standalone server"), patch.object(b,"quiet",return_value=True):
            with self.assertRaises(b.Problem):
                b.ad_clean_host()

    def test_restore_never_targets_live_paths_or_starts_service(self):
        with tempfile.TemporaryDirectory() as d:
            archive = "samba-backup-example.tar.bz2"
            full = "a"*64
            sample = pathlib.Path(d)/"sample"
            self.make_archive(sample)
            payload = sample.read_bytes()
            progress = Mock()
            progress.d = {}
            calls = []
            def command(args, env=None, output=None):
                calls.append(args)
                if output:
                    output.write(payload)
                else:
                    dest = pathlib.Path(next(a.split("=",1)[1] for a in args if a.startswith("--targetdir=")))
                    (dest/"private").mkdir()
                    (dest/"etc").mkdir()
                    (dest/"private/sam.ldb").write_text("data")
                    (dest/"etc/smb.conf").write_text("conf")
            def run(*args, **kw):
                if "server role" in args[2]:
                    return "active directory domain controller"
                return str(pathlib.Path(args[-1]).parent.parent/"private")
            repo = Mock()
            repo.cmd.side_effect = lambda *args: ["restic",*args]
            with patch.object(b,"ad_clean_host"), patch.object(b,"ad_secure_base",return_value=d), patch.object(b,"Repo",return_value=repo), patch.object(b,"ad_archives",return_value=(full,[{"name":archive,"path":b.AD_ARCHIVE_DIR+"/"+archive,"size":len(payload)}])), patch.object(b,"ad_command",side_effect=command), patch.object(b,"run",side_effect=run):
                b.ad_restore(Mock(),"medium",full,archive,"newdc","192.0.2.5",progress)
            self.assertEqual(len(calls),2)
            self.assertEqual(calls[1][:4],["samba-tool","domain","backup","restore"])
            self.assertIn("--newservername=NEWDC",calls[1])
            self.assertTrue(any(x.startswith("--targetdir="+d+"/NEWDC-") for x in calls[1]))
            self.assertFalse(any("systemctl" in c for c in calls))


if __name__ == "__main__":
    unittest.main()
