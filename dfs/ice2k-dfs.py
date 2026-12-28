#!/usr/bin/python3
# ice2k-dfs -- Dienstteil des Verteilten Dateisystems
#
# Von ice2k (dfs) angelegt; Änderungen gehen beim nächsten Speichern dort
# verloren.
#
# Namespaces: Die Definition steht im Active Directory (Format "Version 2" nach
# MS-DFSNM) und kommt mit dessen Replikation auf jeden Domänencontroller. "sync"
# macht daraus dort eine Freigabe mit "msdfs root" und Verweisen.
#
#   state                                 Domäne, Namespaces, Replikation
#   ns-create NAME KOMMENTAR              samt diesem Server als Namespaceserver
#   ns-delete NAME
#   ns-join NAME | ns-leave NAME [FQDN]   Namespaceserver
#   link-set NAME PFAD KOMMENTAR ZIEL...  Ziel \\server\freigabe, "-" davor: offline
#   link-delete NAME PFAD
#   sync                                  AD -> Freigaben (Timer)
#
# Replikation der Inhalte: Syncthing, eigene Instanz, nur feste Adressen.
#
#   repl-id                               Gerätekennung und Name dieses Servers
#   repl-check ORDNER                     Zahl der Einträge darin
#   repl-set                              eine Gruppe (Standardeingabe) übernehmen
#   repl-delete NAME
#   repl-state                            Stand der Replikation
import datetime, fcntl, hashlib, http.client, json, os, re, secrets, shutil, socket, subprocess, sys, time, uuid
import xml.etree.ElementTree as ET
from xml.sax.saxutils import escape, quoteattr

SMB = "/etc/samba/smb.conf"
ROOTS = "/var/lib/ice2k/dfs"
UNITS = "/etc/systemd/system"
SELF = "/usr/local/lib/ice2k/ice2k-dfs"
MARK = "# ice2k-dfs: domänenbasierter Stamm"
XMLNS = "http://schemas.microsoft.com/dfs/2007/03"
RHOME = os.environ.get("ICE2K_DFSR_HOME", "/var/lib/ice2k/dfsr")     # für Tests
RCONF = os.environ.get("ICE2K_DFSR_CONF", "/etc/ice2k/dfsr.conf")
SOCKET = RHOME + "/api.sock"

os.environ["PATH"] = "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin"
os.environ["LC_ALL"] = "C.UTF-8"
sys.stdout.reconfigure(errors="surrogateescape")


class Problem(Exception):
    pass


def run(*args, data=None):
    try:
        p = subprocess.run(args, input=data, capture_output=True, text=True, errors="surrogateescape")
    except FileNotFoundError:
        raise Problem("Das Programm %s fehlt." % args[0])
    if p.returncode:
        raise Problem((p.stderr or p.stdout).strip() or "%s ist fehlgeschlagen." % args[0])
    return p.stdout


def read(path):
    try:
        with open(path, errors="surrogateescape") as f:
            return f.read()
    except OSError:
        return ""


def write(path, text, mode=0o644):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    tmp = path + ".neu"
    fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, mode)
    with os.fdopen(fd, "w", errors="surrogateescape") as f:
        f.write(text)
    os.chmod(tmp, mode)
    os.replace(tmp, path)


def systemctl(*args):
    if os.path.isdir("/run/systemd/system"):
        run("systemctl", *args)


def one_line(s):
    return re.sub(r"[\t\r\n]", " ", s)


def install():
    text = sys.orig_argv[sys.orig_argv.index("-c") + 1] if "-c" in sys.orig_argv else read(__file__)
    if read(SELF) != text:
        write(SELF, text, 0o755)


