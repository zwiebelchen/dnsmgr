import json,unittest
from unittest.mock import patch
import drbd_core as core
class Tests(unittest.TestCase):
    def plan(self,**changes):
        return core.make_plan({"name":"data","minor":"0","port":"7789","bytes":"1073741824","nodes":"a,192.168.10.1,/dev/vg/data b,192.168.10.2,/dev/vg/data c,192.168.10.3,none"}|changes)
    def test_quorum(self):
        p=self.plan();s=p["config"]
        for term in ("auto-promote no","quorum majority","on-no-quorum io-error","protocol C","allow-two-primaries no","disk none","hosts a b c"):self.assertIn(term,s)
        self.assertEqual(p["size"],1073741824);self.assertEqual(p["hash"],core.digest(s))
    def test_invalid(self):
        for d in ({"name":"a;bad"},{"minor":"-1"},{"port":"0"},{"bytes":"1"},{"nodes":"a,1.1.1.1,/dev/sda b,1.1.1.2,/dev/vg/data c,1.1.1.3,none"},{"nodes":"a,1.1.1.1,none b,1.1.1.2,/dev/vg/data c,1.1.1.3,none"},{"nodes":"a,1.1.1.1,/dev/vg/data b,1.1.1.1,/dev/vg/data c,1.1.1.3,none"}):
            with self.assertRaises(core.Error):self.plan(**d)
    def test_kernel_guard(self):
        for v in (None,(8,4,11),(9,0,17)):
            with patch("drbd_core.kernel_version",return_value=v),patch("drbd_core.installed",return_value=True):
                with self.assertRaises(core.Error):core.require9()
    def test_status(self):
        r=core.parse_status(json.dumps([{"name":"a","role":"Secondary","devices":[{"minor":0,"disk-state":"UpToDate","quorum":True}],"connections":[{"peer-node-id":2,"peer-devices":[{"replication-state":"SyncSource","out-of-sync":12}]}]}]))
        self.assertTrue(r[0]["devices"][0]["quorum"]);self.assertEqual(r[0]["connections"][0]["peer_devices"][0]["out-of-sync"],12)
        with self.assertRaises(core.Error):core.parse_status("{}")
    def test_pcs_disabled(self):
        a=core.cluster_args("drbd-data","data")
        self.assertIn("promoted-max=1",a);self.assertIn("--disabled",a);self.assertNotIn("--force",a)
    def test_lv_guard(self):
        for p in ("/dev/sda","/dev/mapper/foo","/dev/vg/../x","/tmp/x"):
            with self.assertRaises(core.Error):core.lv_path(p)
    def test_metadata_requires_exact_confirmation(self):
        p=self.plan()
        with patch("drbd_core.require9"),patch("drbd_core.managed",return_value=(p,None)),patch("drbd_core.local_node",return_value=p["nodes"][0]),patch("drbd_core.ensure_inactive"),patch("drbd_core.run") as run:
            with self.assertRaises(core.Error):core.metadata({"name":"data","confirm":"other","empty":True})
            run.assert_not_called()
if __name__=="__main__":unittest.main()
