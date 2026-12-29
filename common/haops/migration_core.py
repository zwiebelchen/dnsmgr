"""Read-only SSH/rsync source, protected staging destination; no cutover."""
import base64
import fcntl
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import stat
from hostops import Error,run,root_dir,trusted_file,write_new,atomic_replace,digest,apt_preview,apt_apply

ROOT=Path("/var/lib/ice2k/storage-migration")
AUTH=Path("/root/.ssh/authorized_keys")
HOST_KEY=Path("/etc/ssh/ssh_host_ed25519_key.pub")
GROUPS={"target":["rsync","openssh-client"],"source":["rsync","openssh-server"]}
def job_name(s):
    if not isinstance(s,str) or not re.fullmatch(r"[a-z0-9][a-z0-9_-]{0,47}",s):raise Error("Use a lowercase job name.")
    return s
def path(s):
    if not isinstance(s,str) or not re.fullmatch(r"/[A-Za-z0-9_./-]{2,240}",s) or "//" in s or any(x in (".","..") for x in s.split("/")):
        raise Error("Use a simple absolute data path (no spaces or traversal).")
    p=Path(s)
    if p.parts[1] not in ("srv","data","mnt","export","home") or len(p.parts)<3:raise Error("Choose a data subtree under /srv, /data, /mnt, /export or /home.")
    if not p.is_dir() or p.resolve()!=p:raise Error("Data path must be an existing directory without symlinks.")
    return p
def key(s):
    if not isinstance(s,str) or len(s)>400:raise Error("Invalid SSH key.")
    p=s.split()
    if len(p)<2 or p[0]!="ssh-ed25519":raise Error("Use an Ed25519 public key.")
    try:b=base64.b64decode(p[1],validate=True)
    except ValueError as e:raise Error("Invalid Ed25519 key encoding.") from e
    prefix=b"\x00\x00\x00\x0bssh-ed25519\x00\x00\x00\x20"
    if len(b)!=len(prefix)+32 or not b.startswith(prefix):raise Error("Invalid Ed25519 public key blob.")
    fp="SHA256:"+base64.b64encode(hashlib.sha256(b).digest()).decode().rstrip("=")
    return "ssh-ed25519 "+p[1],fp
def host(s):
    if not isinstance(s,str) or len(s)>253 or not re.fullmatch(r"[A-Za-z0-9](?:[A-Za-z0-9.-]*[A-Za-z0-9])?",s) or ".." in s:
        raise Error("Use a hostname or IPv4 address.")
    return s
def port(s):
    if not re.fullmatch(r"[0-9]{1,5}",str(s)) or not 1<=int(s)<=65535:raise Error("Invalid SSH port.")
    return int(s)
def private_root():
    root_dir(ROOT);ROOT.chmod(0o700)
def pkg_plan(d):
    g=d["group"]
    if g not in GROUPS:raise Error("Unknown package group.")
    _,p,h=apt_preview(GROUPS[g]);return {"plan":p,"hash":h}
def pkg_apply(d):
    g=d["group"]
    if g not in GROUPS or d.get("confirm")!=g or d.get("maintenance") is not True:raise Error("Confirm reviewed packages and possible SSH service start.")
    apt_apply(GROUPS[g],None,d["hash"]);return status()
def target_key():
    private_root();f=ROOT/"id_ed25519";p=f.with_suffix(".pub")
    if not f.exists() and not p.exists():return None
    trusted_file(f);trusted_file(p)
    if f.stat().st_mode&0o077:raise Error("Migration private key is not private.")
    public,fp=key(p.read_text())
    actual=key(run(["ssh-keygen","-y","-f",str(f)],timeout=15).stdout)[0]
    if public!=actual:raise Error("SSH key pair mismatch.")
    return {"key":public,"fingerprint":fp}
def generate(d):
    if d.get("confirm")!="generate":raise Error("Confirm dedicated migration key generation.")
    if target_key() is None:run(["ssh-keygen","-q","-t","ed25519","-N","","-C","ice2k-storage-migration","-f",str(ROOT/"id_ed25519")])
    return status()
def auth_line(public,source):
    return 'restrict,command="/usr/bin/rrsync -ro '+str(source)+'" '+public+' ice2k-storage-migration'
def auth_read():
    root_dir(AUTH.parent);AUTH.parent.chmod(0o700)
    if AUTH.exists() or AUTH.is_symlink():trusted_file(AUTH);return AUTH.read_text(),True
    return "",False
def authorize(d):
    source=path(d["source"]);public,fp=key(d["key"])
    if d.get("confirm")!=fp or d.get("read_verified") is not True:raise Error("Verify source subtree and dedicated root-read-only key fingerprint.")
    if not Path("/usr/bin/rrsync").is_file():raise Error("Install rsync with rrsync first.")
    old,exists=auth_read()
    if public.split()[1] in old:raise Error("Key already exists. Revoke existing entry before assigning a subtree.")
    new=old+("\n" if old and not old.endswith("\n") else "")+auth_line(public,source)+"\n"
    if exists:atomic_replace(AUTH,new,digest(old))
    else:write_new(AUTH,new,0o600)
    return status()
def revoke(d):
    public,fp=key(d["key"])
    if d.get("confirm")!=fp:raise Error("Type exact public key fingerprint.")
    old,exists=auth_read()
    # Only remove the exact managed restricted line; never remove unrelated keys.
    lines=old.splitlines(keepends=True)
    pattern=re.compile(r'^restrict,command="/usr/bin/rrsync -ro /[A-Za-z0-9_./-]+" '+re.escape(public)+r' ice2k-storage-migration\s*$')
    new="".join(l for l in lines if not pattern.fullmatch(l.rstrip("\r\n")))
    if not exists or new==old:raise Error("Managed key not found.")
    atomic_replace(AUTH,new,digest(old));return status()
