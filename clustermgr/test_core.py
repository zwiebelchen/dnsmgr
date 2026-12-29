import unittest
from unittest.mock import patch
import core

MON='''<pacemaker-result><summary><current_dc present="true" with_quorum="true"/></summary>
<nodes><node name="a" online="true"/><node name="b" online="true"/><node name="c" online="true"/></nodes>
<resources><resource id="f" resource_agent="stonith:example" role="Started" active="true"/>
<resource id="vip" resource_agent="ocf:heartbeat:IPaddr2" role="Stopped" active="false"/></resources></pacemaker-result>'''
CIB='''<cib><configuration><crm_config><cluster_property_set id="props">
<nvpair name="stonith-enabled" value="true"/><nvpair name="no-quorum-policy" value="stop"/></cluster_property_set></crm_config>
<resources><primitive id="f" class="stonith"/></resources></configuration></cib>'''
class Tests(unittest.TestCase):
    def test_inventory(self):
        c=core.parse_status(MON,CIB)
        self.assertTrue(c["quorate"]);self.assertEqual(c["fence_devices"],["f"])
        self.assertEqual(len(c["nodes"]),3);self.assertEqual(len(c["resources"]),2)
    def test_policy_guard(self):
        for mon,cib in [(MON.replace('with_quorum="true"','with_quorum="false"'),CIB),
                        (MON,CIB.replace('value="stop"','value="ignore"')),
                        (MON,CIB.replace('value="true"','value="false"')),
                        (MON.replace('active="true"','active="false"'),CIB)]:
            with patch("core.status",return_value={"cluster":core.parse_status(mon,cib)}):
                with self.assertRaises(core.Error):core.safe_cluster({"fencing_tested":True})
    def test_fence_ack(self):
        with patch("core.status",return_value={"cluster":core.parse_status(MON,CIB)}):
            with self.assertRaises(core.Error):core.safe_cluster({})
            self.assertTrue(core.safe_cluster({"fencing_tested":True})["quorate"])
    def test_standby(self):
        with patch("core.status",return_value={"cluster":core.parse_status(MON,CIB)}),patch("core.run") as call:
            core.node_action("standby",{"node":"a","fencing_tested":True})
            self.assertEqual(call.call_args.args[0],["pcs","node","standby","a"])
            with self.assertRaises(core.Error):core.node_action("standby",{"node":"not-member","fencing_tested":True})
    def test_vip_disabled(self):
        data={"id":"test","ip":"192.0.2.10","prefix":24}
        self.assertEqual(core.vip_args(data)[-1],"--disabled")
        for ip in ("127.0.0.1","0.0.0.0","192.0.2.0","192.0.2.255"):
            with self.assertRaises(core.Error):core.vip_args(data|{"ip":ip})
    def test_names_and_password(self):
        self.assertEqual(core.nodes("a b c"),["a","b","c"])
        for value in ("a b","a b a","a b --force","a b c..example"):
            with self.assertRaises(core.Error):core.nodes(value)
        with self.assertRaises(core.Error):core.password("test:longpassword")
    def test_new_node_guard(self):
        with patch("core.Path.exists",return_value=True),patch("core.run") as call:
            with self.assertRaises(core.Error):core.prepare({"password":"very-long-password"})
            call.assert_not_called()
if __name__=="__main__":unittest.main()
