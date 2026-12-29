"""Host-local, time-limited, narrowly scoped sudo task leases."""
import datetime as dt
import fcntl
import json
import os
from pathlib import Path
import re
import secrets
import stat
import tempfile
import time
from hostops import Error, run, root_dir, trusted_file, write_new, digest, apt_preview, apt_apply

ROOT=Path("/var/lib/ice2k-jit")
SUDO_DIR=Path("/etc/sudoers.d")
WORKER="/usr/lib/ice2k/haops/jit_worker.py"
USERFILE=Path("/etc/passwd")
SHADOWFILE=Path("/etc/shadow")
SERVICES=("apache2.service","nginx.service","named.service","kea-dhcp4-server.service","cups.service")
ACTIONS=("status","logs","restart")
def ident(v):
    if not isinstance(v,str) or not re.fullmatch(r"[a-f0-9]{24}",v):raise Error("Invalid lease ID.")
    return v
def account(v):
    if not isinstance(v,str) or not re.fullmatch(r"[a-z_][a-z0-9_-]{0,31}",v):raise Error("Local account name required.")
    for line in USERFILE.read_text().splitlines():
        p=line.split(":")
        if len(p)==7 and p[0]==v:
            uid=int(p[2])
            if not 1000<=uid<65534 or p[6].endswith(("nologin","false")):break
            return uid
    raise Error("Choose a local interactive non-system account.")
