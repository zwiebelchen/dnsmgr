#!/usr/bin/python3
# ice2k-backup -- Dienstteil der Sicherung (ntbackup)
#
# Von ice2k (ntbackup) angelegt; Änderungen gehen beim nächsten Speichern dort
# verloren. Nur Standardbibliothek. Die Daten sichert restic, das Startabbild
# für die Automatische Systemwiederherstellung (ASR) baut Relax-and-Recover.
#
#   state                      Medien, Aufträge, Verlauf, Eigenschaften des Servers
#   apply                      Aufträge von der Standardeingabe übernehmen
#   connect                    Medium einrichten oder verbinden (Standardeingabe)
#   forget-medium ID           Medium nicht mehr verwenden (Daten bleiben)
#   key ID                     Schlüssel eines Mediums
#   sshkey                     öffentlicher Schlüssel für SFTP
#   ls ORDNER                  Ordner und Dateien für die Auswahl
#   start AUFTRAG              Auftrag im Hintergrund ausführen
#   startonce                  einmalige Sicherung (Standardeingabe: J-Zeile)
#   run AUFTRAG                dasselbe im Vordergrund (systemd)
#   snapshots ID               Sicherungen auf dem Medium
#   browse ID SATZ ORDNER      Inhalt einer Sicherung
#   startrestore ID SATZ ZIEL ART    Dateien zurückholen (Pfade: Standardeingabe)
#   delete ID SATZ             eine Sicherung löschen
#   status | cancel            laufender Vorgang
#   log DATEI                  Bericht lesen
import calendar, fcntl, ipaddress, json, os, pathlib, re, secrets, shutil, signal, smtplib, stat, subprocess, sys, syslog, tarfile, tempfile, time
from email.message import EmailMessage

ETC = "/etc/ice2k/backup"
CONF = ETC + "/backup.conf"
STATE = "/var/lib/ice2k/backup"
STAGE = STATE + "/systemstatus"
AD_RECOVERY = STATE + "/ad-recovery"
AD_ARCHIVE_DIR = STAGE + "/active-directory"
CACHE = "/var/cache/ice2k-backup"
RUN = "/run/ice2k-backup"
TREE = RUN + "/root"
REPO = RUN + "/medium"
UNITS = "/etc/systemd/system"
SELF = "/usr/local/lib/ice2k/ice2k-backup"
RESCUE = "/usr/local/lib/ice2k/ice2k-asr-restore"
SNAP = ".ice2k-backup"
RESTIC = os.environ.get("ICE2K_RESTIC", "restic")       # nur für Tests
LOCAL = ("btrfs", "ext2", "ext3", "ext4", "xfs", "vfat", "f2fs", "jfs", "reiserfs", "bcachefs", "ntfs3", "exfat")
NETFS = ("nfs", "nfs4", "cifs", "smb3", "fuse.sshfs")
# Was unter Linux dem "Systemstatus" entspricht, soweit vorhanden. Das Active
# Directory und Datenbanken kommen als Abzug nach STAGE.
SYSTEM = ("/etc", "/usr/local", "/root", "/var/lib/ice2k", "/var/lib/samba", "/var/lib/kea", "/var/lib/dhcp", "/var/lib/bind", "/var/cache/bind",
          "/var/lib/prosody", "/var/lib/cups", "/var/spool/cron", "/var/lib/libvirt/dnsmasq", "/var/lib/tftpboot", "/srv/tftp")
MAIL = "/var/vmail"
NEVER = ("/proc/*", "/sys/*", "/dev/*", "/run/*", "/tmp/*", "/var/tmp/*", CACHE, STATE + "/asr", AD_RECOVERY, "/root/.cache", "lost+found", ".shadowcopy", SNAP)
# Auf einem laufenden System ersetzt das niemand im Ganzen
KEEP = ("/", "/bin", "/boot", "/etc", "/lib", "/lib64", "/sbin", "/usr", "/usr/bin", "/usr/lib", "/usr/sbin", "/var", "/var/lib", "/var/lib/samba",
        "/var/lib/samba/private", "/var/lib/dpkg", "/etc/pam.d", "/etc/systemd", "/etc/ssh")

os.environ["LC_ALL"] = "C.UTF-8"
os.environ["PATH"] = "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin"


class Problem(Exception):
    pass


class Stopped(Exception):
    pass


def run(*args, data=None, env=None, ok=(0,)):
    try:
        p = subprocess.run(args, input=data, capture_output=True, text=True, errors="surrogateescape", env=env)
    except FileNotFoundError:
        raise Problem("Das Programm %s fehlt." % args[0])
    if p.returncode not in ok:
        raise Problem((p.stderr or p.stdout).strip()[-1500:] or "%s ist fehlgeschlagen." % args[0])
    return p.stdout


def quiet(*args):
    try:
        return subprocess.run(args, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode == 0
    except FileNotFoundError:
        return False


def write(path, text, mode=0o600):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    tmp = path + ".neu"
    fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, mode)
    with os.fdopen(fd, "w", errors="surrogateescape") as f:
        f.write(text)
    os.chmod(tmp, mode)
    os.replace(tmp, path)


def read(path):
    try:
        with open(path, errors="surrogateescape") as f:
            return f.read()
    except OSError:
        return ""


def clean(s):
    return re.sub(r"[\t\r\n]+", " ", str(s)).strip()


def load(name):
    try:
        return json.loads(read(STATE + "/" + name) or "{}")
    except ValueError:
        return {}


def below(p, top):
    return p == top or top == "/" or p.startswith(top + "/")


def systemd():
    return os.path.isdir("/run/systemd/system")


# ---------------------------------------------------------------------------
# Einstellungen, eine Zeile je Eintrag, Felder durch Tabulator getrennt:
#   O  Option (mail, from, server)  Wert
#   M  ID  Art(folder|smb|sftp|s3)  Ort  Benutzer  Name  Netzgerät(0|1)
#   J  ID  Name  Medium  Auswahl "a|b|-c"  Tage(Bit 0 = Montag)  Std  Min
#      täglich  wöchentlich  monatlich  Schattenkopie(0|1)  prüfen(0|1)
#      ASR-Ordner (leer: kein ASR)
# Auswahl: Pfade, "@system" (Systemstatus), "@mail"; "-" nimmt etwas aus.
# Kennwörter und Schlüssel stehen nur in ID.key und ID.secret (0600).
# ---------------------------------------------------------------------------
class Medium:
    def __init__(self, f):
        self.id, self.type, self.location, self.user, self.name, self.net = f[1], f[2], f[3], f[4], f[5], f[6] == "1"
        if not re.fullmatch(r"[0-9a-f]{8}", self.id) or self.type not in ("folder", "smb", "sftp", "s3"):
            raise ValueError

    def line(self):
        return "\t".join(("M", self.id, self.type, self.location, self.user, self.name, "1" if self.net else "0"))


class Job:
    def __init__(self, f):
        self.id, self.name, self.medium = f[1], f[2], f[3]
        self.items = [x for x in f[4].split("|") if x]
        self.days, self.hour, self.minute = int(f[5]), int(f[6]), int(f[7])
        self.keep = (int(f[8]), int(f[9]), int(f[10]))
        self.shadow, self.verify, self.asr = f[11] == "1", f[12] == "1", f[13]
        if not re.fullmatch(r"[A-Za-z0-9]{1,32}", self.id) or not self.items or not (0 <= self.hour < 24 and 0 <= self.minute < 60):
            raise ValueError
        for x in self.items:
            if x not in ("@system", "@mail") and not x.lstrip("-").startswith("/"):
                raise ValueError

    def line(self):
        return "\t".join(map(str, ("J", self.id, self.name, self.medium, "|".join(self.items), self.days, self.hour, self.minute, *self.keep,
                                   int(self.shadow), int(self.verify), self.asr)))


class Config:
    def __init__(self, text):
        self.options, self.media, self.jobs = {}, [], []
        for n, line in enumerate(text.splitlines(), 1):
            f = line.split("\t")
            try:
                if f[0] == "O":
                    self.options[f[1]] = f[2]
                elif f[0] == "M":
                    self.media.append(Medium(f))
                elif f[0] == "J":
                    self.jobs.append(Job(f))
            except (IndexError, ValueError):
                raise Problem("Zeile %d der Einstellungen ist ungültig." % n)

    def text(self):
        return "\n".join(["# Von ice2k (ntbackup) geschrieben"] + ["O\t%s\t%s" % o for o in sorted(self.options.items())]
                         + [m.line() for m in self.media] + [j.line() for j in self.jobs]) + "\n"

    def medium(self, i):
        for m in self.media:
            if m.id == i:
                return m
        raise Problem("Das Sicherungsmedium gibt es nicht mehr.")


# ---------------------------------------------------------------------------
# Medium: Nur in einem eigenen Mount-Namensraum eingehängt (siehe main), es
# bleibt also nichts zurück, auch wenn der Vorgang abstürzt.
# ---------------------------------------------------------------------------
def mounts(types=None):
    out = []
    for m in json.loads(run("findmnt", "-J", "-l", "-v", "-o", "TARGET,SOURCE,FSTYPE,OPTIONS,FSROOT,UUID"))["filesystems"]:
        if types is None or m["fstype"] in types:
            out.append(m)
    return out


