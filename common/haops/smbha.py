"""Ausfallsicherer Dateiserver: Samba ab 4.25 mit Persistent Handles, CTDB, OCFS2.

Jede Funktion wirkt nur auf den Knoten, auf dem sie läuft. Der Assistent ruft sie
über SSH der Reihe nach auf allen Knoten auf.

Warum so (geprüft am Quelltext von Samba 4.25.4 und Linux):
- "continuous availability" wirkt nur mit persistent handles und ohne kernel
  oplocks, kernel share modes und posix locking (source3/smbd/smb2_tcon.c).
- Beim Wiederverbinden vergleicht Samba die Dateikennung (source3/smbd/durable.c).
  Ohne vfs_fileid enthält sie die Gerätenummer der Platte, und die kann je Knoten
  anders sein. fileid:algorithm = fsid nimmt stattdessen die Kennung des Dateisystems;
  OCFS2 bildet sie aus der UUID (fs/ocfs2/super.c, ocfs2_statfs).
- Persistente Handles öffnet Samba mit O_SYNC, sofern strict sync = yes.
- Der Witness-Dienst (rpcd_witness) meldet Clients den Umzug sofort. Er läuft nur
  mit rpc start on demand helpers = no und einem eigenen samba-dcerpcd."""
import hashlib
import ipaddress
import json
import os
from pathlib import Path
import re
import shutil
import socket
import tarfile
import time
from hostops import *
import smb_core as smb

SMB = smb.SMB
CTDB = Path("/etc/ctdb")
O2CB = Path("/etc/ocfs2/cluster.conf")
O2DEFAULT = Path("/etc/default/o2cb")
FSTAB = Path("/etc/fstab")
STATE = Path("/etc/ice2k/smbha.json")
SYSTEMD = Path("/etc/systemd/system")
SYSCTL = Path("/etc/sysctl.d/90-ice2k-smbha.conf")
SOURCES = Path("/etc/apt/sources.list.d/ice2k-backports.sources")
BACKUPS = Path("/var/backups/ice2k-samba")
SECRETS = Path("/var/lib/samba/private")
VOLATILE = Path("/var/lib/samba")
PERSISTENT = Path("/var/lib/ctdb/persistent")
HELPER = "/usr/lib/ice2k/haops/ctdb_lock.py"
SHARED = ".ice2k"                       # Ordner auf dem gemeinsamen Datenträger
PACKAGES = ("samba", "samba-common-bin", "winbind", "ctdb", "ethtool", "psmisc")   # ethtool und killall brauchen die Ereignisskripte von CTDB
MINIMUM = (4, 25, 0)

# Erkennungszeit: O2CB (Herzschlag auf der Platte, Netz) und CTDB
# Die Zeit muss länger sein als ein Pfadwechsel im SAN, sonst schließt O2CB gesunde Knoten aus.
SPEED = {
    "instant": {"threshold": 3, "idle": 5000, "keepalive": 1, "limit": 3, "seconds": 4},
    "fast":   {"threshold": 8,  "idle": 10000, "keepalive": 1, "limit": 5, "seconds": 14},
    "normal": {"threshold": 16, "idle": 15000, "keepalive": 2, "limit": 5, "seconds": 30},
    "slow":   {"threshold": 31, "idle": 30000, "keepalive": 5, "limit": 5, "seconds": 60},
}
EVENTS = ("00.ctdb", "01.reclock", "05.system", "10.interface")
SERVICES = ("47.samba-dcerpcd", "50.samba")      # erst nach dem Beitritt zur Domäne
WATCH = CTDB / "events/legacy/06.ice2k.script"

SHARE = {"continuous availability": "yes", "durable handles": "yes", "kernel oplocks": "no",
         "kernel share modes": "no", "posix locking": "no", "strict sync": "yes",
         "fileid:algorithm": "fsid"}
# In einen Cluster-Dateiserver gehörende Datenbanken; Samba hält sie danach in CTDB
TDBS = ((SECRETS / "secrets.tdb", "secrets.tdb"), (SECRETS / "passdb.tdb", "passdb.tdb"),
        (VOLATILE / "account_policy.tdb", "account_policy.tdb"), (VOLATILE / "group_mapping.tdb", "group_mapping.tdb"),
        (VOLATILE / "registry.tdb", "registry.tdb"), (VOLATILE / "share_info.tdb", "share_info.tdb"),
        (VOLATILE / "winbindd_idmap.tdb", "winbindd_idmap.tdb"))

def hostname(): return socket.gethostname().split(".")[0]
def new_enough(v=None):
    v = v or smb.samba_version()
    return bool(v) and v >= MINIMUM

# ---------------------------------------------------------------------
# Samba 4.25 aus den Backports, mit Sicherung und Übernahme der Konfiguration
# ---------------------------------------------------------------------
# Parameter, die es bis 4.25 nicht mehr gibt
REMOVED = {"getwd cache": "gibt es seit Samba 4.25 nicht mehr"}

def codename():
    m = re.search(r'^VERSION_CODENAME="?([a-z]+)', Path("/etc/os-release").read_text(), re.M)
    return m[1] if m else ""

def backports(): return codename() + "-backports"

def have_backports():
    return re.search(r"\b" + re.escape(backports()) + r"\b", run(["apt-cache", "policy"], check=False).stdout) is not None

def add_backports():
    if have_backports(): return False
    if codename() != "trixie": raise Error("Samba 4.25 gibt es nur in den Backports von Debian 13 (trixie).")
    key = Path("/usr/share/keyrings/debian-archive-keyring.gpg")
    if not key.is_file(): raise Error("Das Paket debian-archive-keyring fehlt.")
    text = f"Types: deb\nURIs: http://deb.debian.org/debian\nSuites: {backports()}\nComponents: main\nSigned-By: {key}\n"
    if not SOURCES.exists(): write_new(SOURCES, text, 0o644)
    return True

def upgrade_plan(data):
    """Paketliste und was sich an der Konfiguration ändert. Fügt die Paketquelle hinzu."""
    smb.ensure_file_server(allow_missing=True)
    added = add_backports()
    run(["apt-get", "update"], timeout=300)
    packages = list(PACKAGES) + (["ocfs2-tools"] if data.get("cluster") is True else [])
    # Mitziehen, was schon installiert ist: alle Samba-Pakete brauchen dieselbe Version
    for p in ("samba-ad-dc", "libpam-winbind", "libnss-winbind", "smbclient", "samba-vfs-modules", "python3-samba", "samba-dsdb-modules"):
        if installed(p): packages.append(p)
    _, plan, h = apt_preview(packages, backports())
    m = re.search(r"^Inst samba (?:\[[^\]]+\] )?\((\S+)", plan, re.M)
    target = m[1] if m else smb.version_package("samba")
    if not re.match(r"(?:\d+:)?4\.(2[5-9]|[3-9]\d)\.", target or ""): raise Error("Die Backports enthalten kein Samba ab 4.25.")
    return {"packages": packages, "plan": plan, "hash": h, "from": smb.version_package("samba"), "to": target,
            "source_added": added, "notes": migration_notes(), "needed": bool(re.search(r"^Inst ", plan, re.M))}

