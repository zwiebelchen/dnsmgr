// versionscript.h -- archiviert jede gespeicherte Änderung einer Datei.
//
// Wie shadowscript.h steckt es im Programm, damit es auch auf einem per SSH
// verwalteten Server läuft. Geprüft mit test_versions.sh.
#pragma once

static const char VERSION_SCRIPT[] = R"VERSIONEN(#!/usr/bin/python3
# ice2k-dateiversionen -- jede gespeicherte Änderung freigegebener Dateien archivieren
#
#   enable VOLUME TAGE KOPIEN GB VERKNUEPFUNG MAXMB AUSNAHMEN   (Skript auf der Standardeingabe)
#   disable VOLUME      ausschalten und alle Versionen löschen
#   status VOLUME       Einstellungen und Belegung
#   run KENNUNG         Dienst (systemd)
#
# Die Versionen liegen als @GMT-Ordner neben den Schattenkopien. Ein solcher
# Ordner enthält nur die geänderten Dateien, und Samba zeigt beides unter
# "Vorgängerversionen". Die Kopien sind Reflinks: btrfs belegt nur Platz für
# das, was sich unterscheidet. TAGE, KOPIEN (je Datei), GB: 0 = keine Grenze.
# VERKNUEPFUNG "oder": löschen, sobald eine Grenze überschritten ist; "und":
# erst, wenn alle gesetzten überschritten sind.
import calendar, ctypes, errno, fcntl, fnmatch, os, re, resource, select, shutil, signal, stat, struct, subprocess, sys, time

CONF = "/etc/ice2k/shadowcopy"
UNIT = "/etc/systemd/system/ice2k-dateiversionen@.service"
SELF = "/usr/local/lib/ice2k/ice2k-dateiversionen"
LABEL = re.compile(r"^@GMT-\d{4}\.\d\d\.\d\d-\d\d\.\d\d\.\d\d$")
FORMAT = "@GMT-%Y.%m.%d-%H.%M.%S"
FICLONE = 0x40049409
QUIET, QUIET_OPEN = 2, 10       # Sekunden Ruhe nach dem Schließen bzw. bei offener Datei
MERGE = 300                     # so lange nimmt ein Ordner weitere Dateien auf

def die(text):
    print(text, file=sys.stderr)
    sys.exit(1)

def run(*args):
    return subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)

def ident(mount):
    crc = subprocess.run(["cksum"], input=mount.encode(), stdout=subprocess.PIPE).stdout.decode().split()[0]
    return re.sub(rb"[^A-Za-z0-9]", b"_", mount.encode()).decode()[:40] + "-" + crc

def conf_path(ident_): return CONF + "/" + ident_ + ".versions"

def read_conf(ident_):
    c = {}
    try:
        with open(conf_path(ident_)) as f:
            for line in f:
                k, _, v = line.rstrip("\n").partition("=")
                c[k] = v
    except OSError:
        return None
    return c

def is_btrfs(mount):
    r = run("findmnt", "-nro", "FSTYPE", "-M", mount)
    return r.returncode == 0 and r.stdout.split()[-1:] == ["btrfs"] and os.stat(mount).st_ino == 256

def systemd(*args):
    if os.path.isdir("/run/systemd/system"):
        r = run("systemctl", *args)
        if r.returncode: die("systemctl " + " ".join(args) + ": " + r.stdout.strip())

def snapdir(mount): return os.path.join(mount, ".shadowcopy")