# ---------------------------------------------------------------------------
# Active Directory
# ---------------------------------------------------------------------------
class Domain:
    def __init__(self):
        try:
            import ldb
            from samba.auth import system_session
            from samba.param import LoadParm
            from samba.samdb import SamDB
        except ImportError:
            raise Problem("Auf diesem Server fehlt Samba (python3-samba).")
        lp = LoadParm()
        lp.load_default()
        if "domain controller" not in lp.get("server role").lower():
            raise Problem("Dieser Server ist kein Domänencontroller. Domänenbasierte Stämme liegen auf den Domänencontrollern, "
                          "weil Clients den Domänennamen dorthin auflösen.")
        self.ldb = ldb
        self.sam = SamDB(url=lp.private_path("sam.ldb"), session_info=system_session(lp), lp=lp)
        self.realm = lp.get("realm").lower()
        self.host = self.sam.host_dns_name().lower()
        self.base = "CN=Dfs-Configuration,CN=System," + str(self.sam.domain_dn())

    def controllers(self):
        r = self.sam.search("OU=Domain Controllers," + str(self.sam.domain_dn()), self.ldb.SCOPE_SUBTREE, "(objectClass=computer)", ["dNSHostName", "name"])
        return sorted(str(m.get("dNSHostName", m["name"])[0] if "dNSHostName" in m else m["name"][0]).lower() for m in r)

    def dn(self, name, *rest):
        d = self.ldb.Dn(self.sam, self.base)
        for c in (name, name) + rest:
            d.add_child(self.ldb.Dn(self.sam, "CN=x"))
            d.set_component(0, "CN", c)
        return d

    def namespaces(self):
        out = []
        for m in self.sam.search(self.base, self.ldb.SCOPE_SUBTREE, "(objectClass=msDFS-Namespacev2)", ["*"]):
            links = []
            for l in self.sam.search(m.dn, self.ldb.SCOPE_ONELEVEL, "(objectClass=msDFS-Linkv2)", ["*"]):
                links.append(dict(dn=l.dn, path=str(l["msDFS-LinkPathv2"][0]).strip("/"), comment=text(l, "msDFS-Commentv2"), ttl=int(str(l["msDFS-Ttlv2"][0])),
                                  targets=parse_targets(bytes(l["msDFS-TargetListv2"][0])),
                                  online="state=offline" not in [str(x).lower() for x in l["msDFS-Propertiesv2"]]))
            out.append(dict(dn=m.dn, name=str(m["cn"][0]), comment=text(m, "msDFS-Commentv2"), guid=bytes(m["msDFS-NamespaceIdentityGUIDv2"][0]),
                            targets=parse_targets(bytes(m["msDFS-TargetListv2"][0])), links=sorted(links, key=lambda l: l["path"].lower())))
        return sorted(out, key=lambda n: n["name"].lower())

    def namespace(self, name):
        for n in self.namespaces():
            if n["name"].lower() == name.lower():
                return n
        raise Problem("Den Namespace %s gibt es nicht." % name)

    def common(self, comment, targets, props):
        d = {"msDFS-GenerationGUIDv2": uuid.uuid4().bytes_le, "msDFS-LastModifiedv2": datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%d%H%M%S.0Z"),
             "msDFS-TargetListv2": build_targets(targets), "msDFS-Propertiesv2": props}
        if comment:
            d["msDFS-Commentv2"] = comment
        return d

    def change(self, dn, comment, targets, props=None):
        m = self.ldb.Message(dn)
        d = self.common(comment, targets, props)
        if props is None:
            del d["msDFS-Propertiesv2"]
        if not comment:
            d["msDFS-Commentv2"] = []
        for k, v in d.items():
            m[k] = self.ldb.MessageElement(v, self.ldb.FLAG_MOD_REPLACE, k)
        self.sam.modify(m)

    def create(self, name, comment):
        if any(n["name"].lower() == name.lower() for n in self.namespaces()):
            raise Problem("Den Namespace %s gibt es bereits." % name)
        dn = self.dn(name)
        self.sam.add({"dn": dn.parent(), "objectClass": "msDFS-NamespaceAnchor", "msDFS-SchemaMajorVersion": "2"})
        try:
            d = self.common(comment, [(self.target(name), True)], ["State=Okay", "TargetFailback=on"])
            d.update({"dn": dn, "objectClass": "msDFS-Namespacev2", "msDFS-SchemaMajorVersion": "2", "msDFS-SchemaMinorVersion": "0",
                      "msDFS-NamespaceIdentityGUIDv2": uuid.uuid4().bytes_le, "msDFS-Ttlv2": "300"})
            self.sam.add(d)
        except self.ldb.LdbError:
            self.sam.delete(dn.parent())
            raise

    def target(self, name, host=None):
        return "\\\\%s\\%s" % (host or self.host, name)

    def delete(self, name):
        n = self.namespace(name)
        self.sam.delete(n["dn"].parent(), ["tree_delete:1"])

    def set_link(self, name, path, comment, targets):
        n = self.namespace(name)
        path = "/".join(p for p in path.replace("\\", "/").split("/") if p)
        if not path or any(p in (".", "..") for p in path.split("/")):
            raise Problem("Der Name der Verknüpfung ist ungültig.")
        for l in n["links"]:
            if l["path"].lower() == path.lower():
                self.change(l["dn"], comment, targets)
                return
            if (path + "/").lower().startswith(l["path"].lower() + "/") or (l["path"] + "/").lower().startswith(path.lower() + "/"):
                raise Problem("Eine Verknüpfung kann nicht unter einer anderen liegen (%s)." % l["path"])
        guid = uuid.uuid4()
        d = self.common(comment, targets, ["State=Okay", "TargetFailback=on"])
        d.update({"dn": self.dn(name, "link-" + str(guid)), "objectClass": "msDFS-Linkv2", "msDFS-LinkPathv2": "/" + path, "msDFS-Ttlv2": "1800",
                  "msDFS-NamespaceIdentityGUIDv2": n["guid"], "msDFS-LinkIdentityGUIDv2": guid.bytes_le})
        self.sam.add(d)

    def delete_link(self, name, path):
        for l in self.namespace(name)["links"]:
            if l["path"].lower() == path.strip("/").lower():
                self.sam.delete(l["dn"])
                return
        raise Problem("Die Verknüpfung %s gibt es nicht." % path)

    def servers(self, name, add=None, drop=None):
        n = self.namespace(name)
        t = [x for x in n["targets"] if x[0].split("\\")[2].lower() != (drop or add).lower()]
        if add:
            t.append((self.target(n["name"], add), True))
        if not t:
            raise Problem("Das ist der letzte Namespaceserver. Löschen Sie stattdessen den Stamm.")
        self.change(n["dn"], n["comment"], t)


