// versionscript.h -- archiviert jede gespeicherte Änderung einer Datei.
//
// Wie shadowscript.h steckt es im Programm, damit es auch auf einem per SSH
// verwalteten Server läuft. Geprüft mit test_versions.sh.
#pragma once

static const char VERSION_SCRIPT[] = R"VERSIONEN(#!/usr/bin/python3
# ice2k-dateiversionen -- jede gespeicherte Änderung freigegebener Dateien archivieren
#
#   enable VOLUME TAGE KOPIEN GB VERKNUEPFUNG MAXMB AUSNAHMEN   (Skript auf der Standardeingabe)
#   update VOLUME       laufenden Dienst auf diese Fassung bringen (Skript auf der Standardeingabe)
#   disable VOLUME      ausschalten und alle Versionen löschen
#   status VOLUME       Einstellungen und Belegung
#   files VOLUME [ORDNER]         archivierte Dateien mit Anzahl der Versionen
#   versions VOLUME DATEI         Versionen einer Datei, auch aus Schattenkopien
#   restore VOLUME ZEIT DATEI [trotzdem]   diesen Stand zurückholen
#   delete VOLUME                 Versionen löschen (Zeit TAB Datei je Zeile, Standardeingabe)
#   run KENNUNG         Dienst (systemd)
#
# Die Versionen liegen als @GMT-Ordner neben den Schattenkopien. Ein solcher
# Ordner enthält nur die geänderten Dateien, und Samba zeigt beides unter
# "Vorgängerversionen". Die Kopien sind Reflinks: btrfs belegt nur Platz für
# das, was sich unterscheidet. TAGE, KOPIEN (je Datei), GB: 0 = keine Grenze.
# VERKNUEPFUNG "oder": löschen, sobald eine Grenze überschritten ist; "und":
# erst, wenn alle gesetzten überschritten sind.
import calendar, contextlib, ctypes, errno, fcntl, fnmatch, json, os, pwd, re, resource, select, shutil, signal, stat, struct, subprocess, sys, time

CONF = "/etc/ice2k/shadowcopy"
UNIT = "/etc/systemd/system/ice2k-dateiversionen@.service"
SELF = "/usr/local/lib/ice2k/ice2k-dateiversionen"
LABEL = re.compile(r"^@GMT-\d{4}\.\d\d\.\d\d-\d\d\.\d\d\.\d\d$")
FORMAT = "@GMT-%Y.%m.%d-%H.%M.%S"
FICLONE = 0x40049409
SAVER = "trusted.ice2k.von"     # Attribut einer Version: wer gespeichert hat. Nur root sieht es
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

def stamp(ident_): return "/run/ice2k-dateiversionen-" + ident_

@contextlib.contextmanager
def locked(ident_):
    with open("/run/lock/ice2k-dateiversionen-" + ident_, "w") as f:
        fcntl.flock(f, fcntl.LOCK_EX)
        yield

def account(uid):
    try: return pwd.getpwuid(uid).pw_name
    except KeyError: return str(uid)