def prepare(d):
    """Der Ordner muss ein eigenes Untervolume sein. Sonst stecken die Versionen
    in jeder Schattenkopie mit drin und werden nie richtig gelöscht."""
    if os.path.isdir(d) and os.stat(d).st_ino == 256: return
    old = d + ".alt"
    if os.path.isdir(d): os.rename(d, old)
    r = run("btrfs", "subvolume", "create", d)
    if r.returncode:
        if os.path.isdir(old): os.rename(old, d)
        die(r.stdout.strip())
    if not os.path.isdir(old): return
    shutil.copystat(old, d)
    for name in os.listdir(old):
        src = os.path.join(old, name)
        sub = os.stat(src).st_ino == 256
        # Ein schreibgeschütztes Untervolume lässt sich nicht in einen anderen Ordner verschieben
        if sub: run("btrfs", "property", "set", "-f", "-ts", src, "ro", "false")
        r = run("mv", "-T", src, os.path.join(d, name))
        if sub: run("btrfs", "property", "set", "-ts", os.path.join(d, name) if r.returncode == 0 else src, "ro", "true")
        if r.returncode: die("Die Schattenkopie " + name + " ließ sich nicht verschieben: " + r.stdout.strip())
    os.rmdir(old)

def labels(d):
    """Nur die Ordner mit Versionen; Schattenkopien sind Untervolumes."""
    try:
        with os.scandir(d) as it:
            return sorted(e.name for e in it if LABEL.match(e.name) and e.is_dir(follow_symlinks=False) and e.inode() != 256 and os.stat(e.path, follow_symlinks=False).st_ino != 256)
    except FileNotFoundError:
        return []

def label_time(name): return calendar.timegm(time.strptime(name, FORMAT))

class Store:
    """Alle Versionen eines Volumes: Datei -> [(Ordner, Größe, mtime)], älteste zuerst"""
    def __init__(self, mount):
        self.mount, self.dir = mount, snapdir(mount)
        self.files, self.total = {}, 0
        self.count = {}                         # Ordner -> Zahl der Dateien darin
        for name in labels(self.dir):
            top = os.path.join(self.dir, name)
            self.count[name] = 0
            for root, _, files in os.walk(top):
                for f in files:
                    try: s = os.lstat(os.path.join(root, f))
                    except OSError: continue
                    self.note(name, os.path.relpath(os.path.join(root, f), top), s)

    def note(self, label, rel, s):
        self.files.setdefault(rel, []).append((label, s.st_size, s.st_mtime_ns))
        self.total += s.st_size
        self.count[label] = self.count.get(label, 0) + 1

    def label_for(self, rel):
        """Mehrere Dateien teilen sich einen Ordner, sonst fragt Windows je Datei Tausende ab."""
        now = time.time()
        last = max(self.count) if self.count else None
        if last and 0 <= now - label_time(last) < MERGE and not any(v[0] == last for v in self.files.get(rel, [])):
            return last
        while True:
            name = time.strftime(FORMAT, time.gmtime(now))
            if not os.path.lexists(os.path.join(self.dir, name)): return name
            now += 1

    def add(self, fd, rel):
        s = os.fstat(fd)
        have = self.files.get(rel)
        if have and have[-1][1:] == (s.st_size, s.st_mtime_ns): return False
        label = self.label_for(rel)
        # Ordner mit denselben Rechten nachbauen, damit niemand mehr sieht als heute
        here, there = self.mount, os.path.join(self.dir, label)
        if not os.path.isdir(there):
            os.mkdir(there, 0o755)
            self.count[label] = 0
        for part in rel.split("/")[:-1]:
            here, there = os.path.join(here, part), os.path.join(there, part)
            if not os.path.isdir(there):
                os.mkdir(there, 0o700)
                clone_meta(here, there)
        target = os.path.join(there, rel.split("/")[-1])
        tmp = os.path.join(self.dir, ".neu")
        try: os.unlink(tmp)
        except FileNotFoundError: pass
        out = os.open(tmp, os.O_RDWR | os.O_CREAT | os.O_EXCL, 0o600)
        try:
            try: fcntl.ioctl(out, FICLONE, fd)
            except OSError as e:
                if e.errno not in (errno.EINVAL, errno.EOPNOTSUPP, errno.EXDEV, errno.ETXTBSY): raise
                os.lseek(fd, 0, os.SEEK_SET)
                while True:
                    b = os.read(fd, 1 << 20)
                    if not b: break
                    os.write(out, b)
        finally: os.close(out)
        clone_meta("/proc/self/fd/%d" % fd, tmp)
        os.rename(tmp, target)
        self.note(label, rel, os.lstat(target))
        return True

    def drop(self, rel, entry):
        path = os.path.join(self.dir, entry[0], rel)
        try: os.unlink(path)
        except FileNotFoundError: pass
        v = self.files[rel]
        v.remove(entry)
        if not v: del self.files[rel]
        self.total -= entry[1]
        self.count[entry[0]] -= 1
        d = os.path.dirname(path)
        top = os.path.join(self.dir, entry[0])
        while len(d) >= len(top):
            try: os.rmdir(d)
            except OSError: break
            d = os.path.dirname(d)
        if self.count[entry[0]] <= 0:
            del self.count[entry[0]]
            shutil.rmtree(top, ignore_errors=True)

    def prune(self, days, copies, size, every, minfree):
        """every: erst löschen, wenn alle gesetzten Grenzen überschritten sind"""
        now = time.time()
        old = lambda e: now - label_time(e[0]) > days * 86400
        gone = 0
        if days or copies or size:
            for rel in list(self.files):
                v = self.files[rel]
                for n, e in enumerate(list(v)):
                    tests = []
                    if days: tests.append(old(e))
                    if copies: tests.append(len(v) > copies)
                    if every and size: tests.append(self.total > size)
                    if tests and (all(tests) if every else any(tests)): self.drop(rel, e); gone += 1
                    else: break                 # jüngere trifft es erst recht nicht
        def full():
            f = os.statvfs(self.mount)
            return minfree and f.f_blocks and f.f_bavail * 100 < minfree * f.f_blocks
        if size and not every and self.total > size or full():
            order = sorted((e[0], rel, e) for rel, v in self.files.items() for e in v)
            for i, (_, rel, e) in enumerate(order):
                if not (size and not every and self.total > size):
                    # Der Platz wird erst nach dem nächsten Commit frei: in Schritten prüfen
                    if i % 20 == 0: os.sync() if gone else None
                    if not full(): break
                self.drop(rel, e); gone += 1
        return gone

