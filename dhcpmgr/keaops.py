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
PING = "libdhcp_ping_check.so"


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
        # Output of Kea config tests may contain secrets; do not dump it.
        raise Error(f"{args[0]} failed (exit {p.returncode}); check service journal.")
    return p


def digest(b):
    return hashlib.sha256(b).hexdigest()


def unique(pairs):
    obj = {}
    for key, value in pairs:
        if key in obj:
            raise Error(f"Duplicate JSON key: {key}")
        obj[key] = value
    return obj


def parse(raw):
    # Remove Kea's //, # and /* */ comments only outside JSON strings.
    # Includes, malformed JSON and duplicate keys fail closed.
    s = raw.decode("utf-8")
    pattern = r'"(?:\\.|[^"\\])*"|//[^\n]*|#[^\n]*|/\*[\s\S]*?\*/'
    s = re.sub(pattern, lambda m: m[0] if m[0].startswith('"') else " ", s)
    try:
        result = json.loads(s, object_pairs_hook=unique)
    except (ValueError, UnicodeError) as e:
        raise Error("Configuration is not a self-contained unambiguous JSON document.") from e
    if not isinstance(result, dict) or not isinstance(result.get("Dhcp4"), dict):
        raise Error("Dhcp4 object missing.")
    return result


def read_config():
    fd = os.open(CONF, os.O_RDONLY | os.O_NOFOLLOW)
    with os.fdopen(fd, "rb") as file:
        info = os.fstat(file.fileno())
        if not stat.S_ISREG(info.st_mode) or info.st_uid != 0:
            raise Error("Configuration must be a regular root-owned file.")
        raw = file.read(16 * 1024 * 1024 + 1)
        if len(raw) > 16 * 1024 * 1024:
            raise Error("Configuration too large.")
    return raw, parse(raw), info


def hooks(dhcp, name):
    entries = dhcp.get("hooks-libraries", [])
    if not isinstance(entries, list) or any(not isinstance(x, dict) or
                                            not isinstance(x.get("library"), str) for x in entries):
        raise Error("Unsupported hooks-libraries syntax.")
    matches = [x for x in entries if pathlib.Path(x["library"]).name == name]
    if len(matches) > 1:
        raise Error(f"Multiple instances of {name}.")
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
        raise Error("Unsupported ping-check parameters.")
    return {"version": v, "library": path or "", "loaded": h is not None,
            "enabled": p.get("enable-ping-check", True) if h else False,
            "requests": p.get("min-ping-requests", 1),
            "timeout": p.get("reply-timeout", 100), "overrides": overrides(d),
            "ha": hooks(d, "libdhcp_ha.so")[1] is not None, "revision": digest(raw)}


def configure_ping(config, path, enabled, requests, timeout):
    if not isinstance(enabled, bool) or type(requests) is not int or type(timeout) is not int:
        raise Error("Invalid ping settings.")
    if not 1 <= requests <= 5 or not 50 <= timeout <= 2000:
        raise Error("Use 1–5 requests and 50–2000 ms timeout.")
    d = config["Dhcp4"]
    # Subnet overrides take precedence. Disabling globally does not disable
    # their explicit on-switch; refuse ambiguous global changes.
    if not enabled and overrides(d):
        raise Error("Subnet ping-check overrides exist; review them before disabling globally.")
    entries, h = hooks(d, PING)
    if not h:
        if not enabled:
            return False
        if not path:
            raise Error("Ping-check hook unavailable.")
        h = {"library": path, "parameters": {}}
        entries.append(h)
        d["hooks-libraries"] = entries
    elif enabled and pathlib.Path(h["library"]).is_absolute() and h["library"] != path:
        raise Error("Existing ping-check library is not the installed Debian hook.")
    p = h.setdefault("parameters", {})
    if not isinstance(p, dict):
        raise Error("Unsupported ping-check parameters.")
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
            raise Error("Unsafe DHCP worker lock file.")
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
        raise Error("Backup directory must be root-owned 0700.")
    fd, filename = tempfile.mkstemp(prefix="kea-dhcp4-" + time.strftime("%Y%m%d-") + "-", suffix=".conf", dir=BACKUPS)
    with os.fdopen(fd, "wb") as f:
        f.write(raw)
        f.flush()
        os.fsync(f.fileno())
    fsync_dir(BACKUPS)
    return filename


