import os,sys,json
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parent))
import smb_core as core
def main():
    if os.geteuid()!=0:raise core.Error("Dafür sind Root-Rechte nötig.")
    req=json.load(sys.stdin);a=req["action"];d=req.get("data") or {}
    if a=="status":return core.status()
    if a=="package-plan":return core.package_plan(d)
    if a=="package-apply":return core.package_apply(d)
    if a=="preview":return core.preview(d)
    if a=="apply":return core.apply_policy(d)
    if a=="cluster-plan":return core.cluster_plan(d)
    if a=="o2cb":return core.write_o2cb(d)
    if a=="o2cb-register":return core.register_o2cb(d)
    if a=="ctdb":return core.configure_ctdb(d)
    if a in ("start","stop","samba"):return core.ctdb_action(a,d)
    raise core.Error("Unbekannter Vorgang.")
if __name__=="__main__":
    try:print(json.dumps({"ok":True,"result":main()},ensure_ascii=False))
    except (ValueError,KeyError,OSError) as exc:print(json.dumps({"ok":False,"error":str(exc)},ensure_ascii=False));sys.exit(1)
