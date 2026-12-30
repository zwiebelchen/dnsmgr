import os,sys,json
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parent))
import iscsi_core as core
def main():
    if os.geteuid()!=0:raise core.Error("Dafür sind Root-Rechte nötig.")
    r=json.load(sys.stdin)
    if r["action"] not in core.ACTIONS:raise core.Error("Unbekannter Vorgang.")
    return core.ACTIONS[r["action"]](r.get("data") or {})
if __name__=="__main__":
    try:print(json.dumps({"ok":True,"result":main()},ensure_ascii=False))
    except (ValueError,KeyError,OSError) as exc:print(json.dumps({"ok":False,"error":str(exc)},ensure_ascii=False));sys.exit(1)
