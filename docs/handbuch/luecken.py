#!/usr/bin/env python3
"""luecken.py -- welche Menübefehle erklärt das Handbuch noch nicht?

Liest die Menübefehle aus dem Quelltext jedes Programms und sucht sie im
deutschen Handbuch. Drei Stufen:
  Schritte  steht in einer nummerierten Anleitung (enumerate)
  erwähnt   steht nur in einer Tabelle oder im Fließtext
  fehlt     kommt nicht vor
Das ist ein Zählwerk, kein Urteil: "Schritte" heißt nicht, dass die Anleitung
gut ist, und gleichnamige Befehle verschiedener Programme zählen zusammen.
Aufruf: python3 docs/handbuch/luecken.py > docs/handbuch/LUECKEN.md
"""
import glob, os, re
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PROG = "dsadmin gpmc secpol domadmin dssite adfs dnsmgr dhcpmgr ipamgr rras ias compmgmt common/haops common/disk fsrm dfs printmgr inetmgr certsrv termsvc remoteapp rdgateway tsadmin clustermgr hvmgr exadmin ntbackup perfmon eventvwr services servermgr".split()
SKIP = {"datei", "aktion", "ansicht", "hilfe", "info", "beenden", "schließen", "ok", "abbrechen", "konsole", "vorgang", "fenster", "aktualisieren", "kopieren", "einfügen", "ausschneiden", "hilfedatei anzeigen", "neues fenster", "neu", "extras", "bearbeiten", "öffnen", "durchsuchen", "weiter", "zurück"}
def clean(x):
    x = x.replace("&&", "\0").replace("&", "").replace("\0", "&").replace(r"\&", "&").replace("~", " ")
    return re.sub(r"\s+", " ", x).strip(" .:").lower()
def norm(x): return clean(x.split("\\t")[0])
tex = "\n".join(open(f).read() for f in sorted(glob.glob(ROOT + "/docs/handbuch/*-de.tex") + glob.glob(ROOT + "/docs/handbuch/felder/*-de.tex")))
def uis(t): return {norm(p) for m in re.findall(r"\\ui\{((?:[^{}]|\\[{}])*)\}", t) for p in m.split(r"\then")}
steps = uis("\n".join(re.findall(r"\\begin\{enumerate\}.*?\\end\{enumerate\}", tex, re.S)))
plain = clean(re.sub(r"[{}]", "", re.sub(r"\\(ui|prog|emph|textbf|file|then|addlinespace)\b\{?", "", tex)))
pats = [r'FXMenu(?:Command|Check|Radio|Cascade)\([^"\n;]*"([^"]+)"', r'\b(?:cmd|one|submenu)\(\w*(?:, *)?"([^"]+)"', r'\{ *"([^"\n]*&[^"\n]*)", *\[']
rows, out, total = [], [], [0, 0, 0]
for p in PROG:
    names = {}
    for f in sorted(glob.glob(f"{ROOT}/{p}/*.cpp") + glob.glob(f"{ROOT}/{p}/*.h")):
        if "test_" in f: continue
        s = open(f, errors="ignore").read()
        for q in pats:
            for x in re.findall(q, s):
                k = norm(x)
                if re.fullmatch(r"[a-z]+", x) or x.endswith((" ", "(")): continue   # interne Namen, Satzanfänge
                if len(k) > 3 and k not in SKIP and "%" not in k: names.setdefault(k, x.split("\\t")[0].replace("&", ""))
    a = [v for k, v in names.items() if k in steps]; rest = {k: v for k, v in names.items() if k not in steps}
    b = [v for k, v in rest.items() if k in plain]; c = [v for k, v in rest.items() if k not in plain]
    if not names: continue
    rows.append((p, len(a), len(b), len(c)))
    for i, x in enumerate((a, b, c)): total[i] += len(x)
    out.append(f"\n## {p}\n")
    if c: out.append("**Fehlt ganz:** " + "; ".join(sorted(c)) + "\n")
    if b: out.append("**Nur erwähnt:** " + "; ".join(sorted(b)) + "\n")
    if not b and not c: out.append("Alle Befehle kommen in Schritt-Anleitungen vor.\n")
print("# Lücken im Handbuch\n\nErzeugt von `luecken.py`, nicht von Hand ändern. Gezählt werden Menübefehle. Dialogfelder,\nAssistentenseiten und die Qualität der Anleitungen zählt es nicht.\n")
print("| Programm | in Schritten erklärt | nur erwähnt | fehlt |\n|---|--:|--:|--:|")
for r in rows: print("| %s | %d | %d | %d |" % r)
print("| **zusammen** | **%d** | **%d** | **%d** |" % tuple(total))
print("\n".join(out))