def smbstatus(what):
    r = subprocess.run(["smbstatus", what, "--json"], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
    try: return json.loads(r.stdout.decode("utf-8", "surrogateescape"))
    except ValueError: return {}

class Savers:
    """Zu welchem Benutzer gehört der Prozess, der geschrieben hat?"""
    def __init__(self): self.known = {}
    def name(self, pid):
        try:
            with open("/proc/%d/comm" % pid) as f: program = f.read().strip()
            uid = os.stat("/proc/%d" % pid).st_uid
        except OSError: return self.known.get(pid, "")
        # smbd arbeitet unter dem Konto des Benutzers, für den es gerade schreibt
        if uid or not program.startswith("smbd"): who = account(uid)
        else:
            names = {x.get("username", "") for x in smbstatus("--processes").get("sessions", {}).values() if str(x.get("server_id", {}).get("pid")) == str(pid)}
            names = {n for n in names if n and not n.endswith("$")}
            who = names.pop() if len(names) == 1 else ""
        if len(self.known) > 500: self.known.clear()
        self.known[pid] = who
        return who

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

    def add(self, fd, rel, by=""):
        s = os.fstat(fd)
        have = self.files.get(rel)
        same = [e for e in have or [] if e[1:] == (s.st_size, s.st_mtime_ns)]
        if same and same[-1] is have[-1]: return False
        if same:
            # Ein älterer Stand wurde zurückgeholt: Er rückt nach vorn, statt doppelt dazustehen
            try: by = os.getxattr(os.path.join(self.dir, same[-1][0], rel), SAVER).decode("utf-8", "surrogateescape")
            except OSError: by = ""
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
        if by:
            try: os.setxattr(tmp, SAVER, by.encode("utf-8", "surrogateescape"))
            except OSError: pass
        os.rename(tmp, target)
        self.note(label, rel, os.lstat(target))
        for e in same: self.drop(rel, e)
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

def refresh(store, ident_):
    """Hat die Verwaltung etwas gelöscht oder hinzugefügt, neu einlesen"""
    if not os.path.exists(stamp(ident_)): return store
    os.unlink(stamp(ident_))
    return Store(store.mount)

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
    fan, store, savers = watch(mount), Store(mount), Savers()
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
                by = savers.name(pid) or (old[2] if old else "")
                if old: os.close(fd); fd = old[0]
                # Offen halten: Word und LibreOffice schreiben eine Zwischendatei und
                # benennen sie danach um. Der Deskriptor kennt am Ende den richtigen Namen.
                pending[key] = (fd, time.monotonic() + (QUIET if mask & FAN_CLOSE_WRITE else QUIET_OPEN), by)
        now = time.monotonic()
        for key in [k for k, v in pending.items() if v[1] <= now or stop]:
            fd, _, by = pending.pop(key)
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
                with locked(ident_):
                    store = refresh(store, ident_)
                    store.add(fd, os.path.relpath(path, mount), by)
            except FileNotFoundError: pass
            except OSError as e: print("Nicht archiviert: %s" % e, flush=True)
            finally: os.close(fd)
        if now - last_prune > 60 or (limits[2] and not limits[3] and store.total > limits[2]):
            last_prune = now
            with locked(ident_):
                store = refresh(store, ident_)
                n = store.prune(*limits, minfree())
            if n: print("%d alte Versionen gelöscht" % n, flush=True)
        if stop: return

# ---- Verwaltung ----

def emit(*fields):
    """Eine Zeile mit Tabulatoren; Steuerzeichen und % in Namen als %XX"""
    enc = lambda x: re.sub(rb"[\x00-\x1f\x7f%]", lambda m: b"%%%02X" % m.group(0)[0], os.fsencode(str(x)))
    sys.stdout.buffer.write(b"\t".join(map(enc, fields)) + b"\n")

def clean(rel):
    rel = rel.strip("/")
    if not rel or "\n" in rel or any(p in ("", ".", "..") for p in rel.split("/")) or rel.split("/")[0] == ".shadowcopy": die("Ungültiger Dateiname: " + rel)
    return rel

def source(mount, label, rel):
    """Eine Version öffnen, ohne einer Verknüpfung zu folgen"""
    if not LABEL.match(label): die("Ungültiger Zeitpunkt: " + label)
    fd = os.open(os.path.join(snapdir(mount), label), os.O_RDONLY | os.O_DIRECTORY)
    parts = rel.split("/")
    for i, p in enumerate(parts):
        try: n = os.open(p, os.O_RDONLY | os.O_NOFOLLOW | (os.O_DIRECTORY if i + 1 < len(parts) else os.O_NONBLOCK), dir_fd=fd)
        except OSError: die("Diese Version gibt es nicht mehr.")
        os.close(fd); fd = n
    if not stat.S_ISREG(os.fstat(fd).st_mode): die("Das ist keine Datei.")
    return fd

def copy_data(src, dst):
    try: fcntl.ioctl(dst, FICLONE, src)
    except OSError:
        os.lseek(src, 0, os.SEEK_SET)
        while True:
            b = os.read(src, 1 << 20)
            if not b: break
            while b: b = b[os.write(dst, b):]

def files(mount, folder):
    st = Store(mount)
    folder = folder.strip("/")
    for rel in sorted(st.files, key=lambda x: x.lower()):
        if folder and rel != folder and not rel.startswith(folder + "/"): continue
        v = st.files[rel]
        last = os.path.join(st.dir, v[-1][0], rel)
        try: owner = account(os.lstat(last).st_uid)
        except OSError: continue
        by = set()
        for e in v:
            try: by.add(os.getxattr(os.path.join(st.dir, e[0], rel), SAVER).decode("utf-8", "surrogateescape"))
            except OSError: pass
        emit(rel, len(v), v[-1][2] // 10**9, owner, int(os.path.isfile(os.path.join(mount, rel))), sum(e[1] for e in v), "|".join(sorted(by)))

def versions(mount, rel):
    d = snapdir(mount)
    try: s = os.lstat(os.path.join(mount, rel)); now = (s.st_size, s.st_mtime_ns)
    except OSError: now = None
    own, seen = set(labels(d)), set()
    out = []
    names = sorted(n for n in (os.listdir(d) if os.path.isdir(d) else []) if LABEL.match(n))
    # Zuerst die Dateiversionen: Derselbe Stand in einer Schattenkopie ist nichts Neues
    for n in [x for x in names if x in own] + [x for x in names if x not in own]:
        path = os.path.join(d, n, rel)
        try: s = os.lstat(path)
        except OSError: continue
        state = (s.st_size, s.st_mtime_ns)
        if not stat.S_ISREG(s.st_mode) or (n not in own and state in seen): continue
        seen.add(state)
        try: by = os.getxattr(path, SAVER).decode("utf-8", "surrogateescape")
        except OSError: by = ""
        out.append((s.st_mtime_ns, "V" if n in own else "S", n, s.st_size, s.st_mtime_ns // 10**9, account(s.st_uid), by, int(state == now)))
    for x in sorted(out, reverse=True): emit(*x[1:])

def restore(mount, label, rel, anyway):
    src = source(mount, label, rel)
    path = os.path.join(mount, rel)
    if not anyway:
        for name, x in smbstatus("--locks").get("open_files", {}).items():
            if os.path.normpath(os.path.join(x.get("service_path", ""), x.get("filename", ""))) == path:
                who = {account(int(o.get("uid", -1))) for o in x.get("opens", {}).values()}
                print("OFFEN " + ", ".join(sorted(who)), file=sys.stderr)
                sys.exit(3)
    # Ordner für Ordner hinunter: Eine Verknüpfung darin darf nicht woanders hinführen
    here, parts, seen = os.open(mount, os.O_RDONLY | os.O_DIRECTORY), rel.split("/"), ""
    for p in parts[:-1]:
        seen = os.path.join(seen, p)
        try: n = os.open(p, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=here)
        except FileNotFoundError:
            os.mkdir(p, 0o700, dir_fd=here)
            n = os.open(p, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=here)
            clone_meta(os.path.join(snapdir(mount), label, seen), "/proc/self/fd/%d" % n)
        except OSError: die("Der Ordner " + seen + " ist jetzt eine Verknüpfung oder Datei.")
        os.close(here); here = n
    name = parts[-1]
    try: live = os.open(name, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK, dir_fd=here)
    except FileNotFoundError: live = -1
    except OSError: die("Unter diesem Namen liegt jetzt eine Verknüpfung.")
    if live >= 0 and not stat.S_ISREG(os.fstat(live).st_mode): die("Unter diesem Namen liegt jetzt ein Ordner.")
    id_ = ident(mount)
    if live >= 0 and read_conf(id_) and os.fstat(live).st_size:
        # Der jetzige Stand darf nicht verloren gehen
        with locked(id_):
            if Store(mount).add(live, rel): open(stamp(id_), "w").close()
    tmp = ".ice2k-%d" % os.getpid()
    out = os.open(tmp, os.O_RDWR | os.O_CREAT | os.O_EXCL, 0o600, dir_fd=here)
    try:
        copy_data(src, out)
        to = "/proc/self/fd/%d" % out
        clone_meta("/proc/self/fd/%d" % (live if live >= 0 else src), to)   # Rechte wie heute
        try: os.removexattr(to, SAVER)
        except OSError: pass
        s = os.fstat(src)
        os.utime(to, ns=(s.st_atime_ns, s.st_mtime_ns))
        os.rename(tmp, name, src_dir_fd=here, dst_dir_fd=here)
    except BaseException:
        try: os.unlink(tmp, dir_fd=here)
        except OSError: pass
        raise

def delete(mount, lines):
    id_ = ident(mount)
    with locked(id_):
        st, gone = Store(mount), 0
        for line in lines:
            label, _, rel = line.rstrip("\n").partition("\t")
            rel = clean(rel)
            for e in [x for x in st.files.get(rel, []) if x[0] == label]: st.drop(rel, e); gone += 1
        open(stamp(id_), "w").close()
    print(gone)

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
    elif cmd == "update":
        # Nach einer neuen Fassung des Pakets läuft sonst der alte Dienst weiter
        text = sys.stdin.read()
        try:
            with open(SELF) as f: old = f.read()
        except OSError: old = ""
        if read_conf(id_) and len(text) > 1000 and text != old:
            with open(SELF + ".neu", "w") as f: f.write(text)
            os.chmod(SELF + ".neu", 0o755); os.rename(SELF + ".neu", SELF)
            systemd("restart", "ice2k-dateiversionen@*.service")
    elif cmd in ("files", "versions", "restore", "delete"):
        if not is_btrfs(mount): die(mount + " ist kein btrfs-Volume.")
        if cmd == "files": files(mount, a[2] if len(a) > 2 else "")
        elif cmd == "versions": versions(mount, clean(a[2]))
        elif cmd == "restore": restore(mount, a[2], clean(a[3]), a[4:] == ["trotzdem"])
        else: delete(mount, sys.stdin.buffer.read().decode("utf-8", "surrogateescape").splitlines())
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