def mount_of(path):
    p = path
    while not os.path.isdir(p):
        p = os.path.dirname(p)
    return json.loads(run("findmnt", "-J", "-v", "-o", "TARGET,SOURCE,FSTYPE,OPTIONS,FSROOT,UUID", "-T", p))["filesystems"][0]


def disks(source):
    """Physische Datenträger hinter einem Gerät"""
    try:
        return {l.split()[0] for l in run("lsblk", "-snlpo", "NAME,TYPE", source).splitlines() if l.split()[1:] == ["disk"]}
    except (Problem, IndexError):
        return set()


def same_disk(path):
    m = mount_of(path)
    if m["fstype"] in NETFS:
        return False
    r = mount_of("/")
    return m["source"] == r["source"] or bool(disks(m["source"]) & disks(r["source"]))


class Repo:
    def __init__(self, m, key=None, secret=None):
        self.m = m
        self.env = dict(os.environ, RESTIC_CACHE_DIR=CACHE, TMPDIR=CACHE + "/tmp", RESTIC_PROGRESS_FPS="1")
        self.key = key if key is not None else read("%s/%s.key" % (ETC, m.id)).strip()
        self.secret = secret if secret is not None else read("%s/%s.secret" % (ETC, m.id)).rstrip("\n")
        self.opts = []

    def open(self):
        m = self.m
        os.makedirs(CACHE + "/tmp", mode=0o700, exist_ok=True)
        os.makedirs(REPO, mode=0o700, exist_ok=True)
        self.env["RESTIC_PASSWORD"] = self.key
        if m.type == "folder":
            if not os.path.isdir(m.location):
                raise Problem("Der Ordner %s ist nicht vorhanden. Ist das Sicherungsmedium angeschlossen und eingehängt?" % m.location)
            run("mount", "--bind", m.location, REPO)
            self.url = REPO
        elif m.type == "smb":
            cred = RUN + "/smb"
            user, dom = m.user, ""
            if "\\" in user:
                dom, user = user.split("\\", 1)
            write(cred, "username=%s\npassword=%s\n%s" % (user, self.secret, "domain=%s\n" % dom if dom else ""))
            try:
                run("mount", "-t", "cifs", "/".join(m.location.split("/")[:4]), REPO, "-o", "credentials=%s,uid=0,gid=0,dir_mode=0700,file_mode=0600,nobrl" % cred)
            finally:
                os.unlink(cred)
            sub = "/".join(m.location.split("/")[4:])
            self.url = REPO + ("/" + sub if sub else "")
        elif m.type == "sftp":
            host, path = re.fullmatch(r"([^/]+)(/.*)", m.location).groups()
            host, _, port = host.partition(":")
            self.url = "sftp:%s@%s:%s" % (m.user, host, path)
            self.opts = ["-o", "sftp.command=ssh -i %s/ssh_key -o BatchMode=yes -o ConnectTimeout=20 -o UserKnownHostsFile=%s/known_hosts "
                         "-o StrictHostKeyChecking=accept-new -p %s %s@%s -s sftp" % (ETC, ETC, port or "22", m.user, host)]
        else:
            self.url = "s3:" + m.location
            self.env["AWS_ACCESS_KEY_ID"], self.env["AWS_SECRET_ACCESS_KEY"] = m.user, self.secret
        self.env["RESTIC_REPOSITORY"] = self.url
        return self

    def cmd(self, *args):
        return [RESTIC, *self.opts, *args]

    def call(self, *args):
        try:
            return run(*self.cmd(*args), env=self.env)
        except Problem as e:
            raise Problem(explain(str(e)))

    def close(self):
        quiet("umount", "-l", REPO)


def explain(e):
    """Die häufigsten Meldungen von restic in Klartext"""
    for pat, text in (("wrong password|no key found", "Der Schlüssel passt nicht zu diesem Sicherungsmedium."),
                      ("unable to open config file|Is there a repository|repository does not exist", "Auf dem Sicherungsmedium liegt keine Sicherung (mehr). Ist das richtige Medium angeschlossen?"),
                      ("already locked", "Das Sicherungsmedium wird gerade von einem anderen Vorgang benutzt."),
                      ("Host key verification failed|HOST IDENTIFICATION HAS CHANGED", "Der Hostschlüssel des Servers hat sich geändert. Ist das Absicht, entfernen Sie den alten Eintrag aus %s/known_hosts." % ETC),
                      ("Permission denied \\(", "Der Server hat die Anmeldung abgelehnt. Ist der öffentliche Schlüssel dort hinterlegt?"),
                      ("no space left on device", "Auf dem Sicherungsmedium ist kein Platz mehr.")):
        if re.search(pat, e, re.I):
            return text + "\n\n" + e.strip().splitlines()[-1][:300]
    return e


def connect(conf, text):
    f = (text.split("\n") + [""] * 6)[:6]
    kind, loc, user, secret, key, name = [x.strip("\r") for x in f]
    loc = loc.strip()
    if any(c in x for x in (loc, user, name) for c in "\t|"):
        raise Problem("Die Angaben enthalten ein Zeichen, das hier nicht möglich ist.")
    if not shutil.which(RESTIC):
        raise Problem("Das Programm restic fehlt. Installieren Sie es mit: sudo apt install restic")
    net = kind != "folder"
    if kind == "folder":
        loc = os.path.normpath(loc)
        if not loc.startswith("/") or loc in KEEP:
            raise Problem("Geben Sie den vollständigen Pfad eines eigenen Ordners an, zum Beispiel /media/sicherung/server1.")
        if not os.path.isdir(os.path.dirname(loc)):
            raise Problem("Der Ordner %s ist nicht vorhanden." % os.path.dirname(loc))
        os.makedirs(loc, mode=0o700, exist_ok=True)
        net = mount_of(loc)["fstype"] in NETFS
    elif kind == "smb":
        loc = loc.replace("\\", "/").rstrip("/")
        if not re.fullmatch(r"//[^/]+/[^/]+(/.+)?", loc):
            raise Problem("Geben Sie die Freigabe in der Form \\\\server\\freigabe\\ordner an.")
        if not shutil.which("mount.cifs"):
            raise Problem("Das Programm mount.cifs fehlt. Installieren Sie es mit: sudo apt install cifs-utils")
    elif kind == "sftp":
        if not re.fullmatch(r"[\w.\-]+(:\d+)?/.+", loc) or not re.fullmatch(r"[\w.\-]+", user):
            raise Problem("Geben Sie Server, Ordner und Benutzer an. Ordner sind vollständige Pfade.")
        sshkey()
    elif kind == "s3":
        if not re.fullmatch(r"https?://[^/]+/[^/]+.*", loc):
            raise Problem("Geben Sie die Adresse mit Bucket an, zum Beispiel https://s3.example.com/sicherung.")
    else:
        raise Problem("Unbekannte Art von Sicherungsmedium.")
    m = Medium(["M", "0" * 8, kind, loc, user, name or loc, "1" if net else "0"])
    r = Repo(m, key.strip() or secrets.token_hex(16), secret)
    fresh = False
    try:
        r.open()
        p = subprocess.run(r.cmd("cat", "config"), env=r.env, capture_output=True, text=True)
        if p.returncode:
            err = p.stderr
            if re.search("wrong password|no key found", err):
                raise Problem("SCHLUESSEL" if not key.strip() else "Der Schlüssel passt nicht zu diesem Sicherungsmedium.")
            if not re.search("Is there a repository|repository does not exist|unable to open config file", err):
                raise Problem(explain(err.strip()[-1500:]))
            if key.strip():
                raise Problem("Dort liegt keine Sicherung, zu der ein Schlüssel gehören könnte. Lassen Sie das Feld leer, um eine neue zu beginnen.")
            if kind in ("folder", "smb") and os.path.isdir(r.url) and os.listdir(r.url):
                raise Problem("Der Ordner enthält bereits andere Dateien. Wählen Sie einen leeren oder neuen Ordner.")
            r.call("init")
            fresh = True
            p = subprocess.run(r.cmd("cat", "config"), env=r.env, capture_output=True, text=True)
        m.id = json.loads(p.stdout)["id"][:8]
    finally:
        r.close()
    write("%s/%s.key" % (ETC, m.id), r.key + "\n")
    if secret:
        write("%s/%s.secret" % (ETC, m.id), secret + "\n")
    conf.media = [x for x in conf.media if x.id != m.id] + [m]
    write(CONF, conf.text())
    print("%s\t%s\t%d\t%d" % (m.id, r.key, fresh, kind == "folder" and same_disk(loc)))


def sshkey():
    if not os.path.exists(ETC + "/ssh_key"):
        os.makedirs(ETC, mode=0o700, exist_ok=True)
        run("ssh-keygen", "-q", "-t", "ed25519", "-N", "", "-C", "ice2k-backup@" + os.uname().nodename, "-f", ETC + "/ssh_key")
    return read(ETC + "/ssh_key.pub").strip()