def clone_meta(src, dst):
    """Besitzer, Rechte, ACL, Attribute und Zeiten"""
    s = os.stat(src)
    os.chown(dst, s.st_uid, s.st_gid)
    os.chmod(dst, stat.S_IMODE(s.st_mode))
    try: names = os.listxattr(src)
    except OSError: names = []
    for n in names:
        try: os.setxattr(dst, n, os.getxattr(src, n))
        except OSError: pass
    os.utime(dst, ns=(s.st_atime_ns, s.st_mtime_ns))

def shares(mount):
    """Freigegebene Ordner auf dem Volume; Systemfreigaben zählen nicht"""
    out, section = [], ""
    for line in subprocess.run(["testparm", "-s"], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True).stdout.splitlines():
        line = line.strip()
        if line.startswith("["): section = line.strip("[]").lower()
        k, _, v = line.partition("=")
        if k.strip().lower() != "path" or section in ("global", "homes", "printers", "print$", "sysvol", "netlogon"): continue
        p = os.path.realpath(v.strip())
        if "%" not in p and (p + "/").startswith(mount.rstrip("/") + "/"): out.append(p.rstrip("/") + "/")
    return out

FAN_MODIFY, FAN_CLOSE_WRITE = 0x2, 0x8
def watch(mount):
    libc = ctypes.CDLL(None, use_errno=True)
    libc.fanotify_mark.argtypes = [ctypes.c_int, ctypes.c_uint, ctypes.c_uint64, ctypes.c_int, ctypes.c_char_p]
    # CLOEXEC|NONBLOCK|UNLIMITED_QUEUE|UNLIMITED_MARKS; O_RDONLY|O_LARGEFILE|O_CLOEXEC|O_NOATIME
    fd = libc.fanotify_init(0x1 | 0x2 | 0x10 | 0x20, os.O_RDONLY | os.O_LARGEFILE | os.O_CLOEXEC | os.O_NOATIME)
    if fd < 0: die("fanotify: " + os.strerror(ctypes.get_errno()))
    # ADD | FILESYSTEM; ältere Kernel nur den Einhängepunkt
    for how in (0x1 | 0x100, 0x1 | 0x10):
        if libc.fanotify_mark(fd, how, FAN_MODIFY | FAN_CLOSE_WRITE, -100, mount.encode()) == 0: return fd
    die("Das Volume lässt sich nicht überwachen: " + os.strerror(ctypes.get_errno()))

