import os,sys,json
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parent))
import smb_core as core
import smbha as ha
BASE={"status":lambda d:core.status()|{"ha":ha.status()},"preview":core.preview,"apply":ha.apply,
      # Namen, die das Windows Admin Center verwendet
      "start":ha.start,"stop":ha.stop}
def main():
    if os.geteuid()!=0:raise core.Error("Dafür sind Root-Rechte nötig.")
    if sys.argv[1:]==["--sync"]:return ha.sync() if ha.STATE.is_file() and ha.unit("ctdb")=="active" else {}
    req=json.load(sys.stdin);f=BASE.get(req["action"]) or ha.ACTIONS.get(req["action"])
    if not f:raise core.Error("Unbekannter Vorgang.")
    return f(req.get("data") or {})
if __name__=="__main__":
    try:print(json.dumps({"ok":True,"result":main()},ensure_ascii=False))
    except (ValueError,KeyError,OSError) as exc:print(json.dumps({"ok":False,"error":str(exc)},ensure_ascii=False));sys.exit(1)
