import copy
import subprocess
import unittest
from unittest.mock import patch
import core as c

CHECK={"node":"a","workloads_verified":True,"fencing_tested":True}
Q="Expected votes: 3\nTotal votes: 3\nQuorum: 2\nFlags: Quorate\n"
LIST="Nodeid Votes Name\n1 1 a (local)\n2 1 b\n3 1 c\n"
APT="Inst pacemaker [3.0.0-1] (3.0.1-1 Debian:stable [amd64])\nConf pacemaker (3.0.1-1 Debian:stable [amd64])\n"
def reply(s=""):
    return subprocess.CompletedProcess([],0,s,"")
def cluster():
    return {"nodes":[dict(name=n,online=True,standby=n=="a",unclean=False,maintenance=False) for n in "abc"],
            "fence_devices":["f"],"resources":[{"id":"f","active":True,"failed":False,"nodes":"b"}],"failures":False}
class Rolling(unittest.TestCase):
    def test_quorum_projection(self):
        for q,l,ok in ((Q,LIST,True),(Q.replace("Quorum: 2","Quorum: 3"),LIST,False),
                       (Q,LIST.replace("2 1 b","2 2 b"),False),(Q.replace("Quorate","Quorate 2Node"),LIST,False)):
            with patch.object(c,"run",side_effect=[reply(q),reply(l)]):
                if ok:c.rolling_votes(cluster())
                else:
                    with self.assertRaises(c.Error):c.rolling_votes(cluster())
        two=cluster();two["nodes"].pop();two["witness"]={"connected":True}
        with patch.object(c,"run",side_effect=[reply(Q.replace("Quorate","Quorate Qdevice")),reply(LIST.replace("3 1 c","0 1 Qdevice"))]):
            c.rolling_votes(two)
    def test_drain_guard(self):
        good=cluster()
        cases=[]
        for key,val in (("online",False),("maintenance",True),("standby",True)):
            b=copy.deepcopy(good);b["nodes"][1][key]=val;cases.append(b)
        for key,val in (("failed",True),("pending",True),("nodes","a"),("nodes",""),("managed",False)):
            b=copy.deepcopy(good);b["resources"][0][key]=val;cases.append(b)
        for obj in [good]+cases:
            with patch.object(c,"safe_cluster",return_value=obj),patch.object(c,"rolling_node",return_value="a"),patch.object(c,"rolling_votes"):
                if obj==good:self.assertEqual(c.rolling_check(CHECK,True),"a")
                else:
                    with self.assertRaises(c.Error):c.rolling_check(CHECK,True)
        with patch.object(c,"safe_cluster",return_value=good),patch.object(c,"rolling_node",return_value="a"):
            with self.assertRaises(c.Error):c.rolling_check({**CHECK,"node":"b"},True)
    @patch.object(c,"rolling_check",return_value="a")
    @patch.object(c,"rolling_status",return_value={"rolling":{}})
    def test_apt_preview_guards(self,status,check):
        for plan,ok in ((APT,True),(APT.replace("3.0.1-1","4.0.0-1"),False),
                        ("Remv pkg [1]\n",False),("Inst new (1 Debian:stable [amd64])\n",False)):
            with patch.object(c,"run",return_value=reply(plan)):
                if ok:self.assertIn("hash",c.rolling_plan(CHECK)["rolling"])
                else:
                    with self.assertRaises(c.Error):c.rolling_plan(CHECK)
    @patch.object(c,"rolling_check",return_value="a")
    @patch.object(c,"rolling_status",return_value={"rolling":{}})
    @patch.object(c,"rolling_plan",return_value={"rolling":{"hash":"good"}})
    @patch.object(c,"run")
    def test_approve_exact_plan(self,run,plan,status,check):
        data={**CHECK,"confirm":"a","compatibility_verified":True}
        with self.assertRaises(c.Error):c.rolling_upgrade({**data,"hash":"changed"})
        run.assert_not_called()
        c.rolling_upgrade({**data,"hash":"good"})
        args=run.call_args.args[0]
        self.assertIn("--no-remove",args)
        self.assertEqual(args[-1],"upgrade")
        self.assertNotIn("reboot",args)
    @patch.object(c,"rolling_check",return_value="a")
    @patch.object(c,"rolling_status",return_value={"rolling":{}})
    @patch.object(c,"run",return_value=reply())
    def test_persistent_standby_and_rejoin(self,run,status,check):
        c.rolling_drain(CHECK)
        self.assertEqual(run.call_args.args[0],["crm_standby","--node","a","--lifetime","forever","--update","on"])
        with patch.object(c,"REBOOT_REQUIRED") as marker:
            marker.exists.return_value=True
            with self.assertRaises(c.Error):c.rolling_rejoin({**CHECK,"confirm":"a","health_verified":True})
            marker.exists.return_value=False
            with self.assertRaises(c.Error):c.rolling_rejoin({**CHECK,"confirm":"a"})
            c.rolling_rejoin({**CHECK,"confirm":"a","health_verified":True})
            self.assertEqual(run.call_args.args[0],["crm_standby","--node","a","--lifetime","forever","--update","off"])
    @patch.object(c,"rolling_check",return_value="a")
    @patch.object(c,"rolling_status",return_value={"rolling":{}})
    @patch.object(c,"run",return_value=reply())
    def test_explicit_reboot(self,run,status,check):
        with self.assertRaises(c.Error):c.rolling_reboot({**CHECK,"confirm":"b"})
        run.assert_not_called()
        c.rolling_reboot({**CHECK,"confirm":"a"})
        self.assertEqual(run.call_args.args[0],["systemctl","--no-block","reboot"])

if __name__=="__main__":unittest.main()