def installed_and_running():
    state = run(["systemctl", "is-active", UNIT], check=False).stdout.strip()
    if state not in ("active", "inactive", "failed"):
        raise Error("Cannot determine DHCP service state.")
    return state == "active"


def apply_config(raw, config, info, require_stopped=False):
    data = (json.dumps(config, indent=2, ensure_ascii=False) + "\n").encode()
    candidate = write_temp(data, info)
    try:
        # -T validates actual hook loading and parameters, unlike plain -t.
        run([BIN, "-T", str(candidate)])
        if read_config()[0] != raw:
            raise Error("Configuration changed; reopen the dialog.")
        active = installed_and_running()
        if require_stopped and active:
            raise Error("Stop the DHCP service before staging the HA configuration.")
        saved = backup(raw)
        os.replace(candidate, CONF)
        fsync_dir(CONF.parent)
        if active:
            try:
                run(["systemctl", "restart", UNIT])
                if not installed_and_running():
                    raise Error("DHCP did not become active.")
            except Error as e:
                rollback = write_temp(raw, info)
                os.replace(rollback, CONF)
                fsync_dir(CONF.parent)
                recovered = run(["systemctl", "restart", UNIT], check=False).returncode == 0
                raise Error(f"Restart failed; restored configuration. Old service restart "
                            f"{'succeeded' if recovered else 'FAILED'}. Backup: {saved}") from e
        return {"backup": saved, "restarted": active}
    finally:
        candidate.unlink(missing_ok=True)


HA = "libdhcp_ha.so"
LEASE_CMDS = "libdhcp_lease_cmds.so"


def pair_names(primary, secondary):
    if primary == secondary or not all(re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_-]{0,62}", n)
                                       for n in (primary, secondary)):
        raise Error("Distinct primary and partner names required (letters, digits, hyphens, underscores).")


def address(value):
    a = ipaddress.IPv4Address(value)
    if a.is_loopback or a.is_unspecified or a.is_multicast or a.is_link_local or a.is_reserved:
        raise Error("Use a unicast IPv4 address on the HA network.")
    return str(a)


def split_pools(d, primary, secondary):
    # Only basic, unclassified pools. Existing options are preserved. No
    # destructive edits to custom pool IDs or client class expressions.
    for subnet in d.get("subnet4", []):
        pools = []
        network = ipaddress.IPv4Network(subnet["subnet"], strict=True)
        for pool in subnet.get("pools", []):
            if any(k not in ("pool", "option-data", "user-context") for k in pool):
                raise Error("Load balancing requires simple unclassified pools without IDs.")
            value = pool["pool"]
            if "-" in value:
                a, b = [ipaddress.IPv4Address(x.strip()) for x in value.split("-", 1)]
            else:
                net = ipaddress.IPv4Network(value, strict=True)
                a, b = net.network_address, net.broadcast_address
            if a not in network or b not in network or int(b) <= int(a):
                raise Error("Each load-balancing pool needs at least two valid addresses.")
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
        raise Error("Advanced shared-networks/database/classifications require manual HA design.")
    db = d.get("lease-database", {})
    if db.get("type") != "memfile" or db.get("persist", True) is not True:
        raise Error("Only persistent local memfile lease databases are supported.")
    if not d.get("subnet4"):
        raise Error("Configure IPv4 scopes first.")
    ids = set()
    for sub in d["subnet4"]:
        sid = sub.get("id")
        if type(sid) is not int or sid <= 0 or sid in ids:
            raise Error("Each scope must have an explicit, unique positive ID.")
        ids.add(sid)
        if sub.get("client-class") or sub.get("client-classes") or sub.get("require-client-classes") or sub.get("evaluate-additional-classes"):
            raise Error("Scope client classes need a manual HA plan.")
        for pool in sub.get("pools", []):
            if any(k in pool for k in ("client-class", "client-classes", "require-client-classes", "evaluate-additional-classes")):
                raise Error("Existing pool classification needs a manual HA plan.")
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
            raise Error("Select existing CA, certificate and key files under /etc/kea.")
        info = p.stat()
        if info.st_uid != 0 or info.st_mode & 0o022:
            raise Error("TLS files must be root-owned and not group/world writable.")
        files.append(str(p.resolve()))
    ca, cert, key = files
    if pathlib.Path(key).stat().st_mode & 0o007:
        raise Error("Private key must not be accessible to other users.")
    run(["openssl", "verify", "-CAfile", ca, "-purpose", "sslserver", "-verify_ip", local, cert])
    run(["openssl", "verify", "-CAfile", ca, "-purpose", "sslclient", cert])
    cp = run(["openssl", "x509", "-in", cert, "-noout", "-pubkey"]).stdout
    kp = run(["openssl", "pkey", "-in", key, "-passin", "pass:", "-pubout"]).stdout
    if cp != kp:
        raise Error("TLS certificate and key do not match.")
    return ca, cert, key


