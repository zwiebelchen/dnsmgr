"""iSCSI-Initiator über open-iscsi: Portale, Ziele, Sitzungen, bevorzugte Ziele."""
import json
import os
from pathlib import Path
import re

from hostops import Error, apt_apply, apt_preview, atomic_replace, digest, installed, run, trusted_file, unit

NODES = Path("/etc/iscsi/nodes")
INITIATOR = Path("/etc/iscsi/initiatorname.iscsi")
IQN = re.compile(r"(?=.{1,223}\Z)(?:iqn|eui|naa)\.[A-Za-z0-9.:_-]+\Z")
HOST = r"(?:\[[0-9A-Fa-f:.]+\]|[A-Za-z0-9](?:[A-Za-z0-9.-]{0,251}[A-Za-z0-9])?)"
PORTAL = re.compile(HOST + r":([0-9]{1,5})\Z")
IFACE = re.compile(r"[A-Za-z0-9][A-Za-z0-9._:-]{0,63}\Z")
LOGIN_ERRORS = {4: "Das Portal ist nicht erreichbar.", 20: "Der Dienst iscsid läuft nicht.", 8: "Das Ziel antwortet nicht.", 15: "Mit diesem Portal besteht schon eine Verbindung.", 19: "Das Ziel hat die Anmeldung abgelehnt.",
                21: "Diesen Eintrag gibt es nicht mehr. Aktualisieren Sie die Ansicht.", 24: "Das Ziel hat die CHAP-Anmeldung abgelehnt. Prüfen Sie Name und Schlüssel."}


def iqn(v):
    if not isinstance(v, str) or not IQN.fullmatch(v):
        raise Error("Der Name muss mit iqn., eui. oder naa. beginnen und darf keine Leerzeichen enthalten.")
    return v


def portal(v, default=False):
    v = str(v).strip()
    if default and re.fullmatch(HOST, v):
        v += ":3260"
    m = PORTAL.fullmatch(v)
    if not m or not 0 < int(m[1]) < 65536:
        raise Error("Die Adresse des Portals ist ungültig.")
    return v


def adm(args, timeout=60, ok=(0,)):
    p = run(["iscsiadm", *args], check=False, timeout=timeout)
    if p.returncode not in ok:
        raise Error(LOGIN_ERRORS.get(p.returncode) or "Der iSCSI-Initiator meldet einen Fehler (Code %d). Prüfen Sie Netzwerk und Ziel." % p.returncode)
    return p.stdout if p.returncode == 0 else ""


def clean(v):
    return "" if v.strip() in ("<empty>", "default", "None") else v.strip()


def parse_nodes(text):
    out, r = [], None
    for line in text.splitlines():
        if line.startswith("# BEGIN RECORD"):
            r = {}
        elif line.startswith("# END RECORD") and r is not None:
            host, port = r.get("node.conn[0].address", ""), r.get("node.conn[0].port", "3260")
            if ":" in host and not host.startswith("["):
                host = "[" + host + "]"
            out.append({"target": r.get("node.name", ""), "portal": host + ":" + port, "tpg": r.get("node.tpgt", ""), "iface": r.get("iface.iscsi_ifacename", "default"),
                        "automatic": r.get("node.startup") == "automatic", "chap": clean(r.get("node.session.auth.username", "")) if r.get("node.session.auth.authmethod") == "CHAP" else "",
                        "header": r.get("node.conn[0].iscsi.HeaderDigest", "None"), "data": r.get("node.conn[0].iscsi.DataDigest", "None")})
            r = None
        elif r is not None and " = " in line:
            k, v = line.split(" = ", 1)
            r[k.strip()] = "" if v.strip() == "<empty>" else v.strip()
    return out