# ---------------------------------------------------------------------------
# Laufender Vorgang: status.json für die Oberfläche, Bericht zum Nachlesen
# ---------------------------------------------------------------------------
class Progress:
    def __init__(self, what, name):
        self.d = dict(pid=os.getpid(), what=what, name=name, phase="Vorbereitung", percent=0, files=0, total_files=0, bytes=0, total_bytes=0,
                      current="", started=int(time.time()), finished=0, result="", errors=0, report="")
        self.lines, self.last = [], 0
        d = STATE + "/berichte"
        os.makedirs(d, mode=0o700, exist_ok=True)
        self.path = "%s/%s_%s.log" % (d, time.strftime("%Y-%m-%d_%H-%M-%S"), re.sub(r"[^\w-]", "_", name)[:40])
        self.d["report"] = self.path
        self.log("%s: %s" % (what, name))
        self.log("Computer: " + os.uname().nodename)
        self.save(True)

    def log(self, s):
        self.lines.append(time.strftime("%d.%m.%Y %H:%M:%S  ") + s)
        write(self.path, "\n".join(self.lines) + "\n")

    def error(self, s):
        self.d["errors"] += 1
        if self.d["errors"] <= 200:
            self.log("FEHLER: " + s)
        elif self.d["errors"] == 201:
            self.log("Weitere Fehler werden nicht einzeln aufgeführt.")

    def phase(self, s):
        self.d["phase"] = s
        self.log(s)
        self.save(True)

    def save(self, force=False):
        if force or time.time() - self.last > 0.5:
            self.last = time.time()
            write(RUN + "/status.json", json.dumps(self.d))

    def end(self, result):
        self.d.update(result=result, finished=int(time.time()), current="", phase={"ok": "Abgeschlossen", "warn": "Mit Fehlern abgeschlossen", "stop": "Abgebrochen"}.get(result, "Fehlgeschlagen"))
        if result in ("ok", "warn"):
            self.d["percent"] = 100
        self.log(self.d["phase"])
        self.save(True)
        d = os.path.dirname(self.path)
        for f in sorted(os.listdir(d))[:-200]:
            os.unlink(d + "/" + f)


CHILD = None


def stop(*_):
    if CHILD and CHILD.poll() is None:
        CHILD.terminate()
    raise Stopped()


def watch(p, cmd, env, chroot=False):
    """restic mit --json ausführen und den Fortschritt mitlesen; liefert (Code, Zusammenfassung)"""
    global CHILD
    if chroot:
        cmd = ["chroot", TREE] + cmd
    CHILD = subprocess.Popen(cmd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="surrogateescape")
    summary, tail = {}, []
    for line in CHILD.stdout:
        try:
            j = json.loads(line)
        except ValueError:
            j = None
        if not isinstance(j, dict):
            if line.strip():
                tail = (tail + [line.strip()])[-15:]
            continue
        t = j.get("message_type")
        if t == "status":
            d = p.d
            d["percent"] = int(j.get("percent_done", 0) * 100)
            d["files"], d["total_files"] = j.get("files_done", j.get("files_restored", 0)), j.get("total_files", 0)
            d["bytes"], d["total_bytes"] = j.get("bytes_done", j.get("bytes_restored", 0)), j.get("total_bytes", 0)
            d["current"] = (j.get("current_files") or [""])[0]
            p.save()
        elif t == "summary":
            summary = j
        elif t == "error":
            e = j.get("error", {})
            p.error(clean("%s: %s" % (j.get("item", ""), e.get("message") or e)))
        elif t == "exit_error":
            tail.append(j.get("message", ""))
    CHILD.wait()
    rc = CHILD.returncode
    if rc not in (0, 3):
        raise Problem(explain("\n".join(tail) or "restic wurde mit dem Code %d beendet." % rc))
    if tail and rc:
        for t in tail:
            if not t.startswith("Warning: at least one"):
                p.log("  " + t)
    return rc, summary


# ---------------------------------------------------------------------------
# Systemstatus: Abzüge, die sich auch bei laufenden Diensten sicher
# zurückspielen lassen
# ---------------------------------------------------------------------------
def is_dc():
    if shutil.which("testparm"):
        try:
            return run("testparm", "-s", "--parameter-name=server role").strip().lower() == "active directory domain controller"
        except Problem:
            pass
    return bool(re.search(r"^\s*server role\s*=\s*active directory domain controller", read("/etc/samba/smb.conf"), re.M | re.I))


def system_state(p):
    shutil.rmtree(STAGE, ignore_errors=True)
    os.makedirs(STAGE, mode=0o700)

    def dump(name, args, out=None, must=True):
        """Ausgabe direkt in eine Datei; eine Teildatei bleibt nicht liegen"""
        if not shutil.which(args[0]):
            p.log("%s: das Programm %s fehlt, wird ausgelassen." % (name, args[0]))
            return False
        f = STAGE + "/" + (out or name)
        with open(f, "wb") as h:
            r = subprocess.run(args, stdout=h, stderr=subprocess.PIPE, stdin=subprocess.DEVNULL)
        if r.returncode:
            os.unlink(f)
            (p.error if must else p.log)("%s: %s" % (name, clean(r.stderr.decode(errors="replace"))[-600:]))
            return False
        p.log("Systemstatus: " + name)
        return True

    if is_dc():
        d = AD_ARCHIVE_DIR
        os.makedirs(d, mode=0o700)
        r = subprocess.run(["samba-tool", "domain", "backup", "offline", "--targetdir=" + d], capture_output=True, text=True, stdin=subprocess.DEVNULL)
        archives = [f for f in os.listdir(d) if ad_archive_name(f) and os.path.isfile(d + "/" + f)
                    and not os.path.islink(d + "/" + f)]
        if r.returncode or len(archives) != 1:
            shutil.rmtree(d)
            p.error("Active Directory: nativer Samba-Domain-Backup fehlgeschlagen; kein Teilarchiv gespeichert.")
        else:
            os.chmod(d + "/" + archives[0], 0o600)
            p.log("Systemstatus: Active Directory (nativer Domain-Backup)")
    if shutil.which("pg_dumpall") and quiet("runuser", "-u", "postgres", "--", "psql", "-Atc", "select 1"):
        dump("PostgreSQL-Datenbanken", ["runuser", "-u", "postgres", "--", "pg_dumpall", "--clean", "--if-exists"], "postgresql.sql")
    sql = shutil.which("mariadb-dump") or shutil.which("mysqldump")
    if sql and quiet(shutil.which("mariadb") or "mysql", "-e", "select 1"):
        dump("MariaDB-Datenbanken", [sql, "--all-databases", "--single-transaction", "--routines", "--events"], "mariadb.sql")
    if shutil.which("dpkg"):
        dump("Installierte Pakete", ["dpkg", "--get-selections"], "pakete.txt")
        dump("Von Hand installierte Pakete", ["apt-mark", "showmanual"], "pakete-manuell.txt")
    dump("Datenträger", ["lsblk", "-o", "NAME,TYPE,SIZE,FSTYPE,UUID,PARTUUID,MOUNTPOINTS,MODEL,SERIAL"], "datentraeger.txt")
    for d in sorted(disks(mount_of("/")["source"])):
        dump("Partitionstabelle " + d, ["sfdisk", "-d", d], "partitionen-%s.txt" % os.path.basename(d), False)