def configure_ha(config, ha_path, lease_path, primary, secondary, ip1, ip2,
                 port, role, mode, auto, ca, cert, key):
    pair_names(primary, secondary)
    ip1, ip2 = address(ip1), address(ip2)
    if ip1 == ip2 or not 1024 <= port <= 65535:
        raise Error("Use distinct peer IPs and a dedicated TCP port 1024–65535.")
    if role not in ("primary", "partner") or mode not in ("hot-standby", "load-balancing"):
        raise Error("Invalid HA role or mode.")
    d = simple_ha_config(config)
    entries, existing = hooks(d, HA)
    if existing:
        raise Error("Existing HA relationship: inspect only, not overwritten.")
    if not ha_path or not lease_path:
        raise Error("Debian Kea HA/lease command hooks missing.")
    # Only understood hooks can be composed safely in this pilot.
    if any(pathlib.Path(e["library"]).name not in (PING, LEASE_CMDS) for e in entries):
        raise Error("Existing custom hooks require a separate HA integration plan.")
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
        raise Error("A single local UNIX control socket is required.")
    p = pathlib.Path(paths[0]).resolve()
    if not p.is_relative_to("/run/kea"):
        raise Error("Use a UNIX control socket under /run/kea.")
    return p


def local_command(d, command):
    # Not a generic command proxy. Only the fixed read/maintenance actions.
    if command not in ("status-get", "ha-maintenance-start", "ha-maintenance-cancel"):
        raise Error("Unsupported DHCP control command.")
    p = control_path(d)
    if not stat.S_ISSOCK(p.stat().st_mode):
        raise Error("Kea control socket unavailable.")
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
                raise Error(f"Kea rejected {command}; check HA state and service journal.")
            return reply
    raise Error("Incomplete, invalid or oversized Kea response.")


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
        raise Error("Exactly one reachable HA relationship is required.")
    runtime = state["runtime"][0]
    local = runtime["ha-servers"]["local"]
    partner = runtime["ha-servers"]["remote"]
    # Require known, current healthy peer information; don't force partner-down.
    if (not partner.get("in-touch") or partner.get("communication-interrupted") is not False or
            type(partner.get("age")) not in (int, float) or not 0 <= partner["age"] <= 60):
        raise Error("Partner isn't in confirmed communication.")
    current = local.get("state")
    peer = partner.get("last-state")
    if cancel:
        if current != "partner-in-maintenance" or peer != "in-maintenance":
            raise Error("Expected partner-in-maintenance/in-maintenance state.")
    elif current not in ("load-balancing", "hot-standby") or peer != current:
        raise Error("Both peers must be in the same normal HA state.")
    local_command(d, "ha-maintenance-cancel" if cancel else "ha-maintenance-start")
    fresh = ha_status(d)
    if not cancel:
        if len(fresh.get("runtime", [])) != 1 or fresh["runtime"][0].get("ha-servers", {}).get("local", {}).get("state") != "partner-in-maintenance":
            raise Error("Maintenance state not verified; do not stop the partner.")
    return fresh


