import os,sys,json
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parent))
import drbd_core as core
def main():
    if os.geteuid()!=0:raise core.Error("Dafür sind Root-Rechte nötig.")
    r=json.load(sys.stdin);a=r["action"];d=r.get("data") or {}
    if a=="status":return core.status()
    if a=="package-plan":return core.package_plan()
    actions={"package-apply":core.package_apply,"preview":core.preview,"create":core.create,
             "metadata":core.metadata,"up":core.start_secondary,"down":core.stop_secondary,"load":core.load_module,"cluster":core.cluster_config}
    if a not in actions:raise core.Error("Unbekannter Vorgang.")
    return actions[a](d)
if __name__=="__main__":
    try:print(json.dumps({"ok":True,"result":main()},ensure_ascii=False))
    except (ValueError,KeyError,OSError) as exc:print(json.dumps({"ok":False,"error":str(exc)},ensure_ascii=False));sys.exit(1)
