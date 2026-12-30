"""Fixed-command, fail-closed helpers for local management consoles."""
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import tempfile
import time

ENV={"PATH":"/usr/sbin:/usr/bin:/sbin:/bin","LC_ALL":"C","HOME":"/root","DEBIAN_FRONTEND":"noninteractive"}
class Error(ValueError): pass

def run(args, *, check=True, data=None, timeout=60):
    try:
        p=subprocess.run(args,input=data,stdin=subprocess.DEVNULL if data is None else None,
                         capture_output=True,text=True,errors="replace",env=ENV,timeout=timeout)
    except (OSError,subprocess.TimeoutExpired) as e:
        if not check:return subprocess.CompletedProcess(args,127,"","unavailable or timed out")
        raise Error(f"{args[0]} ist nicht verfügbar oder hat nicht rechtzeitig geantwortet.") from e
    if check and p.returncode:
        # Fixed commands can return secrets from local configuration; do not echo it.
        raise Error(f"{args[0]} ist fehlgeschlagen (Code {p.returncode}). Näheres steht in der Ereignisanzeige.")
    return p

def output(args, timeout=30):
    p=run(args,check=False,timeout=timeout)
    return p.stdout.strip() if p.returncode==0 else "Unavailable (exit "+str(p.returncode)+")"

def installed(p):
    r=run(["dpkg-query","-W","-f=${db:Status-Status}",p],check=False)
    return r.returncode==0 and r.stdout.strip()=="installed"

def unit(name): return run(["systemctl","is-active",name+".service"],check=False).stdout.strip() or "unknown"

def version(package):
    r=run(["dpkg-query","-W","-f=${Version}",package],check=False)
    return r.stdout.strip() if r.returncode==0 else ""

def safe_name(s,limit=63):
    if not isinstance(s,str) or not re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_.-]*",s) or len(s)>limit:
        raise Error("Der Name ist ungültig.")
    return s

def safe_path(s):
    if not isinstance(s,str) or not re.fullmatch(r"/[A-Za-z0-9_./+-]+",s) or any(p in (".","..") for p in s.split("/")) or "//" in s:
        raise Error("Geben Sie einen vollständigen Pfad ohne Leerzeichen an.")
    return Path(s)

def root_dir(p):
    p=Path(p)
    p.mkdir(parents=True,exist_ok=True,mode=0o755)
    for x in (p,*p.parents):
        s=x.lstat()
        if not stat.S_ISDIR(s.st_mode) or s.st_uid!=0 or s.st_mode & 0o022:
            raise Error("Ein Konfigurationsordner ist für andere beschreibbar.")

def trusted_file(p):
    p=Path(p); root_dir(p.parent)
    s=p.lstat()
    if not stat.S_ISREG(s.st_mode) or s.st_uid!=0 or s.st_mode & 0o022 or s.st_nlink!=1:
        raise Error("Eine Konfigurationsdatei ist für andere beschreibbar oder ein Link.")
    return s

def digest(s): return hashlib.sha256(s.encode("utf-8")).hexdigest()

def write_new(p,text,mode=0o600):
    p=Path(p);root_dir(p.parent)
    fd=os.open(p,os.O_WRONLY|os.O_CREAT|os.O_EXCL|os.O_NOFOLLOW,mode)
    with os.fdopen(fd,"w") as f:f.write(text);f.flush();os.fsync(f.fileno())

def atomic_replace(p,text,expected,validator=None):
    """Preserve file permissions, check exact previous content and keep a backup."""
    p=Path(p); s=trusted_file(p); old=p.read_text()
    if digest(old)!=expected:raise Error("Die Datei wurde inzwischen geändert. Aktualisieren Sie die Ansicht.")
    fd,tmp=tempfile.mkstemp(prefix=".ice2k-",dir=p.parent)
    try:
        with os.fdopen(fd,"w") as f:
            os.fchmod(f.fileno(),stat.S_IMODE(s.st_mode));os.fchown(f.fileno(),s.st_uid,s.st_gid)
            f.write(text);f.flush();os.fsync(f.fileno())
        if validator:validator(Path(tmp))
        if digest(p.read_text())!=expected or trusted_file(p).st_ino!=s.st_ino:raise Error("Die Datei wurde inzwischen geändert. Aktualisieren Sie die Ansicht.")
        backup=p.with_name(p.name+".ice2k-"+str(time.time_ns())+".bak")
        write_new(backup,old,0o600)
        os.replace(tmp,p)
        return str(backup)
    finally:Path(tmp).unlink(missing_ok=True)

def default_conffile(p,package):
    """Allow only exact vendor conffile or a new file, never user-edited state."""
    p=Path(p)
    if not p.exists() and not p.is_symlink():return None
    trusted_file(p)
    r=run(["dpkg-query","-W","-f=${Conffiles}",package],check=False)
    for row in r.stdout.splitlines():
        bits=row.split()
        if len(bits)>=2 and bits[0]==str(p) and re.fullmatch("[0-9a-f]{32}",bits[1]):
            if hashlib.md5(p.read_bytes(),usedforsecurity=False).hexdigest()==bits[1]:return digest(p.read_text())
    raise Error(f"{p} wurde schon von Hand geändert und wird nicht überschrieben.")

def apt_preview(packages,release=None):
    args=["apt-get","--no-remove"]+(["-t",release] if release else [])+["install",*packages]
    p=run([args[0],"-s",*args[1:]],timeout=180)
    if re.search(r"^Remv |^Purg ",p.stdout,re.M):raise Error("Dabei würden vorhandene Pakete entfernt. Es wurde nichts installiert.")
    return args,p.stdout,digest(p.stdout)

def apt_apply(packages,release,approved):
    args,plan,h=apt_preview(packages,release)
    if approved!=h:raise Error("Die Paketliste hat sich geändert. Prüfen Sie sie noch einmal.")
    run([args[0],"-y",*args[1:]],timeout=None)