def migration_notes():
    notes = []
    if not SMB.exists(): return notes
    text = SMB.read_text()
    for key, why in REMOVED.items():
        if re.search(r"^\s*" + key.replace(" ", r"\s*") + r"\s*=", text, re.M | re.I): notes.append(f"\"{key}\" wird entfernt: {why}.")
    if unit("ctdb") == "active" and not new_enough(): notes.append("Ein Cluster mit älteren Samba-Versionen muss für den Wechsel auf 4.25 auf allen Knoten beendet sein.")
    if re.search(r"^\s*server\s+smb3\s+unix\s+extensions|^\s*smb3\s+unix\s+extensions", text, re.M | re.I) is None:
        notes.append("Seit Samba 4.23 sind die SMB3-UNIX-Erweiterungen eingeschaltet. Windows-Clients betrifft das nicht.")
    return notes

def save_everything():
    """Konfiguration und Datenbanken sichern; die Dienste müssen beendet sein."""
    BACKUPS.mkdir(mode=0o700, parents=True, exist_ok=True)
    os.chmod(BACKUPS, 0o700)
    target = BACKUPS / time.strftime("samba-%Y%m%d-%H%M%S.tar.gz")
    fd = os.open(target, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(fd, "wb") as raw, tarfile.open(fileobj=raw, mode="w:gz") as tar:
        for p in ("/etc/samba", "/etc/ctdb", "/etc/ocfs2", "/var/lib/samba", "/var/lib/ctdb"):
            if Path(p).exists(): tar.add(p, filter=lambda i: None if i.issock() or i.isfifo() else i)
    return str(target)

def stop_services():
    was = [u for u in ("smbd", "nmbd", "winbind") if unit(u) == "active"]
    for u in ("smbd", "nmbd", "winbind", "ctdb"):
        if unit(u) == "active": run(["systemctl", "stop", u + ".service"], timeout=180)
    return was

def migrate_config():
    """smb.conf auf 4.25 bringen: entfernte Parameter auskommentieren."""
    if not SMB.exists(): return []
    old = SMB.read_text(); lines = old.splitlines(); done = []
    unknown = {m[1].strip().lower() for m in re.finditer(r'[Uu]nknown parameter encountered: "([^"]+)"', run(["testparm", "-s", str(SMB)], check=False).stderr)}
    gone = {re.sub(r"\s+", "", k) for k in list(REMOVED) + list(unknown)}
    for i, line in enumerate(lines):
        m = re.match(r"\s*([^=#;\[]+?)\s*=", line)
        if m and re.sub(r"\s+", "", m[1].lower()) in gone:
            lines[i] = "# ice2k: in Samba 4.25 entfernt: " + line.strip(); done.append(" ".join(m[1].split()))
    if done: atomic_replace(SMB, "\n".join(lines) + "\n", digest(old))
    r = run(["testparm", "-s", str(SMB)], check=False)
    if r.returncode: raise Error("Samba 4.25 lehnt die smb.conf ab. Die Sicherung liegt unter " + str(BACKUPS) + ".\n\n" + r.stderr[-600:])
    return done

def upgrade(data):
    plan = upgrade_plan(data)
    if plan["hash"] != data.get("hash"): raise Error("Die Paketliste hat sich geändert. Prüfen Sie sie noch einmal.")
    was = stop_services()
    backup = save_everything()
    failed = None
    try:
        run(["apt-get", "-y", "--no-remove", "-o", "Dpkg::Options::=--force-confdef", "-o", "Dpkg::Options::=--force-confold",
             "-t", backports(), "install", *plan["packages"]], timeout=None)
        if not new_enough(): raise Error("Nach der Installation meldet Samba eine ältere Version.")
        changed = migrate_config()
    except Error as e: failed = e
    # Debian startet neu installierte Dienste sofort; im Cluster macht das CTDB
    managed = STATE.is_file()
    for u in ("smbd", "nmbd", "winbind"):
        if managed or u not in was:
            if unit(u) == "active" and (managed or data.get("cluster") is True): run(["systemctl", "stop", u + ".service"], timeout=180, check=False)
        elif unit(u) != "active": run(["systemctl", "start", u + ".service"], timeout=180, check=False)
    if data.get("cluster") is True and not managed: run(["systemctl", "disable", "--now", "ctdb.service"], check=False)
    if failed: raise Error(str(failed) + "\n\nDie Sicherung von vorher: " + backup)
    return {"version": smb.samba_version(), "backup": backup, "changed": changed}

# ---------------------------------------------------------------------
# Plan
# ---------------------------------------------------------------------
def make_plan(d):
    """Angaben prüfen und alle Dateien ausrechnen. Auf jedem Knoten gleich."""
    cluster = d.get("cluster", "").strip().lower()
    if not re.fullmatch(r"[a-z][a-z0-9]{0,15}", cluster): raise Error("Der Clustername darf nur aus Buchstaben ohne Umlaute und Ziffern bestehen (höchstens 16).")
    nodes = []
    for n in d.get("nodes", []):
        name = safe_name(str(n.get("name", "")).strip().split(".")[0], 63); address = str(smb.ip(str(n.get("address", "")).strip()))
        nodes.append({"name": name, "address": address})
    if not 2 <= len(nodes) <= 8: raise Error("Geben Sie zwei bis acht Server an.")
    if len({n["name"].lower() for n in nodes}) != len(nodes) or len({n["address"] for n in nodes}) != len(nodes): raise Error("Ein Server oder eine Adresse kommt doppelt vor.")
    public = []
    for a in d.get("public", []):
        try: i = ipaddress.IPv4Interface(str(a).strip())
        except ValueError as e: raise Error("Geben Sie die Adressen für Clients mit Präfix an, z. B. 192.168.20.21/24.") from e
        smb.ip(str(i.ip))
        if not 8 <= i.network.prefixlen <= 30 or i.ip in (i.network.network_address, i.network.broadcast_address): raise Error(f"{i} ist keine gültige Adresse für Clients.")
        public.append(i)
    if not public: raise Error("Geben Sie mindestens eine Adresse für Clients an.")
    if len({i.ip for i in public}) != len(public) or {str(i.ip) for i in public} & {n["address"] for n in nodes}:
        raise Error("Die Adressen für Clients müssen frei sein. Die festen Adressen der Server gehören nicht dazu.")
    interface = d.get("interface", "").strip()
    if not re.fullmatch(r"[A-Za-z0-9_.-]{1,15}", interface): raise Error("Geben Sie die Netzwerkverbindung zu den Clients an, z. B. ens18.")
    device = d.get("device", "").strip(); mount = str(safe_path(d.get("mount", "").strip()))
    if not re.fullmatch(r"/dev/[A-Za-z0-9/_:.+-]+", device) or ".." in device: raise Error("Geben Sie den gemeinsamen Datenträger an, z. B. /dev/disk/by-id/wwn-...")
    if mount in ("/", "/srv", "/home", "/var", "/etc", "/usr", "/mnt") or mount.startswith(("/etc/", "/usr/", "/dev/", "/proc/", "/sys/")): raise Error("Geben Sie einen eigenen Ordner an, z. B. /srv/cluster.")
    speed = d.get("speed", "normal")
    if speed not in SPEED: raise Error("Unbekannte Erkennungszeit.")
    durability = d.get("durability", "full_outage")
    if durability not in ("full_outage", "partial_outage"): raise Error("Unbekannte Haltbarkeit.")
    name = d.get("netbios", "").strip().upper()
    if not re.fullmatch(r"[A-Z0-9][A-Z0-9-]{0,14}", name) or name in {n["name"].upper()[:15] for n in nodes}:
        raise Error("Der Name des Dateiservers darf höchstens 15 Zeichen haben (Buchstaben ohne Umlaute, Ziffern, Bindestrich) und nicht der Name eines Servers sein.")
    return {"cluster": cluster, "nodes": nodes, "public": [str(i) for i in public], "interface": interface, "device": device, "mount": mount,
            "speed": speed, "durability": durability, "netbios": name}

def files(p):
    s = SPEED[p["speed"]]
    block = f"cluster:\n\theartbeat_mode = local\n\tnode_count = {len(p['nodes'])}\n\tname = {p['cluster']}\n\n"
    for i, n in enumerate(p["nodes"]):
        block += f"node:\n\tip_port = 7777\n\tip_address = {n['address']}\n\tnumber = {i}\n\tname = {n['name']}\n\tcluster = {p['cluster']}\n\n"
    unit_name = mount_unit(p["mount"])
    guard = (f"# Von ice2k angelegt: ohne den gemeinsamen Datenträger nicht starten\n[Unit]\nRequiresMountsFor={p['mount']}\nBindsTo={unit_name}\nAfter={unit_name} o2cb.service\n")
    return {
        str(O2CB): block,
        str(O2DEFAULT): ("# Von ice2k angelegt. Auf allen Knoten gleich.\nO2CB_ENABLED=true\nO2CB_STACK=o2cb\n"
                         f"O2CB_BOOTCLUSTER={p['cluster']}\nO2CB_HEARTBEAT_THRESHOLD={s['threshold']}\nO2CB_IDLE_TIMEOUT_MS={s['idle']}\n"
                         "O2CB_KEEPALIVE_DELAY_MS=2000\nO2CB_RECONNECT_DELAY_MS=2000\n"),
        str(SYSCTL): "# Ein Knoten, den O2CB ausschließt, muss sofort neu starten statt stehen zu bleiben\nkernel.panic = 5\nkernel.panic_on_oops = 1\n",
        str(CTDB / "nodes"): "".join(n["address"] + "\n" for n in p["nodes"]),
        str(CTDB / "public_addresses"): "".join(f"{a} {p['interface']}\n" for a in p["public"]),
        str(CTDB / "ctdb.conf"): f"# Von ice2k angelegt. Auf allen Knoten gleich.\n[logging]\n\tlocation = syslog\n[cluster]\n\tcluster lock = !{HELPER} {p['mount']}/{SHARED}/ctdb.lock {s['seconds'] + 15}\n",
        str(CTDB / "ctdb.tunables"): f"# Von ice2k angelegt: Ausfall eines Knotens nach {s['keepalive'] * s['limit']} Sekunden erkennen\nKeepaliveInterval={s['keepalive']}\nKeepaliveLimit={s['limit']}\nRecoveryBanPeriod=60\n",
        str(SYSTEMD / "ctdb.service.d/90-ice2k.conf"): guard + STOP + pidfile(),
        # O2CB braucht beim Systemstart die Adresse des Knotens
        str(SYSTEMD / "o2cb.service.d/90-ice2k.conf"): "# Von ice2k angelegt\n[Unit]\nWants=network-online.target\nAfter=network-online.target\n",
        str(SYSTEMD / "smbd.service.d/90-ice2k.conf"): guard,
        str(SYSTEMD / "samba-dcerpcd.service"): ("# Von ice2k angelegt: RPC-Dienste samt Witness für den Dateiservercluster. CTDB startet ihn.\n"
                         "[Unit]\nDescription=Samba RPC-Dienste\nAfter=network.target ctdb.service\n\n[Service]\nType=simple\n"
                         "ExecStart=" + dcerpcd() + " --libexec-rpcds --foreground --no-process-group\nExecReload=/bin/kill -HUP $MAINPID\nKillMode=mixed\n"),
        str(WATCH): ("#!/bin/sh\n# Von ice2k angelegt: ohne den gemeinsamen Datenträger gibt dieser Knoten seine Adressen ab\n"
                     f"case \"$1\" in\nstartup|monitor)\n\tawk -v m='{p['mount']}' '$2 == m && $3 == \"ocfs2\" && $4 ~ /^rw/ {{ ok = 1 }} END {{ exit !ok }}' /proc/mounts || {{ echo 'Der gemeinsame Datenträger fehlt oder ist schreibgeschützt.'; exit 1; }}\n\t;;\nesac\nexit 0\n"),
        str(SYSTEMD / "ice2k-smbha.service"): "# Von ice2k angelegt\n[Unit]\nDescription=smb.conf im Dateiservercluster abgleichen\nAfter=ctdb.service\n\n[Service]\nType=oneshot\nExecStart=/usr/bin/python3 -I /usr/lib/ice2k/haops/smb_worker.py --sync\n",
        str(SYSTEMD / "ice2k-smbha.timer"): "# Von ice2k angelegt\n[Unit]\nDescription=smb.conf im Dateiservercluster abgleichen\n\n[Timer]\nOnBootSec=1min\nOnUnitActiveSec=30s\nAccuracySec=5s\n\n[Install]\nWantedBy=timers.target\n",
    }

# Unter Last überlebt mitunter ein Hilfsprozess von CTDB (ctdb_write_persistent) und hält die
# Verbindung offen; "ctdb shutdown" wartet dann ewig, obwohl CTDB schon beendet ist. Deshalb auf
# den Hauptprozess warten. Übriges räumt systemd danach ab.
STOP_WAIT = "/usr/bin/ctdb shutdown & while kill -0 $MAINPID 2>/dev/null; do sleep 0.2; done"
STOP = f"\n[Service]\nExecStop=\nExecStop=-/bin/sh -c '{STOP_WAIT}'\n"

def pidfile():
    """CTDB 4.25 legt seine PID-Datei unter /run/samba/ctdb ab. Steht in der Dienstdatei des Pakets
    noch der alte Ort, wartet systemd vergeblich und bricht den Start ab."""
    tool = next((x for x in ("/usr/libexec/ctdb/ctdb-path", "/usr/lib/x86_64-linux-gnu/ctdb/ctdb-path", "/usr/lib/ctdb/ctdb-path") if os.access(x, os.X_OK)), None)
    if not tool: return ""
    want = run([tool, "pidfile", "ctdbd"], check=False).stdout.strip().replace("/var/run/", "/run/")
    m = re.search(r"^PIDFile=(\S+)", run(["systemctl", "cat", "ctdb.service"], check=False).stdout.split("90-ice2k.conf")[0], re.M)
    if not want.startswith("/run/") or not m or m[1].replace("/var/run/", "/run/") == want: return ""
    return f"PIDFile={want}\nRuntimeDirectory={Path(want).parent.relative_to('/run')}\nRuntimeDirectoryPreserve=yes\n"

def dcerpcd():
    for p in ("/usr/libexec/samba/samba-dcerpcd", "/usr/lib/x86_64-linux-gnu/samba/samba-dcerpcd", "/usr/sbin/samba-dcerpcd"):
        if os.access(p, os.X_OK): return p
    return "/usr/libexec/samba/samba-dcerpcd"

def mount_unit(path):
    # wie systemd-escape --path --suffix=mount
    out = "".join(c if re.match(r"[A-Za-z0-9:_.]", c) else "\\x%02x" % ord(c) if c != "/" else "-" for c in path.strip("/"))
    return ("\\x2e" + out[1:] if out.startswith(".") else out) + ".mount"

def fstab_line(p, uuid): return f"UUID={uuid} {p['mount']} ocfs2 _netdev,defaults,noatime,x-systemd.requires=o2cb.service,x-systemd.after=o2cb.service 0 0"

def global_changes(p):
    return {"global": {"clustering": "yes", "netbios name": p["netbios"], "persistent handles": "yes", "persistent handles durability": p["durability"],
                       "rpc start on demand helpers": "no", "strict sync": "yes"}}

def preview(d):
    p = make_plan(d)
    t = "".join(f"--- {k}\n{v}\n" for k, v in files(p).items())
    return {"plan": p, "files": t + "--- smb.conf, [global]\n" + "".join(f"{k} = {v}\n" for k, v in global_changes(p)["global"].items())}

# ---------------------------------------------------------------------
# Knoten prüfen
# ---------------------------------------------------------------------
def disks():
    """Datenträger, die als gemeinsamer Speicher in Frage kommen."""
    r = run(["lsblk", "-J", "-b", "-o", "NAME,PATH,TYPE,SIZE,FSTYPE,LABEL,UUID,MOUNTPOINTS,WWN,SERIAL,MODEL"], check=False)
    out = []
    def walk(node, used):
        kids = node.get("children") or []
        points = [m for m in node.get("mountpoints") or [] if m]
        free = not points and not kids
        if node["type"] in ("disk", "part", "mpath", "lvm") and node.get("size") and (free or node.get("fstype") == "ocfs2"):
            out.append({"path": stable(node["path"]), "name": node["path"], "size": int(node["size"]), "fs": node.get("fstype") or "", "label": node.get("label") or "",
                        "uuid": node.get("uuid") or "", "mounted": ", ".join(points), "id": node.get("wwn") or node.get("serial") or ""})
        for k in kids: walk(k, used)
    try: top = json.loads(r.stdout)["blockdevices"] if r.returncode == 0 else []
    except (ValueError, KeyError): top = []
    for n in top: walk(n, False)
    seen = {}
    for x in out: seen.setdefault(x["path"], x)       # Multipath-Geräte erscheinen unter jedem Pfad
    return [x for x in seen.values() if x["size"] >= 1 << 30 or x["fs"] == "ocfs2"]

def stable(path):
    """Name, der einen Neustart übersteht."""
    real = os.path.realpath(path)
    if path.startswith("/dev/mapper/"): return path
    d = Path("/dev/disk/by-id")
    names = sorted(str(x) for x in d.iterdir() if os.path.realpath(x) == real) if d.is_dir() else []
    for prefix in ("wwn-", "scsi-", "virtio-", "nvme-", "ata-", "dm-uuid-"):
        for n in names:
            if Path(n).name.startswith(prefix): return n
    return path

def links():
    r = run(["ip", "-j", "-4", "address"], check=False); out = []
    try: data = json.loads(r.stdout)
    except ValueError: data = []
    for i in data:
        if i.get("ifname") == "lo": continue
        out.append({"name": i["ifname"], "addresses": [f"{a['local']}/{a['prefixlen']}" for a in i.get("addr_info", []) if a.get("local")]})
    return out

def kernel_has(module): return Path("/sys/module/" + module).is_dir() or run(["modprobe", "-n", module], check=False).returncode == 0

def existing():
    """Angaben eines schon von Hand eingerichteten Clusters, als Vorgabe für den Assistenten"""
    out = {}
    def read(p): return p.read_text() if p.is_file() else ""
    m = re.search(r"^cluster:.*?^\s*name\s*=\s*(\S+)", read(O2CB), re.M | re.S)
    if m: out["cluster"] = m[1]
    rows = [l.split() for l in read(CTDB / "public_addresses").splitlines() if l.strip() and not l.lstrip().startswith("#")]
    if rows: out["public"] = [x[0] for x in rows]; out["interface"] = rows[0][1] if len(rows[0]) > 1 else ""
    r = run(["findmnt", "-n", "-t", "ocfs2", "-o", "TARGET"], check=False).stdout.split()
    if r: out["mount"] = r[0]
    if out and SMB.is_file() and installed("samba"): out["netbios"] = smb.testparam("netbios name") or ""
    return out

def inspect(_=None):
    role = smb.testparam("server role") if SMB.exists() and installed("samba") else None
    return {"host": hostname(), "version": smb.samba_version(), "role": role, "disks": disks(), "links": links(), "ocfs2": kernel_has("ocfs2"),
            "dc": unit("samba-ad-dc") == "active", "managed": STATE.is_file(), "codename": codename(),
            "security": (smb.testparam("security") or "") if role else "", "workgroup": (smb.testparam("workgroup") or "") if role else "",
            "users": users(), "time": time.time(),             "smbconf": digest(SMB.read_text()) if SMB.is_file() else "", "existing": existing(), "public": [a for l in links() for a in l["addresses"]]}

def check(d):
    """Alles, was vor dem Schreiben feststehen muss. Liefert eine Liste von Hindernissen."""
    p = make_plan(d); bad = []
    me = [n for n in p["nodes"] if n["name"].lower() == hostname().lower()]
    if not me: bad.append(f"Dieser Server heißt {hostname()} und steht nicht in der Liste.")
    own = {a.split("/")[0]: l["name"] for l in links() for a in l["addresses"]}
    if me and me[0]["address"] not in own: bad.append(f"Die Adresse {me[0]['address']} gehört nicht zu diesem Server.")
    if p["interface"] not in [l["name"] for l in links()]: bad.append(f"Die Netzwerkverbindung {p['interface']} gibt es hier nicht.")
    if unit("samba-ad-dc") == "active": bad.append("Dieser Server ist Domänencontroller. Ein Dateiservercluster braucht eigene Server.")
    if not new_enough(): bad.append("Samba 4.25 ist noch nicht installiert.")
    elif smb.testparam("persistent handles") is None: bad.append("Dieses Samba kennt keine persistenten Handles.")
    missing = [x for x in ("ctdb", "ocfs2-tools", "ethtool", "psmisc") if not installed(x)]
    if missing: bad.append("Diese Pakete fehlen: " + ", ".join(missing) + ". Installieren Sie sie auf der Seite \"Samba 4.25\".")
    if not kernel_has("ocfs2"): bad.append("Der Kernel enthält kein OCFS2. Verwenden Sie den Standardkernel von Debian (nicht \"cloud\").")
    if not Path(p["device"]).exists(): bad.append(f"Den Datenträger {p['device']} gibt es hier nicht. Er muss auf allen Servern verbunden sein.")
    if not Path(HELPER).is_file(): bad.append("Das Paket ice2k-cli ist hier nicht installiert oder zu alt.")
    if run(["getent", "hosts", hostname()], check=False).stdout.startswith(("127.", "::1")): bad.append(f"Der Name {hostname()} zeigt in /etc/hosts auf 127.0.x.1. Tragen Sie dort die Adresse {me[0]['address'] if me else 'dieses Servers'} ein.")
    old = existing()
    if old.get("cluster") and (Path("/sys/kernel/config/cluster") / old["cluster"]).is_dir() and old["cluster"] != p["cluster"]: bad.append(f"Hier läuft schon der OCFS2-Cluster \"{old['cluster']}\". Verwenden Sie diesen Namen, oder beenden Sie ihn zuerst.")
    if SMB.is_file():
        try: smb.read_sections(SMB.read_text())
        except Error as e: bad.append(str(e))
    if STATE.is_file() and json.loads(STATE.read_text()).get("plan") != p: bad.append("Hier ist schon ein anderer Dateiservercluster eingerichtet.")
    import pwd
    for n, uid in (d.get("users") or {}).items():
        try: own_uid = pwd.getpwnam(n).pw_uid
        except KeyError: own_uid = None
        if own_uid != uid: bad.append(f"Der Benutzer {n} braucht hier dieselbe UID wie auf dem ersten Server ({uid})." if own_uid is not None else f"Der Benutzer {n} fehlt hier. Legen Sie ihn mit der UID {uid} an.")
    for a in p["public"]:
        ip = a.split("/")[0]
        if ip in own and unit("ctdb") != "active": bad.append(f"Die Clientadresse {ip} ist auf diesem Server fest eingetragen. Entfernen Sie sie dort; CTDB vergibt sie selbst.")
        elif unit("ctdb") != "active" and a not in old.get("public", []) and run(["ping", "-c1", "-W1", ip], check=False).returncode == 0: bad.append(f"Die Clientadresse {ip} wird schon verwendet.")
    return {"problems": bad, "host": hostname(), "time": time.time()}

# ---------------------------------------------------------------------
# Einrichten
# ---------------------------------------------------------------------
def put(path, text, mode=0o644):
    """Schreiben, vorhandene andere Fassung vorher sichern."""
    path = Path(path); path.parent.mkdir(parents=True, exist_ok=True)
    if path.is_symlink(): raise Error(f"{path} ist ein Link und wird nicht überschrieben.")
    if path.exists():
        old = path.read_text()
        if old == text: return
        atomic_replace(path, text, digest(old))
    else: write_new(path, text, mode)

def storage(d):
    """O2CB einrichten und starten (auf jedem Knoten)."""
    p = make_plan(d); f = files(p)
    require(check(d))
    for k in (O2CB, O2DEFAULT, SYSCTL, SYSTEMD / "o2cb.service.d/90-ice2k.conf"): put(k, f[str(k)])
    wait_for_network(next(n["address"] for n in p["nodes"] if n["name"].lower() == hostname().lower()))
    run(["sysctl", "-p", str(SYSCTL)], check=False)
    # Zeiten gelten erst beim Anmelden des Clusters. Ist er schon aktiv, nur prüfen.
    active = Path("/sys/kernel/config/cluster") / p["cluster"]
    run(["systemctl", "daemon-reload"])
    run(["systemctl", "enable", "o2cb.service"], check=False)
    # Eingehängt wird über /etc/fstab. ocfs2.service würde dasselbe noch einmal tun und
    # beim Systemstart mit systemd um die Wette laufen.
    run(["systemctl", "disable", "ocfs2.service"], check=False)
    if not (active.is_dir() and any((active / "node").iterdir())): run(["systemctl", "restart", "o2cb.service"], timeout=120)
    if not active.is_dir(): raise Error("O2CB hat den Cluster nicht angemeldet. Näheres steht in der Ereignisanzeige unter o2cb.")
    beat = active / "heartbeat/dead_threshold"
    if beat.is_file() and beat.read_text().strip() != str(SPEED[p["speed"]]["threshold"]): raise Error("Die Erkennungszeit gilt noch nicht. Starten Sie diesen Server neu, und wiederholen Sie den Schritt.")
    return {"host": hostname()}

INTERFACES = Path("/etc/network/interfaces")
def wait_for_network(address):
    """network-online.target soll wirklich auf die Adresse des Knotens warten."""
    name = next((l["name"] for l in links() if address in [a.split("/")[0] for a in l["addresses"]]), "")
    # "allow-hotplug" startet nebenher, und niemand wartet darauf
    if name and INTERFACES.is_file():
        old = INTERFACES.read_text()
        new = re.sub(r"^(\s*)allow-hotplug(\s+" + re.escape(name) + r")\s*$", r"\1auto\2", old, flags=re.M)
        if new != old: put(INTERFACES, new)
    for u, service in (("networking", "ifupdown-wait-online"), ("NetworkManager", "NetworkManager-wait-online"), ("systemd-networkd", "systemd-networkd-wait-online")):
        if unit(u) == "active": run(["systemctl", "enable", service + ".service"], check=False)

def require(result):
    if result["problems"]: raise Error("\n".join(result["problems"]))

def signature(device):
    r = run(["blkid", "-p", "-o", "export", device], check=False)
    return dict(l.split("=", 1) for l in r.stdout.splitlines() if "=" in l)

def format_disk(d):
    """Nur auf einem Knoten, nur auf einem leeren Datenträger oder nach ausdrücklicher Bestätigung."""
    p = make_plan(d); found = signature(p["device"])
    if found.get("TYPE") == "ocfs2": return {"uuid": found["UUID"], "kept": True}
    if found.get("TYPE") or found.get("PTTYPE"):
        if d.get("erase") != p["device"]: raise Error(f"Auf {p['device']} sind schon Daten ({found.get('TYPE') or found.get('PTTYPE')}). Es wurde nichts geändert.")
    if run(["findmnt", "-n", "-S", os.path.realpath(p["device"])], check=False).stdout.strip(): raise Error("Der Datenträger ist eingehängt.")
    if (d.get("erase") or d.get("format")) != p["device"]: raise Error("Das Formatieren wurde nicht bestätigt.")
    run(["mkfs.ocfs2", "-x", "-N", str(max(4, len(p["nodes"]))), "-L", p["cluster"], "--fs-feature-level=max-features",
         "--cluster-stack=o2cb", "--cluster-name=" + p["cluster"], p["device"]], timeout=1800)
    found = signature(p["device"])
    if found.get("TYPE") != "ocfs2": raise Error("Das Dateisystem ließ sich nicht anlegen.")
    return {"uuid": found["UUID"], "kept": False}

def mount(d):
    """Einhängen, auch nach jedem Neustart."""
    p = make_plan(d); found = signature(p["device"])
    if found.get("TYPE") != "ocfs2": raise Error("Auf dem gemeinsamen Datenträger ist kein OCFS2.")
    uuid = found["UUID"]; line = fstab_line(p, uuid); text = FSTAB.read_text()
    rows = [l for l in text.splitlines() if l.split()[1:2] == [p["mount"]] and not l.lstrip().startswith("#")]
    if rows and rows != [line]:
        if len(rows) != 1 or rows[0].split()[2:3] != ["ocfs2"]: raise Error(f"In /etc/fstab steht für {p['mount']} schon etwas anderes.")
        put(FSTAB, "\n".join(line if l == rows[0] else l for l in text.splitlines()) + "\n")
    elif not rows: put(FSTAB, text.rstrip("\n") + "\n" + line + "\n")
    Path(p["mount"]).mkdir(parents=True, exist_ok=True)
    run(["systemctl", "daemon-reload"])
    if run(["findmnt", "-n", "-M", p["mount"]], check=False).returncode:
        if any(Path(p["mount"]).iterdir()): raise Error(f"Der Ordner {p['mount']} ist nicht leer. Verschieben Sie den Inhalt zuerst.")
        run(["mount", p["mount"]], timeout=180)
    smb.exact_mount(p["mount"], uuid)
    options = run(["findmnt", "-n", "-M", p["mount"], "-o", "OPTIONS"]).stdout.strip().split(",")
    if "localflocks" in options: raise Error("Der Datenträger ist mit localflocks eingehängt. Entfernen Sie die Option aus /etc/fstab.")
    shared = Path(p["mount"]) / SHARED
    shared.mkdir(mode=0o700, exist_ok=True); os.chmod(shared, 0o700)
    return {"uuid": uuid, "host": hostname(), "fsid": fsid(p["mount"])}

def fsid(path): return "%x" % os.statvfs(path).f_fsid

def lock_probe(d):
    """Gegenprobe über die Knoten hinweg: Der eine hält die Sperre, der andere darf sie nicht bekommen."""
    import fcntl, subprocess, sys
    p = make_plan(d); path = Path(p["mount"]) / SHARED / "probe.lock"
    if d.get("hold") is True:
        code = "import fcntl,os,sys,time\nfd=os.open(sys.argv[1],os.O_RDWR|os.O_CREAT,0o600)\nfcntl.flock(fd,fcntl.LOCK_EX|fcntl.LOCK_NB)\nprint('ok',flush=True)\ntime.sleep(30)\n"
        q = subprocess.Popen(["/usr/bin/python3", "-I", "-c", code, str(path)], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, stdin=subprocess.DEVNULL, start_new_session=True, text=True)
        if q.stdout.readline().strip() != "ok": raise Error("Die Testsperre ließ sich nicht setzen.")
        return {"held": True}
    fd = os.open(path, os.O_RDWR | os.O_CREAT, 0o600)
    try: fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError: return {"blocked": True}
    finally: os.close(fd)
    return {"blocked": False}

def import_tdbs(p, first):
    """Vorhandene Benutzer, Domänenmitgliedschaft und Zuordnungen nach CTDB übernehmen."""
    done = []
    if not first or unit("ctdb") == "active": return done
    PERSISTENT.mkdir(parents=True, exist_ok=True)
    for source, name in TDBS:
        target = PERSISTENT / (name + ".0")
        if not source.is_file() or target.exists(): continue
        run(["ltdbtool", "convert", "-s0", str(source), str(target)]); os.chmod(target, 0o600)
        done.append(name)
    return done

def configure(d):
    """Samba und CTDB auf diesem Knoten einrichten. Der Datenträger ist schon eingehängt."""
    p = make_plan(d); f = files(p); uuid = d["uuid"]; first = d.get("first") is True
    require(check(d)); smb.exact_mount(p["mount"], uuid)
    backup = None
    if not STATE.is_file():
        stop_services(); backup = save_everything()
    if not SMB.is_file(): write_new(SMB, "[global]\n\tworkgroup = WORKGROUP\n\tserver role = standalone server\n", 0o644)
    if d.get("smbconf"): install_conf(d["smbconf"])             # weitere Knoten: Fassung des ersten
    if first:
        changes = global_changes(p); result, new = smb.prepare_changes(changes)
        if new != SMB.read_text(): atomic_replace(SMB, new, result["hash"], lambda x: smb.validate_smb(x, changes))
    imported = import_tdbs(p, first)
    put(WATCH, f[str(WATCH)], 0o755); os.chmod(WATCH, 0o755)
    for k in (SYSTEMD / "ice2k-smbha.service", SYSTEMD / "ice2k-smbha.timer", CTDB / "nodes", CTDB / "public_addresses", CTDB / "ctdb.conf", CTDB / "ctdb.tunables", SYSTEMD / "ctdb.service.d/90-ice2k.conf",
              SYSTEMD / "smbd.service.d/90-ice2k.conf", SYSTEMD / "samba-dcerpcd.service"): put(k, f[str(k)])
    for e in EVENTS: run(["ctdb", "event", "script", "enable", "legacy", e])
    # Nur CTDB startet Samba. Selbst gestartet würde smbd am Cluster vorbei schreiben.
    run(["systemctl", "disable", "--now", "smbd.service", "nmbd.service", "winbind.service"], check=False, timeout=180)
    run(["systemctl", "daemon-reload"])
    run(["systemctl", "enable", "ctdb.service"])
    STATE.parent.mkdir(parents=True, exist_ok=True)
    put(STATE, json.dumps({"plan": p, "uuid": uuid}, indent=2) + "\n", 0o600)
    return {"host": hostname(), "backup": backup, "imported": imported, "smbconf": SMB.read_text()}

def join(d):
    """Der Domäne unter dem Namen des Clusters beitreten; das Computerkonto gilt für alle Knoten."""
    s = state()
    if not winbind_needed(): return {"joined": False}
    if run(["net", "ads", "testjoin"], check=False).returncode == 0: return {"joined": True, "already": True}
    user = d.get("user", ""); password = d.get("password", "")
    if not re.fullmatch(r"[^\x00-\x1f%=]{1,256}", user) or not password or re.search(r"[\x00\r\n]", password): raise Error("Geben Sie Benutzername und Kennwort eines Domänenadministrators an.")
    fd = os.memfd_create("auth", 0)
    try:
        os.write(fd, f"username = {user}\npassword = {password}\n".encode())
        r = run(["net", "ads", "join", "-A", f"/proc/{os.getpid()}/fd/{fd}", "--no-dns-updates"], check=False, timeout=180)
        if r.returncode: raise Error("Der Beitritt zur Domäne ist fehlgeschlagen.\n\n" + "\n".join(l for l in (r.stdout + r.stderr).splitlines() if password not in l)[-500:])
        name = s["plan"]["netbios"].lower() + "." + (smb.testparam("realm") or "").lower()
        dns = run(["net", "ads", "dns", "register", "-P", name, *[a.split("/")[0] for a in s["plan"]["public"]]], check=False, timeout=60)
    finally: os.close(fd)
    return {"joined": True, "name": name, "dns": dns.returncode == 0}

def services(_=None):
    """Samba in CTDB einschalten. Die Ereignisse "startup" laufen nur beim Start von CTDB."""
    state()
    for e in SERVICES + (("49.winbind",) if winbind_needed() else ()): run(["ctdb", "event", "script", "enable", "legacy", e])
    run(["systemctl", "enable", "--now", "ice2k-smbha.timer"])
    run(["systemctl", "restart", "ctdb.service"], timeout=240)
    return {"host": hostname()}

def users():
    """Eigene Samba-Benutzer mit der UID, die sie hier haben"""
    import pwd
    out = {}
    if not SMB.is_file(): return out
    for l in run(["pdbedit", "-L"], check=False).stdout.splitlines():
        n = l.split(":")[0]
        try: out[n] = pwd.getpwnam(n).pw_uid
        except KeyError: pass
    return out

def winbind_needed(): return (smb.testparam("security") or "").lower() in ("ads", "domain")

def install_conf(text):
    old = SMB.read_text()
    if text == old: return False
    smb.read_sections(text)
    atomic_replace(SMB, text, digest(old), lambda x: smb.validate_smb(x, {}))
    return True

def state():
    if not STATE.is_file() or STATE.is_symlink(): raise Error("Auf diesem Server ist kein Dateiservercluster eingerichtet.")
    trusted_file(STATE); s = json.loads(STATE.read_text())
    if "plan" not in s: raise Error("Dieser Dateiservercluster stammt aus einer älteren Version von ice2k. Entfernen Sie /etc/ice2k/smbha.json, und richten Sie ihn mit dem Assistenten neu ein.")
    return s

def start(_=None):
    s = state(); smb.exact_mount(s["plan"]["mount"], s["uuid"])
    run(["systemctl", "start", "ctdb.service"], timeout=180)
    return {"host": hostname()}

def ctdb_nodes():
    """Zustand aller Knoten laut CTDB"""
    r = run(["ctdb", "-X", "status"], check=False); out = []
    if r.returncode and not r.stdout: return out
    rows = [l.strip("|").split("|") for l in r.stdout.splitlines() if l.startswith("|")]
    if not rows: return out
    head = [h.strip().lower() for h in rows[0]]
    for row in rows[1:]:
        x = dict(zip(head, row)); flags = [h for h in head[2:] if x.get(h) == "1" and h != "thisnode"]
        out.append({"pnn": x.get("node", ""), "address": x.get("ip", ""), "flags": flags, "this": row[-1] in ("Y", "1")})
    return out

def ctdb_ips():
    r = run(["ctdb", "-X", "ip", "all"], check=False)
    return [{"address": x[0], "pnn": x[1]} for x in (l.strip("|").split("|") for l in r.stdout.splitlines()[1:]) if len(x) >= 2]

def wait_healthy(d):
    """Nach dem Start: alle Knoten ohne Fehler, alle Adressen vergeben."""
    end = time.monotonic() + min(int(d.get("seconds", 120)), 300); want = len(state()["plan"]["nodes"])
    while True:
        nodes = ctdb_nodes()
        if len(nodes) == want and all(not n["flags"] for n in nodes) and unit("smbd") == "active" or time.monotonic() > end: break
        time.sleep(2)
    bad = [n["address"] + ": " + ", ".join(n["flags"]) for n in nodes if n["flags"]]
    if len(nodes) != want or bad: raise Error("Der Cluster ist nicht fehlerfrei.\n\n" + ("\n".join(bad) or "CTDB antwortet nicht. Näheres steht in der Ereignisanzeige unter ctdb."))
    return {"nodes": nodes, "ips": ctdb_ips(), "level": output(["net", "clusterlevel", "show"])}

# ---------------------------------------------------------------------
# Freigaben
# ---------------------------------------------------------------------
def share_changes(name, on=True):
    s = state(); name = safe_name(name.lower(), 80)
    if name in ("global", "homes", "printers", "print$", "ipc$", "netlogon", "sysvol"): raise Error("Wählen Sie eine gewöhnliche Dateifreigabe.")
    if not on: return {name: {"continuous availability": "no"}}
    path = smb.testparam("path", name); root = Path(s["plan"]["mount"])
    if not path or not Path(path).is_dir(): raise Error("Den Ordner der Freigabe gibt es nicht.")
    real = Path(path).resolve()
    if real == root or not real.is_relative_to(root) or real.is_relative_to(root / SHARED): raise Error(f"Die Freigabe muss in einem eigenen Ordner unter {root} liegen.")
    vfs = [x for x in (smb.testparam("vfs objects", name) or "").split() if x.lower() != "fileid"]
    return {name: SHARE | {"vfs objects": " ".join(["fileid"] + vfs)}}

def share(d):
    """Freigabe ausfallsicher machen oder neu anlegen; verteilt wird danach über den gemeinsamen Datenträger."""
    s = state(); name = d["share"]; text = SMB.read_text()
    if d.get("create") is True:
        safe_name(name, 80); folder = Path(s["plan"]["mount"]) / safe_name(d.get("folder") or name, 80)
        if name.lower() in smb.read_sections(text): raise Error("Diese Freigabe gibt es schon.")
        folder.mkdir(mode=0o770, exist_ok=True)
        group = d.get("group", "").strip()
        if group:
            if not re.fullmatch(r"[^\x00-\x1f\",;]{1,104}", group): raise Error("Der Gruppenname ist ungültig.")
            try: shutil.chown(folder, group=group)
            except LookupError as e: raise Error(f"Die Gruppe {group} gibt es auf diesem Server nicht.") from e
            os.chmod(folder, 0o2770)
        put(SMB, text.rstrip("\n") + f"\n\n[{name}]\n\tpath = {folder}\n\tread only = no\n\tcreate mask = 0660\n\tdirectory mask = 2770\n" + (f"\tvalid users = \"@{group}\"\n" if group else ""))
    try:
        changes = share_changes(name, d.get("off") is not True)
        result, new = smb.prepare_changes(changes)
        atomic_replace(SMB, new, result["hash"], lambda x: smb.validate_smb(x, changes))
    except Error:
        if d.get("create") is True: put(SMB, text)
        raise
    publish()
    # Bestehende Verbindungen behalten ihre Eigenschaften bis zum nächsten Verbinden
    run(["smbcontrol", "all", "reload-config"], check=False)
    return status()

def apply(d):
    """Einstellungen des Servers ändern. Im laufenden Cluster ohne Neustart: neue Verbindungen verwenden sie sofort."""
    if not (STATE.is_file() and unit("ctdb") == "active"): return smb.apply_policy(d)
    if d.get("maintenance") is not True: raise Error("Die Bestätigung fehlt.")
    changes = smb.policy_changes(d); result, new = smb.prepare_changes(changes)
    if result["hash"] != d.get("hash"): raise Error("Die smb.conf wurde inzwischen geändert. Versuchen Sie es noch einmal.")
    atomic_replace(SMB, new, result["hash"], lambda x: smb.validate_smb(x, changes)); publish()
    run(["smbcontrol", "all", "reload-config"], check=False)
    return smb.status()

# ---------------------------------------------------------------------
# smb.conf auf allen Knoten gleich halten. Ein Zeitgeber ruft sync() alle 30 Sekunden auf.
# ---------------------------------------------------------------------
LAST = Path("/var/lib/ice2k/smbha-synced")
def shared_dir():
    s = state(); smb.exact_mount(s["plan"]["mount"], s["uuid"]); return Path(s["plan"]["mount"]) / SHARED

def write_shared(path, text):
    tmp = path.with_name(f".{path.name}.{hostname()}")
    tmp.write_text(text); os.chmod(tmp, 0o600)
    with open(tmp) as f: os.fsync(f.fileno())
    os.replace(tmp, path)

def remember(text):
    LAST.parent.mkdir(parents=True, exist_ok=True); LAST.write_text(digest(text) + "\n")

def publish():
    text = SMB.read_text(); write_shared(shared_dir() / "smb.conf", text); remember(text)

def sync(_=None):
    """Geändert ist, was nicht mehr dem letzten gemeinsamen Stand entspricht. Haben beide Seiten geändert, gewinnt der gemeinsame Stand; die eigene Fassung bleibt als .bak."""
    folder = shared_dir(); common = folder / "smb.conf"; mine = SMB.read_text()
    last = LAST.read_text().strip() if LAST.is_file() else ""
    what = "gleich"
    if not common.is_file(): publish(); what = "verteilt"
    else:
        theirs = common.read_text()
        if theirs == mine: remember(mine)
        elif digest(theirs) == last:
            r = run(["testparm", "-s", str(SMB)], check=False)
            if r.returncode: raise Error("Die geänderte smb.conf ist ungültig und wurde nicht verteilt.")
            publish(); what = "verteilt"
        else:
            install_conf(theirs); remember(theirs); what = "übernommen"
    if what == "übernommen": run(["smbcontrol", "all", "reload-config"], check=False)
    nodes = folder / "nodes"; nodes.mkdir(mode=0o700, exist_ok=True)
    write_shared(nodes / (hostname() + ".json"), json.dumps({"host": hostname(), "version": smb.version_package("samba"), "smbconf": digest(SMB.read_text()),
                 "fsid": fsid(folder.parent), "ice2k": smb.version_package("ice2k-cli"), "time": time.time()}))
    return {"result": what}

# ---------------------------------------------------------------------
# Wartung
# ---------------------------------------------------------------------
def drain(_=None):
    """Adressen abgeben; danach darf der Knoten beendet, aktualisiert oder neu gestartet werden."""
    state(); nodes = ctdb_nodes(); me = next((n for n in nodes if n["this"]), None)
    if not me: raise Error("CTDB läuft auf diesem Server nicht.")
    others = [n for n in nodes if not n["this"] and not n["flags"]]
    if not others: raise Error("Kein anderer Server kann die Freigaben übernehmen. Die Wartung wurde nicht begonnen.")
    run(["ctdb", "disable"], timeout=90)
    end = time.monotonic() + 60
    while any(i["pnn"] == me["pnn"] for i in ctdb_ips()):
        if time.monotonic() > end: raise Error("Die Adressen sind noch nicht umgezogen.")
        time.sleep(1)
    return {"host": hostname(), "to": [n["address"] for n in others]}

def resume(_=None):
    state()
    if unit("ctdb") != "active": run(["systemctl", "start", "ctdb.service"], timeout=180)
    run(["ctdb", "enable"], timeout=90)
    return {"host": hostname()}

def stop(_=None):
    state()
    if any(n["this"] and "disabled" not in n["flags"] for n in ctdb_nodes()) and any(not n["this"] and not n["flags"] for n in ctdb_nodes()): drain()
    run(["systemctl", "stop", "ctdb.service"], timeout=180)
    return {"host": hostname()}

# ---------------------------------------------------------------------
# Status mit Diagnose
# ---------------------------------------------------------------------
FLAGS = {"disconnected": "nicht erreichbar", "banned": "gesperrt", "disabled": "in Wartung", "unhealthy": "fehlerhaft", "stopped": "angehalten", "inactive": "inaktiv", "partially online": "teilweise verbunden", "partiallyonline": "teilweise verbunden", "unknown": "unbekannt"}
def status(_=None):
    if not STATE.is_file(): return {"managed": False} | {"version": smb.samba_version()}
    s = state(); p = s["plan"]; nodes = ctdb_nodes(); ips = ctdb_ips(); warn = []
    mounted = run(["findmnt", "-n", "-t", "ocfs2", "-M", p["mount"]], check=False).returncode == 0
    info = {}
    if mounted:
        d = Path(p["mount"]) / SHARED / "nodes"
        for f in d.glob("*.json") if d.is_dir() else []:
            try: x = json.loads(f.read_text()); info[x["host"].lower()] = x
            except (OSError, ValueError, KeyError): pass
    else: warn.append("Der gemeinsame Datenträger ist hier nicht eingehängt.")
    rows = []
    for i, n in enumerate(p["nodes"]):
        c = next((x for x in nodes if x["address"] == n["address"]), None); x = info.get(n["name"].lower(), {})
        rows.append({"name": n["name"], "address": n["address"], "state": "Unbekannt" if not c else ", ".join(FLAGS.get(f, f) for f in c["flags"]) or "Online",
                     "ok": bool(c) and not c["flags"], "version": x.get("version", ""), "ips": [a["address"] for a in ips if c and a["pnn"] == c["pnn"]], "this": n["name"].lower() == hostname().lower()})
    if unit("ctdb") != "active": warn.append("CTDB läuft auf diesem Server nicht.")
    elif sum(r["ok"] for r in rows) < 2: warn.append("Zurzeit ist nur ein Server einsatzbereit. Fällt er aus, sind die Freigaben nicht erreichbar.")
    fresh = [x for x in info.values()]
    if len({x["version"] for x in fresh}) > 1: warn.append("Auf den Servern laufen verschiedene Samba-Versionen.")
    if len({x["fsid"] for x in fresh}) > 1: warn.append("Die Server sehen verschiedene Dateisysteme. Offene Dateien überstehen einen Ausfall so nicht.")
    if len({x["smbconf"] for x in fresh}) > 1: warn.append("Die smb.conf ist nicht auf allen Servern gleich. Sie wird innerhalb einer Minute abgeglichen.")
    level = output(["net", "clusterlevel", "show"]) if unit("ctdb") == "active" else ""
    if any(smb.testparam(k) not in v for k, v in (("persistent handles", ("Yes",)), ("clustering", ("Yes",)), ("rpc start on demand helpers", ("No",)), ("strict sync", ("Yes", None)))):
        warn.append("In der smb.conf fehlen Einstellungen des Clusters.")
    if unit("ctdb") == "active" and unit("samba-dcerpcd") != "active": warn.append("Der Witness-Dienst läuft nicht. Clients bemerken einen Umzug dann später.")
    elif unit("ctdb") == "active" and not run(["ss", "-Hltn", "sport = :135"], check=False).stdout.strip():
        # Samba öffnet die RPC-Anschlüsse für IPv4 und IPv6 zusammen; fehlt IPv6 im Kernel, bleiben alle zu
        warn.append("Der Witness-Dienst ist im Netz nicht erreichbar." + ("" if Path("/proc/sys/net/ipv6").is_dir() else " IPv6 ist im Kernel abgeschaltet (ipv6.disable=1); Samba braucht es dafür.") + " Clients bemerken einen Umzug dann später.")
    shares = []
    try:
        for sec in smb.read_sections(SMB.read_text()):
            if sec in ("global", "homes", "printers", "print$", "ipc$", "netlogon", "sysvol"): continue
            path = smb.testparam("path", sec) or ""
            on = all((smb.testparam(k, sec) or "").lower() == v for k, v in SHARE.items() if ":" not in k) and "fileid" in (smb.testparam("vfs objects", sec) or "").split()
            shares.append({"share": sec, "path": path, "inside": path.startswith(p["mount"] + "/"), "ca": on})
    except (OSError, Error) as e: warn.append(str(e))
    return {"managed": True, "plan": p, "nodes": rows, "ips": ips, "warnings": warn, "shares": shares, "level": level, "version": smb.samba_version(),
            "ctdb": unit("ctdb"), "witness": unit("samba-dcerpcd"), "seconds": SPEED[p["speed"]]["seconds"], "mounted": mounted}

def clients(_=None):
    """Angemeldete Clients und ob ihre offenen Dateien einen Ausfall überstehen"""
    r = run(["smbstatus", "--json"], check=False, timeout=60)
    try: v = json.loads(r.stdout)
    except ValueError: raise Error("Samba hat keine Verbindungsliste geliefert.") from None
    out = []
    for x in v.get("sessions", {}).values():
        dialect = x.get("session_dialect", ""); out.append({"user": x.get("username", ""), "client": x.get("remote_machine", ""), "dialect": dialect, "able": dialect.startswith("SMB3")})
    files_ = [{"file": f.get("filename", ""), "share": f.get("service_path", ""), "opens": len(f.get("opens", {}))} for f in v.get("open_files", {}).values()]
    return {"clients": out, "files": files_}

ACTIONS = {"inspect": inspect, "upgrade-plan": upgrade_plan, "upgrade": upgrade, "preview": preview, "check": check, "storage": storage, "format": format_disk, "mount": mount,
           "lock-probe": lock_probe, "configure": configure, "join": join, "services": services, "ha-start": start, "wait": wait_healthy, "share": share, "sync": sync, "drain": drain, "resume": resume, "ha-stop": stop,
           "ha-status": status, "clients": clients}