def parse_sessions(text):
    out, target, s, where = [], "", None, ""
    for line in text.splitlines():
        t = line.strip()
        if t.startswith("Target: "):
            target = t[8:].split(" ")[0]
        elif t.startswith("Current Portal: "):
            where = t[16:]
        elif t.startswith("Iface Name: "):
            addr, _, tpg = where.rpartition(",")
            s = {"target": target, "portal": addr, "tpg": tpg, "iface": t[12:], "sid": "", "state": "", "source": "", "chap": False, "header": "", "data": "", "devices": []}
            out.append(s)
        elif s is None:
            continue
        elif t.startswith("SID: "):
            s["sid"] = t[5:]
        elif t.startswith("Iface IPaddress: "):
            s["source"] = clean(t[17:])
        elif t.startswith("iSCSI Session State: "):
            s["state"] = t[21:]
        elif t.startswith("username: "):
            s["chap"] = clean(t[10:]) != ""
        elif t.startswith("HeaderDigest: "):
            s["header"] = t[14:]
        elif t.startswith("DataDigest: "):
            s["data"] = t[12:]
        elif t.startswith("Attached scsi disk "):
            name = t[19:].split()[0]
            if re.fullmatch(r"sd[a-z]+", name):
                s["devices"].append(name)
    return out


def walk(d):
    yield d
    for c in d.get("children") or []:
        yield from walk(c)


def disks(names):
    if not names:
        return []
    p = run(["lsblk", "-J", "-b", "-o", "PATH,NAME,TYPE,SIZE,MOUNTPOINTS,VENDOR,MODEL,HCTL,FSTYPE"], check=False)
    try:
        rows = {d["name"]: d for d in json.loads(p.stdout)["blockdevices"]}
    except (ValueError, KeyError):
        return []
    out = []
    for n in sorted(names):
        d = rows.get(n)
        if not d:
            continue
        below = list(walk(d))
        mounts = sorted({m for x in below for m in x.get("mountpoints") or [] if m})
        uses = sorted({x["type"] for x in below if x["type"] not in ("disk", "part", "mpath")} | {x["fstype"] for x in below if x.get("fstype") in ("LVM2_member", "linux_raid_member")})
        out.append({"name": n, "path": d["path"], "size": int(d["size"] or 0), "model": " ".join(filter(None, ((d.get("vendor") or "").strip(), (d.get("model") or "").strip()))),
                    "address": d.get("hctl") or "", "mounts": mounts, "uses": uses, "multipath": next((x["name"] for x in below if x["type"] == "mpath"), "")})
    return out


def busy(names):
    """Geräte, die gerade verwendet werden. O_EXCL scheitert bei allem, was der Kernel festhält."""
    p = run(["lsblk", "-J", "-o", "PATH,NAME,TYPE,MOUNTPOINTS"], check=False)
    try:
        rows = {d["name"]: d for d in json.loads(p.stdout)["blockdevices"]}
    except (ValueError, KeyError):
        raise Error("Die Datenträger lassen sich nicht prüfen.") from None
    out = []
    for n in names:
        if n not in rows:
            continue
        for d in walk(rows[n]):
            mpath = any(c["type"] == "mpath" for c in d.get("children") or [])
            if any(d.get("mountpoints") or []):
                out.append(d["path"])
            elif not mpath and not d.get("children"):
                try:
                    os.close(os.open(d["path"], os.O_RDONLY | os.O_EXCL | os.O_CLOEXEC))
                except OSError:
                    out.append(d["path"])
            elif not mpath and any(c["type"] not in ("part", "mpath") for c in d["children"]):
                out.append(d["path"])
    return sorted(set(out))


def initiator():
    try:
        for line in INITIATOR.read_text().splitlines():
            if line.startswith("InitiatorName="):
                return line[14:].strip()
    except OSError:
        pass
    return ""