def text(m, k):
    return str(m[k][0]) if k in m else ""


def build_targets(targets):
    size = sum(2 * (len(t) + 1) for t, _ in targets)
    x = '<?xml version="1.0" encoding="utf-16"?>\r\n<targets majorVersion="2" minorVersion="0" targetCount="%d" totalStringLengthInBytes="%d" xmlns="%s">' % (len(targets), size, XMLNS)
    for t, on in targets:
        x += '\r\n  <target state="%s" priorityClass="siteCostNormal" priorityRank="0">%s</target>' % ("online" if on else "offline", escape(t))
    return b"\xff\xfe" + (x + "\r\n</targets>").encode("utf-16-le")


def parse_targets(raw):
    try:
        return [(e.text.strip(), e.get("state", "online") != "offline") for e in ET.fromstring(raw).iter("{%s}target" % XMLNS)]
    except ET.ParseError:
        return []


# ---------------------------------------------------------------------------
# Freigaben und Verweise auf diesem Domänencontroller
# ---------------------------------------------------------------------------
def sections(conf):
    out = [["", []]]
    for line in conf.splitlines():
        s = line.strip()
        if s.startswith("[") and "]" in s:
            out.append([s[1:s.index("]")].strip(), []])
        out[-1][1].append(line)
    return out


def ours(lines):
    return any(l.strip() == MARK for l in lines)


def clash(name):
    for n, lines in sections(read(SMB)):
        if n.lower() == name.lower() and not ours(lines):
            raise Problem("Auf diesem Server gibt es bereits eine Freigabe namens %s." % name)


def sync_samba(mine):
    old = read(SMB)
    keep, taken = [], set()
    for n, lines in sections(old):
        if ours(lines):
            continue
        keep += lines
        taken.add(n.lower())
    while keep and not keep[-1].strip():
        keep.pop()
    for n in mine:
        if n["name"].lower() in taken:
            print("Die Freigabe %s ist auf diesem Server schon anders belegt." % n["name"], file=sys.stderr)
            continue
        keep += ["", "[%s]" % n["name"], "\t" + MARK] + (["\tcomment = " + one_line(n["comment"])] if n["comment"] else []) + [
            "\tpath = %s/%s" % (ROOTS, n["name"]), "\tmsdfs root = yes", "\tread only = yes"]
    neu = "\n".join(keep) + "\n"
    if [l for l in neu.splitlines() if l.strip()] == [l for l in old.splitlines() if l.strip()]:
        return
    tmp = SMB + ".ice2k-neu"
    write(tmp, neu, 0o600)
    try:
        run("testparm", "-s", tmp)
        shutil.copy2(SMB, SMB + ".ice2k-dfs")
        with open(SMB, "w", errors="surrogateescape") as f:
            f.write(neu)
    finally:
        os.unlink(tmp)
    subprocess.run(["smbcontrol", "all", "reload-config"], capture_output=True)


