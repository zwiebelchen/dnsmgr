import os
import subprocess
import time
import unittest
from pathlib import Path
from unittest.mock import patch,MagicMock
import jit_core as c

ID="a"*24
D={"user":"alice","action":"status","service":"apache2.service","minutes":"30"}
def lease(now=10000):
    return {"id":ID,"user":"alice","uid":1001,"action":"status","service":"apache2.service","issued":now,"expires":now+1800}
class JitTests(unittest.TestCase):
    def test_exact_task(self):
        for action,service in (("shell","apache2.service"),("restart","evil.service"),("logs","--all")):
            with self.assertRaises(c.Error):c.command(action,service)
        self.assertEqual(c.command("logs","apache2.service"),["/usr/bin/journalctl","--no-pager","--unit","apache2.service","--lines","100"])
    @patch.object(c,"account",return_value=1001)
    @patch.object(c,"active_account")
    def test_plan_and_confirmation(self,active,acct):
        plan=c.plan(D)
        self.assertEqual(plan["minutes"],30)
        for minutes in ("0","121","-1","1.5"):
            with self.assertRaises(c.Error):c.plan({**D,"minutes":minutes})
        with patch.object(c,"run") as run:
            with self.assertRaises(c.Error):c.grant({**D,"hash":"wrong","confirm":"alice","scope_verified":True})
            run.assert_not_called()
    def test_rule_has_exact_command_and_expiry(self):
        r=c.rule(lease())
        self.assertIn("NOTBEFORE=19700101024640Z NOTAFTER=19700101031640Z",r)
        self.assertIn("NOSETENV: NOPASSWD:",r)
        self.assertTrue(r.endswith("--execute "+ID+"\n"))
        self.assertNotIn("*",r)
        with self.assertRaises(c.Error):c.sudo_path("../etc/sudoers")
    @patch.object(c,"account",return_value=1001)
    def test_account_binding(self,acct):
        self.assertEqual(c.valid_meta(lease(),ID)["uid"],1001)
        with self.assertRaises(c.Error):c.valid_meta({**lease(),"uid":1002},ID)
        with self.assertRaises(c.Error):c.valid_meta({**lease(),"expires":100000},ID)
    @patch.object(c.os,"geteuid",return_value=0)
    @patch.object(c,"read_meta",return_value=lease())
    @patch.object(c,"trusted_file")
    @patch.object(c,"sudo_path")
    @patch.object(c,"active_account")
    @patch.object(c,"audit")
    @patch.object(c,"run",return_value=subprocess.CompletedProcess([],0,"OK",""))
    def test_execute_exact_user_time_rule(self,run,audit,active,sudo_path,trusted,read,uid):
        sudo_path.return_value.read_text.return_value=c.rule(lease())
        with patch.dict(os.environ,{"SUDO_UID":"1001","SUDO_USER":"alice"},clear=True),patch.object(c.time,"time",return_value=10001):
            self.assertEqual(c.execute(ID)["exit"],0)
            run.assert_called_once_with(c.command("status","apache2.service"),check=False,timeout=120)
        run.reset_mock()
        with patch.dict(os.environ,{"SUDO_UID":"1002","SUDO_USER":"alice"},clear=True),patch.object(c.time,"time",return_value=10001):
            with self.assertRaises(c.Error):c.execute(ID)
        with patch.dict(os.environ,{"SUDO_UID":"1001","SUDO_USER":"alice"},clear=True),patch.object(c.time,"time",return_value=11800):
            with self.assertRaises(c.Error):c.execute(ID)
        run.assert_not_called()
if __name__=="__main__":unittest.main()
