"""Anfragen des Server-Managers: JSON auf der Eingabe, JSON auf der Ausgabe.

Als normaler Benutzer: Bestand, Pläne und die IPAM-Datenbank dieses Benutzers.
Als root (i2ksudo oder sudo) allein "apply": Der Plan wird neu gebildet und nur
ausgeführt, wenn er genau dem bestätigten entspricht.
"""
from datetime import datetime
import csv
import hashlib
import io
import json
import os
from pathlib import Path
import shlex
import shutil
import socket
import sqlite3
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import rolescore as core
from catalog import BY_ID, VERSIONS, VERSION_NAMES, visible


def item(i, inv):
    return {"id": i.id, "kind": i.kind, "name": i.de, "backend": i.backend, "state": core.state(i, inv),
            "packages": list(i.packages), "units": [{"name": u, "state": inv.units.get(u, "")} for u in i.units],
            "tool": i.tool, "manager": i.manager, "mode": i.mode, "parent": i.parent, "note": i.de_note,
            "since": VERSION_NAMES[VERSIONS.index(i.since)],
            "add": core.can_select(i, "add"), "remove": core.can_select(i, "remove")}


def first(args, timeout=10):
    rc, out = core.run(args, timeout)
    return out.strip() if rc == 0 else ""


def system(inv):
    fqdn = socket.getfqdn()
    if fqdn.startswith("localhost"):
        fqdn = socket.gethostname()
    realm = first(["testparm", "-s", "--parameter-name=realm"]).splitlines()
    nets = []
    try:
        for dev in json.loads(first(["ip", "-j", "address"]) or "[]"):
            ips = [a["local"] + "/" + str(a["prefixlen"]) for a in dev.get("addr_info", []) if a.get("scope") == "global"]
            if dev.get("ifname") != "lo":
                nets.append({"name": dev["ifname"], "addresses": ips, "state": dev.get("operstate", "")})
    except (ValueError, KeyError):
        pass
    osname = ""
    try:
        for line in Path("/etc/os-release").read_text().splitlines():
            if line.startswith("PRETTY_NAME="):
                osname = line.split("=", 1)[1].strip().strip('"')
    except OSError:
        pass
    # Simulation ohne Rechte: Zahl der Pakete, für die es Neueres gibt
    rc, out = core.run(["apt-get", "-s", "-o", "Debug::NoLocking=1", "upgrade"], 60)
    updates = sum(line.startswith("Inst ") for line in out.splitlines()) if rc == 0 else None
    checked = ""
    try:
        checked = datetime.fromtimestamp(max(p.stat().st_mtime for p in Path("/var/lib/apt/lists").glob("*Packages*"))).strftime("%d.%m.%Y %H:%M")
    except (ValueError, OSError):
        pass
    active = lambda u: first(["systemctl", "is-active", u]) == "active"
    return {"host": socket.gethostname(), "fqdn": fqdn, "realm": realm[-1].strip() if realm else "", "role": inv.role,
            "timezone": datetime.now().astimezone().tzname(), "networks": nets, "os": osname, "kernel": os.uname().release,
            "updates": updates, "updates_checked": checked, "rdp": active("xrdp.service"), "ssh": active("ssh.service"),
            "firewall": [n for u, n in (("ice2k-rras.service", "Routing und RAS (nftables)"), ("nftables.service", "nftables"), ("ufw.service", "ufw"), ("firewalld.service", "firewalld")) if active(u)]}


def edition(data):
    e = data.get("edition") or core.edition()
    if e not in VERSIONS:
        raise core.PlanError("Unbekannte Windows-Version.")
    return e


def inventory(data):
    e, inv = edition(data), core.inventory()
    out = {"edition": e, "edition_name": VERSION_NAMES[VERSIONS.index(e)], "generation": VERSIONS.index(e),
           "versions": [{"key": k, "name": n} for k, n in zip(VERSIONS, VERSION_NAMES)],
           "items": [item(i, inv) for i in visible(e)], "packages_ok": inv.packages_ok, "services_ok": inv.services_ok}
    if data.get("system") is not False:
        out["system"] = system(inv)
    return out


