#!/usr/bin/python3
"""Internal privileged worker for the DHCP console. No network listener."""
import argparse
import contextlib
import fcntl
import hashlib
import json
import copy
import csv
import ipaddress
import socket
import os
import pathlib
import pwd
import re
import stat
import subprocess
import sys
import tempfile
import time

CONF = pathlib.Path("/etc/kea/kea-dhcp4.conf")
UNIT = "kea-dhcp4-server.service"
BIN = "/usr/sbin/kea-dhcp4"
BACKUPS = pathlib.Path("/var/lib/ice2k/dhcp-config-backups")
LEASES = pathlib.Path("/var/lib/kea")
PING = "libdhcp_ping_check.so"
FAMILY = "Dhcp4"


class Error(ValueError):
    pass


def run(args, timeout=60, check=True):
    try:
        p = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           text=True, timeout=timeout, env={"PATH": "/usr/sbin:/usr/bin:/sbin:/bin",
                                                           "LC_ALL": "C", "DEBIAN_FRONTEND": "noninteractive"})
    except (OSError, subprocess.TimeoutExpired) as e:
        raise Error(f"{args[0]}: {e}") from e
    if check and p.returncode:
        # Kea nennt den Grund in einer Zeile. Die übrige Ausgabe kann Kennwörter enthalten.
        reason = re.findall(r"^Error encountered: (.{1,300})$", p.stdout or "", re.M)
        if reason:
            raise Error("Kea lehnt die Konfiguration ab: " + reason[-1])
        raise Error(f"Der Befehl {args[0]} ist fehlgeschlagen (Code {p.returncode}). Einzelheiten stehen im Systemprotokoll.")
    return p


def digest(b):
    return hashlib.sha256(b).hexdigest()


def unique(pairs):
    obj = {}
    for key, value in pairs:
        if key in obj:
            raise Error(f"Der Eintrag {key} steht doppelt in der Kea-Konfiguration.")
        obj[key] = value
    return obj


def parse(raw, family="Dhcp4"):
    # Remove Kea's //, # and /* */ comments only outside JSON strings.
    # Includes, malformed JSON and duplicate keys fail closed.
    s = raw.decode("utf-8")
    pattern = r'"(?:\\.|[^"\\])*"|//[^\n]*|#[^\n]*|/\*[\s\S]*?\*/'
    s = re.sub(pattern, lambda m: m[0] if m[0].startswith('"') else " ", s)
    # Kea allows a trailing comma; Debian's packaged example contains one.
    s = re.sub(r'"(?:\\.|[^"\\])*"|,(?=\s*[}\]])', lambda m: m[0] if m[0].startswith('"') else "", s)
    try:
        result = json.loads(s, object_pairs_hook=unique)
    except (ValueError, UnicodeError) as e:
        raise Error("Die Kea-Konfiguration ist kein gültiges JSON, oder sie bindet andere Dateien ein.") from e
    if not isinstance(result, dict) or not isinstance(result.get(family), dict):
        raise Error(f"In der Konfiguration fehlt der Abschnitt {family}.")
    return result


def without_example(config, family):
    # The packaged example serves no interface and only documentation networks.
    # Its invented options and reservations must never reach real clients.
    d = config[family]
    v = family[-1]
    subnets = d.get("subnet" + v)
    ic = d.get("interfaces-config")
    if not (isinstance(ic, dict) and ic.get("interfaces") == [] and isinstance(subnets, list) and len(subnets) == 1
            and isinstance(subnets[0], dict) and subnets[0].get("subnet") in ("192.0.2.0/24", "2001:db8:1::/64")):
        return config
    return {family: {"interfaces-config": {"interfaces": ["*"] if v == "4" else []},
                     "control-socket": {"socket-type": "unix", "socket-name": f"/run/kea/kea{v}-ctrl-socket"},
                     "lease-database": {"type": "memfile", "lfc-interval": 3600},
                     "valid-lifetime": 86400, "renew-timer": 43200, "rebind-timer": 75600, "subnet" + v: []}}


def read_config():
    fd = os.open(CONF, os.O_RDONLY | os.O_NOFOLLOW)
    with os.fdopen(fd, "rb") as file:
        info = os.fstat(file.fileno())
        if not stat.S_ISREG(info.st_mode) or info.st_uid not in service_uids():
            raise Error("Die Kea-Konfiguration muss eine normale Datei sein, die root oder _kea gehört.")
        raw = file.read(16 * 1024 * 1024 + 1)
        if len(raw) > 16 * 1024 * 1024:
            raise Error("Die Kea-Konfiguration ist zu groß.")
    return raw, without_example(parse(raw, FAMILY), FAMILY), info


def hooks(dhcp, name):
    entries = dhcp.get("hooks-libraries", [])
    if not isinstance(entries, list) or any(not isinstance(x, dict) or
                                            not isinstance(x.get("library"), str) for x in entries):
        raise Error("Die Liste der Kea-Module hat ein unbekanntes Format.")
    matches = [x for x in entries if pathlib.Path(x["library"]).name == name]
    if len(matches) > 1:
        raise Error(f"Das Kea-Modul {name} ist mehrfach eingetragen.")
    return entries, matches[0] if matches else None


def hook_path(name):
    # Only use a regular library delivered by the installed Debian package.
    listing = run(["dpkg-query", "-L", "kea-common"], check=False)
    if listing.returncode:
        return None
    paths = [p for p in listing.stdout.splitlines()
             if p.startswith("/usr/lib/") and pathlib.Path(p).name == name
             and pathlib.Path(p).is_file()]
    return paths[0] if len(paths) == 1 else None


def version():
    return run([BIN, "-v"], check=False).stdout.strip()


def major(v):
    m = re.match(r"^(\d+)\.", v)
    return int(m[1]) if m else 0


def overrides(dhcp):
    subnets = list(dhcp.get("subnet4", []))
    for shared in dhcp.get("shared-networks", []):
        subnets += shared.get("subnet4", [])
    return [s.get("subnet", "?") for s in subnets
            if isinstance(s.get("user-context"), dict) and "ping-check" in s["user-context"]]


