"""Anfragen des Remotedesktopgateway-Managers: JSON auf der Eingabe, JSON auf der Ausgabe.

Läuft als normaler Benutzer, dem die Gateways gehören und der Docker verwenden
darf. Welche Ordner das sind, steht in ~/.config/ice2k/rdgateways.
"""
import datetime
import json
import os
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import broker
import core
from brokercore import Directory, health, inventory

LIST = Path(os.environ.get("XDG_CONFIG_HOME") or Path.home() / ".config") / "ice2k" / "rdgateways"


def known():
    try:
        return [Path(l) for l in LIST.read_text().splitlines() if l.startswith("/")]
    except OSError:
        return []


def remember(paths):
    LIST.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
    new = LIST.with_suffix(".new")
    new.write_text("".join(str(p) + "\n" for p in dict.fromkeys(paths)))
    os.replace(new, LIST)


def run(args, timeout=60):
    try:
        p = subprocess.run(args, stdin=subprocess.DEVNULL, capture_output=True, text=True, errors="replace", timeout=timeout)
        return p.returncode, p.stdout, p.stderr
    except FileNotFoundError:
        return 127, "", args[0] + " ist nicht installiert."
    except (OSError, subprocess.TimeoutExpired):
        return 125, "", args[0] + " hat nicht rechtzeitig geantwortet."


def unit(path):
    rc, out, err = run(["systemd-escape", "--path", "--template=ice2k-rdbroker@.service", str(path)], 5)
    if rc:
        raise ValueError(err or "systemd-escape ist fehlgeschlagen.")
    return out.strip()


def describe(path):
    r = {"path": str(path), "ok": False, "error": ""}
    try:
        st = path.stat()
        if st.st_uid != os.getuid() or st.st_mode & 0o077:
            raise ValueError("Der Ordner muss Ihnen gehören und darf für andere nicht zugänglich sein.")
        cfg = json.loads((path / "rdpgw.yaml").read_text())
        compose = json.loads((path / "compose.yaml").read_text())
        s, o = cfg["Server"], cfg["OpenId"]
        port = compose["services"]["gateway"]["ports"][0]
        alias = ""
        for line in (path / "default.rdp").read_text().splitlines():
            if line.startswith("remoteapplicationname:s:"):
                alias = line.split(":", 2)[2]
        r.update(ok=True, address=s["GatewayAddress"], hosts=s["Hosts"], issuer=o["ProviderUrl"], client=o["ClientId"], listen=port.rsplit(":", 1)[0],
                 farm=s["HostSelection"] == "signed", alias=alias, image=compose["services"]["gateway"]["image"])
        rc, out, _ = run(["openssl", "x509", "-in", str(path / "gateway.crt"), "-noout", "-enddate"], 10)
        if rc == 0:
            end = datetime.datetime.strptime(out.strip().split("=", 1)[1], "%b %d %H:%M:%S %Y %Z")
            r["cert_until"] = end.strftime("%d.%m.%Y")
            r["cert_days"] = (end - datetime.datetime.now(datetime.timezone.utc).replace(tzinfo=None)).days
        rc, out, err = run(core.compose_command(path, "state"), 20)
        states = [json.loads(l) for l in out.splitlines() if l.startswith("{")] if rc == 0 else []
        r["state"] = (states[0].get("State", "") if states else "stopped") if rc == 0 else "unknown"
        r["state_error"] = "" if rc == 0 else (err or out).strip()[-300:]
        r["broker"] = None
        if r["farm"] and (path / "broker.json").is_file():
            b = json.loads((path / "broker.json").read_text())
            rc, out, _ = run(["systemctl", "--user", "is-active", unit(path)], 10)
            r["broker"] = {"url": b["public_url"], "client": b["client"], "failover": b.get("failover") is True, "state": out.strip() or "unknown"}
    except (OSError, ValueError, KeyError, IndexError, TypeError) as e:
        r["error"] = str(e) if isinstance(e, ValueError) else "Der Ordner ist nicht lesbar oder enthält kein RD-Gateway."
    return r


def own(data):
    p = Path(data["path"])
    if p not in known():
        raise ValueError("Dieses Gateway ist nicht in der Liste.")
    return p


