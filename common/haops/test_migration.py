import base64
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch,MagicMock
import migration_core as c

RAW=b"\x00\x00\x00\x0bssh-ed25519\x00\x00\x00\x20"+b"X"*32
KEY="ssh-ed25519 "+base64.b64encode(RAW).decode()
FP="SHA256:"+base64.b64encode(hashlib.sha256(RAW).digest()).decode().rstrip("=")
def reply(s="",stderr=""):return subprocess.CompletedProcess([],0,s,stderr)
class MigrationTests(unittest.TestCase):
    def test_key_fingerprint(self):
        self.assertEqual(c.key(KEY+" comment"),(KEY,FP))
        for value in ("ssh-rsa xxx","ssh-ed25519 bad","ssh-ed25519 "+base64.b64encode(b"x"*51).decode()):
            with self.assertRaises(c.Error):c.key(value)
    def test_inputs(self):
        for v in ("-oProxyCommand=x","foo;id","foo..bar","root@foo"):
            with self.assertRaises(c.Error):c.host(v)
        for v in ("/etc","/srv/../etc","/","/srv/file name","/srv//x"):
            with self.assertRaises(c.Error):c.path(v)
        with self.assertRaises(c.Error):c.job_name("../x")
        with self.assertRaises(c.Error):c.port("65536")
    def test_authorize_exact_read_only(self):
        with patch.object(c,"path",return_value=Path("/srv/data")),patch.object(c.Path,"is_file",return_value=True),patch.object(c,"auth_read",return_value=("old-key\n",True)),patch.object(c,"atomic_replace") as write,patch.object(c,"status",return_value={}):
            c.authorize({"source":"/srv/data","key":KEY,"confirm":FP,"read_verified":True})
            text=write.call_args.args[1]
            self.assertIn('restrict,command="/usr/bin/rrsync -ro /srv/data" '+KEY,text)
            self.assertTrue(text.startswith("old-key\n"))
        with patch.object(c,"path",return_value=Path("/srv/data")),patch.object(c,"auth_read") as read:
            with self.assertRaises(c.Error):c.authorize({"source":"/srv/data","key":KEY,"confirm":"wrong","read_verified":True})
            read.assert_not_called()
    def test_revocation_preserves_other_keys(self):
        line=c.auth_line(KEY,Path("/srv/data"))
        with patch.object(c,"auth_read",return_value=("unrelated\n"+line+"\n",True)),patch.object(c,"atomic_replace") as write,patch.object(c,"status",return_value={}):
            c.revoke({"key":KEY,"confirm":FP})
            self.assertEqual(write.call_args.args[1],"unrelated\n")
    @patch.object(c,"job")
    @patch.object(c,"run")
    def test_plan_hash_stable_and_verify_only_delete(self,run,job):
        r=MagicMock();r.exists.return_value=True
        job.return_value=({"job":"j"},r,Path("/srv/stage"),["/usr/bin/rsync","-a","--","root@source:/","/srv/stage/data/"])
        run.return_value=reply("Number of files: 4\nsent 1 bytes received 2 bytes 3 bytes/sec\n")
        p=c.simulate({})
        run.return_value=reply("Number of files: 4\nsent 1 bytes received 2 bytes 99 bytes/sec\n")
        self.assertEqual(p["hash"],c.simulate({})["hash"])
        self.assertNotIn("--delete",run.call_args.args[0])
        c.simulate({},True)
        self.assertIn("--dry-run",run.call_args.args[0])
        self.assertIn("--delete",run.call_args.args[0])
        self.assertIn("--checksum",run.call_args.args[0])
    @patch.object(c,"job")
    @patch.object(c,"simulate",return_value={"hash":"valid"})
    @patch.object(c,"run",return_value=reply("OK"))
    def test_transfer_confirm_no_delete(self,run,simulate,job):
        r=MagicMock();r.exists.return_value=True
        args=["/usr/bin/rsync","-a","--","root@source:/","/srv/stage/data/"]
        job.return_value=({"job":"j"},r,Path("/srv/stage"),args)
        with self.assertRaises(c.Error):c.transfer({"confirm":"j","ids_verified":True,"hash":"changed"})
        run.assert_not_called()
        c.transfer({"confirm":"j","ids_verified":True,"hash":"valid"})
        self.assertEqual(run.call_args.args[0],[args[0],"--partial",*args[1:]])
        self.assertNotIn("--delete",run.call_args.args[0])
if __name__=="__main__":unittest.main()