def status(d=None):
    if not installed("open-iscsi"):
        return {"installed": False}
    nodes = parse_nodes(adm(["-m", "node", "-o", "show"], ok=(0, 21)))
    sessions = parse_sessions(adm(["-m", "session", "-P", "3"], ok=(0, 21)))
    portals = [l.split(" via ")[0] for l in adm(["-m", "discoverydb"], ok=(0, 21)).splitlines() if l.endswith(" via sendtargets")]
    ifaces = [l.split(" ")[0] for l in adm(["-m", "iface"], ok=(0, 21)).splitlines() if l]
    devs = disks({n for s in sessions for n in s["devices"]})
    return {"installed": True, "service": unit("iscsid"), "initiator": initiator(), "nodes": nodes, "sessions": sessions, "portals": portals, "interfaces": ifaces or ["default"], "devices": devs}


def discover(d):
    p = portal(d["portal"], default=True)
    adm(["-m", "discoverydb", "-t", "sendtargets", "-p", p, "-o", "new", "--discover"], timeout=60)
    return status()


def remove_portal(d):
    adm(["-m", "discoverydb", "-t", "sendtargets", "-p", portal(d["portal"]), "-o", "delete"])
    return status()


def pick(d, need=True):
    """Einträge eines Ziels; mit portal/iface genau diese."""
    t = iqn(d["target"])
    rows = [n for n in parse_nodes(adm(["-m", "node", "-o", "show"], ok=(0, 21))) if n["target"] == t and d.get("portal") in (None, "", n["portal"]) and d.get("iface") in (None, "", n["iface"])]
    if need and not rows:
        raise Error("Dieses Ziel gibt es nicht mehr. Aktualisieren Sie die Ansicht.")
    return rows


def where(n):
    return ["-m", "node", "-T", n["target"], "-p", n["portal"] + "," + n["tpg"], "-I", n["iface"]]


def set_values(n, values):
    for k, v in values.items():
        adm(where(n) + ["-o", "update", "-n", k, "-v", v])


def set_secret(n, key, value, root=None):
    """Der Schlüssel darf in keiner Befehlszeile stehen; deshalb direkt in die Datei."""
    if not 12 <= len(value) <= 255 or not value.isascii() or not value.isprintable() or " " in value:
        raise Error("Der Zielschlüssel braucht mindestens 12 Zeichen, ohne Leerzeichen und Umlaute.")
    host, _, port = n["portal"].rpartition(":")
    f = (root or NODES) / n["target"] / ",".join((host.strip("[]"), port, n["tpg"])) / n["iface"]
    trusted_file(f)
    old = f.read_text()
    lines = [l for l in old.splitlines() if not l.startswith(key + " =")]
    end = next((i for i, l in enumerate(lines) if l.startswith("# END RECORD")), len(lines))
    lines.insert(end, key + " = " + value)
    backup = atomic_replace(f, "\n".join(lines) + "\n", digest(old))
    Path(backup).unlink()        # sonst hält open-iscsi die Sicherung für einen weiteren Eintrag
    os.chmod(f, 0o600)


def login(d):
    iface = d.get("iface") or "default"
    if not IFACE.fullmatch(iface):
        raise Error("Der Adapter ist ungültig.")
    rows = pick({"target": d["target"], "portal": d.get("portal")})
    if d.get("multipath") is not True:
        rows = rows[:1]
    if iface not in {n["iface"] for n in rows}:
        for n in rows:
            adm(["-m", "node", "-T", n["target"], "-p", n["portal"] + "," + n["tpg"], "-I", iface, "-o", "new"])
        rows = pick({"target": d["target"], "portal": d.get("portal"), "iface": iface})
        if d.get("multipath") is not True:
            rows = rows[:1]
    else:
        rows = [n for n in rows if n["iface"] == iface]
    values = {"node.startup": "automatic" if d.get("favorite") is True else "manual"}
    if d.get("advanced") is True:
        values["node.conn[0].iscsi.HeaderDigest"] = "CRC32C" if d.get("header") is True else "None"
        values["node.conn[0].iscsi.DataDigest"] = "CRC32C" if d.get("data") is True else "None"
        values["node.session.auth.authmethod"] = "CHAP" if d.get("chap") is True else "None"
    user = str(d.get("user", ""))
    if d.get("chap") is True:
        if not re.fullmatch(r"[A-Za-z0-9.:_@-]{1,223}", user):
            raise Error("Geben Sie einen gültigen CHAP-Namen an.")
        values["node.session.auth.username"] = user
    run(["systemctl", "start", "iscsid.socket"], check=False)
    if d.get("favorite") is True:
        run(["systemctl", "enable", "open-iscsi.service"], check=False)
    done, problem = 0, None
    for n in rows:
        try:
            set_values(n, values)
            if d.get("chap") is True:
                set_secret(n, "node.session.auth.password", str(d.get("secret", "")))
            adm(where(n) + ["--login"], timeout=90, ok=(0, 15) if len(rows) > 1 else (0,))
            done += 1
        except Error as e:
            problem = e
    if not done and problem:
        raise problem
    return status() | {"warning": "" if not problem else "Nicht alle Portale sind erreichbar: " + str(problem)}


