#!/usr/bin/python3
"""Internal privileged worker for the DHCP console. No network listener."""
import argparse
import contextlib
import fcntl
import hashlib
import json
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
                           text=True, timeout=timeout, env={**os.environ, "LC_ALL": "C",
                                                           "DEBIAN_FRONTEND": "noninteractive"})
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
    with open("/run/lock/ice2k-kea-admin.lock", "a", encoding="ascii") as f:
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


def apply_config(raw, config, info):
    data = (json.dumps(config, indent=2, ensure_ascii=False) + "\n").encode()
    candidate = write_temp(data, info)
    try:
        # -T validates actual hook loading and parameters, unlike plain -t.
        run([BIN, "-T", str(candidate)])
        if read_config()[0] != raw:
            raise Error("Configuration changed; reopen the dialog.")
        active = installed_and_running()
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
    parser.add_argument("action", choices=("ping-status", "ping-apply", "ping-install-plan", "ping-install"))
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
    with lock():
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
                return apply_config(raw, config, info)
            return {"restarted": False}
    raise Error("Invalid operation or parameters.")


if __name__ == "__main__":
    try:
        print(json.dumps(main(), ensure_ascii=False))
    except (Error, OSError, ValueError, TypeError, AttributeError) as e:
        print(str(e), file=sys.stderr)
        sys.exit(1)
