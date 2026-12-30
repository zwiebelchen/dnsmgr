"""Anfragen der SYSVOL-Konsole: JSON auf der Eingabe, JSON auf der Ausgabe. Die Arbeit macht ctl.py."""
import json
from pathlib import Path
import subprocess
import sys

ORDER = {"configure": ("host", "key"), "authorize": ("label", "key"), "revoke": ("label",), "apply": ("approval",)}
PLAIN = ("status", "source-enable", "source-disable", "preview", "enable", "disable", "recover")


def main():
    req = json.load(sys.stdin)
    action, data = req["action"], req.get("data") or {}
    if action not in ORDER and action not in PLAIN:
        return {"ok": False, "error": "Unbekannter Vorgang."}
    values = [data.get(k) for k in ORDER.get(action, ())]
    if not all(isinstance(v, str) and v and not v.startswith("-") for v in values):
        return {"ok": False, "error": "Es fehlen Angaben."}
    p = subprocess.run(["/usr/bin/python3", "-Es", str(Path(__file__).resolve().with_name("ctl.py")), action, *values],
                       stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if p.returncode:
        text = p.stderr.strip()
        if "Resource temporarily unavailable" in text:
            text = "Gerade läuft schon ein Abgleich. Versuchen Sie es in einer Minute noch einmal."
        return {"ok": False, "error": text[-3000:] or "Der Vorgang ist fehlgeschlagen."}
    return {"ok": True, "result": json.loads(p.stdout)}


if __name__ == "__main__":
    print(json.dumps(main(), ensure_ascii=False))
