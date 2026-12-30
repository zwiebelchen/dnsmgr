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
    def test_mount_guard(self):
        with tempfile.TemporaryDirectory() as d:
            with patch("smb_core.run",return_value=type("P",(),{"returncode":0,"stdout":'{"filesystems":[{"target":"/","fstype":"ext4","uuid":"abc"}]}'})()):
                with self.assertRaises(core.Error):core.exact_mount(d,"a"*32)
    def test_dc_guard(self):
        with patch("smb_core.installed",return_value=False),patch("smb_core.testparam",return_value="active directory domain controller"):
            with patch("smb_core.SMB") as f:
                f.exists.return_value=True
                with self.assertRaises(core.Error):core.ensure_file_server()
if __name__=="__main__":unittest.main()