def token(plan, changed):
    return hashlib.sha256(json.dumps([plan.action, plan.items, plan.packages, plan.setups, changed]).encode()).hexdigest()


def plan(data):
    p = core.plan(edition(data), data.get("ids") or [], core.inventory(), data.get("action", "add"))
    changed, output = core.simulate(p)
    return {"items": [{"id": i, "name": BY_ID[i].de} for i in p.items], "packages": list(p.packages), "setups": list(p.setups),
            "command": shlex.join(core.apply_args(p)), "output": output, "changes": len(changed), "token": token(p, changed)}


def apply(data):
    if os.geteuid() != 0:
        raise core.PlanError("Dafür sind Root-Rechte nötig.")
    p = core.plan(edition(data), data.get("ids") or [], core.inventory(), data.get("action", "add"))
    if token(p, core.simulate(p)[0]) != data.get("token"):
        raise core.PlanError("Der Paketbestand hat sich seit der Prüfung geändert. Prüfen Sie die Auswahl erneut.")
    args = core.apply_args(p)
    if not args:
        return {"code": 0, "output": "Es waren keine Pakete zu ändern."}
    # Keine Zeitgrenze: Ein laufender Paketvorgang darf nicht abgebrochen werden
    r = subprocess.run(args, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace",
                       env={"PATH": "/usr/sbin:/usr/bin:/sbin:/bin", "LC_ALL": "C.UTF-8", "HOME": "/root", "DEBIAN_FRONTEND": "noninteractive"})
    return {"code": r.returncode, "output": r.stdout[-60000:]}


# ---------------------------------------------------------------------
# IPAM: Datenbank des angemeldeten Benutzers, Abfragen nur lesend
# ---------------------------------------------------------------------
def local_kea():
    import ipamcore
    helper = Path(__file__).resolve().with_name("ipamworker.py")
    # Nie Skripte aus einem änderbaren Ordner mit Root-Rechten starten
    for p in (helper, helper.with_name("ipamcore.py"), *helper.parents):
        if p.stat().st_uid != 0 or p.stat().st_mode & 0o022:
            raise ipamcore.Error("Für die Abfrage des lokalen DHCP-Servers muss das Paket ice2k-servermgr installiert sein.")
    auth = shutil.which("i2ksudo")
    if not auth:
        raise ipamcore.Error("i2ksudo fehlt.")
    return json.loads(ipamcore.run_command([auth, "/usr/bin/python3", "-I", str(helper)], timeout=180))


def stamp(value):
    return datetime.fromtimestamp(value).astimezone().strftime("%d.%m.%Y %H:%M") if value else ""


WORDS = (("unread", "Noch nicht gelesen"), ("stale; ", "Veraltet; "), ("DNS observed", "DNS gelesen"), ("unavailable", "nicht verfügbar"),
         ("history", "nur Verlauf"), ("file", "aus der Datei"), ("live", "aktuell"), ("absent", "nicht vorhanden"))


def german(status):
    for a, b in WORDS:
        status = status.replace(a, b)
    return status


