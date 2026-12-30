import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch
import iscsi_core as core

P3 = """iSCSI Transport Class version 2.0-870
version 2.1.9
Target: iqn.2005-10.example.san:daten (non-flash)
\tCurrent Portal: 192.0.2.10:3260,1
\tPersistent Portal: 192.0.2.10:3260,1
\t\tIface Name: default
\t\tIface IPaddress: 192.0.2.5
\t\tSID: 3
\t\tiSCSI Session State: LOGGED_IN
\t\tusername: chapuser
\t\tHeaderDigest: CRC32C
\t\tDataDigest: None
\t\t\tAttached scsi disk sdb\t\tState: running
\tCurrent Portal: [2001:db8::1]:3260,2
\t\tIface Name: eth1
\t\tSID: 4
\t\tusername: <empty>
"""
NODE = """# BEGIN RECORD 2.1.9
node.name = iqn.2005-10.example.san:daten
node.tpgt = 1
node.startup = automatic
iface.iscsi_ifacename = default
node.session.auth.authmethod = CHAP
node.session.auth.username = chapuser
node.conn[0].address = 2001:db8::1
node.conn[0].port = 3260
node.conn[0].iscsi.HeaderDigest = None
# END RECORD
"""


class IscsiTest(unittest.TestCase):
    def test_sessions(self):
        a, b = core.parse_sessions(P3)
        self.assertEqual((a["sid"], a["portal"], a["tpg"], a["source"], a["chap"], a["header"], a["devices"]), ("3", "192.0.2.10:3260", "1", "192.0.2.5", True, "CRC32C", ["sdb"]))
        self.assertEqual((b["sid"], b["portal"], b["iface"], b["chap"], b["devices"]), ("4", "[2001:db8::1]:3260", "eth1", False, []))

    def test_nodes(self):
        n = core.parse_nodes(NODE)[0]
        self.assertEqual((n["portal"], n["automatic"], n["chap"]), ("[2001:db8::1]:3260", True, "chapuser"))

    def test_input(self):
        self.assertEqual(core.portal("192.0.2.1", True), "192.0.2.1:3260")
        self.assertEqual(core.portal("[2001:db8::1]", True), "[2001:db8::1]:3260")
        for bad in ("-x", "a b", "a:0", "a:99999", "a;b:1", ""):
            with self.assertRaises(core.Error):
                core.portal(bad, True)
        for bad in ("daten", "iqn.x y", "iqn.a;b", "iqn." + "x" * 300):
            with self.assertRaises(core.Error):
                core.iqn(bad)

    def test_secret_goes_into_the_file_only(self):
        with tempfile.TemporaryDirectory() as t:
            d = Path(t) / "iqn.a:b" / "192.0.2.10,3260,1"
            d.mkdir(parents=True)
            f = d / "default"
            f.write_text("# BEGIN RECORD\nnode.session.auth.password = alt\n# END RECORD\n")
            n = {"target": "iqn.a:b", "portal": "192.0.2.10:3260", "tpg": "1", "iface": "default"}
            with patch("iscsi_core.trusted_file"), patch("hostops.trusted_file", return_value=f.stat()), patch("hostops.root_dir"):
                core.set_secret(n, "node.session.auth.password", "geheim-123456", Path(t))
            self.assertEqual(f.read_text(), "# BEGIN RECORD\nnode.session.auth.password = geheim-123456\n# END RECORD\n")
            self.assertEqual([x.name for x in d.iterdir()], ["default"])
            with self.assertRaises(core.Error):
                core.set_secret(n, "node.session.auth.password", "kurz", Path(t))

    def test_logout_refused_while_in_use(self):
        with patch("iscsi_core.adm", return_value=P3) as adm, patch("iscsi_core.busy", return_value=["/dev/sdb1"]):
            with self.assertRaisesRegex(core.Error, "/dev/sdb1"):
                core.logout({"target": "iqn.2005-10.example.san:daten"})
            self.assertFalse(any("--logout" in c.args[0] for c in adm.call_args_list))

    def test_logout_one_multipath_way(self):
        with patch("iscsi_core.adm", return_value=P3) as adm, patch("iscsi_core.disks", return_value=[{"multipath": "mpatha"}]), patch("iscsi_core.status", return_value={}), patch("iscsi_core.busy", side_effect=AssertionError):
            core.logout({"sid": "3"})
            self.assertIn(["-m", "session", "-r", "3", "--logout"], [c.args[0] for c in adm.call_args_list])


if __name__ == "__main__":
    unittest.main()
