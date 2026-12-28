#!/usr/bin/python3
# ice2k-fsrm -- Dienstteil des Ressourcen-Managers für Dateiserver
#
# Von ice2k (fsrm) angelegt; Änderungen gehen beim nächsten Speichern dort
# verloren. Nur Standardbibliothek, damit auch ein anderer Server ohne
# weitere Pakete verwaltet werden kann.
#
#   state                 Einstellungen, Belegung, Freigaben, Berichte
#   apply                 neue Einstellungen von der Standardeingabe übernehmen
#   run                   messen, melden, prüfen, fällige Berichte (Timer)
#   check ORDNER          geht dort eine harte Grenze?
#   matches ORDNER MUSTER...   vorhandene Dateien, auf die die Muster passen
#   report AUFTRAG        Bericht jetzt erstellen, gibt den Dateinamen aus
#   testmail
import collections, fcntl, fnmatch, heapq, html, json, os, pwd, re, shutil, smtplib, stat, subprocess, sys, syslog, time
from email.message import EmailMessage

ROOT = os.environ.get("ICE2K_FSRM_ROOT", "")            # nur für Tests
CONF = ROOT + "/etc/ice2k/fsrm.conf"
STATE = ROOT + "/var/lib/ice2k/fsrm"
UNITS = ROOT + "/etc/systemd/system"
SELF = ROOT + "/usr/local/lib/ice2k/ice2k-fsrm"
SMB = ROOT + "/etc/samba/smb.conf"
SKIP = {".shadowcopy", ".snapshots"}                    # Snapshots zählen nicht doppelt
MARK = "# ice2k-fsrm, vorher: "
ROWS = 1000

os.environ["LC_ALL"] = "C.UTF-8"
os.environ["PATH"] = "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin"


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


def write(path, text, mode=0o644):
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


# ---------------------------------------------------------------------------
# Einstellungen (Format siehe fsrmcore.h)
# ---------------------------------------------------------------------------
class Config:
    def __init__(self, text):
        self.options, self.groups, self.templates = {}, {}, {}
        self.quotas, self.autos, self.screens, self.reports = [], [], [], []
        for n, line in enumerate(text.splitlines(), 1):
            f = line.split("\t")
            try:
                if f[0] == "O":
                    self.options[f[1]] = f[2]
                elif f[0] == "G":
                    self.groups[f[1]] = [p for p in f[2].split("/") if p]
                elif f[0] == "T":
                    self.templates[f[1]] = (int(f[2]), f[3] == "1", thresholds(f[4]))
                elif f[0] == "Q":
                    self.quotas.append(dict(path=folder(f[1]), limit=int(f[2]), hard=f[3] == "1", marks=thresholds(f[4]), auto=""))
                elif f[0] == "A":
                    self.autos.append((folder(f[1]), f[2]))
                elif f[0] == "F":
                    self.screens.append(dict(path=folder(f[1]), active=f[2] == "1", groups=[g for g in f[3].split("/") if g], notify=f[4]))
                elif f[0] == "R":
                    self.reports.append(dict(name=f[1], paths=[folder(p) for p in f[2].split("|") if p], kinds=f[3].split(","), days=int(f[4]),
                                             hour=int(f[5]), minute=int(f[6]), big=int(f[7]), old=int(f[8]), recent=int(f[9]),
                                             groups=[g for g in f[10].split("/") if g], mail=f[11] == "1"))
            except (IndexError, ValueError):
                raise Problem("Zeile %d der Einstellungen ist ungültig." % n)

    def patterns(self, groups):
        out = []
        for g in groups:
            out += [p for p in self.groups.get(g, []) if p not in out]
        return out

    def busy(self):
        return bool(self.quotas or self.autos or self.screens or self.reports)


def folder(p):
    if not p.startswith("/"):
        raise ValueError
    return os.path.normpath(p) if p.strip("/") else "/"


def thresholds(s):
    return [(int(x.split(":")[0]), x.split(":")[1]) for x in s.split(",") if x]


def load_state():
    try:
        return json.loads(read(STATE + "/state.json") or "{}")
    except ValueError:
        return {}


def save_state(st):
    write(STATE + "/state.json", json.dumps(st), 0o600)