def ping_state(config, path, v, raw):
    d = config["Dhcp4"]
    _, h = hooks(d, PING)
    p = h.get("parameters", {}) if h else {}
    if not isinstance(p, dict):
        raise Error("Die Einstellungen zur Konflikterkennung haben ein unbekanntes Format.")
    return {"version": v, "library": path or "", "loaded": h is not None,
            "enabled": p.get("enable-ping-check", True) if h else False,
            "requests": p.get("min-ping-requests", 1),
            "timeout": p.get("reply-timeout", 100), "overrides": overrides(d),
            "ha": hooks(d, "libdhcp_ha.so")[1] is not None, "revision": digest(raw)}


def configure_ping(config, path, enabled, requests, timeout):
    if not isinstance(enabled, bool) or type(requests) is not int or type(timeout) is not int:
        raise Error("Ungültige Einstellungen für die Konflikterkennung.")
    if not 1 <= requests <= 5 or not 50 <= timeout <= 2000:
        raise Error("Geben Sie 1 bis 5 Versuche und eine Wartezeit von 50 bis 2000 Millisekunden ein.")
    d = config["Dhcp4"]
    # Subnet overrides take precedence. Disabling globally does not disable
    # their explicit on-switch; refuse ambiguous global changes.
    if not enabled and overrides(d):
        raise Error("Einzelne Bereiche haben eigene Einstellungen zur Konflikterkennung. Entfernen Sie diese zuerst aus der Kea-Konfiguration.")
    entries, h = hooks(d, PING)
    if not h:
        if not enabled:
            return False
        if not path:
            raise Error("Das Kea-Modul zur Konflikterkennung fehlt.")
        h = {"library": path, "parameters": {}}
        entries.append(h)
        d["hooks-libraries"] = entries
    elif enabled and pathlib.Path(h["library"]).is_absolute() and h["library"] != path:
        raise Error("Kea lädt ein anderes Modul zur Konflikterkennung als das installierte.")
    p = h.setdefault("parameters", {})
    if not isinstance(p, dict):
        raise Error("Die Einstellungen zur Konflikterkennung haben ein unbekanntes Format.")
    p.update({"enable-ping-check": enabled, "min-ping-requests": requests,
              "reply-timeout": timeout})
    return True


@contextlib.contextmanager
def lock():
    fd = os.open("/run/lock/ice2k-kea-admin.lock",
                 os.O_RDWR | os.O_CREAT | os.O_NOFOLLOW | os.O_CLOEXEC, 0o600)
    with os.fdopen(fd, "r+b") as f:
        st = os.fstat(f.fileno())
        if not stat.S_ISREG(st.st_mode) or st.st_uid != 0 or st.st_mode & 0o022:
            raise Error("Die Sperrdatei des DHCP-Managers ist nicht vertrauenswürdig.")
        os.fchmod(f.fileno(), 0o600)
        fcntl.flock(f, fcntl.LOCK_EX)
        yield


def write_temp(data, info):
    fd, filename = tempfile.mkstemp(prefix=".ice2k-kea-", suffix=".conf", dir=CONF.parent)
    try:
        with os.fdopen(fd, "wb") as file:
            os.fchmod(file.fileno(), stat.S_IMODE(info.st_mode))
            os.fchown(file.fileno(), info.st_uid, info.st_gid)
            file.write(data)
            file.flush()
            os.fsync(file.fileno())
    except BaseException:
        os.unlink(filename)
        raise
    return pathlib.Path(filename)


def fsync_dir(directory):
    fd = os.open(directory, os.O_DIRECTORY)
    try:
        os.fsync(fd)
    finally:
        os.close(fd)


def backup(raw):
    BACKUPS.mkdir(mode=0o700, parents=True, exist_ok=True)
    st = BACKUPS.lstat()
    if not stat.S_ISDIR(st.st_mode) or st.st_uid != 0 or stat.S_IMODE(st.st_mode) != 0o700:
        raise Error("Der Sicherungsordner muss root gehören und die Rechte 0700 haben.")
    fd, filename = tempfile.mkstemp(prefix=CONF.stem + "-" + time.strftime("%Y%m%d-") + "-", suffix=".conf", dir=BACKUPS)
    with os.fdopen(fd, "wb") as f:
        f.write(raw)
        f.flush()
        os.fsync(f.fileno())
    fsync_dir(BACKUPS)
    return filename


def installed_and_running():
    state = run(["systemctl", "is-active", UNIT], check=False).stdout.strip()
    if state not in ("active", "inactive", "failed"):
        raise Error("Der Zustand des DHCP-Dienstes ließ sich nicht feststellen.")
    return state == "active"


def as_service():
    # AppArmor strips root's file privileges from Kea, and Debian 13 ships
    # /etc/kea as _kea 0750: only the service user can read it there.
    try:
        pwd.getpwnam("_kea")
    except KeyError:
        return []
    return ["setpriv", "--reuid=_kea", "--regid=_kea", "--init-groups"]


def service_uids():
    # Debian's package may hand the file itself to the service user.
    try:
        return (0, pwd.getpwnam("_kea").pw_uid)
    except KeyError:
        return (0,)


def check_config(path):
    # "-T" öffnet auch die Leasedatei und legt sie als root an, wenn sie fehlt.
    # Der Dienst läuft als _kea und könnte sie dann nicht beschreiben.
    before = set(LEASES.glob("kea-leases*")) if LEASES.is_dir() else set()
    try:
        run(as_service() + [BIN, "-T", str(path)])
    finally:
        if LEASES.is_dir():
            owner = LEASES.stat()
            for p in set(LEASES.glob("kea-leases*")) - before:
                os.lchown(p, owner.st_uid, owner.st_gid)


def apply_config(raw, config, info, require_stopped=False):
    data = (json.dumps(config, indent=2, ensure_ascii=False) + "\n").encode()
    candidate = write_temp(data, info)
    try:
        # -T validates actual hook loading and parameters, unlike plain -t.
        check_config(candidate)
        if read_config()[0] != raw:
            raise Error("Die Konfiguration wurde inzwischen geändert. Wiederholen Sie den Vorgang.")
        active = installed_and_running()
        if require_stopped and active:
            raise Error("Beenden Sie zuerst den DHCP-Dienst.")
        saved = backup(raw)
        os.replace(candidate, CONF)
        fsync_dir(CONF.parent)
        if active:
            try:
                run(["systemctl", "restart", UNIT])
                if not installed_and_running():
                    raise Error("Der DHCP-Dienst ist nicht gestartet.")
            except Error as e:
                rollback = write_temp(raw, info)
                os.replace(rollback, CONF)
                fsync_dir(CONF.parent)
                recovered = run(["systemctl", "restart", UNIT], check=False).returncode == 0
                raise Error(f"Der Dienst startet mit der neuen Konfiguration nicht. Die alte wurde wiederhergestellt; der Neustart damit "
                            f"{'ist gelungen' if recovered else 'ist auch fehlgeschlagen'}. Sicherung: {saved}") from e
        return {"backup": saved, "restarted": active}
    finally:
        candidate.unlink(missing_ok=True)