def logout(d):
    rows = [s for s in parse_sessions(adm(["-m", "session", "-P", "3"], ok=(0, 21))) if (s["sid"] == str(d["sid"]) if d.get("sid") else s["target"] == iqn(d["target"]))]
    if not rows:
        raise Error("Diese Sitzung gibt es nicht mehr.")
    everything = parse_sessions(adm(["-m", "session", "-P", "3"], ok=(0, 21)))
    rest = [s for s in everything if s["target"] == rows[0]["target"] and s["sid"] not in {r["sid"] for r in rows}]
    if not rest:                 # letzter Weg zu den Volumes; sonst übernimmt Multipath
        used = busy([n for s in rows for n in s["devices"]])
        if used:
            raise Error("Das Ziel wird noch verwendet: " + ", ".join(used) + ". Trennen Sie zuerst Laufwerke, Volumegruppen und virtuelle Computer davon.")
    elif any(s["devices"] for s in rows) and not all(x["multipath"] for x in disks({n for s in rows for n in s["devices"]})):
        used = busy([n for s in rows for n in s["devices"]])
        if used:
            raise Error("Über diese Sitzung wird noch zugegriffen: " + ", ".join(used) + ".")
    for s in rows:
        if not re.fullmatch(r"[0-9]{1,10}", s["sid"]):
            raise Error("Die Sitzung ist ungültig.")
        adm(["-m", "session", "-r", s["sid"], "--logout"], timeout=90)
    return status()


def favorite(d):
    for n in pick(d):
        set_values(n, {"node.startup": "automatic" if d.get("on") is True else "manual"})
    return status()


def rescan(d):
    adm(["-m", "session", "--rescan"], timeout=90, ok=(0, 21))
    return status()


def rename(d):
    new = iqn(str(d["name"]).strip())
    if parse_sessions(adm(["-m", "session", "-P", "3"], ok=(0, 21))):
        raise Error("Trennen Sie zuerst alle Ziele.")
    trusted_file(INITIATOR)
    old = INITIATOR.read_text()
    lines = [l for l in old.splitlines() if not l.startswith("InitiatorName=")] + ["InitiatorName=" + new]
    atomic_replace(INITIATOR, "\n".join(lines) + "\n", digest(old))
    run(["systemctl", "try-restart", "iscsid.service"], check=False)
    return status()


def report(d=None):
    s = status()
    out = ["Initiatorname: " + s["initiator"], ""]
    out.append(adm(["-m", "session", "-P", "3"], ok=(0, 21)) or "Keine Sitzungen")
    return {"text": "\n".join(out)}


def package_plan(d=None):
    _, plan, h = apt_preview(["open-iscsi"])
    return {"plan": plan, "hash": h}


def package_apply(d):
    apt_apply(["open-iscsi"], None, d["hash"])
    return status()


ACTIONS = {"status": status, "discover": discover, "remove-portal": remove_portal, "login": login, "logout": logout, "favorite": favorite,
           "rescan": rescan, "rename": rename, "report": report, "package-plan": package_plan, "package-apply": package_apply}
