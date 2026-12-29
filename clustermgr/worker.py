"""Root worker for fixed, validated operations; secrets only via stdin."""
import json, os, sys
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parent))
import core

def main():
    if os.geteuid()!=0:
        raise core.Error("Administrator authorization required.")
    data=json.load(sys.stdin)
    action=data["action"]; params=data.get("data") or {}
    if action=="status": return core.status()
    if action=="install": return core.install(params["packages"])
    if action=="prepare": return core.prepare(params)
    if action=="setup": return core.setup(params)
    if action in ("standby","unstandby"): return core.node_action(action,params)
    if action=="vip": return core.create_vip(params)
    if action=="optional-install": return core.optional_install(params)
    if action=="witness-setup": return core.setup_witness(params)
    if action=="witness-attach": return core.attach_witness(params)
    if action=="fence-secret": return core.fence_secret(params)
    if action=="fence-add": return core.add_fence(params)
    if action=="fence-test": return core.test_fence(params)
    if action=="service-resource": return core.service_resource(params)
    if action in ("enable","disable"): return core.change_resource(action,params)
    if action=="constraint": return core.constraint(params)
    if action=="vrrp-create": return core.create_vrrp(params)
    if action in ("vrrp-start","vrrp-stop"): return core.vrrp_action(action.split("-")[1],params)
    if action.startswith("rolling-"): return core.rolling_action(action,params)
    raise core.Error("Unknown action.")
if __name__=="__main__":
    try: print(json.dumps({"ok":True,"result":main()}))
    except (ValueError,KeyError,OSError) as exc:
        print(json.dumps({"ok":False,"error":str(exc)}))
        sys.exit(1)