def secondary_empty(d):
    # Never join a second independent lease database to a new pair.
    name = d["lease-database"].get("name", "/var/lib/kea/kea-leases4.csv")
    p = pathlib.Path(name)
    if not p.is_absolute() or not p.resolve().is_relative_to("/var/lib/kea"):
        raise Error("Use a local Kea memfile under /var/lib/kea.")
    for candidate in p.parent.glob(p.name + "*"):
        if not candidate.is_file():
            continue
        if candidate.name not in (p.name, p.name + ".1", p.name + ".2"):
            raise Error("Unexpected memfile artifact on partner; review before joining.")
        with candidate.open(newline="") as f:
            if any(row and row[0] != "address" for row in csv.reader(f)):
                raise Error("Partner lease database is not empty. No lease files are deleted.")
    return True


KEA_PACKAGES = ("kea-common", "kea-dhcp4-server", "kea-dhcp6-server",
                "kea-ctrl-agent", "kea-dhcp-ddns-server", "kea-admin", "kea")


def apt_plan():
    # Keep all installed Kea components coherent during a backports upgrade.
    raw, config, _ = read_config()
    if hooks(config["Dhcp4"], "libdhcp_ha.so")[1]:
        raise Error("Kea HA configured: do not upgrade a member via this assistant.")
    names = ["kea-common", "kea-dhcp4-server"]
    for package in KEA_PACKAGES[2:]:
        p = run(["dpkg-query", "-W", "-f=${db:Status-Status}", package], check=False)
        if p.returncode == 0 and p.stdout.strip() == "installed":
            names.append(package)
    args = ["apt-get", "--no-remove", "--no-install-recommends", "-t",
            "trixie-backports", "install", *names]
    result = run([args[0], "-s", *args[1:]], timeout=90)
    if re.search(r"^Remv ", result.stdout, re.M):
        raise Error("APT would remove packages.")
    # Require explicit 3.x candidate, not an unrelated version or a no-op.
    if not re.search(r"^Inst kea-common(?: \[[^\]]+\])? \(3\.", result.stdout, re.M):
        raise Error("No suitable Kea 3.x backports upgrade found. Check configured APT sources.")
    return args, result.stdout, digest((digest(raw) + "\n" + result.stdout).encode())


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("action", choices=("ping-status", "ping-apply", "ping-install-plan", "ping-install",
                                           "ha-status", "ha-stage", "ha-maintenance-start", "ha-maintenance-cancel"))
    parser.add_argument("parameters", nargs="*")
    ns = parser.parse_args()
    if os.geteuid() != 0:
        raise Error("Root privileges required.")
    p = ns.parameters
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
                raise Error("Configuration changed or unsupported Kea version.")
            if auto not in ("on", "off"):
                raise Error("Invalid auto failover setting.")
            if run(["systemctl", "is-active", UNIT], check=False).stdout.strip() != "inactive":
                raise Error("Both DHCP servers must be deliberately stopped before staging.")
            local = address(ip1 if role == "primary" else ip2)
            addresses = json.loads(run(["ip", "-j", "-4", "addr", "show"]).stdout)
            if not any(a.get("local") == local for i in addresses for a in i.get("addr_info", [])):
                raise Error("Local HA address is not present on this host.")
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
                raise Error("APT plan or configuration changed; reopen preview.")
            raw, _, _ = read_config()
            saved = backup(raw)
            run([args[0], "-y", "-o", "Dpkg::Options::=--force-confold", *args[1:]], timeout=900)
            if major(version()) != 3 or not hook_path(PING):
                raise Error(f"Installed packages do not provide the expected Kea 3.x hook. Backup: {saved}")
            return {"backup": saved}
        if ns.action == "ping-apply" and len(p) == 4 and p[1] in ("on", "off"):
            raw, config, info = read_config()
            if digest(raw) != p[0]:
                raise Error("Configuration changed; reopen the dialog.")
            path = hook_path(PING)
            if major(version()) != 3 or not path:
                raise Error("Supported Kea 3.x and packaged ping-check hook required.")
            if configure_ping(config, path, p[1] == "on", int(p[2]), int(p[3])):
                return apply_config(raw, config, info, require_stopped=hooks(config["Dhcp4"], HA)[1] is not None)
            return {"restarted": False}
    raise Error("Invalid operation or parameters.")


if __name__ == "__main__":
    try:
        print(json.dumps(main(), ensure_ascii=False))
    except (Error, OSError, ValueError, TypeError, AttributeError) as e:
        print(str(e), file=sys.stderr)
        sys.exit(1)
