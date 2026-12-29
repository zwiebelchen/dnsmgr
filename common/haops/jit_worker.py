"""Same installed worker for administrator grant/revoke and grantee tasks."""
import json,os,sys
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parent))
import jit_core as c
def main():
    if len(sys.argv)==2 and sys.argv[1]=="--mine":return {"leases":c.list_leases(os.getuid())}
    if len(sys.argv)==3 and sys.argv[1]=="--execute":return c.execute(sys.argv[2])
    if len(sys.argv)!=1 or os.geteuid()!=0:raise c.Error("Administrator authorization required.")
    r=json.load(sys.stdin);a=r["action"];d=r.get("data") or {}
    if a=="status":return c.status()
    if a=="plan":return c.plan(d)
    if a=="install-plan":return c.install_plan()
    if a=="install-apply":return c.install_apply(d)
    if a in ("grant","revoke"):return c.change(a,d)
    raise c.Error("Unknown action.")
if __name__=="__main__":
    try:print(json.dumps({"ok":True,"result":main()}))
    except (ValueError,KeyError,OSError,TypeError) as e:
        print(json.dumps({"ok":False,"error":str(e)}));sys.exit(1)