# ---------------------------------------------------------------------------
# Kontingente
# ---------------------------------------------------------------------------
def mount_of(path):
    f = run("findmnt", "-P", "-n", "-v", "-o", "TARGET,FSTYPE,OPTIONS", "-T", path).strip().splitlines()[-1]
    d = dict(re.findall(r'(\w+)="([^"]*)"', f))
    d["TARGET"] = re.sub(r"\\x([0-9a-f]{2})", lambda m: chr(int(m.group(1), 16)), d["TARGET"])
    return d["TARGET"], d["FSTYPE"], d["OPTIONS"].split(",")


def capability(path):
    """(Art, Grund): btrfs, empty (wird Untervolume), project oder leer"""
    if not os.path.isdir(path):
        return "", "Der Ordner ist nicht vorhanden."
    mnt, fs, opts = mount_of(path)
    if fs == "btrfs":
        if not shutil.which("btrfs"):
            return "", "Auf dem Server fehlt das Paket btrfs-progs."
        if os.stat(path).st_ino == 256:
            return "btrfs", ""
        if not os.path.ismount(path) and not os.listdir(path):
            return "empty", ""
        return "", "Auf btrfs gilt eine harte Grenze nur für ein eigenes Untervolume. Dieser Ordner ist keines und enthält bereits Dateien."
    if fs in ("ext4", "xfs"):
        if "prjquota" not in opts and "pquota" not in opts:
            return "", "Das Volume %s ist ohne Projektkontingente (prjquota) eingehängt." % mnt
        if not shutil.which("setquota"):
            return "", "Auf dem Server fehlt das Paket quota."
        if path == mnt:
            return "", "Für ein ganzes Volume gibt es hier keine harte Grenze."
        return "project", ""
    return "", "Das Dateisystem %s kennt keine Kontingente für Ordner." % fs


def to_subvolume(path):
    st = os.lstat(path)
    attrs = [(a, os.getxattr(path, a)) for a in os.listxattr(path)]
    os.rmdir(path)                                       # scheitert, wenn inzwischen etwas darin liegt
    try:
        run("btrfs", "subvolume", "create", path)
    except Problem:
        os.mkdir(path)
        raise
    finally:
        os.chown(path, st.st_uid, st.st_gid)
        os.chmod(path, stat.S_IMODE(st.st_mode))
        for a, v in attrs:
            try:
                os.setxattr(path, a, v)
            except OSError:
                pass


def project_id(path):
    try:
        return int(run("lsattr", "-pd", path).split()[0])
    except (Problem, ValueError, IndexError):
        return 0