def overview(data=None):
    rc, out, _ = run(["docker", "compose", "version", "--short"], 15)
    return {"gateways": [describe(p) for p in known()], "docker": out.strip() if rc == 0 else ""}


def create(d):
    config, defaults = core.build_config(d["name"], d["port"], d["hosts"].split(), d["issuer"], d["client"], d["secret"], d.get("alias", ""), signed=d.get("farm") is True)
    path = core.write_bundle(d["directory"], config, defaults, core.build_compose(d["bind"], d["port"], os.getuid(), os.getgid()), d["cert"], d["key"])
    remember(known() + [path])
    return overview() | {"path": str(path), "redirect": "https://" + config["Server"]["GatewayAddress"] + "/callback"}


def compose(d):
    path, action = own(d), d["what"]
    rc, out, err = run(core.compose_command(path, action), 600)
    if rc and action != "logs":
        raise ValueError("Docker meldet einen Fehler:\n" + (err or out).strip()[-1500:])
    return {"output": out + err} if action == "logs" else overview()


def farm(path):
    path, gw = broker.get_deployment(path)
    directory = Directory(path / "assignments.sqlite3", gw["Server"]["Hosts"])
    drained, ready = set(directory.drains()), health(directory.hosts)
    rows = directory.list()
    stamp = lambda t: datetime.datetime.fromtimestamp(t).strftime("%d.%m.%Y %H:%M")
    return {"hosts": [{"name": h, "ready": ready[h], "drained": h in drained, "count": sum(r["target"] == h for r in rows)} for h in directory.hosts],
            "assignments": [{"identity": r["identity"], "user": r["label"] or r["identity"][:12], "host": r["target"], "created": stamp(r["created"]), "last": stamp(r["last_request"])} for r in rows]}


def main():
    req = json.load(sys.stdin)
    a, d = req["action"], req.get("data") or {}
    if a == "list":
        return overview()
    if a == "create":
        return create(d)
    if a == "add":
        p = Path(d["path"]).expanduser().absolute()
        r = describe(p)
        if not r["ok"]:
            raise ValueError(r["error"])
        remember(known() + [p])
        return overview()
    if a == "forget":
        remember([p for p in known() if p != own(d)])
        return overview()
    if a == "compose":
        return compose(d)
    if a == "hosts":
        path = own(d)
        core.replace_hosts(path, d["hosts"])
        # Der Broker liest die Hosts nur beim Start; Sitzungen berührt das nicht
        run(["systemctl", "--user", "try-restart", unit(path)], 60)
        return overview()
    if a == "broker-configure":
        redirect = broker.configure(own(d), d["bind"], d["port"], d["client"], d["secret"], d.get("failover") is True)
        return overview() | {"redirect": redirect}
    if a in ("broker-start", "broker-stop"):
        rc, out, err = run(["systemctl", "--user", *(("enable", "--now") if a == "broker-start" else ("disable", "--now")), unit(own(d))], 60)
        if rc:
            raise ValueError("Der Brokerdienst lässt sich nicht umschalten:\n" + (err or out).strip()[-800:])
        return overview()
    if a == "farm":
        return farm(own(d))
    path, gw = broker.get_deployment(own(d))
    directory = Directory(path / "assignments.sqlite3", gw["Server"]["Hosts"])
    if a in ("drain", "resume"):
        directory.drain(d["host"], a == "drain")
    elif a == "release":
        if not directory.release(d["identity"]):
            raise ValueError("Diese Zuordnung gibt es nicht.")
    elif a == "sessions":
        return {"hosts": inventory(directory.hosts, d["user"], d.get("key") or None)}
    else:
        raise ValueError("Unbekannter Vorgang.")
    return farm(path)


if __name__ == "__main__":
    os.umask(0o077)
    try:
        print(json.dumps({"ok": True, "result": main()}, ensure_ascii=False))
    except (ValueError, OSError, KeyError, subprocess.SubprocessError) as e:
        text = "Die Datei oder der Ordner ist schon vorhanden: " + str(e.filename) if isinstance(e, FileExistsError) else "Zertifikat und Schlüssel passen nicht zusammen oder sind nicht lesbar." if type(e).__name__ == "SSLError" else str(e)
        print(json.dumps({"ok": False, "error": text}, ensure_ascii=False))
        sys.exit(1)