def sync_links(n):
    top = os.path.join(ROOTS, n["name"])
    os.makedirs(top, mode=0o755, exist_ok=True)
    want = {}
    for l in n["links"]:
        t = [x.lstrip("\\") for x, on in l["targets"] if on]
        if l["online"] and t:
            want[l["path"]] = "msdfs:" + ",".join(t)
    for d, dirs, files in os.walk(top, topdown=False):
        for f in dirs + files:
            p = os.path.join(d, f)
            rel = os.path.relpath(p, top)
            if os.path.islink(p):
                if os.readlink(p).startswith("msdfs:") and want.get(rel) != os.readlink(p):
                    os.unlink(p)
            elif os.path.isdir(p) and not any(w.startswith(rel + "/") for w in want):
                try:
                    os.rmdir(p)                          # nur leere
                except OSError:
                    pass
    for rel, t in want.items():
        p = os.path.join(top, rel)
        if not os.path.lexists(p):
            os.makedirs(os.path.dirname(p), exist_ok=True)
            os.symlink(t, p)


def sync(dom):
    os.makedirs(ROOTS, mode=0o755, exist_ok=True)
    mine = [n for n in dom.namespaces() if any(t.split("\\")[2].lower() == dom.host for t, _ in n["targets"])]
    for n in mine:
        sync_links(n)
    sync_samba(mine)
    names = {n["name"] for n in mine}
    for d in os.listdir(ROOTS):
        if d not in names and os.path.isdir(os.path.join(ROOTS, d)):
            sync_links(dict(name=d, links=[]))
            try:
                os.rmdir(os.path.join(ROOTS, d))
            except OSError:
                pass
    timer = UNITS + "/ice2k-dfs.timer"
    if mine and not os.path.exists(timer):
        write(UNITS + "/ice2k-dfs.service", "[Unit]\nDescription=DFS-Namespaces aus dem Active Directory übernehmen\nAfter=samba-ad-dc.service\n\n"
              "[Service]\nType=oneshot\nExecStart=/usr/bin/python3 %s sync\n" % SELF)
        write(timer, "[Unit]\nDescription=DFS-Namespaces aus dem Active Directory übernehmen\n\n[Timer]\nOnBootSec=1min\nOnCalendar=*:0/5\n\n[Install]\nWantedBy=timers.target\n")
        systemctl("daemon-reload")
        systemctl("enable", "-q", "--now", "ice2k-dfs.timer")
    elif not mine and os.path.exists(timer):
        systemctl("disable", "-q", "--now", "ice2k-dfs.timer")
        os.unlink(timer)
        os.unlink(UNITS + "/ice2k-dfs.service")
        systemctl("daemon-reload")


# ---------------------------------------------------------------------------
# Replikation mit Syncthing
# ---------------------------------------------------------------------------
# dfsr.conf, durch Tabulator getrennt:
#   G  Gruppe  Kennung  Filter (durch / getrennt)  KB/s (0 = unbegrenzt)
#   M  Gruppe  Server  Gerätekennung  Adresse:Port  Ordner  SSH-Ziel
def groups(conf):
    out = []
    for line in conf.splitlines():
        f = line.split("\t")
        if f[0] == "G" and len(f) >= 5:
            out.append(dict(name=f[1], id=f[2], filters=[x for x in f[3].split("/") if x], rate=int(f[4] or 0), members=[]))
        elif f[0] == "M" and len(f) >= 7:
            for g in out:
                if g["name"] == f[1]:
                    g["members"].append(dict(host=f[2], device=f[3], addr=f[4], path=f[5], ssh=f[6]))
    return out