def set_hard(q, st):
    path, limit = q["path"], q["limit"]
    kind, why = capability(path)
    if kind == "empty" and not q["auto"]:
        to_subvolume(path)
        kind = "btrfs"
    if kind == "btrfs":
        try:
            run("btrfs", "qgroup", "show", path)
        except Problem:
            run("btrfs", "quota", "enable", path)
        run("btrfs", "qgroup", "limit", str(limit), path)
        return dict(kind="btrfs", limit=limit)
    if kind == "project":
        ids = st.setdefault("ids", {})
        used = set(ids.values())
        pid = ids.get(path) or next(i for i in range(420000, 430000) if i not in used)
        ids[path] = pid
        if project_id(path) != pid:
            run("chattr", "-R", "-f", "-p", str(pid), "+P", path)
        run("setquota", "-P", str(pid), "0", str(max(1, limit // 1024)), "0", "0", mount_of(path)[0])
        return dict(kind="project", limit=limit, id=pid)
    raise Problem(why or "Der Ordner ist kein Untervolume.")


def lift(path, a):
    if not os.path.isdir(path):
        return
    if a["kind"] == "btrfs":
        run("btrfs", "qgroup", "limit", "none", path)
    else:
        run("setquota", "-P", str(a["id"]), "0", "0", "0", "0", mount_of(path)[0])


def all_quotas(conf):
    out = {q["path"]: q for q in conf.quotas}
    for base, name in conf.autos:
        t = conf.templates.get(name)
        if not t or not os.path.isdir(base):
            continue
        for e in sorted(os.scandir(base), key=lambda e: e.name):
            if e.is_dir(follow_symlinks=False) and e.name not in SKIP and "\t" not in e.name and "\n" not in e.name:
                out.setdefault(e.path, dict(path=e.path, limit=t[0], hard=t[1], marks=t[2], auto=base))
    return list(out.values())


def enforce(conf, st):
    applied, errors = st.setdefault("applied", {}), {}
    quotas = all_quotas(conf)
    hard = {q["path"] for q in quotas if q["hard"]}
    for path in [p for p in applied if p not in hard]:
        try:
            lift(path, applied[path])
            del applied[path]
        except Problem as e:
            errors[path] = str(e)
    for q in quotas:
        path = q["path"]
        if not os.path.isdir(path):
            errors[path] = "Der Ordner ist nicht vorhanden."
            applied.pop(path, None)
            continue
        if not q["hard"]:
            continue
        a = applied.get(path)
        # Wurde der Ordner gelöscht und neu angelegt, fehlt ihm die Grenze
        if a and a["limit"] == q["limit"] and (os.stat(path).st_ino == 256 if a["kind"] == "btrfs" else project_id(path) == a["id"]):
            continue
        try:
            applied[path] = set_hard(q, st)
        except (Problem, OSError) as e:
            applied.pop(path, None)
            errors[path] = "Nur überwacht: " + str(e)
    st["errors"] = errors
    keep = {q["path"] for q in quotas}
    for k in ("used", "peak", "told"):
        st[k] = {p: v for p, v in st.get(k, {}).items() if p in keep}
    return quotas


def walk(top):
    """Dateien unterhalb von top: (Pfad, stat); ohne Snapshots und Verweise"""
    todo = [top]
    while todo:
        d = todo.pop()
        try:
            with os.scandir(d) as it:
                for e in it:
                    try:
                        if e.is_dir(follow_symlinks=False):
                            if e.name not in SKIP:
                                todo.append(e.path)
                        elif e.is_file(follow_symlinks=False):
                            yield e.path, e.stat(follow_symlinks=False)
                    except OSError:
                        pass
        except OSError:
            pass


def disk_usage(path):
    total, seen = 0, set()
    for _, s in walk(path):
        if s.st_nlink > 1:
            if (s.st_dev, s.st_ino) in seen:
                continue
            seen.add((s.st_dev, s.st_ino))
        total += s.st_blocks * 512
    return total


def kernel_usage(path, a):
    if a["kind"] == "btrfs":
        for line in run("btrfs", "qgroup", "show", "--raw", "-f", path).splitlines():
            f = line.split()
            if len(f) > 1 and f[0].startswith("0/"):
                return int(f[1])
    else:
        for line in run("repquota", "-P", "-n", mount_of(path)[0]).splitlines():
            f = line.split()
            if f and f[0] == "#%d" % a["id"]:
                return int(f[2]) * 1024
        return 0
    raise Problem("Die Belegung ist nicht lesbar.")


def timed(st, key, force, f):
    """Teure Durchläufe seltener: Pause mindestens das Zwanzigfache der Dauer"""
    c = st.setdefault("cost", {}).get(key)
    now = time.time()
    if c and not force and now < c[0] + 20 * c[1]:
        return None
    t = time.monotonic()
    r = f()
    st["cost"][key] = [now, time.monotonic() - t]
    return r


def measure(conf, st, quotas, force=False):
    used, peak = st.setdefault("used", {}), st.setdefault("peak", {})
    for q in quotas:
        p = q["path"]
        if not os.path.isdir(p):
            continue
        n = None
        if p in st["applied"]:
            try:
                n = kernel_usage(p, st["applied"][p])
            except Problem:
                pass
        if n is None:
            n = timed(st, "du " + p, force, lambda: disk_usage(p))
        if n is None:
            continue
        used[p] = n
        if n >= peak.get(p, [0])[0]:
            peak[p] = [n, int(time.time())]


def tell(conf, st, quotas):
    told = st.setdefault("told", {})
    for q in quotas:
        p, n = q["path"], st["used"].get(q["path"])
        if n is None or q["limit"] <= 0:
            continue
        old = told.get(p, [])
        over = [m for m, _ in q["marks"] if n * 100 >= m * q["limit"]]
        for m, how in q["marks"]:
            if m in over and m not in old:
                notify(conf, how, "Kontingent %s: %d %% erreicht" % (p, m),
                       "Der Ordner %s auf dem Server %s belegt %s von %s (%d %%).\n%s" % (
                           p, os.uname().nodename, size(n), size(q["limit"]), n * 100 // q["limit"],
                           "Es ist eine harte Grenze: Ist sie erreicht, lassen sich keine Daten mehr speichern." if p in st["applied"]
                           else "Das Kontingent dient nur der Überwachung."))
        told[p] = over


# ---------------------------------------------------------------------------
# Benachrichtigungen
# ---------------------------------------------------------------------------
def notify(conf, how, subject, body, attach=None):
    if "log" in how:
        syslog.openlog("ice2k-fsrm", 0, syslog.LOG_DAEMON)
        syslog.syslog(syslog.LOG_WARNING, clean(subject + ". " + body.replace("\n", " ")))
    if "mail" in how:
        try:
            mail(conf, subject, body, attach)
        except (Problem, OSError, smtplib.SMTPException, ValueError) as e:
            syslog.syslog(syslog.LOG_ERR, clean("ice2k-fsrm: E-Mail nicht gesendet: %s" % e))


def clean(s):
    return "".join(c if c.isprintable() else "?" for c in s)


def mail(conf, subject, body, attach=None):
    to = conf.options.get("mail", "")
    if not to:
        raise Problem("Es ist keine E-Mail-Adresse des Administrators eingetragen.")
    m = EmailMessage()
    m["Subject"] = clean(subject)
    m["To"] = to
    m["From"] = conf.options.get("from") or "fsrm@" + os.uname().nodename
    m.set_content(body.encode("utf-8", "replace").decode())
    if attach:
        with open(attach, "rb") as f:
            m.add_attachment(f.read(), maintype="text", subtype="html", filename=os.path.basename(attach))
    server = conf.options.get("server", "")
    if server:
        host, _, port = server.partition(":")
        with smtplib.SMTP(host, int(port or 25), timeout=20) as s:
            s.send_message(m)
        return
    if not os.path.exists("/usr/sbin/sendmail"):
        raise Problem("Es ist kein SMTP-Server eingetragen, und auf dem Server ist kein Mailprogramm (sendmail) installiert.")
    p = subprocess.run(["/usr/sbin/sendmail", "-t", "-i"], input=m.as_bytes(), capture_output=True)
    if p.returncode:
        raise Problem(p.stderr.decode(errors="replace").strip() or "sendmail ist fehlgeschlagen.")


# ---------------------------------------------------------------------------
# Dateiprüfung: Samba "veto files" weist ab, der Durchlauf findet den Rest
# ---------------------------------------------------------------------------
def matcher(patterns):
    if not patterns:
        return lambda name: False
    # wie bei Samba: nur * und ?, Groß- und Kleinschreibung egal
    r = re.compile("|".join("(?:%s)" % re.escape(p).replace(r"\*", ".*").replace(r"\?", ".") for p in patterns), re.I | re.S)
    return lambda name: r.fullmatch(name) is not None


def sections(text):
    out = [["", []]]
    for line in text.splitlines():
        s = line.strip()
        if s.startswith("[") and "]" in s:
            out.append([s[1:s.index("]")].strip(), []])
        out[-1][1].append(line)
    return out


def param(line):
    s = line.strip()
    if not s or s[0] in "#;[" or "=" not in s:
        return "", ""
    k, v = s.split("=", 1)
    return re.sub(r"\s", "", k).lower(), v.strip()


def shares(text):
    out = []
    for name, lines in sections(text):
        d = dict(param(l) for l in lines)
        path = (d.get("path") or d.get("directory") or "").strip('"')
        if name.lower() in ("", "global", "homes", "printers", "print$", "sysvol", "netlogon") or not path.startswith("/") or "%" in path:
            continue
        if d.get("printable", "no").lower() in ("yes", "true", "1", "on"):
            continue
        out.append((name, path))
    return out


def below(path, top):
    a, b = os.path.realpath(path), os.path.realpath(top)
    return a == b or b == "/" or a.startswith(b + "/")


def new_smb(text, conf):
    glob = ""
    for name, lines in sections(text):
        if name.lower() == "global":
            for l in lines:
                k, v = param(l)
                if k == "vetofiles":
                    glob = v
    valid = dict(shares(text))
    out = []
    for name, lines in sections(text):
        mine = [l for l in lines if l.strip().startswith(MARK.strip())]
        if mine:
            # unsere Zeilen heraus, die ursprüngliche zurück
            old = mine[0].strip()[len(MARK.strip()):].strip()
            body, put = [], False
            for l in lines:
                if l in mine:
                    continue
                if param(l)[0] == "vetofiles":
                    if old and not put:
                        body.append("\tveto files = " + old)
                        put = True
                    continue
                body.append(l)
            lines = body
        pats = []
        if name in valid:
            for s in conf.screens:
                if s["active"] and below(valid[name], s["path"]):
                    pats += [p for p in conf.patterns(s["groups"]) if p not in pats]
        if pats:
            own = [param(l)[1] for l in lines if param(l)[0] == "vetofiles"]
            base = own[-1] if own else glob
            pats = [p for p in base.split("/") if p] + [p for p in pats if p not in base.split("/")]
            lines = [l for l in lines if param(l)[0] != "vetofiles"]
            at = len(lines)
            while at > 1 and (not lines[at - 1].strip() or lines[at - 1].strip()[0] in "#;"):
                at -= 1
            lines[at:at] = ["\t" + MARK + (own[-1] if own else ""), "\tveto files = /%s/" % "/".join(pats)]
        out += lines
    return "".join(l + "\n" for l in out)


def sync_samba(conf):
    old = read(SMB)
    if not old:
        return
    neu = new_smb(old, conf)
    if neu.rstrip("\n") == old.rstrip("\n"):
        return
    tmp = SMB + ".ice2k-neu"
    write(tmp, neu, 0o600)
    try:
        if shutil.which("testparm"):
            run("testparm", "-s", tmp)
        shutil.copy2(SMB, SMB + ".ice2k-fsrm")
        with open(SMB, "w", errors="surrogateescape") as f:       # Rechte und Verweise der Datei bleiben
            f.write(neu)
    finally:
        os.unlink(tmp)
    if shutil.which("smbcontrol"):
        subprocess.run(["smbcontrol", "all", "reload-config"], capture_output=True)


def owner(uid):
    try:
        return pwd.getpwuid(uid).pw_name
    except KeyError:
        return str(uid)


def screen(conf, st, force=False):
    last, audit = st.setdefault("screened", {}), st.setdefault("audit", [])
    for s in conf.screens:
        p, hit = s["path"], matcher(conf.patterns(s["groups"]))
        if not os.path.isdir(p):
            continue
        since, now = last.get(p), time.time()

        def scan():
            return [] if since is None else [(f, x) for f, x in walk(p) if x.st_ctime >= since and hit(os.path.basename(f))]
        found = timed(st, "scan " + p, force, scan)
        if found is None:
            continue
        last[p] = now
        for f, x in found:
            audit.append([int(x.st_ctime), f, owner(x.st_uid), s["active"]])
        if found:
            names = "\n".join("%s (Besitzer: %s)" % (clean(f), owner(x.st_uid)) for f, x in found[:20])
            if len(found) > 20:
                names += "\n... und %d weitere" % (len(found) - 20)
            notify(conf, s["notify"], "Dateiprüfung %s: %d unerwünschte Datei(en)" % (p, len(found)), names)
    del audit[:-5000]
    st["screened"] = {s["path"]: last[s["path"]] for s in conf.screens if s["path"] in last}


# ---------------------------------------------------------------------------
# Speicherberichte
# ---------------------------------------------------------------------------
def size(n):
    for unit in ("Byte", "KB", "MB", "GB", "TB"):
        if n < 1024 or unit == "TB":
            return ("%d %s" % (n, unit)) if unit == "Byte" else ("%.2f %s" % (n, unit)).replace(".", ",")
        n /= 1024


def when(t):
    return time.strftime("%d.%m.%Y %H:%M", time.localtime(t))


CSS = """body{font:13px Tahoma,Verdana,sans-serif;margin:24px;color:#000}h1{font-size:20px;color:#003399}h2{font-size:15px;margin-top:28px;
border-bottom:1px solid #6487dc;color:#003399}table{border-collapse:collapse;width:100%}th{background:#d6dff7;text-align:left}
th,td{padding:3px 8px;border:1px solid #c0c8e0;vertical-align:top}td.n{text-align:right;white-space:nowrap}td.p{word-break:break-all}.k{color:#555}"""


def table(head, rows, numeric=()):
    if not rows:
        return "<p>Keine Einträge.</p>"
    o = ["<table><tr>%s</tr>" % "".join("<th>%s</th>" % html.escape(h) for h in head)]
    for r in rows:
        o.append("<tr>%s</tr>" % "".join('<td class="%s">%s</td>' % ("n" if i in numeric else "p", html.escape(clean(str(c)))) for i, c in enumerate(r)))
    return "\n".join(o) + "</table>"


def cut(n):
    return "<p class=k>Angezeigt werden die ersten %d von %d Einträgen.</p>" % (ROWS, n) if n > ROWS else ""


def report(conf, st, r):
    now = time.time()
    kinds = set(r["kinds"])
    big, old, recent, owners, dup, groups = [], [], [], collections.defaultdict(lambda: [0, 0]), {}, {}
    ngroups = r["groups"] or list(conf.groups)
    hits = [(g, matcher(conf.groups.get(g, []))) for g in ngroups]
    count = total = 0
    cnt = dict(big=0, old=0, recent=0)
    seen = set()

    def push(heap, name, key, item):
        cnt[name] += 1
        (heapq.heappush if len(heap) < ROWS else heapq.heappushpop)(heap, (key, item))

    for top in r["paths"]:
        for f, s in walk(top):
            if (f in seen) if len(r["paths"]) > 1 else False:
                continue
            if len(r["paths"]) > 1:
                seen.add(f)
            count += 1
            total += s.st_size
            name = os.path.basename(f)
            # relatime/noatime: Eine Änderung ist auch ein Zugriff
            access = max(s.st_atime, s.st_mtime)
            if "big" in kinds and s.st_size >= r["big"] << 20:
                push(big, "big", s.st_size, (f, s.st_uid, s.st_mtime))
            if "old" in kinds and access < now - r["old"] * 86400:
                push(old, "old", -access, (f, s.st_size, s.st_uid))
            if "recent" in kinds and access >= now - r["recent"] * 86400:
                push(recent, "recent", access, (f, s.st_size, s.st_uid))
            if "owner" in kinds:
                owners[s.st_uid][0] += 1
                owners[s.st_uid][1] += s.st_size
            if "dup" in kinds and s.st_size and s.st_nlink == 1:
                dup.setdefault((name.lower(), s.st_size, int(s.st_mtime)), []).append(f)
            if "group" in kinds:
                for g, m in hits:
                    if m(name):
                        x = groups.setdefault(g, [0, 0])
                        x[0] += 1
                        x[1] += s.st_size
    o = ["<!DOCTYPE html><html lang=de><meta charset=utf-8><title>%s</title><style>%s</style>" % (html.escape(clean(r["name"])), CSS),
         "<h1>Speicherbericht: %s</h1>" % html.escape(clean(r["name"])),
         "<p>Server %s, erstellt am %s<br>Ordner: %s<br>%d Dateien, %s</p>" % (html.escape(os.uname().nodename), when(now),
                                                                              html.escape(clean(", ".join(r["paths"]))), count, size(total))]
    if "quota" in kinds:
        rows = []
        for q in all_quotas(conf):
            n = st.get("used", {}).get(q["path"])
            if any(below(q["path"], t) for t in r["paths"]):
                pk = st.get("peak", {}).get(q["path"])
                rows.append((q["path"], size(q["limit"]), size(n) if n is not None else "-", "%d %%" % (n * 100 // q["limit"]) if n is not None and q["limit"] else "-",
                             "%s (%s)" % (size(pk[0]), when(pk[1])) if pk else "-", "Hart" if q["path"] in st.get("applied", {}) else "Weich"))
        o.append("<h2>Kontingentverwendung</h2>" + table(("Ordner", "Grenze", "Belegt", "Anteil", "Höchststand", "Typ"), rows, (1, 2, 3)))
    if "big" in kinds:
        o.append("<h2>Große Dateien (ab %d MB)</h2>" % r["big"] + table(("Datei", "Größe", "Besitzer", "Geändert"),
                 [(f, size(k), owner(u), when(m)) for k, (f, u, m) in sorted(big, reverse=True)], (1,)) + cut(cnt["big"]))
    if "owner" in kinds:
        o.append("<h2>Dateien nach Besitzer</h2>" + table(("Besitzer", "Dateien", "Größe"),
                 [(owner(u), n, size(b)) for u, (n, b) in sorted(owners.items(), key=lambda x: -x[1][1])], (1, 2)))
    if "group" in kinds:
        o.append("<h2>Dateien nach Dateigruppe</h2>" + table(("Dateigruppe", "Dateien", "Größe"),
                 [(g, n, size(b)) for g, (n, b) in sorted(groups.items(), key=lambda x: -x[1][1])], (1, 2)))
    if "dup" in kinds:
        d = sorted(((k[1] * (len(v) - 1), k, v) for k, v in dup.items() if len(v) > 1), key=lambda x: -x[0])
        o.append("<h2>Doppelte Dateien</h2><p class=k>Gleicher Name, gleiche Größe, gleiches Änderungsdatum. Der Inhalt wird nicht verglichen.</p>"
                 + table(("Name", "Anzahl", "Größe", "Verschwendet", "Fundorte"),
                         [(os.path.basename(v[0]), len(v), size(k[1]), size(w), " | ".join(v[:10]) + (" ..." if len(v) > 10 else "")) for w, k, v in d[:ROWS]], (1, 2, 3)) + cut(len(d)))
    if "old" in kinds:
        o.append("<h2>Lange nicht verwendete Dateien (seit %d Tagen)</h2>" % r["old"] + table(("Datei", "Letzter Zugriff", "Größe", "Besitzer"),
                 [(f, when(-k), size(b), owner(u)) for k, (f, b, u) in sorted(old, reverse=True)], (1, 2)) + cut(cnt["old"]))
    if "recent" in kinds:
        o.append("<h2>Zuletzt verwendete Dateien (letzte %d Tage)</h2>" % r["recent"] + table(("Datei", "Letzter Zugriff", "Größe", "Besitzer"),
                 [(f, when(k), size(b), owner(u)) for k, (f, b, u) in sorted(recent, reverse=True)], (1, 2)) + cut(cnt["recent"]))
    if "screen" in kinds:
        a = [x for x in st.get("audit", []) if any(below(os.path.dirname(x[1]), t) for t in r["paths"])]
        o.append("<h2>Dateiprüfungsüberwachung</h2><p class=k>Von Samba abgewiesene Versuche stehen nicht dabei.</p>"
                 + table(("Zeit", "Datei", "Besitzer"), [(when(t), f, u) for t, f, u, _ in reversed(a[-ROWS:])]) + cut(len(a)))
    d = STATE + "/berichte/" + re.sub(r"[^\w-]", "_", r["name"])
    os.makedirs(d, mode=0o700, exist_ok=True)
    path = d + "/" + time.strftime("%Y-%m-%d_%H-%M-%S", time.localtime(now)) + ".html"
    write(path, "\n".join(o) + "</html>\n", 0o600)
    for f in sorted(x for x in os.listdir(d) if x.endswith(".html"))[:-50]:
        os.unlink(d + "/" + f)
    st.setdefault("reports", {})[r["name"]] = [int(now), path]
    if r["mail"]:
        notify(conf, "mail", "Speicherbericht %s" % r["name"], "Der Bericht liegt als Anlage bei.\n\nServer: %s\nDatei: %s" % (os.uname().nodename, path), path)
    return path


def due(r, last, now):
    if not r["days"]:
        return False
    t = time.localtime(now)
    for back in range(8):
        c = time.mktime((t.tm_year, t.tm_mon, t.tm_mday - back, r["hour"], r["minute"], 0, 0, 0, -1))
        if c <= now and r["days"] >> time.localtime(c).tm_wday & 1:
            return last < c
    return False


# ---------------------------------------------------------------------------
def systemctl(*args):
    if os.path.isdir("/run/systemd/system") and not ROOT:
        run("systemctl", *args)


def install(conf):
    if conf.busy():
        write(SELF, sys.orig_argv[sys.orig_argv.index("-c") + 1] if "-c" in sys.orig_argv else read(__file__), 0o755)
        write(UNITS + "/ice2k-fsrm.service", "[Unit]\nDescription=Ressourcen-Manager für Dateiserver: Kontingente, Dateiprüfung, Berichte\nAfter=local-fs.target\n\n"
              "[Service]\nType=oneshot\nExecStart=/usr/bin/python3 %s run\nNice=10\nIOSchedulingClass=idle\n" % SELF)
        write(UNITS + "/ice2k-fsrm.timer", "[Unit]\nDescription=Ressourcen-Manager für Dateiserver\n\n[Timer]\nOnBootSec=2min\nOnCalendar=*:0/10\n\n[Install]\nWantedBy=timers.target\n")
        systemctl("daemon-reload")
        systemctl("enable", "-q", "--now", "ice2k-fsrm.timer")
    elif os.path.exists(UNITS + "/ice2k-fsrm.timer"):
        systemctl("disable", "-q", "--now", "ice2k-fsrm.timer")
        for f in ("/ice2k-fsrm.timer", "/ice2k-fsrm.service"):
            os.unlink(UNITS + f)
        systemctl("daemon-reload")


def main(args):
    cmd = args[0] if args else ""
    if cmd == "check":
        kind, why = capability(args[1])
        print(kind + "\t" + why)
        return
    if cmd == "matches":
        hit, n = matcher(args[2:]), 0
        for f, _ in walk(args[1]):
            if hit(os.path.basename(f)):
                n += 1
                if n <= 5:
                    print("M\t" + clean(f))
        print("N\t%d" % n)
        return
    text = sys.stdin.read() if cmd == "apply" else read(CONF)
    conf = Config(text)
    if cmd == "state":
        sys.stdout.reconfigure(errors="surrogateescape")
        st = load_state()
        print(text if os.path.exists(CONF) else "N")
        for q in all_quotas(conf):
            p = q["path"]
            pk = st.get("peak", {}).get(p, [0, 0])
            print("\t".join(map(str, ("U", p, q["limit"], st.get("used", {}).get(p, -1), "hard" if p in st.get("applied", {}) else "soft",
                                      pk[0], pk[1], q["auto"], clean(st.get("errors", {}).get(p, ""))))))
        for n, p in shares(read(SMB)):
            print("H\t%s\t%s" % (n, p))
        for n, (t, f) in st.get("reports", {}).items():
            print("L\t%s\t%d\t%s" % (n, t, f))
        return
    if cmd not in ("apply", "run", "report", "testmail"):
        print(__doc__ or "ice2k-fsrm state|apply|run|check|matches|report|testmail", file=sys.stderr)
        sys.exit(2)
    if cmd == "testmail":
        mail(conf, "Test des Ressourcen-Managers für Dateiserver", "Diese Nachricht bestätigt, dass Benachrichtigungen von %s ankommen." % os.uname().nodename)
        return
    os.makedirs(STATE, mode=0o700, exist_ok=True)
    lock = open(STATE + "/lock", "w")
    try:
        fcntl.flock(lock, fcntl.LOCK_EX | (fcntl.LOCK_NB if cmd == "run" else 0))
    except OSError:
        return                                           # der vorige Lauf ist noch dran
    st = load_state()
    if cmd == "report":
        r = [x for x in conf.reports if x["name"] == args[1]]
        if not r:
            raise Problem("Den Auftrag %s gibt es nicht." % args[1])
        measure(conf, st, enforce(conf, st))
        print(report(conf, st, r[0]))
        save_state(st)
        return
    if cmd == "apply":
        sync_samba(conf)                                 # wirft, bevor etwas gespeichert ist
        write(CONF, text)
    quotas = enforce(conf, st)
    save_state(st)
    if cmd == "apply":
        install(conf)
    measure(conf, st, quotas, False)
    tell(conf, st, quotas)
    screen(conf, st)
    now = time.time()
    seen = st.setdefault("due", {})
    for r in conf.reports:
        last = seen.setdefault(r["name"], now)           # neuer Auftrag: ab jetzt
        if cmd == "run" and due(r, last, now):
            seen[r["name"]] = now
            report(conf, st, r)
    st["due"] = {r["name"]: seen[r["name"]] for r in conf.reports}
    st["reports"] = {k: v for k, v in st.get("reports", {}).items() if k in st["due"]}
    save_state(st)


if __name__ == "__main__":
    try:
        main(sys.argv[1:])
    except (Problem, OSError) as e:
        print(e, file=sys.stderr)
        sys.exit(1)