HA = "libdhcp_ha.so"
LEASE_CMDS = "libdhcp_lease_cmds.so"


def pair_names(primary, secondary):
    if primary == secondary or not all(re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_-]{0,62}", n)
                                       for n in (primary, secondary)):
        raise Error("Die beiden Server brauchen verschiedene Namen aus Buchstaben ohne Umlaute, Ziffern, Binde- und Unterstrichen.")


def address(value):
    a = ipaddress.IPv4Address(value)
    if a.is_loopback or a.is_unspecified or a.is_multicast or a.is_link_local or a.is_reserved:
        raise Error("Geben Sie eine gültige IPv4-Adresse für jeden Server ein.")
    return str(a)


def split_pools(d, primary, secondary):
    # Only basic, unclassified pools. Existing options are preserved. No
    # destructive edits to custom pool IDs or client class expressions.
    for subnet in d.get("subnet4", []):
        pools = []
        network = ipaddress.IPv4Network(subnet["subnet"], strict=True)
        for pool in subnet.get("pools", []):
            if any(k not in ("pool", "option-data", "user-context") for k in pool):
                raise Error("Lastenausgleich geht nur mit einfachen Adresspools ohne Clientklassen.")
            value = pool["pool"]
            if "-" in value:
                a, b = [ipaddress.IPv4Address(x.strip()) for x in value.split("-", 1)]
            else:
                net = ipaddress.IPv4Network(value, strict=True)
                a, b = net.network_address, net.broadcast_address
            if a not in network or b not in network or int(b) <= int(a):
                raise Error("Für den Lastenausgleich braucht jeder Adresspool mindestens zwei Adressen.")
            mid = ipaddress.IPv4Address((int(a) + int(b)) // 2)
            for name, lo, hi in [(primary, a, mid),
                                 (secondary, ipaddress.IPv4Address(int(mid) + 1), b)]:
                item = copy.deepcopy(pool)
                item["pool"] = f"{lo} - {hi}"
                item["client-classes"] = [f"HA_{name}"]
                pools.append(item)
        if pools:
            subnet["pools"] = pools


def simple_ha_config(config):
    d = config["Dhcp4"]
    # Restrict first implementation to ordinary matching subnet4/memfile
    # configurations. Advanced shared networks, DB backends, custom
    # classifications or multiple HA relationships require a tailored plan.
    if d.get("shared-networks") or d.get("config-control") or d.get("hosts-database") or d.get("hosts-databases") or d.get("client-classes"):
        raise Error("Geteilte Netze, externe Datenbanken und Clientklassen lassen sich hier nicht mit Failover verbinden.")
    db = d.get("lease-database", {})
    if db.get("type") != "memfile" or db.get("persist", True) is not True:
        raise Error("Failover geht nur mit einer lokalen Memfile-Leasedatenbank.")
    if not d.get("subnet4"):
        raise Error("Legen Sie zuerst einen IPv4-Bereich an.")
    ids = set()
    for sub in d["subnet4"]:
        sid = sub.get("id")
        if type(sid) is not int or sid <= 0 or sid in ids:
            raise Error("Jeder Bereich braucht eine eigene Kennung.")
        ids.add(sid)
        if sub.get("client-class") or sub.get("client-classes") or sub.get("require-client-classes") or sub.get("evaluate-additional-classes"):
            raise Error("Bereiche mit Clientklassen lassen sich hier nicht mit Failover verbinden.")
        for pool in sub.get("pools", []):
            if any(k in pool for k in ("client-class", "client-classes", "require-client-classes", "evaluate-additional-classes")):
                raise Error("Adresspools mit Clientklassen lassen sich hier nicht mit Failover verbinden.")
    return d


def pair_fingerprint(d):
    # Scope/option identity, not proof of identical whole host configs.
    # Do not silently include host-specific certificates or credentials.
    fields = ("subnet4", "option-data", "option-def", "reservations", "valid-lifetime",
              "min-valid-lifetime", "max-valid-lifetime", "renew-timer", "rebind-timer",
              "calculate-tee-times", "t1-percent", "t2-percent", "host-reservation-identifiers")
    payload = {f: d.get(f) for f in fields}
    _, ha = hooks(d, HA)
    if ha:
        payload["ha"] = [{k: pair.get(k) for k in ("mode", "peers", "heartbeat-delay",
                            "max-response-delay", "max-ack-delay", "max-unacked-clients")}
                         for pair in ha.get("parameters", {}).get("high-availability", [])]
        # Never hash passwords or certificates, and exclude this-server-name.
        for pair in payload["ha"]:
            pair["peers"] = [{k: p.get(k) for k in ("name", "url", "role", "auto-failover")}
                             for p in (pair["peers"] or [])]
    _, ping = hooks(d, PING)
    payload["ping-check"] = ping.get("parameters", {}) if ping else None
    return digest(json.dumps(payload, sort_keys=True, separators=(",", ":")).encode())


def tls_files(ca, cert, key, local):
    files = []
    for value in (ca, cert, key):
        p = pathlib.Path(value)
        if not p.is_absolute() or not p.resolve().is_relative_to("/etc/kea") or not p.is_file():
            raise Error("Zertifikate und Schlüssel müssen unter /etc/kea liegen.")
        info = p.stat()
        if info.st_uid != 0 or info.st_mode & 0o022:
            raise Error("Zertifikate und Schlüssel müssen root gehören und dürfen für andere nicht beschreibbar sein.")
        files.append(str(p.resolve()))
    ca, cert, key = files
    if pathlib.Path(key).stat().st_mode & 0o007:
        raise Error("Den privaten Schlüssel darf nur root lesen können.")
    run(["openssl", "verify", "-CAfile", ca, "-purpose", "sslserver", "-verify_ip", local, cert])
    run(["openssl", "verify", "-CAfile", ca, "-purpose", "sslclient", cert])
    cp = run(["openssl", "x509", "-in", cert, "-noout", "-pubkey"]).stdout
    kp = run(["openssl", "pkey", "-in", key, "-passin", "pass:", "-pubout"]).stdout
    if cp != kp:
        raise Error("Zertifikat und Schlüssel gehören nicht zusammen.")
    return ca, cert, key


def configure_ha(config, ha_path, lease_path, primary, secondary, ip1, ip2,
                 port, role, mode, auto, ca, cert, key):
    pair_names(primary, secondary)
    ip1, ip2 = address(ip1), address(ip2)
    if ip1 == ip2 or not 1024 <= port <= 65535:
        raise Error("Die Server brauchen verschiedene Adressen und einen TCP-Port von 1024 bis 65535.")
    if role not in ("primary", "partner") or mode not in ("hot-standby", "load-balancing"):
        raise Error("Unbekannte Failoverrolle oder unbekannter Modus.")
    d = simple_ha_config(config)
    entries, existing = hooks(d, HA)
    if existing:
        raise Error("Es gibt schon eine Failoverbeziehung. Sie wird nicht überschrieben.")
    if not ha_path or not lease_path:
        raise Error("Die Kea-Module für Failover fehlen.")
    # Only understood hooks can be composed safely in this pilot.
    if any(pathlib.Path(e["library"]).name not in (PING, LEASE_CMDS) for e in entries):
        raise Error("Kea lädt weitere Module. Failover lässt sich hier deshalb nicht einrichten.")
    if mode == "load-balancing":
        split_pools(d, primary, secondary)
    name = primary if role == "primary" else secondary
    peers = [{"name": primary, "url": f"https://{ip1}:{port}/", "role": "primary",
              "auto-failover": auto},
             {"name": secondary, "url": f"https://{ip2}:{port}/",
              "role": "standby" if mode == "hot-standby" else "secondary",
              "auto-failover": auto}]
    # Lease commands must precede the HA hook. Preserve ping parameters.
    _, existing_lease = hooks(d, LEASE_CMDS)
    entries = [existing_lease or {"library": lease_path, "parameters": {}}] + [
        h for h in entries if pathlib.Path(h["library"]).name != LEASE_CMDS]
    entries.append({"library": ha_path, "parameters": {"high-availability": [{
        "this-server-name": name, "mode": mode, "heartbeat-delay": 10000,
        "max-response-delay": 60000, "max-ack-delay": 5000, "max-unacked-clients": 5,
        "trust-anchor": ca, "cert-file": cert, "key-file": key, "require-client-certs": True,
        "restrict-commands": True, "multi-threading": {"enable-multi-threading": True,
                                                        "http-dedicated-listener": True},
        "peers": peers}]}})
    d["hooks-libraries"] = entries
    d.setdefault("multi-threading", {})["enable-multi-threading"] = True
    if "control-socket" not in d and "control-sockets" not in d:
        d["control-socket"] = {"socket-type": "unix", "socket-name": "/run/kea/kea4-ctrl-socket"}
    control_path(d)
    return pair_fingerprint(d)


def control_path(d):
    sockets = d.get("control-sockets", [d.get("control-socket")])
    paths = [s.get("socket-name") for s in sockets if isinstance(s, dict)
             and s.get("socket-type") == "unix"]
    if len(paths) != 1 or not isinstance(paths[0], str):
        raise Error("Kea braucht genau einen lokalen UNIX-Steuersocket.")
    p = pathlib.Path(paths[0]).resolve()
    if not p.is_relative_to("/run/kea"):
        raise Error("Der Steuersocket muss unter /run/kea liegen.")
    return p


def local_command(d, command):
    # Not a generic command proxy. Only the fixed read/maintenance actions.
    if command not in ("status-get", "ha-maintenance-start", "ha-maintenance-cancel"):
        raise Error("Unbekannter Kea-Befehl.")
    p = control_path(d)
    if not stat.S_ISSOCK(p.stat().st_mode):
        raise Error("Der Steuersocket von Kea ist nicht erreichbar.")
    data = b""
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as conn:
        conn.settimeout(15)
        conn.connect(str(p))
        conn.sendall(json.dumps({"command": command}).encode())
        while len(data) < 1024 * 1024:
            chunk = conn.recv(65536)
            if not chunk:
                break
            data += chunk
            try:
                reply = json.loads(data)
            except ValueError:
                continue
            if isinstance(reply, list) and len(reply) == 1:
                reply = reply[0]
            if not isinstance(reply, dict) or reply.get("result") != 0:
                raise Error(f"Kea hat den Befehl {command} abgelehnt. Prüfen Sie den Failoverzustand und das Systemprotokoll.")
            return reply
    raise Error("Kea hat unvollständig geantwortet.")


def ha_status(d):
    _, h = hooks(d, HA)
    if not h:
        return {"configured": False, "fingerprint": pair_fingerprint(d)}
    pairs = h.get("parameters", {}).get("high-availability", [])
    result = {"configured": True, "relationships": len(pairs),
              "fingerprint": pair_fingerprint(d)}
    if len(pairs) == 1:
        pair = pairs[0]
        # Never return TLS keys or basic-auth secrets.
        result.update({"mode": pair.get("mode"), "this-server-name": pair.get("this-server-name"),
                       "peers": [{k: p.get(k) for k in ("name", "url", "role", "auto-failover")}
                                 for p in pair.get("peers", [])]})
    try:
        reply = local_command(d, "status-get")
        result["runtime"] = reply.get("arguments", {}).get("high-availability", [])
    except (OSError, Error) as e:
        result["runtime-error"] = str(e)
    return result


def maintenance(d, cancel=False):
    state = ha_status(d)
    if state.get("relationships") != 1 or len(state.get("peers", [])) != 2 or len(state.get("runtime", [])) != 1:
        raise Error("Es muss genau eine Failoverbeziehung geben, und der Partner muss erreichbar sein.")
    runtime = state["runtime"][0]
    local = runtime["ha-servers"]["local"]
    partner = runtime["ha-servers"]["remote"]
    # Require known, current healthy peer information; don't force partner-down.
    if (not partner.get("in-touch") or partner.get("communication-interrupted") is not False or
            type(partner.get("age")) not in (int, float) or not 0 <= partner["age"] <= 60):
        raise Error("Der Partner antwortet nicht.")
    current = local.get("state")
    peer = partner.get("last-state")
    if cancel:
        if current != "partner-in-maintenance" or peer != "in-maintenance":
            raise Error("Der Partner ist nicht im Wartungszustand.")
    elif current not in ("load-balancing", "hot-standby") or peer != current:
        raise Error("Beide Server müssen im normalen Failoverzustand sein.")
    local_command(d, "ha-maintenance-cancel" if cancel else "ha-maintenance-start")
    fresh = ha_status(d)
    if not cancel:
        if len(fresh.get("runtime", [])) != 1 or fresh["runtime"][0].get("ha-servers", {}).get("local", {}).get("state") != "partner-in-maintenance":
            raise Error("Der Wartungszustand ließ sich nicht bestätigen. Beenden Sie den Partner nicht.")
    return fresh


def secondary_empty(d):
    # Never join a second independent lease database to a new pair.
    name = d["lease-database"].get("name", "/var/lib/kea/kea-leases4.csv")
    p = pathlib.Path(name)
    if not p.is_absolute() or not p.resolve().is_relative_to("/var/lib/kea"):
        raise Error("Die Leasedatei muss unter /var/lib/kea liegen.")
    for candidate in p.parent.glob(p.name + "*"):
        if not candidate.is_file():
            continue
        if candidate.name not in (p.name, p.name + ".1", p.name + ".2"):
            raise Error("Neben der Leasedatei des Partners liegen unbekannte Dateien. Prüfen Sie den Ordner /var/lib/kea.")
        with candidate.open(newline="") as f:
            if any(row and row[0] != "address" for row in csv.reader(f)):
                raise Error("Die Leasedatenbank des Partners ist nicht leer. Es wurde nichts gelöscht.")
    return True


KEA_PACKAGES = ("kea-common", "kea-dhcp4-server", "kea-dhcp6-server",
                "kea-ctrl-agent", "kea-dhcp-ddns-server", "kea-admin", "kea")


def apt_plan():
    # Keep all installed Kea components coherent during a backports upgrade.
    raw, config, _ = read_config()
    if hooks(config["Dhcp4"], "libdhcp_ha.so")[1]:
        raise Error("Dieser Server hat einen Failoverpartner. Aktualisieren Sie Kea deshalb von Hand.")
    names = ["kea-common", "kea-dhcp4-server"]
    for package in KEA_PACKAGES[2:]:
        p = run(["dpkg-query", "-W", "-f=${db:Status-Status}", package], check=False)
        if p.returncode == 0 and p.stdout.strip() == "installed":
            names.append(package)
    args = ["apt-get", "--no-remove", "--no-install-recommends", "-t",
            "trixie-backports", "install", *names]
    result = run([args[0], "-s", *args[1:]], timeout=90)
    if re.search(r"^Remv ", result.stdout, re.M):
        raise Error("Die Installation würde andere Pakete entfernen.")
    # Require explicit 3.x candidate, not an unrelated version or a no-op.
    if not re.search(r"^Inst kea-common(?: \[[^\]]+\])? \(3\.", result.stdout, re.M):
        raise Error("Kea 3 ist in den eingerichteten Paketquellen nicht verfügbar. Es steht in Debian 13 Backports.")
    return args, result.stdout, digest((digest(raw) + "\n" + result.stdout).encode())


def v6_network(value):
    net = ipaddress.IPv6Network(value, strict=True)
    if (net.prefixlen == 0 or net.overlaps(ipaddress.IPv6Network("ff00::/8"))
            or net.overlaps(ipaddress.IPv6Network("fe80::/10"))
            or net.overlaps(ipaddress.IPv6Network("::/128"))
            or net.overlaps(ipaddress.IPv6Network("::1/128"))):
        raise Error("Das eingegebene Präfix ist ungültig.")
    return net


def v6_simple(d):
    # No writes to configurations with a shared/external database, hooks,
    # classification, or shared networks. Preserve unrelated JSON fields.
    if any(d.get(key) for key in ("shared-networks", "hooks-libraries", "config-control",
                                  "hosts-database", "hosts-databases", "client-classes")):
        raise Error("Diese Konfiguration enthält Einstellungen, die der DHCP-Manager nicht kennt. Sie lässt sich nur ansehen.")
    db = d.get("lease-database", {})
    if db.get("type", "memfile") != "memfile" or db.get("persist", True) is not True:
        raise Error("Die Leasedatenbank muss eine lokale Memfile-Datei sein.")
    scopes = d.setdefault("subnet6", [])
    ids = set()
    for sub in scopes:
        sid = sub.get("id")
        if type(sid) is not int or sid <= 0 or sid in ids:
            raise Error("Jeder vorhandene Bereich braucht eine eigene Kennung.")
        ids.add(sid)
    return scopes


def v6_add(d, prefix, first, last, pd, delegated, dns, search, lifetime):
    scopes = v6_simple(d)
    net = v6_network(prefix)
    if any(net.overlaps(ipaddress.IPv6Network(s["subnet"])) for s in scopes):
        raise Error("Der Bereich überschneidet sich mit einem vorhandenen.")
    if bool(first) != bool(last) or (not first and not pd):
        raise Error("Geben Sie Start- und Endadresse ein oder einen Präfixpool.")
    sid = max((s["id"] for s in scopes), default=0) + 1
    if sid > 4294967294:
        raise Error("Es ist keine Bereichskennung mehr frei.")
    sub = {"id": sid, "subnet": str(net)}
    seconds = int(lifetime)
    if not 60 <= seconds <= 31536000:
        raise Error("Die Gültigkeitsdauer muss zwischen einer Minute und 365 Tagen liegen.")
    sub.update({"valid-lifetime": seconds, "preferred-lifetime": seconds // 2,
                "renew-timer": seconds // 4, "rebind-timer": seconds * 2 // 5})
    if first:
        a, b = ipaddress.IPv6Address(first), ipaddress.IPv6Address(last)
        if a not in net or b not in net or a > b or a == net.network_address:
            raise Error("Start- und Endadresse müssen im Präfix liegen, und die Startadresse muss die kleinere sein.")
        sub["pools"] = [{"pool": f"{a} - {b}"}]
    if pd:
        pool = v6_network(pd)
        length = int(delegated)
        if not pool.prefixlen <= length <= 128:
            raise Error("Die delegierte Präfixlänge darf nicht kleiner sein als die des Präfixpools.")
        if pool.overlaps(net) or any(pool.overlaps(ipaddress.IPv6Network(s["subnet"])) for s in scopes):
            raise Error("Der Präfixpool darf sich nicht mit einem Bereich überschneiden.")
        for s in scopes:
            for p in s.get("pd-pools", []):
                if pool.overlaps(ipaddress.IPv6Network(f'{p["prefix"]}/{p["prefix-len"]}')):
                    raise Error("Der Präfixpool überschneidet sich mit einem vorhandenen.")
        sub["pd-pools"] = [{"prefix": str(pool.network_address), "prefix-len": pool.prefixlen,
                            "delegated-len": length}]
    elif delegated:
        raise Error("Geben Sie zur delegierten Präfixlänge auch einen Präfixpool ein.")
    for s in scopes:
        for p in s.get("pd-pools", []):
            if net.overlaps(ipaddress.IPv6Network(f'{p["prefix"]}/{p["prefix-len"]}')):
                raise Error("Der Bereich überschneidet sich mit einem vorhandenen Präfixpool.")
    opts = v6_options(dns, search)
    if opts:
        sub["option-data"] = opts
    scopes.append(sub)


def v6_options(dns, search):
    opts = []
    if dns:
        servers = [ipaddress.IPv6Address(x.strip()) for x in dns.split(",")]
        if any(a.is_unspecified or a.is_multicast or a.is_loopback for a in servers):
            raise Error("Die Adresse eines DNS-Servers ist ungültig.")
        opts.append({"name": "dns-servers", "data": ", ".join(map(str, servers))})
    if search:
        names = [x.strip().rstrip(".") for x in search.split(",")]
        if any(len(n) > 253 or not all(re.fullmatch(r"[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?", l)
                                        for l in n.split(".")) for n in names):
            raise Error("Eine DNS-Suchdomäne ist ungültig.")
        opts.append({"name": "domain-search", "data": ", ".join(names)})
    return opts


def v6_scope(d, sid):
    return next((s for s in v6_simple(d) if s["id"] == int(sid)), None)


def v6_edit_options(d, sid, dns, search, lifetime):
    sub = v6_scope(d, sid)
    if sub is None:
        raise Error("Den Bereich gibt es nicht mehr.")
    seconds = int(lifetime)
    if not 60 <= seconds <= 31536000:
        raise Error("Die Gültigkeitsdauer muss zwischen einer Minute und 365 Tagen liegen.")
    opts = v6_options(dns, search)
    names = {"dns-servers", "domain-search"}
    existing = sub.get("option-data", [])
    for o in existing:
        if (o.get("code") in (23, 24) and o.get("name") not in names
                and o.get("space", "dhcp6") == "dhcp6"):
            raise Error("Die DNS-Optionen dieses Bereichs sind mit Nummern statt Namen eingetragen und lassen sich hier nicht ändern.")
        if o.get("name") in names and (o.get("space", "dhcp6") != "dhcp6" or
                                      set(o) - {"name", "data", "space"}):
            raise Error("Die DNS-Optionen dieses Bereichs enthalten Zusätze, die der DHCP-Manager nicht kennt.")
    sub["option-data"] = [o for o in existing if o.get("name") not in names] + opts
    sub.update({"valid-lifetime": seconds, "preferred-lifetime": seconds // 2,
                "renew-timer": seconds // 4, "rebind-timer": seconds * 2 // 5})


def v6_reserve(d, sid, duid, address):
    sub = v6_scope(d, sid)
    if sub is None:
        raise Error("Den Bereich gibt es nicht mehr.")
    if not re.fullmatch(r"(?:[0-9a-fA-F]{2}:){2,127}[0-9a-fA-F]{2}", duid):
        raise Error("Geben Sie die DUID hexadezimal mit Doppelpunkten ein, zum Beispiel 00:01:00:01:2a:3b:4c:5d.")
    addr = ipaddress.IPv6Address(address)
    net = ipaddress.IPv6Network(sub["subnet"])
    if addr not in net or addr == net.network_address:
        raise Error("Die Adresse muss im Präfix des Bereichs liegen.")
    # Keep reservations outside pools; avoids taking an existing dynamic lease.
    for p in sub.get("pools", []):
        v = p["pool"]
        if "-" in v:
            a, b = map(ipaddress.IPv6Address, (x.strip() for x in v.split("-", 1)))
            inside = a <= addr <= b
        else:
            inside = addr in ipaddress.IPv6Network(v)
        if inside:
            raise Error("Die Adresse darf nicht im Adresspool liegen.")
    for s in v6_simple(d):
        for r in s.get("reservations", []):
            if (s is sub and r.get("duid", "").lower() == duid.lower()) or any(
                    ipaddress.IPv6Address(a) == addr for a in r.get("ip-addresses", [])):
                raise Error("Für diese DUID oder Adresse gibt es schon eine Reservierung.")
    if d.get("reservations"):
        raise Error("Es gibt Reservierungen, die für alle Bereiche gelten. Neue lassen sich deshalb nicht anlegen.")
    sub.setdefault("reservations", []).append({"duid": duid.lower(), "ip-addresses": [str(addr)]})


def v6_interfaces(d, value):
    v6_simple(d)
    names = [x.strip() for x in value.split(",")]
    actual = {i["ifname"] for i in json.loads(run(["ip", "-j", "link", "show"]).stdout)}
    if not names or len(set(names)) != len(names) or any(x == "lo" or x not in actual for x in names):
        raise Error("Wählen Sie mindestens eine vorhandene Netzwerkkarte aus.")
    d.setdefault("interfaces-config", {})["interfaces"] = names


def v6_memfile(d):
    v6_simple(d)
    db = d.get("lease-database", {})
    p = pathlib.Path(db.get("name", "/var/lib/kea/kea-leases6.csv"))
    if not p.is_absolute() or not p.resolve().is_relative_to("/var/lib/kea"):
        raise Error("Die Leasedatei muss unter /var/lib/kea liegen.")
    return p


def v6_memfile_empty(d):
    p = v6_memfile(d)
    for candidate in p.parent.glob(p.name + "*"):
        if candidate.name not in (p.name, p.name + ".1", p.name + ".2") or candidate.is_symlink() or not candidate.is_file():
            raise Error("Neben der Leasedatei liegen unbekannte Dateien. Prüfen Sie den Ordner /var/lib/kea.")
        with candidate.open(newline="") as f:
            if any(row and row[0] != "address" for row in csv.reader(f)):
                raise Error("In der Leasedatei stehen noch Einträge. Löschen ist erst möglich, wenn sie leer ist.")


def v6_history(d):
    # Memfile is append-only between compactions, not a live lease API.
    # Return the latest records in the current file only, with a size cap.
    from collections import deque
    p = v6_memfile(d)
    if not p.exists():
        return {"records": [], "file": str(p)}
    fd = os.open(p, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
    with os.fdopen(fd, newline="") as f:
        info = os.fstat(f.fileno())
        if not stat.S_ISREG(info.st_mode) or info.st_size > 32 * 1024 * 1024:
            raise Error("Die Leasedatei ist zu groß für die Anzeige oder keine normale Datei.")
        reader = csv.DictReader(f)
        records = deque(({k: row.get(k, "") for k in ("address", "duid", "subnet_id", "lease_type",
                                                        "prefix_len", "expire", "valid_lifetime", "state")}
                         for row in reader if row.get("address")), maxlen=200)
    return {"records": list(records), "file": str(p)}



def v6_installed():
    p = run(["dpkg-query", "-W", "-f=${db:Status-Status}", "kea-dhcp6-server"], check=False)
    return p.returncode == 0 and p.stdout.strip() == "installed"


def v6_install_plan():
    if v6_installed():
        raise Error("DHCPv6 ist bereits installiert.")
    p = run(["dpkg-query", "-W", "-f=${Version}", "kea-common"], check=False)
    package = "kea-dhcp6-server" + ("=" + p.stdout.strip() if p.returncode == 0 and p.stdout.strip() else "")
    args = ["apt-get", "--no-remove", "--no-install-recommends", "install", package]
    preview = run([args[0], "-s", *args[1:]], timeout=90).stdout
    if re.search(r"^Remv |^Inst \S+ \[", preview, re.M) or not re.search(r"^Inst kea-dhcp6-server(?: |:)", preview, re.M):
        raise Error("Das Paket für DHCPv6 ist nicht verfügbar, oder die Installation würde andere Pakete ändern.")
    return args, preview, digest(preview.encode())


def v6_install(token):
    args, _, current = v6_install_plan()
    if current != token:
        raise Error("Die Paketliste hat sich geändert. Wiederholen Sie die Installation.")
    # Do not let package installation start a factory/sample configuration.
    mask = pathlib.Path("/etc/systemd/system") / UNIT
    if mask.exists() or mask.is_symlink():
        raise Error("Für den DHCPv6-Dienst gibt es schon eine eigene systemd-Datei. Prüfen Sie sie vor der Installation.")
    run(["systemctl", "mask", UNIT])
    try:
        run([args[0], "-y", *args[1:]], timeout=900)
        run(["systemctl", "disable", UNIT])
        run(["systemctl", "unmask", UNIT])
    except Error as e:
        raise Error("Die Installation wurde nicht abgeschlossen. Prüfen Sie APT und den Zustand des DHCPv6-Dienstes.") from e
    if installed_and_running():
        run(["systemctl", "stop", UNIT])
        raise Error("DHCPv6 ist nach der Installation von selbst gestartet und wurde wieder beendet. Prüfen Sie die Konfiguration.")


def v6_status():
    if not v6_installed():
        return {"installed": False}
    raw, config, _ = read_config()
    d = config["Dhcp6"]
    try:
        v6_simple(copy.deepcopy(d))
        writable = True
    except Error:
        writable = False
    # Deliberately do not expose credentials or hook configuration.
    scopes = list(d.get("subnet6", []))
    for shared in d.get("shared-networks", []):
        scopes.extend(shared.get("subnet6", []))
    scopes = [{k: s[k] for k in ("id", "subnet", "pools", "pd-pools", "option-data",
                                  "reservations", "valid-lifetime", "preferred-lifetime") if k in s} for s in scopes]
    return {"installed": True, "running": installed_and_running(), "revision": digest(raw),
            "version": version(), "writable": writable,
            "links": [i["ifname"] for i in json.loads(run(["ip", "-j", "link", "show"]).stdout) if i["ifname"] != "lo"],
            "interfaces": d.get("interfaces-config", {}).get("interfaces", []), "scopes": scopes}


def v6_action(action, p):
    global CONF, UNIT, BIN, FAMILY
    CONF = pathlib.Path("/etc/kea/kea-dhcp6.conf")
    UNIT, BIN, FAMILY = "kea-dhcp6-server.service", "/usr/sbin/kea-dhcp6", "Dhcp6"
    if action == "v6-status" and not p:
        return v6_status()
    if action == "v6-history" and not p:
        _, config, _ = read_config()
        return v6_history(config["Dhcp6"])
    if action == "v6-install-plan" and not p:
        _, preview, token = v6_install_plan()
        return {"preview": preview, "revision": token}
    with lock():
        if action == "v6-install" and len(p) == 1:
            v6_install(p[0])
            return v6_status()
        raw, config, info = read_config()
        if not p or digest(raw) != p[0]:
            raise Error("Die Konfiguration wurde inzwischen geändert. Wiederholen Sie den Vorgang.")
        d = config["Dhcp6"]
        if action == "v6-service" and len(p) == 2:
            if p[1] == "start":
                v6_simple(d)
                interfaces = d.get("interfaces-config", {}).get("interfaces", [])
                actual = {i["ifname"] for i in json.loads(run(["ip", "-j", "link", "show"]).stdout)}
                if not interfaces or any(n == "lo" or n not in actual for n in interfaces) or not d.get("subnet6"):
                    raise Error("Wählen Sie unter \"Bindungen\" eine Netzwerkkarte aus, und legen Sie einen Bereich an.")
                check_config(CONF)
            elif p[1] != "stop":
                raise Error("Unbekannter Dienstbefehl.")
            if p[1] == "start":
                run(["systemctl", "enable", UNIT])   # nach einem Neustart wieder da
            run(["systemctl", p[1], UNIT])
            if installed_and_running() != (p[1] == "start"):
                raise Error("Der DHCPv6-Dienst hat den Befehl nicht ausgeführt.")
            return v6_status()
        if installed_and_running():
            raise Error("Beenden Sie zuerst den DHCPv6-Dienst.")
        if action == "v6-add" and len(p) == 9:
            v6_add(d, *p[1:])
        elif action == "v6-interfaces" and len(p) == 2:
            v6_interfaces(d, p[1])
        elif action == "v6-options" and len(p) == 5:
            v6_edit_options(d, *p[1:])
        elif action == "v6-reserve" and len(p) == 4:
            v6_reserve(d, *p[1:])
        elif action == "v6-delete" and len(p) == 2:
            sub = v6_scope(d, p[1])
            if sub is None:
                raise Error("Den Bereich gibt es nicht mehr.")
            v6_memfile_empty(d)
            d["subnet6"].remove(sub)
        elif action == "v6-unreserve" and len(p) == 3:
            sub = v6_scope(d, p[1])
            if sub is None:
                raise Error("Den Bereich gibt es nicht mehr.")
            v6_memfile_empty(d)
            r = next((r for r in sub.get("reservations", []) if r.get("duid", "").lower() == p[2].lower()), None)
            if r is None or set(r) != {"duid", "ip-addresses"}:
                raise Error("Die Reservierung gibt es nicht, oder sie enthält Angaben, die der DHCP-Manager nicht kennt.")
            sub["reservations"].remove(r)
        else:
            raise Error("Unbekannter DHCPv6-Vorgang.")
        return {**apply_config(raw, config, info, require_stopped=True), **v6_status()}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("action", choices=("ping-status", "ping-apply", "ping-install-plan", "ping-install",
                                           "ha-status", "ha-stage", "ha-maintenance-start", "ha-maintenance-cancel",
                                           "v6-status", "v6-install-plan", "v6-install", "v6-add", "v6-delete",
                                           "v6-interfaces", "v6-service", "v6-reserve", "v6-unreserve", "v6-options", "v6-history"))
    parser.add_argument("parameters", nargs="*")
    ns = parser.parse_args()
    if os.geteuid() != 0:
        raise Error("Dafür sind Administratorrechte nötig.")
    p = ns.parameters
    if ns.action.startswith("v6-"):
        return v6_action(ns.action, p)
    if ns.action == "ping-status" and not p:
        raw, config, _ = read_config()
        return ping_state(config, hook_path(PING), version(), raw)
    if ns.action == "ping-install-plan" and not p:
        _, preview, token = apt_plan()
        return {"preview": preview, "revision": token}
    if ns.action == "ha-status" and not p:
        raw, config, _ = read_config()
        return {**ha_status(config["Dhcp4"]), "revision": digest(raw),
                "version": version(), "ha-library": hook_path(HA) or "",
                "lease-library": hook_path(LEASE_CMDS) or ""}
    with lock():
        if ns.action in ("ha-maintenance-start", "ha-maintenance-cancel") and len(p) == 0:
            _, config, _ = read_config()
            return maintenance(config["Dhcp4"], ns.action == "ha-maintenance-cancel")
        if ns.action == "ha-stage" and len(p) == 12:
            rev, primary, secondary, ip1, ip2, port, role, mode, auto, ca, cert, key = p
            raw, config, info = read_config()
            if digest(raw) != rev or major(version()) != 3:
                raise Error("Die Konfiguration wurde inzwischen geändert, oder diese Kea-Version wird nicht unterstützt.")
            if auto not in ("on", "off"):
                raise Error("Ungültige Einstellung für das automatische Umschalten.")
            if run(["systemctl", "is-active", UNIT], check=False).stdout.strip() != "inactive":
                raise Error("Beenden Sie zuerst den DHCP-Dienst auf beiden Servern.")
            local = address(ip1 if role == "primary" else ip2)
            addresses = json.loads(run(["ip", "-j", "-4", "addr", "show"]).stdout)
            if not any(a.get("local") == local for i in addresses for a in i.get("addr_info", [])):
                raise Error("Die angegebene Adresse gehört nicht zu diesem Server.")
            if role == "partner":
                secondary_empty(simple_ha_config(config))
            ca, cert, key = tls_files(ca, cert, key, local)
            fingerprint = configure_ha(config, hook_path(HA), hook_path(LEASE_CMDS),
                                       primary, secondary, ip1, ip2, int(port), role, mode,
                                       auto == "on", ca, cert, key)
            return {**apply_config(raw, config, info, require_stopped=True), "fingerprint": fingerprint}
        if ns.action == "ping-install" and len(p) == 1:
            args, _, token = apt_plan()
            if token != p[0]:
                raise Error("Die Paketliste oder die Konfiguration hat sich geändert. Wiederholen Sie den Vorgang.")
            raw, _, _ = read_config()
            saved = backup(raw)
            run([args[0], "-y", "-o", "Dpkg::Options::=--force-confold", *args[1:]], timeout=900)
            if major(version()) != 3 or not hook_path(PING):
                raise Error(f"Nach der Installation fehlt das erwartete Kea-Modul. Sicherung: {saved}")
            return {"backup": saved}
        if ns.action == "ping-apply" and len(p) == 4 and p[1] in ("on", "off"):
            raw, config, info = read_config()
            if digest(raw) != p[0]:
                raise Error("Die Konfiguration wurde inzwischen geändert. Wiederholen Sie den Vorgang.")
            path = hook_path(PING)
            if major(version()) != 3 or not path:
                raise Error("Dafür ist Kea 3 mit dem Modul zur Konflikterkennung nötig.")
            if configure_ping(config, path, p[1] == "on", int(p[2]), int(p[3])):
                return apply_config(raw, config, info, require_stopped=hooks(config["Dhcp4"], HA)[1] is not None)
            return {"restarted": False}
    raise Error("Ungültiger Vorgang.")


if __name__ == "__main__":
    try:
        print(json.dumps(main(), ensure_ascii=False))
    except (Error, OSError, ValueError, TypeError, AttributeError) as e:
        print(str(e), file=sys.stderr)
        sys.exit(1)