def active_account(user):
    for line in SHADOWFILE.read_text().splitlines():
        p=line.split(":")
        if len(p)==9 and p[0]==user:
            if not p[1] or p[1].startswith(("!","*")) or (p[7] and int(p[7])<=int(time.time()//86400)):
                raise Error("Local account is locked, passwordless or expired.")
            return
    raise Error("Account not found in local shadow database.")
def command(action,service):
    if service not in SERVICES or action not in ACTIONS:raise Error("Unknown fixed task.")
    if action=="status":return ["/usr/bin/systemctl","--no-pager","--full","status",service]
    if action=="logs":return ["/usr/bin/journalctl","--no-pager","--unit",service,"--lines","100"]
    return ["/usr/bin/systemctl","restart",service]
def sudo_path(i):return SUDO_DIR/("ice2k-jit-"+ident(i))
def meta_path(i):return ROOT/(ident(i)+".json")
def stamp(t):return dt.datetime.fromtimestamp(t,dt.timezone.utc).strftime("%Y%m%d%H%M%SZ")
def rule(m):
    # The only privileged argv is the installed worker + exact lease ID.
    return (f"{m['user']} ALL=(root) NOTBEFORE={stamp(m['issued'])} NOTAFTER={stamp(m['expires'])} "
            f"NOSETENV: NOPASSWD: /usr/bin/python3 -I {WORKER} --execute {m['id']}\n")
def valid_meta(m,i):
    if not isinstance(m,dict) or set(m)!={"id","user","uid","service","action","issued","expires"} or m["id"]!=i:
        raise Error("Invalid lease metadata.")
    command(m["action"],m["service"])
    if not isinstance(m["uid"],int) or not isinstance(m["issued"],int) or not isinstance(m["expires"],int) or not 300<=m["expires"]-m["issued"]<=7200:
        raise Error("Invalid lease duration.")
    if account(m["user"])!=m["uid"]:raise Error("Local account changed; lease invalid.")
    return m
def read_meta(i):
    p=meta_path(i)
    for d in (p.parent,*p.parent.parents):
        s=d.lstat()
        if not stat.S_ISDIR(s.st_mode) or s.st_uid!=0 or s.st_mode&0o022:raise Error("Unsafe policy directory.")
    s=p.lstat()
    if not stat.S_ISREG(s.st_mode) or s.st_uid!=0 or s.st_mode&0o022 or s.st_nlink!=1:raise Error("Unsafe policy file.")
    return valid_meta(json.loads(p.read_text()),i)
def list_leases(uid=None):
    if not ROOT.is_dir():return []
    result=[]
    for p in sorted(ROOT.glob("*.json")):
        try:
            m=read_meta(ident(p.stem))
            if uid is None or uid==m["uid"]:
                active=m["issued"]<=int(time.time())<m["expires"]
                if uid is None:
                    try:
                        f=sudo_path(m["id"]);trusted_file(f)
                        active=active and f.read_text()==rule(m)
                    except (OSError,Error):active=False
                result.append({**m,"active":active})
        except (Error,OSError,ValueError,TypeError):
            if uid is None and re.fullmatch(r"[a-f0-9]{24}",p.stem):
                result.append({"id":p.stem,"active":False,"invalid":True})
    return result
def install_plan():
    _,p,h=apt_preview(["sudo"])
    return {"plan":p,"hash":h}
def install_apply(d):
    if d.get("confirm")!="sudo" or d.get("maintenance") is not True:raise Error("Confirm sudo installation and authentication policy impact.")
    apt_apply(["sudo"],None,d["hash"])
    return status()
def status():return {"leases":list_leases(),"services":SERVICES,"actions":ACTIONS,
                     "sudo":Path("/usr/bin/sudo").is_file() and Path("/usr/sbin/visudo").is_file()}
def plan(d):
    user=d["user"];uid=account(user);active_account(user);cmd=command(d["action"],d["service"])
    if isinstance(d.get("minutes"),bool) or not re.fullmatch(r"[0-9]{1,3}",str(d.get("minutes",""))):raise Error("Duration 5–120 minutes.")
    minutes=int(d["minutes"])
    if not 5<=minutes<=120:raise Error("Duration 5–120 minutes.")
    p={"user":user,"uid":uid,"action":d["action"],"service":d["service"],"minutes":minutes,"command":cmd}
    return p|{"hash":digest(json.dumps(p,sort_keys=True))}
def restart_guard(service):
    # Do not bypass an active HA manager for service restart.
    if any(Path(p).exists() for p in ("/etc/corosync/corosync.conf","/etc/ctdb/nodes","/etc/keepalived/keepalived.conf")):
        raise Error("HA configuration exists; use cluster management.")
    for u in ("pacemaker.service","ctdb.service","keepalived.service"):
        if run(["systemctl","is-active",u],check=False).returncode==0 or run(["systemctl","is-enabled",u],check=False).stdout.strip() in ("enabled","enabled-runtime"):
            raise Error("HA service active/enabled; use cluster management.")
    frag=run(["systemctl","show",service,"--property=FragmentPath","--value"]).stdout.strip()
    if not frag or not frag.startswith("/"):raise Error("Service unit unavailable.")
    for path in [frag]+run(["systemctl","show",service,"--property=DropInPaths","--value"]).stdout.split():
        trusted_file(Path(path).resolve())
def audit(msg):
    # Do not pass user supplied shell/format strings or credentials.
    run(["logger","-t","ice2k-jit","--",msg],check=False)
def grant(d):
    p=plan(d)
    if d.get("hash")!=p["hash"] or d.get("confirm")!=p["user"] or d.get("scope_verified") is not True:
        raise Error("Review exact task, local account and passwordless lease.")
    if p["action"]=="restart":restart_guard(p["service"])
    run(["/usr/sbin/visudo","-c"])
    root_dir(ROOT);root_dir(SUDO_DIR)
    # Dedicated public metadata contains no credentials/reasons. Make only
    # this directory traversable, never identity deployment secret paths.
    ROOT.chmod(0o755)
    i=secrets.token_hex(12);now=int(time.time())
    m={k:p[k] for k in ("user","uid","action","service")}|{"id":i,"issued":now,"expires":now+p["minutes"]*60}
    # Validate in an ignored dot-file; publish one complete drop-in atomically.
    fd,tmp=tempfile.mkstemp(prefix=".ice2k-jit-",dir=SUDO_DIR)
    created=False;metadata=False
    try:
        with os.fdopen(fd,"w") as f:
            os.fchmod(f.fileno(),0o440);f.write(rule(m));f.flush();os.fsync(f.fileno())
        run(["/usr/sbin/visudo","-c","-f",tmp])
        write_new(meta_path(i),json.dumps(m)+"\n",0o644);metadata=True
        meta_path(i).chmod(0o644)
        os.link(tmp,sudo_path(i));created=True
        os.unlink(tmp)
        validated=run(["/usr/sbin/visudo","-c"])
        if str(sudo_path(i))+": parsed OK" not in validated.stdout+validated.stderr:
            raise Error("sudoers.d entry not confirmed included by visudo.")
    except Exception:
        if created:sudo_path(i).unlink(missing_ok=True)
        if metadata:meta_path(i).unlink(missing_ok=True)
        raise
    finally:Path(tmp).unlink(missing_ok=True)
    audit(f"grant id={i} user={m['user']} uid={m['uid']} task={m['action']}:{m['service']} expires={stamp(m['expires'])}")
    return status()
def revoke(d):
    i=ident(d["id"])
    if d.get("confirm")!=i:raise Error("Type exact lease ID.")
    # Can revoke even malformed metadata; only dedicated managed filenames.
    f=sudo_path(i);p=meta_path(i)
    if not f.exists() and not p.exists():raise Error("Lease not found.")
    if f.exists():trusted_file(f);f.unlink()
    if p.exists():trusted_file(p);p.unlink()
    audit("revoke id="+i)
    run(["/usr/sbin/visudo","-c"])
    return status()
def execute(i):
    if os.geteuid()!=0:raise Error("Lease must be invoked via sudo.")
    m=read_meta(ident(i));f=sudo_path(i);trusted_file(f)
    if f.read_text()!=rule(m):raise Error("Lease rule changed.")
    if os.environ.get("SUDO_USER")!=m["user"] or os.environ.get("SUDO_UID")!=str(m["uid"]):raise Error("Lease belongs to another account.")
    if not m["issued"]<=int(time.time())<m["expires"]:raise Error("Lease expired or not yet valid.")
    active_account(m["user"])
    if m["action"]=="restart":restart_guard(m["service"])
    audit(f"execute id={i} user={m['user']} task={m['action']}:{m['service']}")
    p=run(command(m["action"],m["service"]),check=False,timeout=120)
    return {"output":(p.stdout+"\n"+p.stderr)[-60000:],"exit":p.returncode}
def change(action,data):
    if action not in ("grant","revoke"):raise Error("Unknown action.")
    root_dir(ROOT)
    fd=os.open(ROOT/"lock",os.O_CREAT|os.O_RDWR|os.O_NOFOLLOW,0o600)
    try:
        fcntl.flock(fd,fcntl.LOCK_EX)
        return grant(data) if action=="grant" else revoke(data)
    finally:os.close(fd)
