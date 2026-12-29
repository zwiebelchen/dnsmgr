"""Fixed-action container worker (local host only, root via Cockpit)."""
import json,os,sys
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parent))
import container_core as c
def main():
    if os.geteuid()!=0:raise c.Error("Administrator authorization required.")
    r=json.load(sys.stdin);a=r["action"];d=r.get("data") or {}
    args={"status":lambda:c.status(),"packages-plan":lambda:c.package_plan(d),"packages-apply":lambda:c.package_apply(d),"docker-start":lambda:c.docker_start(d),
          "containers":lambda:c.container_list(d["engine"]),"images":lambda:c.image_list(d["engine"]),"volumes":lambda:c.volumes(d["engine"]),"networks":lambda:c.networks(d["engine"]),
          "pull":lambda:c.image_pull(d),"container-action":lambda:c.container_action(d),"resource-create":lambda:c.resource_create(d),
          "run-plan":lambda:c.run_plan(d),"run-apply":lambda:c.run_apply(d),"compose-list":lambda:c.compose_list(),"projects":lambda:c.project_inventory(),
          "project-plan":lambda:c.project_plan(d),"project-apply":lambda:c.project_apply(d),"project-action":lambda:c.project_action(d)}
    if a not in args:raise c.Error("Unknown action.")
    # All replies follow the existing worker envelope, including list results.
    return {"value":args[a]()}
if __name__=="__main__":
    try:print(json.dumps({"ok":True,"result":main()}))
    except (ValueError,KeyError,OSError,TypeError) as exc:print(json.dumps({"ok":False,"error":str(exc)}));sys.exit(1)
