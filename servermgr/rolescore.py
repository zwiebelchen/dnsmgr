"""Read-only inventory and conservative, testable Debian package plans."""
from dataclasses import dataclass
import os
from pathlib import Path
import re
import shutil
import subprocess
from catalog import BY_ID, ITEMS, VERSIONS, VERSION_NAMES, visible

def parse_version(value):
    s = ''.join(str(value).lower().replace('"', '').split())
    if s in VERSIONS:
        return s
    for p in ("windows", "server", "srv", "win"):
        if s.startswith(p):
            s = s[len(p):]
    if s in ("2000", "2k"):
        return "2k"
    if s.startswith("2k"):
        s = "20" + ("0" if len(s) > 2 and s[2] in "3456789" else "") + s[2:]
    key = "srv" + s[2:] if s.startswith("20") else ""
    return key if key in VERSIONS else None

def edition(path="/etc/ice2k/edition", env=None):
    env = os.environ if env is None else env
    vals = {}
    try:
        for line in Path(path).read_text().splitlines():
            line = line.split("#", 1)[0]
            if "=" in line:
                key, value = line.split("=", 1)
                vals.setdefault(key.strip().lower(), value)
    except OSError:
        pass
    return (parse_version(env.get("ICE2K_TOOLS", "")) or parse_version(vals.get("tools", "")) or
            parse_version(env.get("ICE2K_WINDOWS", "")) or parse_version(vals.get("windows", "")) or "2k")

def run(args, timeout=30):
    """No shell, no elevation for reads; LC_ALL=C makes parser output stable."""
    try:
        p = subprocess.run(args, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, text=True, errors="replace",
                           env={**os.environ, "LC_ALL": "C"}, timeout=timeout)
        return p.returncode, p.stdout
    except (OSError, subprocess.TimeoutExpired) as e:
        return 125, str(e)

def parse_packages(text):
    return {p.split(":")[0] for line in text.splitlines() if "\t" in line
            for p, status in [line.split("\t", 1)] if status.strip() == "installed"}

def parse_units(text):
    result = {}
    for block in text.strip().split("\n\n"):
        p = dict(line.split("=", 1) for line in block.splitlines() if "=" in line)
        if p.get("Id") and p.get("LoadState") == "loaded":
            for name in set(p.get("Names", "").split()) | {p["Id"]}:
                result[name] = p.get("ActiveState", "unknown")
    return result

@dataclass(frozen=True)
class Inventory:
    packages: frozenset
    units: dict
    tools: frozenset
    role: str = ""
    packages_ok: bool = True
    services_ok: bool = True
    apt: bool = True

def inventory(runner=run, which=shutil.which):
    rc, out = runner(["dpkg-query", "-W", "-f=${binary:Package}\t${db:Status-Status}\n"])
    packages = frozenset(parse_packages(out)) if rc == 0 else frozenset()
    packages_ok = rc == 0 and bool(packages)
    units = sorted({u for item in ITEMS for u in item.units})
    urc, uout = runner(["systemctl", "show", "--no-pager", "--property=Id,Names,LoadState,ActiveState", *units])
    # systemctl may report nonexistent units with nonzero status; use valid blocks only.
    states = parse_units(uout)
    src, sout = runner(["testparm", "-s", "--parameter-name=server role"])
    sam = sout.strip().splitlines()[-1].strip().lower() if src == 0 and sout.strip() else ""
    tools = frozenset(i.tool for i in ITEMS if i.tool and which(i.tool))
    return Inventory(packages, states, tools, sam, packages_ok,
                     urc == 0 or bool(states), bool(which("apt-get") and which("dpkg")))

def state(item, inv):
    # Package state and configuration are deliberately separate.
    if item.mode == "external":
        return "external"
    if item.mode == "native":
        return "native"
    if not inv.packages_ok:
        return "unknown"
    if item.id == "ad" and inv.role == "active directory domain controller":
        return "running" if inv.units.get("samba-ad-dc.service") == "active" else "configured"
    if item.id == "dns" and inv.role == "active directory domain controller":
        return "configured"  # AD DNS backend is selected by dnsmgr, not guessed
    active = any(inv.units.get(u) == "active" for u in item.units)
    if active:
        return "running"
    have = set(item.packages) & inv.packages
    tool = item.tool and item.tool in inv.tools
    if item.mode == "wizard":
        if have or tool:
            return "setup"  # e.g. openssl installed does not prove a CA exists
        return "missing"
    if item.packages and set(item.packages) <= inv.packages:
        return "installed" if not item.manager or tool or item.manager in inv.packages else "partial"
    if item.manager and (tool or item.manager in inv.packages) and not item.packages:
        return "installed"
    return "partial" if have or tool else "missing"

class PlanError(ValueError):
    pass

@dataclass(frozen=True)
class Plan:
    action: str
    items: tuple
    packages: tuple
    setups: tuple