def format_groups(gs):
    o = "# Von ice2k (dfs) geschrieben\n"
    for g in gs:
        o += "\t".join(("G", g["name"], g["id"], "/".join(g["filters"]), str(g["rate"]))) + "\n"
        for m in g["members"]:
            o += "\t".join(("M", g["name"], m["host"], m["device"], m["addr"], m["path"], m["ssh"])) + "\n"
    return o


def device_id():
    if not shutil.which("syncthing"):
        raise Problem("Das Programm syncthing fehlt.")
    os.makedirs(RHOME, mode=0o700, exist_ok=True)
    if not os.path.exists(RHOME + "/cert.pem"):
        run("syncthing", "generate", "--home=" + RHOME, "--no-default-folder")
    return run("syncthing", "--home=" + RHOME, "--device-id").strip()


def fqdn():
    try:
        return Domain().host
    except Problem:
        return socket.getfqdn().lower()


def api_key():
    key = read(RHOME + "/api.key").strip()
    if not key:
        key = secrets.token_hex(24)
        write(RHOME + "/api.key", key, 0o600)
    return key


def syncthing_config(gs, me):
    port = "22000"
    rates = [g["rate"] for g in gs if g["rate"]]
    devices, o = {}, ['<configuration version="37">']
    for g in gs:
        for m in g["members"]:
            devices.setdefault(m["device"], (m["host"], m["addr"]))
        path = next(m["path"] for m in g["members"] if m["device"] == me)
        port = next(m["addr"] for m in g["members"] if m["device"] == me).rpartition(":")[2] or port
        o.append('<folder id=%s label=%s path=%s type="sendreceive" rescanIntervalS="3600" fsWatcherEnabled="true" fsWatcherDelayS="5" ignorePerms="false" autoNormalize="false">'
                 % (quoteattr(g["id"]), quoteattr(g["name"]), quoteattr(path)))
        o += ['<filesystemType>basic</filesystemType><minDiskFree unit="%">1</minDiskFree><maxConflicts>10</maxConflicts>',
              # Gelöschtes und Überschriebenes bleibt 30 Tage, wie "ConflictAndDeleted"
              '<versioning type="trashcan"><param key="cleanoutDays" val="30"></param><cleanupIntervalS>3600</cleanupIntervalS></versioning>',
              '<syncOwnership>true</syncOwnership><sendOwnership>true</sendOwnership><syncXattrs>true</syncXattrs><sendXattrs>true</sendXattrs>',
              '<xattrFilter><entry match="security.NTACL" permit="true"></entry><entry match="system.posix_acl_*" permit="true"></entry>'
              '<entry match="user.*" permit="true"></entry><entry match="*" permit="false"></entry></xattrFilter>']
        o += ['<device id="%s"></device>' % m["device"] for m in g["members"]] + ["</folder>"]
    for d, (host, addr) in devices.items():
        o.append('<device id="%s" name=%s compression="metadata"><address>%s</address></device>' % (d, quoteattr(host), "dynamic" if d == me else escape("tcp://" + addr)))
    o.append('<gui enabled="true" tls="false"><address>%s</address><unixSocketPermissions>0600</unixSocketPermissions><apikey>%s</apikey></gui>' % (escape(SOCKET), api_key()))
    o.append("<options><listenAddress>tcp://:%s</listenAddress>" % port)
    o.append("<globalAnnounceEnabled>false</globalAnnounceEnabled><localAnnounceEnabled>false</localAnnounceEnabled><relaysEnabled>false</relaysEnabled><natEnabled>false</natEnabled>"
             "<startBrowser>false</startBrowser><urAccepted>-1</urAccepted><autoUpgradeIntervalH>0</autoUpgradeIntervalH><crashReportingEnabled>false</crashReportingEnabled>"
             "<limitBandwidthInLan>true</limitBandwidthInLan><maxSendKbps>%d</maxSendKbps><setLowPriority>true</setLowPriority></options></configuration>" % (min(rates) if rates else 0))
    return "\n".join(o) + "\n"


