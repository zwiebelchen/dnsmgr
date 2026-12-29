"""Fixed-action file migration worker, selected Cockpit host only."""
import json,os,sys
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parent))
import migration_core as c
def main():
    if os.geteuid()!=0:raise c.Error("Administrator authorization required.")
    r=json.load(sys.stdin)
    return c.action(r["action"],r.get("data") or {})
if __name__=="__main__":
    try:print(json.dumps({"ok":True,"result":main()}))
    except (ValueError,KeyError,OSError,TypeError) as e:
        print(json.dumps({"ok":False,"error":str(e)}));sys.exit(1)