def number(c, k, default=0):
    try: return max(0, int(c.get(k, default)))
    except ValueError: return default

def service(ident_):
    c = read_conf(ident_)
    if not c: die("Keine Einstellungen für " + ident_ + ".")
    mount = c["MOUNT"]
    if not is_btrfs(mount): die(mount + " ist kein btrfs-Volume.")
    prepare(snapdir(mount))
    hard = resource.getrlimit(resource.RLIMIT_NOFILE)[1]
    resource.setrlimit(resource.RLIMIT_NOFILE, (hard, hard))
    fan, store = watch(mount), Store(mount)
    me, hidden, pending = os.getpid(), snapdir(mount) + "/", {}
    skip = [p.strip().lower() for p in c.get("SKIP", "").split(";") if p.strip()]
    biggest = number(c, "MAXMB") << 20
    limits = (number(c, "DAYS"), number(c, "COPIES"), number(c, "GB") << 30, c.get("MODE") == "und")
    def minfree():
        try:
            with open(CONF + "/" + ident_ + ".conf") as f: return int(re.search(r"^MINFREE=(\d+)", f.read(), re.M).group(1))
        except (OSError, AttributeError): return 0
    roots, conf_time, last_prune, stop = [], None, 0, []
    signal.signal(signal.SIGTERM, lambda *a: stop.append(1))
    print("Überwacht wird %s: %d Versionen von %d Dateien" % (mount, sum(map(len, store.files.values())), len(store.files)), flush=True)
    while True:
        if select.select([fan], [], [], 0 if not last_prune else 0.5 if pending else 5)[0]:
            try: data = os.read(fan, 65536)
            except BlockingIOError: data = b""
            except InterruptedError: data = b""
            while len(data) >= 24:
                size, _, _, _, mask, fd, pid = struct.unpack_from("=IBBHQii", data)
                data = data[size:]
                if fd < 0: continue
                try: s = os.fstat(fd)
                except OSError: os.close(fd); continue
                if pid == me or not stat.S_ISREG(s.st_mode): os.close(fd); continue
                key = (s.st_dev, s.st_ino)
                old = pending.get(key)
                if old: os.close(fd); fd = old[0]
                # Offen halten: Word und LibreOffice schreiben eine Zwischendatei und
                # benennen sie danach um. Der Deskriptor kennt am Ende den richtigen Namen.
                pending[key] = (fd, time.monotonic() + (QUIET if mask & FAN_CLOSE_WRITE else QUIET_OPEN))
        now = time.monotonic()
        for key in [k for k, v in pending.items() if v[1] <= now or stop]:
            fd = pending.pop(key)[0]
            try:
                path = os.readlink("/proc/self/fd/%d" % fd)
                name = os.path.basename(path).lower()
                s = os.fstat(fd)
                try: m = os.stat("/etc/samba/smb.conf").st_mtime_ns
                except OSError: m = 0
                if m != conf_time: roots, conf_time = shares(mount), m
                if s.st_nlink == 0 or s.st_size == 0 or path.startswith(hidden) or (biggest and s.st_size > biggest): continue
                if not any(path.startswith(r) for r in roots) or any(fnmatch.fnmatchcase(name, p) for p in skip): continue
                if not os.path.samestat(os.stat(path, follow_symlinks=False), s): continue
                store.add(fd, os.path.relpath(path, mount))
            except FileNotFoundError: pass
            except OSError as e: print("Nicht archiviert: %s" % e, flush=True)
            finally: os.close(fd)
        if now - last_prune > 60 or (limits[2] and not limits[3] and store.total > limits[2]):
            last_prune = now
            n = store.prune(*limits, minfree())
            if n: print("%d alte Versionen gelöscht" % n, flush=True)
        if stop: return