def apply_repl(gs):
    me = device_id()
    gs = [g for g in gs if any(m["device"] == me for m in g["members"])]
    for g in gs:
        path = next(m["path"] for m in g["members"] if m["device"] == me)
        os.makedirs(path, exist_ok=True)
        os.makedirs(path + "/.stfolder", exist_ok=True)
        # Snapshots des Servers gehören nicht mit hinüber
        write(path + "/.stignore", "// Von ice2k (dfs) geschrieben\n/.shadowcopy\n/.snapshots\n" + "".join("(?d)" + f + "\n" for f in g["filters"]))
    write(RCONF, format_groups(gs), 0o644)
    conf = syncthing_config(gs, me)
    digest = hashlib.sha256(conf.encode()).hexdigest()
    unit = UNITS + "/ice2k-dfsr.service"
    if not gs:
        if os.path.exists(unit):
            systemctl("disable", "-q", "--now", "ice2k-dfsr")
            os.unlink(unit)
            systemctl("daemon-reload")
        if os.path.exists(RHOME + "/stand"):
            os.unlink(RHOME + "/stand")
        return
    text = ("[Unit]\nDescription=DFS-Replikation (Syncthing)\nAfter=network-online.target local-fs.target\nWants=network-online.target\n\n"
            "[Service]\nEnvironment=STNOUPGRADE=1\nExecStart=%s serve --no-browser --no-restart --home=%s\nSuccessExitStatus=3 4\nRestart=on-failure\nRestartSec=5\nNice=5\n\n"
            "[Install]\nWantedBy=multi-user.target\n" % (shutil.which("syncthing"), RHOME))
    if read(unit) != text and "ICE2K_DFSR_HOME" not in os.environ:
        write(unit, text)
        systemctl("daemon-reload")
        systemctl("enable", "-q", "ice2k-dfsr")
    if read(RHOME + "/stand") != digest:
        if "ICE2K_DFSR_HOME" not in os.environ:
            systemctl("stop", "ice2k-dfsr")              # schreibt seine Einstellungen beim Beenden
        write(RHOME + "/config.xml", conf, 0o600)
        write(RHOME + "/stand", digest)
    if "ICE2K_DFSR_HOME" not in os.environ:
        systemctl("start", "ice2k-dfsr")


class Unix(http.client.HTTPConnection):
    def connect(self):
        self.sock = socket.socket(socket.AF_UNIX)
        self.sock.settimeout(10)
        self.sock.connect(SOCKET)


def rest(path):
    c = Unix("localhost")
    c.request("GET", "/rest/" + path, headers={"X-API-Key": api_key(), "Host": "localhost"})
    r = c.getresponse()
    data = r.read()
    if r.status != 200:
        raise OSError("%s: %d" % (path, r.status))
    return json.loads(data)


def conflicts(path):
    n = 0
    for d, dirs, files in os.walk(path):
        dirs[:] = [x for x in dirs if x not in (".stversions", ".shadowcopy", ".snapshots")]
        n += sum(".sync-conflict-" in f for f in files)
    return n


def repl_state():
    gs = groups(read(RCONF))
    print(format_groups(gs), end="")
    if not gs:
        return
    try:
        me = rest("system/status")["myID"]
        conn = rest("system/connections")["connections"]
    except (OSError, ValueError, KeyError):
        for g in gs:
            print("S\t%s\tstopped\t0\t0\t0\t0\t" % g["name"])
        return
    for g in gs:
        try:
            s = rest("db/status?folder=" + g["id"])
            err = s.get("error") or ""
            if not err and s.get("errors"):
                e = rest("folder/errors?folder=" + g["id"]).get("errors") or []
                err = "%s: %s" % (e[0]["path"], e[0]["error"]) if e else ""
            path = next(m["path"] for m in g["members"] if m["device"] == me)
            print("\t".join(map(str, ("S", g["name"], s["state"], s["globalBytes"], s["needBytes"], s["needTotalItems"], conflicts(path), one_line(err)))))
            for m in g["members"]:
                if m["device"] == me:
                    print("P\t%s\t%s\tself\t100\t0" % (g["name"], m["host"]))
                    continue
                c = rest("db/completion?folder=%s&device=%s" % (g["id"], m["device"]))
                print("P\t%s\t%s\t%s\t%d\t%d" % (g["name"], m["host"], "on" if conn.get(m["device"], {}).get("connected") else "off", c["completion"], c["needItems"] + c.get("needDeletes", 0)))
        except (OSError, ValueError, KeyError) as e:
            print("S\t%s\terror\t0\t0\t0\t0\t%s" % (g["name"], one_line(str(e))))