def ipam_view(store):
    import ipamcore as ip
    scopes, rows, details = store.observed()
    rows = sorted(ip.reconcile(rows, scopes), key=lambda r: (ip.bounds(r["address"])[:2], r["kind"], r["source"]))
    status = {d["id"]: d for d in details}
    nets, names = {n["cidr"]: n for n in store.networks()}, {s["cidr"] for s in scopes}
    out = []
    for cidr in sorted(set(nets) | names, key=lambda c: (ip.network(c).version, int(ip.network(c).network_address), ip.network(c).prefixlen)):
        n = dict(nets.get(cidr) or dict(cidr=cidr, label="", site="", vlan="", note=""))
        n["documented"] = cidr in nets
        n["scopes"] = []
        for s in scopes:
            if s["cidr"] != cidr:
                continue
            u = ip.scope_usage(s, rows)
            n["scopes"].append({"source": s["source"], "id": s["id"], "stale": bool(s["stale"]), "pools": [a + " - " + b for a, b in s["pools"]],
                                "pd": [p["prefix"] + " in /" + str(p["delegated"]) for p in s["pd"]], "used": u["used"], "capacity": u["capacity"], "live": bool(u["verified"])})
        n["count"] = sum(1 for r in rows if ip.contains(ip.network(cidr), r["address"]))
        out.append(n)
    return {"sources": [{**s, "status": german(status[s["id"]]["status"]), "time": stamp(status[s["id"]]["time"]), "detail": status[s["id"]].get("note") or ""} for s in store.sources()],
            "networks": out, "total": len(rows)}, rows, scopes


def ipam_rows(data, rows, limit):
    import ipamcore as ip
    net = ip.network(data["network"]) if data.get("network") else None
    q = (data.get("search") or "").casefold()
    hits = [r for r in rows if (not net or ip.contains(net, r["address"])) and (not data.get("flags") or r["flags"])
            and (not q or q in " ".join(str(x) for x in r.values()).casefold())]
    return hits, [{**r, "expires": stamp(r["expires"]), "time": stamp(r["time"])} for r in hits[:limit]]


def ipam(action, data):
    import ipamcore as ip
    store = ip.Store()
    try:
        if action == "add-source":
            store.add_source(ip.source_config(data["kind"], **{k: data.get(k, "") for k in ("target", "param", "extra")}))
        elif action == "delete-source":
            store.delete_source(data["id"])
        elif action == "refresh":
            for s in store.sources():
                if data.get("id") and s["id"] != data["id"]:
                    continue
                try:
                    store.result(s["id"], ip.validate_snapshot(ip.refresh_source(s, local_kea)), "")
                except (OSError, ValueError, TypeError, KeyError, AttributeError) as e:
                    store.result(s["id"], None, ip.clean(e, 500))
        elif action == "save-network":
            store.save_network(**{k: data.get(k, "") for k in ("cidr", "label", "site", "vlan", "note")}, replace=data.get("replace") is True)
        elif action == "delete-network":
            store.delete_network(data["cidr"])
        elif action == "import":
            store.import_scopes(store.observed()[0])
        elif action == "save-address":
            store.save_manual(**{k: data.get(k, "") for k in ("cidr", "value", "kind", "hostname", "identity", "note")}, replace=data.get("replace") is True)
        elif action == "delete-address":
            store.delete_manual(data["address"])
        view, rows, scopes = ipam_view(store)
        if action == "free":
            return {"addresses": ip.unobserved(data["network"], rows, scopes)}
        if action == "export":
            f = io.StringIO()
            csv.writer(f).writerows(ip.csv_rows(ipam_rows(data, rows, None)[0]))
            return {"csv": f.getvalue()}
        if action == "rows":
            hits, shown = ipam_rows(data, rows, 5000)
            return {"rows": shown, "hits": len(hits)}
        return view
    finally:
        store.close()


def main():
    req = json.load(sys.stdin)
    action, data = req["action"], req.get("data") or {}
    if action.startswith("ipam-"):
        return ipam(action[5:], data)
    return {"inventory": inventory, "plan": plan, "apply": apply}[action](data)


if __name__ == "__main__":
    try:
        print(json.dumps({"ok": True, "result": main()}, ensure_ascii=False))
    except sqlite3.Error as e:
        print(json.dumps({"ok": False, "error": "Die IPAM-Datenbank kann nicht gelesen werden: " + str(e)}, ensure_ascii=False))
        sys.exit(1)
    except (ValueError, KeyError, OSError, TypeError) as e:
        print(json.dumps({"ok": False, "error": str(e)}, ensure_ascii=False))
        sys.exit(1)