def main(a):
    if len(a) < 2: die("Aufruf: ice2k-dateiversionen enable|disable|status|run ...")
    cmd, mount = a[0], a[1]
    if cmd == "run": return service(mount)
    id_ = ident(mount)
    if cmd == "status":
        c = read_conf(id_) or {}
        st = Store(mount)
        up = run("systemctl", "is-active", "ice2k-dateiversionen@%s" % id_).stdout.strip() == "active" if os.path.isdir("/run/systemd/system") else bool(c)
        for k in ("DAYS", "COPIES", "GB", "MODE", "MAXMB", "SKIP"):
            if k in c: print(k + "\t" + c[k])
        print("ON\t%d\nACTIVE\t%d\nFILES\t%d\nVERSIONS\t%d\nBYTES\t%d" % (bool(c), up, len(st.files), sum(map(len, st.files.values())), st.total))
    elif cmd == "enable":
        if len(a) != 8: die("Es fehlen Angaben.")
        if not is_btrfs(mount): die("Dateiversionen gibt es nur auf einem eigenen btrfs-Volume.")
        if a[5] not in ("und", "oder") or not all(x.isdigit() for x in a[2:5] + a[6:7]) or "\n" in a[7]: die("Ungültige Einstellungen.")
        text = sys.stdin.read()
        if len(text) < 1000: die("Das Skript fehlt.")
        prepare(snapdir(mount))
        os.makedirs(CONF, exist_ok=True); os.makedirs(os.path.dirname(SELF), exist_ok=True)
        with open(SELF + ".neu", "w") as f: f.write(text)
        os.chmod(SELF + ".neu", 0o755); os.rename(SELF + ".neu", SELF)
        with open(conf_path(id_) + ".neu", "w") as f:
            f.write("MOUNT=%s\nDAYS=%s\nCOPIES=%s\nGB=%s\nMODE=%s\nMAXMB=%s\nSKIP=%s\n" % tuple([mount] + a[2:8]))
        os.rename(conf_path(id_) + ".neu", conf_path(id_))
        with open(UNIT, "w") as f:
            f.write("[Unit]\nDescription=Dateiversionen archivieren (%i)\nAfter=local-fs.target\nBefore=smbd.service samba-ad-dc.service\n"
                    "ConditionPathExists=" + CONF + "/%i.versions\n\n[Service]\nExecStart=" + SELF + " run %i\nRestart=on-failure\nRestartSec=10\nNice=5\nLimitNOFILE=524288\n\n"
                    "[Install]\nWantedBy=multi-user.target\n")
        systemd("daemon-reload"); systemd("enable", "-q", "ice2k-dateiversionen@%s.service" % id_); systemd("restart", "ice2k-dateiversionen@%s.service" % id_)
    elif cmd == "disable":
        if os.path.exists(conf_path(id_)):
            systemd("disable", "-q", "--now", "ice2k-dateiversionen@%s.service" % id_)
            os.unlink(conf_path(id_))
        d = snapdir(mount)
        for name in labels(d): shutil.rmtree(os.path.join(d, name))
        if not any(f.endswith(".versions") for f in (os.listdir(CONF) if os.path.isdir(CONF) else [])):
            for f in (UNIT, SELF):
                if os.path.exists(f): os.unlink(f)
            systemd("daemon-reload")
    else: die("Unbekannter Befehl: " + cmd)

if __name__ == "__main__": main(sys.argv[1:])
)VERSIONEN";
