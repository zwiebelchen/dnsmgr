import json
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch
import container_core as c

IMAGE="docker.io/library/nginx:stable"
ID="a"*64
SERVICE={"engine":"docker","name":"web","image":IMAGE,"host_ip":"127.0.0.1","host_port":"8080","container_port":"80"}
def reply(s=""):
    return subprocess.CompletedProcess([],0,s,"")

class ContainerTests(unittest.TestCase):
    def test_engines_are_local(self):
        self.assertIn("unix:///var/run/docker.sock",c.engine("docker"))
        self.assertIn("--remote=false",c.engine("podman"))
        with self.assertRaises(c.Error):c.engine("remote")
    def test_reference_and_names(self):
        self.assertEqual(c.image_ref(IMAGE),IMAGE)
        for value in ("--privileged","nginx:stable","foo/bar:stable","docker.io/../foo","docker.io/foo;id"):
            with self.assertRaises(c.Error):c.image_ref(value)
        with self.assertRaises(c.Error):c.name("../../tmp")
    def test_port_binding(self):
        self.assertEqual(c.port_spec(SERVICE),"127.0.0.1:8080:80/tcp")
        for value in ("0.0.0.0","224.0.0.1","::","not-ip"):
            with self.assertRaises(c.Error):c.port_spec({**SERVICE,"host_ip":value})
        with patch.object(c,"run",return_value=reply('[{"addr_info":[{"family":"inet","local":"192.168.1.2"}]}]')):
            with self.assertRaises(c.Error):c.port_spec({**SERVICE,"host_ip":"192.168.1.2"})
            self.assertEqual(c.port_spec({**SERVICE,"host_ip":"192.168.1.2","expose":True}),"192.168.1.2:8080:80/tcp")
            with self.assertRaises(c.Error):c.port_spec({**SERVICE,"host_ip":"192.168.1.3","expose":True})
    def test_volume_inspection(self):
        for opts,driver,ok in (({},"local",True),({"device":"/"},"local",False),({},"plugin",False)):
            with patch.object(c,"cmd",return_value=reply(json.dumps([{"Name":"data","Driver":driver,"Options":opts}]))):
                if ok:self.assertEqual(c.local_volume("docker","data"),"data")
                else:
                    with self.assertRaises(c.Error):c.local_volume("docker","data")
    @patch.object(c,"container_list",return_value=[])
    @patch.object(c,"require")
    @patch.object(c,"cmd",return_value=reply("sha256:"+ID+"\n"))
    @patch.object(c,"run")
    def test_run_immutable_and_confirm(self,run,cmd,require,ls):
        plan=c.run_plan(SERVICE)
        self.assertEqual(plan["args"][-1],"sha256:"+ID)
        self.assertIn("--pull=never",plan["args"])
        self.assertIn("no-new-privileges",plan["args"])
        with self.assertRaises(c.Error):c.run_apply({**SERVICE,"hash":"wrong","confirm":"web"})
        run.assert_not_called()
        c.run_apply({**SERVICE,"hash":plan["hash"],"confirm":"web"})
        run.assert_called_once_with(plan["args"],timeout=180)
    @patch.object(c,"require")
    @patch.object(c,"cmd")
    def test_rm_running_blocked(self,cmd,require):
        with patch.object(c,"container_list",return_value=[{"id":ID,"name":"web","state":"running"}]):
            with self.assertRaises(c.Error):c.container_action({"engine":"docker","id":ID,"operation":"rm","confirm":"web"})
        cmd.assert_not_called()
    def test_compose_canonical(self):
        s=c.service({**SERVICE,"volume":"data","target":"/srv"},"docker",False)
        conf=json.loads(c.render_project([s]))
        self.assertEqual(conf["volumes"]["data"],{"external":True,"name":"data"})
        self.assertEqual(conf["services"]["web"]["pull_policy"],"never")
        self.assertNotIn("privileged",conf["services"]["web"])
        with self.assertRaises(c.Error):c.render_project([s,s])
        with self.assertRaises(c.Error):c.render_project([{**s,"privileged":True}])
        self.assertIn("/dev/null",c.compose_args("project",Path("/tmp/compose.json")))
    def test_manifest_tamper(self):
        with tempfile.TemporaryDirectory() as tmp,patch.object(c,"ROOT",Path(tmp)),patch.object(c,"trusted_file"):
            f=Path(tmp)/"project";f.mkdir()
            s=c.service(SERVICE,"docker",False)
            (f/"services.json").write_text(json.dumps([s]))
            m=f/"compose.json";m.write_text(c.render_project([s]))
            self.assertEqual(c.manifest("project")[1],[s])
            m.write_text('{"services":{"web":{"privileged":true}}}')
            with self.assertRaises(c.Error):c.manifest("project")
    def test_foreign_compose_project(self):
        f=Path("/var/lib/ice2k/compose/project/compose.json")
        with patch.object(c,"cmd",side_effect=[reply(ID),reply("{}")]):
            with self.assertRaises(c.Error):c.project_owned("project",f,[{"name":"web"}])
        labels={"com.docker.compose.project.config_files":str(f),"com.docker.compose.project.working_dir":str(f.parent),"com.docker.compose.service":"web"}
        with patch.object(c,"cmd",side_effect=[reply(ID),reply(json.dumps(labels))]):
            c.project_owned("project",f,[{"name":"web"}])
    def test_apt_plan_allowlist(self):
        with patch.object(c,"apt_preview",return_value=([],"plan","hash")) as preview:
            self.assertEqual(c.package_plan({"group":"docker"})["hash"],"hash")
            preview.assert_called_once_with(["docker.io","docker-compose"])
        with self.assertRaises(c.Error):c.package_plan({"group":"--force"})
        with patch.object(c,"apt_apply") as apply:
            with self.assertRaises(c.Error):c.package_apply({"group":"docker","confirm":"docker","maintenance":False,"hash":"hash"})
            apply.assert_not_called()

if __name__=="__main__":unittest.main()