# ---------------------------------------------------------------------------
def main(a):
    cmd = a[0] if a else ""
    if cmd == "repl-id":
        print("%s\t%s" % (fqdn(), device_id()))
    elif cmd == "repl-check":
        n = 0
        if os.path.exists(a[1]) and not os.path.isdir(a[1]):
            raise Problem("%s ist kein Ordner." % a[1])
        for d, dirs, files in os.walk(a[1]):
            dirs[:] = [x for x in dirs if not x.startswith(".st") and x not in (".shadowcopy", ".snapshots")]
            n += len(files)
            if n > 10000:
                break
        print(n)
    elif cmd == "repl-set":
        neu = groups(sys.stdin.read())
        if len(neu) != 1:
            raise Problem("Die Replikationsgruppe ist ungültig.")
        apply_repl([g for g in groups(read(RCONF)) if g["name"] != neu[0]["name"] and g["id"] != neu[0]["id"]] + neu)
    elif cmd == "repl-delete":
        apply_repl([g for g in groups(read(RCONF)) if g["name"] != a[1]])
    elif cmd == "repl-state":
        repl_state()
    elif cmd == "state":
        try:
            dom = Domain()
        except Problem as e:
            print("W\t%s\nX\t%s" % (socket.getfqdn().lower(), one_line(str(e))))
        else:
            print("W\t" + dom.host)
            print("D\t%s\t%s" % (dom.realm, dom.host))
            for c in dom.controllers():
                print("C\t" + c)
            for n in dom.namespaces():
                print("N\t%s\t%s" % (n["name"], one_line(n["comment"])))
                for t, _ in n["targets"]:
                    print("NT\t" + t.split("\\")[2].lower())
                for l in n["links"]:
                    print("K\t%s\t%s" % (l["path"], one_line(l["comment"])))
                    for t, on in l["targets"]:
                        print("KT\t%s\t%d" % (t, on))
        repl_state()
    elif cmd in ("ns-create", "ns-delete", "ns-join", "ns-leave", "link-set", "link-delete", "sync"):
        dom = Domain()
        os.makedirs(ROOTS, mode=0o755, exist_ok=True)
        with open("/run/ice2k-dfs.lock", "w") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX)
            if cmd != "sync":
                install()
            if cmd in ("ns-create", "ns-join"):
                clash(a[1])
            if cmd == "ns-create":
                if not re.fullmatch(r"[^\s\\/\[\]:*?\"<>|,;=+%]{1,80}", a[1]) or a[1].lower() in ("sysvol", "netlogon", "global", "homes", "printers", "print$", "ipc$"):
                    raise Problem("Der Name des Stamms ist nicht möglich.")
                dom.create(a[1], a[2])
            elif cmd == "ns-delete":
                dom.delete(a[1])
            elif cmd == "ns-join":
                dom.servers(a[1], add=dom.host)
            elif cmd == "ns-leave":
                dom.servers(a[1], drop=a[2] if len(a) > 2 else dom.host)
            elif cmd == "link-set":
                t = [(x[1:], False) if x.startswith("-") else (x, True) for x in a[4:]]
                if not t or any(not re.fullmatch(r"\\\\[^\\/,\t\n]+(\\[^\\/,\t\n]+)+", x) for x, _ in t):
                    raise Problem("Ein Verweisziel hat die Form \\\\server\\freigabe und enthält kein Komma.")
                dom.set_link(a[1], a[2], a[3], t)
            elif cmd == "link-delete":
                dom.delete_link(a[1], a[2])
            sync(dom)
    else:
        print("ice2k-dfs state|ns-...|link-...|sync|repl-...", file=sys.stderr)
        sys.exit(2)


if __name__ == "__main__":
    try:
        main(sys.argv[1:])
    except (Problem, OSError) as e:
        print(e, file=sys.stderr)
        sys.exit(1)
    except Exception as e:
        if type(e).__name__ != "LdbError":
            raise
        print("Active Directory: %s" % (e.args[1] if len(e.args) > 1 else e), file=sys.stderr)
        sys.exit(1)