# ---------------------------------------------------------------------------
# Quelle: Ein Abbild des Dateisystems unter TREE, aus Schattenkopien, wo das
# Volume das kann. restic läuft per chroot darin und sieht die gewohnten Pfade.
# ---------------------------------------------------------------------------
class Source:
    def __init__(self, p, shadow):
        self.p, self.shadow, self.undo = p, shadow, []
        self.stamp = "%d" % os.getpid()

    def build(self, paths, medium):
        vols = {}
        for m in mounts(LOCAL):
            t = m["target"]
            if below(t, RUN) or below(t, STATE.rsplit("/", 1)[0] + "/shadowcopy") or "/" + SNAP in t:
                continue
            vols[t] = m                                  # das zuletzt eingehängte gilt
        if "/" not in vols:                              # z.B. ein Container
            vols["/"] = dict(target="/", fstype="", options="", fsroot="/", source="")
        used = {t for t in vols for p in paths if below(t, p) or self.owner(vols, p) == t}
        if medium.type == "folder":                      # das Medium selbst nicht mitsichern
            repo = mount_of(medium.location)["target"]
            if repo != "/" and not any(below(p, repo) for p in paths):
                used.discard(repo)
        need = {t for t in vols if t in used or any(below(u, t) for u in used)} | {"/"}
        for t in sorted(need, key=lambda x: (x != "/", x.count("/"), x)):
            self.add(vols[t], t in used and self.shadow, t in used)

    @staticmethod
    def owner(vols, p):
        return max((t for t in vols if below(p, t)), key=len)

    def add(self, m, shadow, wanted):
        t, dst = m["target"], TREE if m["target"] == "/" else TREE + m["target"]
        if t == "/":
            os.makedirs(TREE, exist_ok=True)
        if shadow and m["fstype"] == "btrfs" and shutil.which("btrfs") and self.btrfs(m, dst):
            return
        if shadow and m["fstype"] in ("ext4", "ext3", "xfs") and self.thin(m, dst):
            return
        if wanted:
            self.p.log("%s wird ohne Schattenkopie gesichert." % t)
        if not os.path.isdir(dst):
            raise Problem("%s lässt sich nicht bereitstellen." % t)
        run("mount", "--bind", t, dst)

    def btrfs(self, m, dst):
        t = m["target"]
        if os.stat(t).st_ino != 256 or "ro" in m["options"].split(","):
            return False
        base = "%s/%s" % (t.rstrip("/"), SNAP)
        try:
            os.makedirs(base, mode=0o700, exist_ok=True)
            subs = [(t, dst)] + [(s, dst + s[len(t.rstrip("/")):]) for s in self.nested(t, m["fsroot"])]
            for i, (src, to) in enumerate(subs):
                snap = "%s/%s-%d" % (base, self.stamp, i)
                run("btrfs", "subvolume", "snapshot", "-r", src, snap)
                self.undo.append(lambda s=snap, b=base: (quiet("btrfs", "subvolume", "delete", s), os.path.isdir(b) and not os.listdir(b) and os.rmdir(b)))
                run("mount", "--bind", snap, to)
            self.p.log("%s: Schattenkopie erstellt%s." % (t, " (mit %d Untervolumes)" % (len(subs) - 1) if len(subs) > 1 else ""))
            return True
        except (Problem, OSError) as e:
            if os.path.ismount(dst):                     # halb fertig: lieber abbrechen als Lücken
                raise Problem("Die Schattenkopie von %s ist fehlgeschlagen: %s" % (t, e))
            self.p.log("%s: keine Schattenkopie möglich (%s)" % (t, clean(e)))
            return False

    def nested(self, top, fsroot):
        """Untervolumes unter top, die im Snapshot nur als leere Ordner erscheinen"""
        out = []
        prefix = fsroot.strip("/")
        prefix = prefix + "/" if prefix else ""
        mounted = {m["target"] for m in mounts()}
        todo = [top]
        while todo:
            for l in run("btrfs", "subvolume", "list", "-o", todo.pop()).splitlines():
                path = l.split(" path ", 1)[1]
                if path.startswith("<FS_TREE>/"):
                    path = path[10:]
                if not path.startswith(prefix):
                    continue
                full = top.rstrip("/") + "/" + path[len(prefix):]
                parts = full.split("/")
                if SNAP in parts or ".shadowcopy" in parts or full in mounted or not os.path.isdir(full) or os.stat(full).st_ino != 256:
                    continue
                if "ro=true" in run("btrfs", "property", "get", "-ts", full, "ro"):
                    continue                             # ältere Schattenkopien
                out.append(full)
                todo.append(full)
        return sorted(out, key=lambda x: x.count("/"))

    def thin(self, m, dst):
        if m["fsroot"] != "/" or not shutil.which("lvs"):
            return False
        f = subprocess.run(["lvs", "--noheadings", "--separator", " ", "-o", "vg_name,lv_name,pool_lv", m["source"]], capture_output=True, text=True).stdout.split()
        if len(f) < 3:
            return False
        name = "%s_bk_%s" % (f[1], self.stamp)
        try:
            run("lvcreate", "-q", "-s", "-n", name, "%s/%s" % (f[0], f[1]))
            self.undo.append(lambda: quiet("lvremove", "-q", "-y", "%s/%s" % (f[0], name)))
            run("lvchange", "-ay", "-K", "%s/%s" % (f[0], name))
            run("mount", "-t", m["fstype"], "-o", "ro,nouuid" if m["fstype"] == "xfs" else "ro", "/dev/%s/%s" % (f[0], name), dst)
            self.undo.append(lambda: quiet("umount", dst))
        except Problem as e:
            self.p.log("%s: keine Schattenkopie möglich (%s)" % (m["target"], clean(e)))
            return False
        self.p.log("%s: Schattenkopie erstellt." % m["target"])
        return True

    def system(self):
        for d in ("/proc", "/sys", "/dev", "/run"):
            if os.path.isdir(TREE + d):
                run("mount", "--rbind", d, TREE + d)
        os.makedirs(RUN + "/cache", exist_ok=True)
        run("mount", "--bind", CACHE, TREE + RUN + "/cache")

    def close(self):
        # Erst alles aushängen, dann die Schattenkopien löschen
        quiet("umount", "-R", "-l", TREE)
        for f in reversed(self.undo):
            f()
        self.undo = []


def sweep():
    """Reste eines abgebrochenen Laufs (Stromausfall)"""
    for m in mounts(("btrfs",)):
        d = m["target"].rstrip("/") + "/" + SNAP
        if os.path.isdir(d):
            for s in os.listdir(d):
                quiet("btrfs", "subvolume", "delete", d + "/" + s)
            if not os.listdir(d):
                os.rmdir(d)
    if shutil.which("lvs"):
        for l in subprocess.run(["lvs", "--noheadings", "--separator", "/", "-o", "vg_name,lv_name"], capture_output=True, text=True).stdout.split():
            if re.search(r"_bk_\d+$", l):
                quiet("lvremove", "-q", "-y", l)


# ---------------------------------------------------------------------------
# Automatische Systemwiederherstellung
# ---------------------------------------------------------------------------
RESCUE_SCRIPT = r"""#!/bin/bash
# ice2k-asr-restore -- läuft im Rettungssystem, von Relax-and-Recover gerufen,
# nachdem die Datenträger neu eingerichtet sind.
. /etc/ice2k/backup/asr.env
T=${TARGET_FS_ROOT:-/mnt/local}
export RESTIC_PASSWORD="$(cat "$KEYFILE")" RESTIC_CACHE_DIR="$T/.ice2k-asr" TMPDIR="$T/.ice2k-asr"
M=/tmp/ice2k-medium
mkdir -p "$M" "$RESTIC_CACHE_DIR"
OPT=()
attach() {
	case "$TYPE" in
	folder)
		mountpoint -q "$M" || mount $MOUNTARGS "$M" || return 1
		export RESTIC_REPOSITORY="$M$SUBDIR" ;;
	smb)
		mountpoint -q "$M" || mount -t cifs "$SHARE" "$M" -o "credentials=/etc/ice2k/backup/asr.smb,nobrl" || return 1
		export RESTIC_REPOSITORY="$M$SUBDIR" ;;
	sftp)
		export RESTIC_REPOSITORY="$URL"; OPT=(-o "sftp.command=$SFTP") ;;
	s3)
		export RESTIC_REPOSITORY="$URL" AWS_ACCESS_KEY_ID="$S3USER" AWS_SECRET_ACCESS_KEY="$(cat /etc/ice2k/backup/asr.secret)" ;;
	esac
	restic "${OPT[@]}" cat config >/dev/null
}
until attach; do
	echo
	echo "Das Sicherungsmedium ist nicht erreichbar: $LABEL"
	echo "Schließen Sie es an bzw. prüfen Sie das Netzwerk (ip addr)."
	read -r -p "Eingabetaste: erneut versuchen, a: abbrechen > " x || exit 1
	[ "$x" != a ] || exit 1
done
echo "Sicherungen dieses Computers:"
restic "${OPT[@]}" snapshots --host "$ASRHOST" --tag asr --compact
restic "${OPT[@]}" restore latest --host "$ASRHOST" --tag asr --target "$T" || exit 1
for d in proc sys dev run tmp var/tmp mnt media; do mkdir -p "$T/$d"; done
chmod 1777 "$T/tmp" "$T/var/tmp"
umount "$M" 2>/dev/null
rm -rf "$T/.ice2k-asr"
exit 0
"""


def shq(s):
    return "'" + s.replace("'", "'\\''") + "'"