DECOMMISSION = {"ad", "routing"}  # existing, role-specific removal/deactivation dialogs

def can_select(item, action):
    if item.mode in ("external", "native"):
        return False
    return action == "add" or item.removable or item.id in DECOMMISSION

def plan(version, ids, inv, action="add"):
    if version not in VERSIONS or action not in ("add", "remove"):
        raise PlanError("Ungültige Version oder Aktion.")
    allowed = {i.id for i in visible(version)}
    if not ids or not set(ids) <= allowed:
        raise PlanError("Wählen Sie mindestens eine Komponente aus, die es in dieser Version gibt.")
    if not inv.packages_ok or not inv.apt:
        raise PlanError("Der Paketbestand oder APT ist nicht verfügbar.")
    selected = set(ids)
    if action == "add":
        for ident in list(selected):
            item = BY_ID[ident]
            if item.parent:
                selected.add(item.parent)
    packages, setups = set(), []
    chosen = [i for i in ITEMS if i.id in selected]
    for item in chosen:
        if not can_select(item, action):
            raise PlanError("Diese Komponente lässt sich hier nicht ändern: " + item.de)
        if action == "remove":
            if item.id in DECOMMISSION:
                setups.append(item.id)
                continue
            if not item.removable or not item.manager:
                raise PlanError("Diese Rolle wird in ihrem eigenen Programm zurückgebaut, nicht hier: " + item.de)
            # Never remove other role tools or daemon packages, never purge.
            if item.manager in inv.packages:
                packages.add(item.manager)
            continue
        if item.tool and (item.mode == "wizard" or item.kind in ("role", "service")):
            setups.append(item.id)
        if item.id in ("smb3","replica","containers","wac","jit","migration") and "ice2k-cli" not in inv.packages:
            packages.add("ice2k-cli")
        if item.mode != "wizard":
            packages.update(set(item.packages) - inv.packages)
        if item.manager and item.tool not in inv.tools and item.manager not in inv.packages:
            packages.add(item.manager)
    if action == "remove" and not packages and not setups:
        raise PlanError("Es ist kein Paket installiert, das sich hier entfernen lässt.")
    return Plan(action, tuple(i.id for i in chosen), tuple(sorted(packages)), tuple(setups))

def simulation_args(p):
    if not p.packages:
        return []
    if p.action == "add":
        return ["apt-get", "-s", "--no-install-recommends", "--no-remove", "install", *p.packages]
    return ["apt-get", "-s", "--no-auto-remove", "remove", *p.packages]

def changes(output):
    return tuple(sorted(line.strip() for line in output.splitlines()
                        if re.match(r"^(Inst|Remv|Purg|Conf)\s", line)))

def verify_simulation(p, rc, output):
    if rc != 0:
        raise PlanError("APT kann die Änderung nicht ausführen:\n" + output)
    removed = {line.split()[1].split(":")[0] for line in changes(output) if line.startswith(("Remv ", "Purg "))}
    if p.action == "add" and removed:
        raise PlanError("APT würde dafür andere Pakete entfernen. Die Installation wird nicht ausgeführt.")
    if p.action == "remove":
        if removed != set(p.packages) or any(line.startswith(("Inst ", "Purg ", "Conf ")) for line in changes(output)):
            raise PlanError("Das Entfernen würde weitere Pakete betreffen und wird nicht ausgeführt.\n" + output)
    return changes(output)

def apply_args(p):
    if not p.packages:
        return []
    if p.action == "add":
        # No remove/downgrade/held-package overrides. --no-install-recommends prevents
        # manager packages from silently installing daemon backends.
        return ["apt-get", "-y", "--no-install-recommends", "--no-remove", "install", *p.packages]
    # dpkg enforces reverse dependencies even if their state changes since simulation.
    # No force-depends, autoremove or purge. Only curated manager packages.
    return ["dpkg", "--remove", *p.packages]

def simulate(p, runner=run):
    args = simulation_args(p)
    if not args:
        return (), "Keine Pakete zu ändern. Die Einrichtung erfolgt im jeweiligen Programm."
    rc, output = runner(args, timeout=120)
    return verify_simulation(p, rc, output), output

def elevated_args(p, which=shutil.which):
    args = apply_args(p)
    if not args:
        return []
    if os.geteuid() == 0:
        raise PlanError("Starten Sie das Programm als normaler Benutzer, nicht als root.")
    auth = which("i2ksudo")
    if not auth:
        raise PlanError("i2ksudo fehlt; ohne es lassen sich keine Pakete ändern.")
    cmd = which(args[0])
    if not cmd:
        raise PlanError("Das Paketprogramm fehlt.")
    return [auth, "/usr/bin/env", "DEBIAN_FRONTEND=noninteractive", cmd, *args[1:]]
