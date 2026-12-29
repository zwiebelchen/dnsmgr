import unittest
from unittest.mock import patch
from types import SimpleNamespace
import core
from test_core import MON,CIB
class Extensions(unittest.TestCase):
    def test_two_node_guard(self):
        c=core.parse_status(MON,CIB);c["nodes"].pop()
        with patch("core.status",return_value={"cluster":c}):
            with self.assertRaises(core.Error):core.safe_cluster({"fencing_tested":True})
            c["witness"]={"connected":True}
            self.assertTrue(core.safe_cluster({"fencing_tested":True})["quorate"])
    def test_witness(self):
        a=SimpleNamespace(returncode=0,stdout="Expected votes: 3\nFlags: Quorate Qdevice\n")
        b=SimpleNamespace(returncode=0,stdout="State: Connected\nAlgorithm: Fifty-Fifty split\nTLS active: Yes (client certificate sent)\n")
        with patch("core.run",side_effect=[a,b]):self.assertTrue(core.witness_status()["connected"])
        a.stdout="Expected votes: 3\nFlags: 2Node Quorate Qdevice\n"
        with patch("core.run",side_effect=[a,b]):self.assertFalse(core.witness_status()["connected"])
    def test_ipmi(self):
        d={"id":"fence01","node":"node1","user":"operator","ip":"192.168.10.2"}
        args=core.fence_args(d)
        self.assertIn("lanplus=1",args);self.assertIn("cipher=17",args)
        self.assertNotIn("password=", " ".join(args))
        with self.assertRaises(core.Error):core.fence_args(d|{"node":"a;exit"})
    def test_vrrp(self):
        d={"interface":"eth0","source":"192.168.10.10","peer":"192.168.10.11","vip":"192.168.10.20/24",
           "vrid":10,"priority":120,"service":"haproxy","stateless":True,"ip_verified":True}
        cfg=core.vrrp_config(d);self.assertIn("nopreempt",cfg);self.assertIn("weight 0",cfg)
        for change in ({"service":"samba"},{"peer":"192.168.11.11"},{"ip_verified":False},{"interface":"eth0;sh"}):
            with self.assertRaises(core.Error):core.vrrp_config(d|change)
    def test_no_local_fence(self):
        with patch("core.idle_cluster",return_value=core.parse_status(MON,CIB)),patch("core.run",return_value=SimpleNamespace(stdout="a\n")) as r:
            with self.assertRaises(core.Error):core.test_fence({"node":"a","confirm":"a"})
            r.assert_called_once_with(["crm_node","-n"])
    def test_no_arbitrary_resource(self):
        c={"simple":{"vip":"vip"}}
        with patch("core.safe_cluster",return_value=c),patch("core.run") as r:
            with self.assertRaises(core.Error):core.change_resource("enable",{"id":"fence","dependencies_verified":True})
            r.assert_not_called()
if __name__=="__main__":unittest.main()