def asr_media(p, job, m):
    """Startabbild bauen: Partitionen, LVM, Dateisysteme und Startladeprogramm richtet rear wieder ein"""
    if not shutil.which("rear"):
        raise Problem("Das Programm rear (Relax-and-Recover) fehlt. Installieren Sie es mit: sudo apt install rear")
    p.phase("Startabbild für die Systemwiederherstellung erstellen")
    host = os.uname().nodename.split(".")[0]
    env = dict(TYPE=m.type, KEYFILE="/etc/ice2k/backup/%s.key" % m.id, LABEL=m.name, ASRHOST=os.uname().nodename)
    copy, progs, exclude = ["/etc/ice2k/backup/asr.env", env["KEYFILE"], RESCUE], ["restic", "mountpoint"], []
    if m.type == "folder":
        mp = mount_of(m.location)
        if mp["fstype"] not in NETFS and same_disk(m.location):
            raise Problem("Das Sicherungsmedium liegt auf dem Datenträger des Systems. Bei der Wiederherstellung wird er neu eingerichtet, die Sicherung ginge dabei verloren.")
        sub = m.location[len(mp["target"].rstrip("/")):]
        env["SUBDIR"] = sub
        opts = [o for o in mp["options"].split(",") if re.match(r"(subvol|vers|sec|username|nfsvers)=", o)] if mp["fstype"] in NETFS + ("btrfs",) else []
        src = mp["source"] if mp["fstype"] in NETFS or not mp["uuid"] else "UUID=" + mp["uuid"]
        env["MOUNTARGS"] = "-t %s %s%s" % (mp["fstype"], "-o %s " % ",".join(opts) if opts else "", src)
        if mp["target"] != "/":
            exclude.append(mp["target"])
        if mp["fstype"].startswith("nfs"):
            progs.append("mount.nfs")
    elif m.type == "smb":
        user, dom = m.user, ""
        if "\\" in user:
            dom, user = user.split("\\", 1)
        write(ETC + "/asr.smb", "username=%s\npassword=%s\n%s" % (user, read("%s/%s.secret" % (ETC, m.id)).rstrip("\n"), "domain=%s\n" % dom if dom else ""))
        copy.append(ETC + "/asr.smb")
        parts = m.location.split("/")
        env["SHARE"], env["SUBDIR"] = "/".join(parts[:4]), "".join("/" + x for x in parts[4:])
        progs.append("mount.cifs")
    elif m.type == "sftp":
        host_, path = re.fullmatch(r"([^/]+)(/.*)", m.location).groups()
        h, _, port = host_.partition(":")
        env["URL"] = "sftp:%s@%s:%s" % (m.user, h, path)
        env["SFTP"] = "ssh -i %s/ssh_key -o BatchMode=yes -o UserKnownHostsFile=%s/known_hosts -p %s %s@%s -s sftp" % (ETC, ETC, port or "22", m.user, h)
        copy += [ETC + "/ssh_key", ETC + "/known_hosts"]
        progs.append("ssh")
    else:
        env["URL"], env["S3USER"] = "s3:" + m.location, m.user
        write(ETC + "/asr.secret", read("%s/%s.secret" % (ETC, m.id)))
        copy += [ETC + "/asr.secret", "/etc/ssl/certs/ca-certificates.crt"]
    write(ETC + "/asr.env", "".join("%s=%s\n" % (k, shq(v)) for k, v in env.items()))
    write(RESCUE, RESCUE_SCRIPT, 0o755)
    out = STATE + "/asr"
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out, mode=0o700)
    # Eine Kopie von /etc/rear mit unseren Angaben am Ende von local.conf, nur in
    # diesem Mount-Namensraum: So stehen sie im Startabbild ("rear recover"
    # genügt dort), und die Einstellungen des Servers bleiben unberührt.
    conf = RUN + "/rear"
    shutil.rmtree(conf, ignore_errors=True)
    shutil.copytree("/etc/rear", conf, symlinks=True)
    write(conf + "/local.conf", read("/etc/rear/local.conf") + "\n# Von ice2k (ntbackup)\n"
          "OUTPUT=ISO\nOUTPUT_URL=null\nISO_DIR=%s\nISO_PREFIX=%s\nISO_VOLID=ICE2K-ASR\nBACKUP=EXTERNAL\nEXTERNAL_BACKUP=true\nEXTERNAL_CHECK=true\nEXTERNAL_IGNORE_ERRORS=()\n"
          "EXTERNAL_RESTORE=%s\nCOPY_AS_IS+=( %s )\nREQUIRED_PROGS+=( %s )\nEXCLUDE_MOUNTPOINTS+=( %s )\nSSH_UNPROTECTED_PRIVATE_KEYS=yes\nSSH_FILES=no\n"
          # Diese ergänzte local.conf weicht absichtlich von der gesicherten ab
          "CHECK_CONFIG_FILES=( $( printf '%%s\\n' \"${CHECK_CONFIG_FILES[@]}\" | grep -v '^/etc/rear' ) )\n"
          "BACKUP_PROG_EXCLUDE+=( %s )\n" % (out, shq(host + "-asr"), shq(RESCUE), " ".join(map(shq, copy)), " ".join(progs), " ".join(map(shq, exclude)), shq(CACHE + "/*")))
    run("mount", "--bind", conf, "/etc/rear")
    global CHILD
    CHILD = subprocess.Popen(["rear", "mkrescue"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL, text=True, errors="replace")
    tail = []
    for l in CHILD.stdout:
        tail = (tail + [l.rstrip()])[-25:]
    CHILD.wait()
    quiet("umount", "-l", "/etc/rear")
    shutil.rmtree(conf, ignore_errors=True)
    iso = "%s/%s-asr.iso" % (out, host)
    if CHILD.returncode or not os.path.exists(iso):
        raise Problem("Das Startabbild konnte nicht erstellt werden.\n\n" + "\n".join(tail))
    os.chmod(iso, 0o600)
    if job.asr != out:
        if not os.path.isdir(job.asr):
            raise Problem("Der Ordner %s für das Startabbild ist nicht vorhanden." % job.asr)
        shutil.copyfile(iso, job.asr + "/" + os.path.basename(iso))
        os.chmod(job.asr + "/" + os.path.basename(iso), 0o600)
    p.log("Startabbild: %s/%s" % (job.asr, os.path.basename(iso)))


# ---------------------------------------------------------------------------
# Sichern und Wiederherstellen
# ---------------------------------------------------------------------------
def expand(items):
    inc, exc = [], []
    for i in items:
        if i == "@system":
            inc += [d for d in SYSTEM if os.path.exists(d)]
        elif i == "@mail":
            inc.append(MAIL)
        elif i.startswith("-"):
            exc.append(os.path.normpath(i[1:]))
        else:
            inc.append(os.path.normpath(i))
    return inc, exc


def glob_escape(p):
    return re.sub(r"([\\*?\[])", r"\\\1", p)


def backup(conf, job, p):
    m = conf.medium(job.medium)
    inc, exc = expand(job.items)
    real = []
    for i in inc:
        if os.path.lexists(i):
            if not any(below(i, o) for o in real if o != i):
                real = [o for o in real if not below(o, i)] + [i]
        else:
            p.error("%s ist nicht mehr vorhanden." % i)
    if not real:
        raise Problem("Von der Auswahl ist nichts mehr vorhanden.")
    p.log("Sicherungsmedium: %s" % m.name)
    p.log("Auswahl: " + ", ".join(job.items))
    repo, src = Repo(m), Source(p, job.shadow)
    try:
        repo.open()
        repo.call("cat", "config")                       # erreichbar? Dann erst lange arbeiten
        repo.call("unlock")
        if "@system" in job.items or job.asr:
            p.phase("Systemstatusdaten zusammenstellen")
            system_state(p)
            if not any(below(STAGE, r) for r in real):
                real.append(STAGE)
        if job.asr:
            asr_media(p, job, m)
        p.phase("Schattenkopien erstellen" if job.shadow else "Dateisysteme bereitstellen")
        src.build(real, m)
        src.system()
        env = dict(repo.env, RESTIC_CACHE_DIR=RUN + "/cache", TMPDIR=RUN + "/cache/tmp")
        write(RUN + "/pfade", "".join(r + "\0" for r in real))
        ex = [x if not x.startswith("/") or x.endswith("/*") else glob_escape(x) for x in NEVER] + [glob_escape(x) for x in exc]
        if m.type == "folder":
            ex.append(glob_escape(m.location))
        write(RUN + "/ausnahmen", "\n".join(ex).replace("$", "$$") + "\n")
        p.phase("Sichern")
        cmd = repo.cmd("backup", "--json", "--host", os.uname().nodename, "--tag", "job=" + job.id, "--tag", "name=" + re.sub("[,\\s]+", " ", job.name),
                       "--files-from-raw", RUN + "/pfade", "--exclude-file", RUN + "/ausnahmen")
        if job.asr:
            cmd += ["--tag", "asr"]
        cmd[0] = shutil.which(cmd[0]) or cmd[0]
        rc, s = watch(p, cmd, env, chroot=True)
        p.d.update(files=s.get("total_files_processed", 0), bytes=s.get("total_bytes_processed", 0))
        p.log("Dateien: %d, davon neu %d, geändert %d" % (p.d["files"], s.get("files_new", 0), s.get("files_changed", 0)))
        p.log("Verarbeitet: %s, neu auf dem Medium: %s" % (size(p.d["bytes"]), size(s.get("data_added_packed", s.get("data_added", 0)))))
        src.close()
        if any(job.keep) and job.id != "einmalig":
            p.phase("Alte Sicherungen entfernen")
            repo.call("forget", "--host", os.uname().nodename, "--tag", "job=" + job.id, "--group-by", "host", "--prune",
                      *[x for k, n in zip(("daily", "weekly", "monthly"), job.keep) if n for x in ("--keep-" + k, str(n))])
        if job.verify:
            p.phase("Daten überprüfen")
            repo.call("check", "--read-data-subset=5%")
        return s.get("snapshot_id", "")[:8], s
    finally:
        src.close()
        repo.close()
        shutil.rmtree(STAGE, ignore_errors=True)


def size(b):
    for u in ("Byte", "KB", "MB", "GB"):
        if b < 1024 or u == "GB":
            return ("%d %s" if u == "Byte" else "%.1f %s") % (b, u) if u == "Byte" else ("%.1f" % b).replace(".", ",") + " " + u
        b /= 1024.0


def version():
    v = re.search(r"restic (\d+)\.(\d+)", run(RESTIC, "version"))
    return (int(v.group(1)), int(v.group(2))) if v else (0, 0)


def restore(conf, medium, snap, target, how, paths, p):
    if not re.fullmatch(r"[0-9a-f]{8,64}", snap):
        raise Problem("Ungültige Sicherung.")
    if not paths:
        raise Problem("Es ist nichts zum Wiederherstellen ausgewählt.")
    if target == "-":
        target = "/"
        for x in paths:
            if x in KEEP or below(x, "/var/lib/samba"):
                raise Problem("%s lässt sich nicht im laufenden Betrieb am ursprünglichen Ort ersetzen. Stellen Sie es in einem anderen Ordner wieder her, oder verwenden Sie die Automatische Systemwiederherstellung." % x)
    else:
        target = os.path.normpath(target)
        if not target.startswith("/") or target == "/":
            raise Problem("Geben Sie den vollständigen Pfad eines Ordners an.")
        os.makedirs(target, mode=0o700, exist_ok=True)
    args = ["restore", snap, "--json", "--target", target]
    if version() >= (0, 17):
        args += ["--overwrite", {"never": "never", "newer": "if-newer", "always": "always"}[how]]
    elif how != "always":
        raise Problem("Vorhandene Dateien auszulassen geht erst ab restic 0.17. Stellen Sie in einem anderen Ordner wieder her.")
    for x in paths:
        args += ["--include", glob_escape(x)]
    m = conf.medium(medium)
    p.log("Sicherungsmedium: %s, Sicherung %s" % (m.name, snap))
    p.log("Auswahl: " + ", ".join(paths))
    p.log("Ziel: " + ("ursprünglicher Ort" if target == "/" else target))
    # Übergeordnete Ordner fasst restic mit an; ihre Rechte bleiben, wie sie sind
    up = {}
    for x in paths:
        d = os.path.dirname(x)
        while d not in up:
            q = target.rstrip("/") + d
            up[d] = os.lstat(q) if os.path.isdir(q) and not os.path.islink(q) else None
            d = os.path.dirname(d)
    repo = Repo(m)
    try:
        repo.open()
        p.phase("Wiederherstellen")
        rc, s = watch(p, repo.cmd(*args), repo.env)
        p.d.update(files=s.get("files_restored", p.d["files"]), bytes=s.get("bytes_restored", p.d["bytes"]))
        if not s.get("total_files", 0):
            raise Problem("In der Sicherung wurde nichts davon gefunden.")
        p.log("Dateien und Ordner: %d, %s" % (p.d["files"], size(p.d["bytes"])))
    finally:
        repo.close()
        for d, st in up.items():
            if st:
                q = target.rstrip("/") + d
                now = os.lstat(q)
                if (now.st_uid, now.st_gid) != (st.st_uid, st.st_gid):
                    os.chown(q, st.st_uid, st.st_gid)
                if now.st_mode != st.st_mode:
                    os.chmod(q, stat.S_IMODE(st.st_mode))


# ---------------------------------------------------------------------------
# Forest/domain recovery: restore an authenticated native Samba archive from a
# restic snapshot into a new private directory, NEVER the live Samba paths.
# ---------------------------------------------------------------------------
def ad_archive_name(name):
    return bool(re.fullmatch(r"samba-backup-[A-Za-z0-9._+:-]+\.tar\.bz2", name))


def ad_archives(repo, snap):
    if not re.fullmatch(r"[0-9a-f]{8,64}", snap):
        raise Problem("Ungültige Sicherung.")
    snapshots = json.loads(repo.call("snapshots", "--json", snap))
    if len(snapshots) != 1 or not re.fullmatch(r"[0-9a-f]{64}", snapshots[0].get("id", "")):
        raise Problem("Sicherung nicht eindeutig.")
    full = snapshots[0]["id"]
    entries = []
    for line in repo.call("ls", "--json", full, AD_ARCHIVE_DIR).splitlines():
        n = json.loads(line)
        if n.get("struct_type", n.get("message_type")) != "node" or n.get("type") != "file":
            continue
        path, name = n.get("path", ""), n.get("name", "")
        if path == AD_ARCHIVE_DIR + "/" + name and ad_archive_name(name) and n.get("size", 0) > 0:
            entries.append(n)
    return full, entries


def ad_parameters(name, address):
    if not re.fullmatch(r"[A-Za-z][A-Za-z0-9-]{0,13}[A-Za-z0-9]|[A-Za-z]", name):
        raise Problem("Neuer DC-Name: 1–15 ASCII-Zeichen, beginnt mit Buchstaben, endet nicht mit Bindestrich.")
    try:
        addr = ipaddress.IPv4Address(address)
    except ValueError as e:
        raise Problem("Geben Sie die geplante IPv4-Adresse des neuen DC ein.") from e
    if addr.is_unspecified or addr.is_loopback or addr.is_multicast or addr.is_link_local or addr.is_reserved:
        raise Problem("Benötigt wird eine IPv4-Unicast-Adresse des neuen DC.")
    return name.upper(), str(addr)


def ad_clean_host():
    for tool in ("samba-tool", "testparm", "pgrep"):
        if not shutil.which(tool):
            raise Problem("Benötigtes Programm fehlt: %s. Bereiten Sie zuerst einen getrennten Samba-Wiederherstellungsserver vor." % tool)
    # Refuse even a stopped configured DC/member, or a running file server.
    role = run("testparm", "-s", "--parameter-name=server role").strip().lower()
    if role != "standalone server":
        raise Problem("Zielserver ist kein unkonfigurierter Standalone-Server. Kein Eingriff in bestehende Domänen.")
    if any(quiet("pgrep", "-x", proc) for proc in ("samba", "smbd", "nmbd", "winbindd")):
        raise Problem("Samba-Dienste laufen auf dem Zielserver. Verwenden Sie einen isolierten, gestoppten Wiederherstellungsserver.")
    if systemd() and quiet("systemctl", "is-active", "--quiet", "samba-ad-dc", "smbd", "nmbd", "winbind"):
        raise Problem("Samba-Dienste sind aktiv.")
    for path in ("/var/lib/samba/private/sam.ldb", "/var/lib/samba/private/secrets.ldb"):
        if os.path.lexists(path):
            raise Problem("Vorhandene Samba-AD-Daten erkannt. Kein Eingriff in diesen Server.")


def ad_secure_base():
    os.makedirs(AD_RECOVERY, mode=0o700, exist_ok=True)
    st = os.lstat(AD_RECOVERY)
    if not stat.S_ISDIR(st.st_mode) or st.st_uid != 0 or stat.S_IMODE(st.st_mode) != 0o700:
        raise Problem("Zielordner muss root gehören und Modus 0700 haben.")
    if os.path.realpath(AD_RECOVERY) != AD_RECOVERY:
        raise Problem("Zielordner darf nicht über symbolische Links erreicht werden.")
    return AD_RECOVERY


def ad_verify_tar(path, free_bytes):
    # The outer archive is supplied by our authenticated backup repo. Do not
    # permit paths or special entries that could escape Samba's extraction.
    files, count, size = set(), 0, 0
    try:
        with tarfile.open(path, "r:bz2") as tar:
            for m in tar:
                n = pathlib.PurePosixPath(m.name)
                if n.is_absolute() or ".." in n.parts or not (m.isfile() or m.isdir()):
                    raise Problem("Archiv enthält unsicheren Pfad oder Spezialdatei; Wiederherstellung abgebrochen.")
                count += 1
                size += m.size
                if count > 1000000 or size * 2 > free_bytes:
                    raise Problem("Archiv zu groß für den Zielordner.")
                if m.isfile():
                    files.add(n.name)
    except (tarfile.TarError, EOFError) as e:
        raise Problem("Ungültiges Samba-Backup-Archiv.") from e
    if not {"sam.ldb", "smb.conf"} <= files:
        raise Problem("Kein vollständiges Samba-AD-Backup (sam.ldb/smb.conf fehlen).")


def ad_command(args, env=None, output=None):
    global CHILD
    try:
        CHILD = subprocess.Popen(args, env=env, stdin=subprocess.DEVNULL,
                                 stdout=output if output is not None else subprocess.PIPE,
                                 stderr=subprocess.PIPE)
        CHILD.communicate()
        if CHILD.returncode:
            raise Problem("%s fehlgeschlagen (Exit %d). Keine Live-Konfiguration geändert." % (args[0], CHILD.returncode))
    finally:
        if CHILD and CHILD.poll() is None:
            CHILD.terminate()
            try:
                CHILD.wait(timeout=10)
            except subprocess.TimeoutExpired:
                CHILD.kill()
                CHILD.wait()
        CHILD = None


def ad_restore(conf, medium, snap, archive, name, address, p):
    if not re.fullmatch(r"[0-9a-f]{64}", snap) or not ad_archive_name(archive):
        raise Problem("Ungültige Sicherung oder Archivname.")
    name, address = ad_parameters(name, address)
    ad_clean_host()
    base = ad_secure_base()
    target = tempfile.mkdtemp(prefix=name + "-", dir=base)
    p.log("Neuer DC: %s (%s); isolierter Zielordner: %s" % (name, address, target))
    p.log("Kein Samba-Dienst wird gestartet; alte DCs dürfen nicht mit der wiederhergestellten Domäne verbunden werden.")
    try:
        with tempfile.TemporaryDirectory(prefix=".archive-", dir=base) as tmp:
            repo = Repo(conf.medium(medium))
            try:
                repo.open()
                full, entries = ad_archives(repo, snap)
                found = next((e for e in entries if e["name"] == archive), None)
                if full != snap or not found:
                    raise Problem("Das ausgewählte Archiv wurde nicht mehr gefunden.")
                if found["size"] * 3 > shutil.disk_usage(base).free:
                    raise Problem("Nicht genug freier Platz für Sicherung und Wiederherstellung.")
                p.phase("AD-Archiv aus verschlüsseltem Sicherungsmedium lesen")
                tarpath = tmp + "/backup.tar.bz2"
                with open(tarpath, "xb") as file:
                    os.fchmod(file.fileno(), 0o600)
                    ad_command(repo.cmd("dump", snap, found["path"]), repo.env, file)
                if os.path.getsize(tarpath) != found["size"]:
                    raise Problem("Archivgröße stimmt nicht mit Sicherung überein.")
            finally:
                repo.close()
            p.phase("AD-Archiv prüfen")
            ad_verify_tar(tarpath, shutil.disk_usage(base).free)
            ad_clean_host()
            p.phase("Native Samba-Domänenwiederherstellung")
            ad_command(["samba-tool", "domain", "backup", "restore", "--backup-file=" + tarpath,
                        "--targetdir=" + target, "--newservername=" + name, "--host-ip=" + address])
        cfg = target + "/etc/smb.conf"
        sam = target + "/private/sam.ldb"
        if not all(os.path.isfile(f) and os.path.realpath(f).startswith(target + "/") for f in (cfg, sam)):
            raise Problem("Samba hat keine erkennbare DC-Konfiguration im Zielordner erzeugt.")
        p.phase("Wiederhergestellte Konfiguration prüfen")
        role = run("testparm", "-s", "--parameter-name=server role", cfg).strip().lower()
        if role != "active directory domain controller":
            raise Problem("Wiederhergestellte Konfiguration ist kein DC.")
        for key in ("private dir", "state directory"):
            value = run("testparm", "-s", "--parameter-name=" + key, cfg).strip()
            if not os.path.realpath(value).startswith(target + "/"):
                raise Problem("Wiederhergestellte Pfade liegen außerhalb des Zielordners; nicht starten.")
        p.log("Wiederherstellung erstellt: " + cfg)
        p.log("Nur Offline-Wiederherstellung; DNS, SYSVOL, Replikationszustand und Anmeldung auf isoliertem Testnetz prüfen. Keine automatische Produktivumschaltung.")
        p.d.update(files=1, total_files=1, bytes=found["size"])
    except BaseException:
        p.log("Unvollständige oder ungeprüfte Wiederherstellung bleibt gesperrt im Zielordner. Nicht als Produktiv-DC verwenden.")
        raise


# ---------------------------------------------------------------------------
def mail(conf, subject, text):
    o = conf.options
    if not o.get("mail"):
        return
    e = EmailMessage()
    e["Subject"], e["To"], e["From"] = subject, o["mail"], o.get("from") or "root@" + os.uname().nodename
    e.set_content(text)
    if o.get("server"):
        with smtplib.SMTP(o["server"], timeout=20) as s:
            s.send_message(e)
    else:
        run("sendmail", "-t", "-i", data=e.as_string())


def guarded(conf, p, work, job=None):
    """Einen Vorgang ausführen, Ergebnis festhalten und bei Fehlern melden"""
    err, snap, s = "", "", {}
    try:
        snap, s = work() or ("", {})
        result = "warn" if p.d["errors"] else "ok"
    except Stopped:
        result = "stop"
    except Exception as e:                               # auch Unerwartetes gehört in den Bericht
        result, err = "fail", str(e) if isinstance(e, (Problem, OSError)) else "%s: %s" % (type(e).__name__, e)
        p.log("FEHLER: " + err)
        p.d["current"] = ""
    p.end(result)
    if job:
        h = load("verlauf.json")
        h[job.id] = dict(time=p.d["started"], end=p.d["finished"], result=result, files=p.d["files"], bytes=p.d["bytes"],
                         added=s.get("data_added_packed", s.get("data_added", 0)), snapshot=snap, report=p.path, error=clean(err)[:400])
        if snap:
            h[job.id]["good"] = p.d["started"]
        write(STATE + "/verlauf.json", json.dumps(h))
    what = "%s \"%s\": %s" % (p.d["what"], p.d["name"], p.d["phase"])
    syslog.openlog("ice2k-backup")
    syslog.syslog(syslog.LOG_INFO if result == "ok" else syslog.LOG_WARNING if result in ("warn", "stop") else syslog.LOG_ERR, what + (". " + clean(err) if err else ""))
    if result in ("warn", "fail"):
        try:
            mail(conf, "Sicherung auf %s: %s" % (os.uname().nodename, p.d["phase"]), what + "\n\n" + read(p.path))
        except (Problem, OSError, smtplib.SMTPException) as e:
            syslog.syslog(syslog.LOG_WARNING, "E-Mail-Benachrichtigung fehlgeschlagen: %s" % clean(e))
    return result


def lock(wait=False):
    os.makedirs(RUN, mode=0o700, exist_ok=True)
    f = open(RUN + "/lock", "w")
    try:
        fcntl.flock(f, fcntl.LOCK_EX | (0 if wait else fcntl.LOCK_NB))
    except OSError:
        raise Problem("Es läuft bereits ein Sicherungs- oder Wiederherstellungsvorgang.")
    return f


def busy():
    try:
        lock().close()
        return False
    except Problem:
        return True


def me():
    return sys.orig_argv[sys.orig_argv.index("-c") + 1] if "-c" in sys.orig_argv else read(__file__)


def private(args):
    """Sich selbst in einem eigenen Mount-Namensraum neu starten"""
    if os.environ.get("ICE2K_BACKUP_NS"):
        return
    os.environ["ICE2K_BACKUP_NS"] = "1"
    os.execvp("unshare", ["unshare", "-m", "--propagation", "private", "/usr/bin/python3"] + (["-c", me()] if "-c" in sys.orig_argv else [os.path.abspath(__file__)]) + args)


def install(conf):
    write(SELF, me(), 0o755)
    write(UNITS + "/ice2k-backup@.service", "[Unit]\nDescription=Sicherung (%%i)\nAfter=network-online.target local-fs.target\nWants=network-online.target\n\n"
          "[Service]\nType=oneshot\nExecStart=/usr/bin/python3 %s run %%i\nNice=10\nIOSchedulingClass=idle\nTimeoutStopSec=5min\n" % SELF, 0o644)
    want = {}
    for j in conf.jobs:
        if j.days & 127:
            d = ",".join(n for i, n in enumerate(("Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun")) if j.days >> i & 1)
            want["ice2k-backup@%s.timer" % j.id] = ("[Unit]\nDescription=Zeitplan der Sicherung %s\n\n[Timer]\nOnCalendar=%s *-*-* %02d:%02d:00\nPersistent=true\nAccuracySec=1s\n\n"
                                                    "[Install]\nWantedBy=timers.target\n" % (clean(j.name), d, j.hour, j.minute))
    old = [f for f in os.listdir(UNITS) if re.fullmatch(r"ice2k-backup@.+\.timer", f)]
    for f in old:
        if f not in want:
            if systemd():
                quiet("systemctl", "disable", "-q", "--now", f)
            os.unlink(UNITS + "/" + f)
    changed = []
    for f, t in want.items():
        if read(UNITS + "/" + f) != t:
            write(UNITS + "/" + f, t, 0o644)
            changed.append(f)
    if systemd():
        run("systemctl", "daemon-reload")
        for f in changed:
            run("systemctl", "enable", "-q", f)
            run("systemctl", "restart", f)


def launch(*args, unit=None):
    """Im Hintergrund starten; läuft weiter, wenn das Fenster zugeht"""
    if busy():
        raise Problem("Es läuft bereits ein Sicherungs- oder Wiederherstellungsvorgang.")
    os.makedirs(RUN, mode=0o700, exist_ok=True)
    write(RUN + "/status.json", json.dumps(dict(phase="Vorbereitung", started=int(time.time()), finished=0, result="", name="", what="")))
    if systemd():
        if unit:
            run("systemctl", "reset-failed", unit, ok=(0, 1))
            run("systemctl", "start", "--no-block", unit)
        else:
            run("systemd-run", "-q", "--collect", "--unit=ice2k-restore", "/usr/bin/python3", SELF, *args)
    else:
        subprocess.Popen(["/usr/bin/python3", SELF, *args], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)


def listing(path):
    try:
        names = sorted(os.listdir(path), key=str.lower)
    except OSError as e:
        raise Problem("%s: %s" % (path, e.strerror))
    out = []
    for n in names:
        if "\t" in n or "\n" in n or "|" in n or (path == "/" and n in ("proc", "sys", "dev", "run", "lost+found")):
            continue
        try:
            s = os.lstat(os.path.join(path, n))
        except OSError:
            continue
        out.append("%s\t%s\t%d\t%d" % ("D" if stat.S_ISDIR(s.st_mode) else "F", n, 0 if stat.S_ISDIR(s.st_mode) else s.st_size, s.st_mtime))
    return sorted(out, key=lambda x: x[0] != "D")


def when(t):
    """Zeitangabe von restic (mit Zeitzone und Nanosekunden) als Unix-Zeit"""
    if not t:
        return 0
    z = re.search(r"([+-])(\d\d):(\d\d)$", t)
    off = (1 if z.group(1) == "+" else -1) * (int(z.group(2)) * 3600 + int(z.group(3)) * 60) if z else 0
    return calendar.timegm(time.strptime(t[:19], "%Y-%m-%dT%H:%M:%S")) - off


def with_repo(conf, i):
    return Repo(conf.medium(i)).open()


def main(args):
    sys.stdout.reconfigure(errors="surrogateescape")
    cmd = args[0] if args else ""
    if cmd in ("connect", "snapshots", "browse", "delete", "run", "restore", "ad-archives", "adrestore"):
        private(args)
    text = read(CONF)
    conf = Config(text)
    if cmd == "state":
        print(conf.text(), end="")
        for i, h in load("verlauf.json").items():
            print("\t".join(map(str, ("H", i, h["time"], h["end"], h["result"], h["files"], h["bytes"], h["added"], h["report"], h["error"], h.get("good", 0)))))
        for name, on in (("restic", shutil.which(RESTIC)), ("rear", shutil.which("rear")), ("dc", is_dc()), ("mail", os.path.isdir(MAIL)), ("busy", busy()),
                         ("overwrite", shutil.which(RESTIC) and version() >= (0, 17))):
            print("P\t%s\t%d" % (name, bool(on)))
        print("P\thost\t" + os.uname().nodename)
        d = STATE + "/berichte"
        for f in sorted(os.listdir(d), reverse=True)[:50] if os.path.isdir(d) else []:
            print("L\t%s/%s" % (d, f))
    elif cmd == "status":
        try:
            d = json.loads(read(RUN + "/status.json") or "{}")
        except ValueError:
            d = {}
        if d and not d.get("finished") and not busy() and time.time() - d.get("started", 0) > 20:
            d.update(finished=int(time.time()), result="fail", phase="Fehlgeschlagen")     # Prozess ist weg
        for k, v in d.items():
            print("%s\t%s" % (k, clean(v)))
    elif cmd == "cancel":
        d = json.loads(read(RUN + "/status.json") or "{}")
        if d.get("pid") and busy():
            os.kill(d["pid"], signal.SIGTERM)
    elif cmd == "ls":
        print("\n".join(listing(args[1])))
    elif cmd == "log":
        f = os.path.normpath(args[1])
        if not below(f, STATE + "/berichte"):
            raise Problem("Kein Bericht der Sicherung.")
        print(read(f), end="")
    elif cmd == "key":
        conf.medium(args[1])
        print(read("%s/%s.key" % (ETC, args[1])).strip())
    elif cmd == "sshkey":
        print(sshkey())
    elif cmd == "connect":
        connect(conf, sys.stdin.read())
    elif cmd == "forget-medium":
        m = conf.medium(args[1])
        for j in conf.jobs:
            if j.medium == m.id:
                raise Problem("Der Auftrag \"%s\" verwendet dieses Medium noch." % j.name)
        conf.media.remove(m)
        write(CONF, conf.text())
        for e in ("key", "secret"):
            if os.path.exists("%s/%s.%s" % (ETC, m.id, e)):
                os.unlink("%s/%s.%s" % (ETC, m.id, e))
    elif cmd == "apply":
        new = Config(sys.stdin.read())
        new.media = conf.media                           # Medien ändert nur connect
        ids = {j.id for j in new.jobs}
        if len(ids) != len(new.jobs):
            raise Problem("Zwei Aufträge haben dieselbe Kennung.")
        for j in new.jobs:
            new.medium(j.medium)
        write(CONF, new.text())
        install(new)
        h = load("verlauf.json")
        if set(h) - ids - {"einmalig"}:
            write(STATE + "/verlauf.json", json.dumps({k: v for k, v in h.items() if k in ids or k == "einmalig"}))
    elif cmd == "start":
        if args[1] not in [j.id for j in conf.jobs]:
            raise Problem("Den Auftrag gibt es nicht mehr.")
        install(conf)
        launch("run", args[1], unit="ice2k-backup@%s.service" % args[1])
    elif cmd == "startonce":
        t = sys.stdin.read()
        one = Config(t)
        conf.medium(one.jobs[0].medium)
        write(STATE + "/einmalig.conf", t)
        install(conf)
        launch("run", "einmalig", unit="ice2k-backup@einmalig.service")
    elif cmd == "startrestore":
        write(STATE + "/wiederherstellen.txt", sys.stdin.read())
        install(conf)
        launch("restore", *args[1:5])
    elif cmd == "ad-archives" and len(args) == 3:
        repo = with_repo(conf, args[1])
        try:
            full, entries = ad_archives(repo, args[2])
            print(full)
            for e in entries:
                print("F\t%s\t%d\t%d" % (e["name"], e["size"], when(e.get("mtime", ""))))
        finally:
            repo.close()
    elif cmd == "startadrestore" and len(args) == 7 and args[6] == "ISOLATED":
        ad_parameters(args[4], args[5])
        ad_clean_host()
        if not re.fullmatch(r"[0-9a-f]{64}", args[2]) or not ad_archive_name(args[3]):
            raise Problem("Ungültige Sicherung oder Archivname.")
        write(SELF, me(), 0o755)
        launch("adrestore", *args[1:6])
    elif cmd in ("run", "restore", "adrestore"):
        signal.signal(signal.SIGTERM, stop)
        signal.signal(signal.SIGINT, stop)
        if cmd == "run":
            jobs = {j.id: j for j in conf.jobs + (Config(read(STATE + "/einmalig.conf")).jobs if args[1] == "einmalig" else [])}
            if args[1] not in jobs:
                raise Problem("Den Auftrag gibt es nicht mehr.")
            job = jobs[args[1]]
            l = lock(True)                               # geplante Aufträge warten aufeinander
            sweep()
            p = Progress("Automatische Systemwiederherstellung" if job.asr else "Sicherung", job.name)
            r = guarded(conf, p, lambda: backup(conf, job, p), job)
        elif cmd == "adrestore":
            l = lock()
            p = Progress("Active Directory wiederherstellen", conf.medium(args[1]).name)
            r = guarded(conf, p, lambda: ad_restore(conf, *args[1:6], p))
        else:
            l = lock()
            paths = [x for x in read(STATE + "/wiederherstellen.txt").split("\n") if x]
            p = Progress("Wiederherstellung", conf.medium(args[1]).name)
            r = guarded(conf, p, lambda: restore(conf, args[1], args[2], args[3], args[4], paths, p))
        l.close()
        sys.exit(0 if r in ("ok", "warn") else 1)
    elif cmd == "snapshots":
        r = with_repo(conf, args[1])
        try:
            for s in sorted(json.loads(r.call("snapshots", "--json", "--no-lock")) or [], key=lambda s: s["time"], reverse=True):
                tags = s.get("tags") or []
                name = [t[5:] for t in tags if t.startswith("name=")]
                sm = s.get("summary") or {}
                print("\t".join(map(str, ("S", s["short_id"], when(s["time"]), s["hostname"], name[0] if name else ", ".join(tags), int("asr" in tags),
                                          sm.get("total_bytes_processed", -1), "|".join(s["paths"])))))
        finally:
            r.close()
    elif cmd == "browse":
        r = with_repo(conf, args[1])
        try:
            top = args[3]
            for l in r.call("ls", "--json", "--no-lock", args[2], top).splitlines():
                n = json.loads(l)
                if n.get("struct_type", n.get("message_type")) != "node" or os.path.dirname(n["path"]) != top or n["path"] == top:
                    continue
                print("%s\t%s\t%d\t%d" % ("D" if n["type"] == "dir" else "F", clean(n["name"]), n.get("size", 0), when(n.get("mtime", ""))))
        finally:
            r.close()
    elif cmd == "delete":
        if not re.fullmatch(r"[0-9a-f]{8,64}", args[2]):
            raise Problem("Ungültige Sicherung.")
        r = with_repo(conf, args[1])
        try:
            r.call("forget", args[2], "--prune")
        finally:
            r.close()
    else:
        print("ice2k-backup state|apply|connect|run|...", file=sys.stderr)
        sys.exit(2)


if __name__ == "__main__":
    try:
        main(sys.argv[1:])
    except BrokenPipeError:
        os._exit(0)
    except (Problem, OSError, subprocess.SubprocessError) as e:
        print(e, file=sys.stderr)
        sys.exit(1)