def status():
    private_root()
    pub=target_key()
    source_key=None
    if HOST_KEY.is_file():
        public,fp=key(HOST_KEY.read_text());source_key={"key":public,"fingerprint":fp}
    jobs=[]
    for p in sorted(ROOT.glob("job-*.json")):
        try:trusted_file(p);m=json.loads(p.read_text());jobs.append(m)
        except (Error,OSError,ValueError):pass
    return {"target_key":pub,"host_key":source_key,"jobs":jobs,
            "rsync":Path("/usr/bin/rsync").is_file(),"rrsync":Path("/usr/bin/rrsync").is_file(),
            "ssh":Path("/usr/bin/ssh").is_file(),"sshd":run(["systemctl","is-active","ssh.service"],check=False).stdout.strip()}
def job(d):
    private_root()
    if not target_key():raise Error("Generate destination SSH key first.")
    n=job_name(d["job"]);h=host(d["host"]);pt=port(d.get("port","22"));parent=path(d["parent"]);root_dir(parent)
    public,fp=key(d["host_key"])
    if d.get("fingerprint")!=fp:raise Error("Verify exact source host key fingerprint out of band.")
    dest=parent/("ice2k-migrate-"+n);rec=ROOT/("job-"+n+".json");known=ROOT/("known-"+n)
    cfg={"job":n,"host":h,"port":pt,"host_key":public,"fingerprint":fp,"parent":str(parent),"directory":str(dest)}
    if rec.exists() or rec.is_symlink():
        trusted_file(rec);m=json.loads(rec.read_text())
        if m["config"]!=cfg:raise Error("Job already bound to different host, key or destination.")
        if not dest.is_dir() or dest.is_symlink():raise Error("Staging directory no longer exists.")
        root_dir(dest)
        st=dest.stat()
        if st.st_dev!=m["device"] or st.st_ino!=m["inode"] or st.st_mode&0o077:raise Error("Staging directory moved or permissions changed.")
        if (dest/"data").is_symlink():raise Error("Unsafe staging data directory.")
    elif dest.exists() or dest.is_symlink():raise Error("Destination must not already exist.")
    expected=(h if pt==22 else f"[{h}]:{pt}")+" "+public+"\n"
    if known.exists() or known.is_symlink():
        trusted_file(known)
        if known.read_text()!=expected:raise Error("Pinned source host key changed; choose new job after verification.")
    else:write_new(known,expected,0o600)
    ssh=["/usr/bin/ssh","-F","/dev/null","-p",str(pt),"-i",str(ROOT/"id_ed25519"),"-o","BatchMode=yes","-o","IdentitiesOnly=yes","-o","StrictHostKeyChecking=yes","-o","UserKnownHostsFile="+str(known),"-o","GlobalKnownHostsFile=/dev/null","-o","CheckHostIP=no","-o","ConnectTimeout=10","-o","ClearAllForwardings=yes","-o","HostKeyAlgorithms=ssh-ed25519"]
    args=["/usr/bin/rsync","-aHAX","--numeric-ids","--safe-links","--no-devices","--no-specials","--chmod=Fu-s,Fg-s","--filter=-x security.capability","--mkpath","--stats","-e",shlex.join(ssh),"--","root@"+h+":/",str(dest/"data")+"/"]
    return cfg,rec,dest,args
def simulate(d,verify=False):
    cfg,rec,dest,args=job(d)
    if verify and not rec.exists():raise Error("No staged migration to verify.")
    opts=["--dry-run","--itemize-changes"]+(["--checksum","--delete"] if verify else [])
    p=run([args[0],*opts,*args[1:]],timeout=1800)
    # --delete is confined to the dry-run comparison; never present in transfer.
    stable="\n".join(l for l in p.stdout.splitlines() if not l.startswith(("sent ","total size is ","File list generation time:","File list transfer time:","Total bytes sent:","Total bytes received:")))
    return {"config":cfg,"preview":(p.stdout+"\n"+p.stderr)[-80000:],"hash":digest(json.dumps([cfg,args,stable],sort_keys=True)),"compare":verify}
def transfer(d):
    cfg,rec,dest,args=job(d)
    if d.get("confirm")!=cfg["job"] or d.get("ids_verified") is not True:raise Error("Confirm job, source trust, destination capacity, matching numeric IDs/ACLs and staging isolation.")
    p=simulate(d)
    if d.get("hash")!=p["hash"]:raise Error("Dry-run changed. Review again.")
    if not rec.exists():
        dest.mkdir(mode=0o700);dest.chmod(0o700)
        st=dest.stat();write_new(rec,json.dumps({"config":cfg,"device":st.st_dev,"inode":st.st_ino})+"\n",0o600)
    job(d)
    # Receiver writes only inside new/previously managed private staging.
    p=run([args[0],"--partial",*args[1:]],timeout=None)
    return {"config":cfg,"summary":(p.stdout+"\n"+p.stderr)[-80000:]}
def action(a,d):
    if a=="status":return status()
    if a=="package-plan":return pkg_plan(d)
    if a=="package-apply":return pkg_apply(d)
    private_root()
    fd=os.open(ROOT/"lock",os.O_CREAT|os.O_RDWR|os.O_NOFOLLOW,0o600)
    try:
        try:fcntl.flock(fd,fcntl.LOCK_EX|fcntl.LOCK_NB)
        except BlockingIOError:raise Error("Another local migration operation is running.") from None
        actions={"generate":generate,"authorize":authorize,"revoke":revoke,"preview":simulate,"verify":lambda d:simulate(d,True),"transfer":transfer}
        if a not in actions:raise Error("Unknown migration action.")
        return actions[a](d)
    finally:os.close(fd)
