"""Samba file server controls and CTDB/OCFS2 preparation, no disk formatting."""
import hashlib
import ipaddress
import json
import os
from pathlib import Path
import re
import shutil
import tempfile
import sys
try:from hostops import *
except ModuleNotFoundError:
    sys.path.append(str(Path(__file__).resolve().parents[1]/"common/haops"))
    from hostops import *

SMB=Path("/etc/samba/smb.conf")
CTDB=Path("/etc/ctdb")
O2CB=Path("/etc/ocfs2/cluster.conf")
STATE=Path("/etc/ice2k/smbha.json")
SAMBA_PACKAGES=("samba","samba-common-bin","winbind","ctdb","samba-vfs-modules")
FS_PACKAGES=("ocfs2-tools",)
SUPPORTED_ROLES=("standalone server","member server")
SETTINGS=("server min protocol","server multi channel support","server smb encrypt","clustering","persistent handles")
CA_OPTIONS={"continuous availability":"yes","kernel oplocks":"no","kernel share modes":"no","posix locking":"no","durable handles":"yes"}

def testparam(key,section=None,path=SMB):
    a=["testparm","-s","--parameter-name="+key]
    if section is not None:a+=["--section-name="+section]
    r=run(a+[str(path)],check=False)
    if r.returncode or re.search(r"unknown parameter|ignoring unknown|not found|error loading",r.stderr,re.I) or not r.stdout.strip():
        return None
    return r.stdout.strip()

def samba_version():
    v=output(["smbd","--version"]);m=re.search(r"\b(\d+)\.(\d+)\.(\d+)",v)
    return tuple(map(int,m.groups())) if m else None

def ensure_file_server(allow_missing=False):
    if installed("samba-ad-dc") or unit("samba-ad-dc")=="active":
        # Debian may install samba-ad-dc as dependency even on member server;
        # use effective Samba role when a config exists.
        if unit("samba-ad-dc")=="active":raise Error("AD DC is never a CTDB file server.")
    if not SMB.exists() and allow_missing:return
    role=testparam("server role")
    if role is None or role.lower() not in SUPPORTED_ROLES:
        raise Error("Only standalone/member Samba file servers; AD DC or unknown config blocked.")

def read_sections(text):
    if "\0" in text or any(line.rstrip().endswith("\\") for line in text.splitlines()):
        raise Error("Complex/continued smb.conf is read-only.")
    sections={}; current=None
    for i,line in enumerate(text.splitlines()):
        section=re.fullmatch(r"\s*\[([^\[\]]+)\]\s*(?:[#;].*)?",line)
        if section:
            current=section[1].strip().lower()
            if current in sections:raise Error("Duplicate section; use dedicated admin workflow.")
            sections[current]={"start":i,"params":{}}
        elif line.strip() and not line.lstrip().startswith(("#",";")):
            m=re.fullmatch(r"\s*([^=]+?)\s*=\s*(.*)",line)
            if not m or current is None:raise Error("Unknown smb.conf syntax; read only.")
            key=" ".join(m[1].lower().split())
            if key in ("include","config file","config backend","registry shares","copy"):
                raise Error("Includes/registry/inheritance are not modified by this assistant.")
            if key in sections[current]["params"]:raise Error("Duplicate parameter.")
            sections[current]["params"][key]=(i,m[2])
    if "global" not in sections:raise Error("No global section.")
    return sections

def edit(text,changes):
    sections=read_sections(text); lines=text.splitlines()
    for sec,params in changes.items():
        if sec not in sections:raise Error("Select an existing simple share.")
        for key,value in params.items():
            current=sections[sec]["params"].get(key)
            if current:lines[current[0]]=f"\t{key} = {value}"
        # insertion calculated on original indices, deferred
    for sec,info in sorted(sections.items(),key=lambda x:x[1]["start"],reverse=True):
        if sec not in changes:continue
        pos=next((x["start"] for x in sections.values() if x["start"]>info["start"]),len(lines))
        additions=[f"\t{k} = {v}" for k,v in changes[sec].items() if k not in info["params"]]
        lines[pos:pos]=additions
    return "\n".join(lines)+"\n"

def validate_smb(path,changes):
    r=run(["testparm","-s",str(path)],check=False)
    if r.returncode or re.search(r"unknown parameter|ignoring unknown|error loading",r.stderr,re.I):
        raise Error("testparm did not accept proposed configuration.")
    for sec,params in changes.items():
        for key,value in params.items():
            actual=testparam(key,sec if sec!="global" else None,path)
            if actual is None or actual.lower()!=value.lower():
                raise Error("Effective parameter differs: "+key)

def mounts():
    p=run(["findmnt","-J","-t","ocfs2","-o","TARGET,SOURCE,FSTYPE,UUID"],check=False)
    try:return json.loads(p.stdout).get("filesystems",[]) if p.returncode==0 else []
    except ValueError:return []

def lock_stack():
    """Aktiver Cluster-Stack von OCFS2: "o2cb", "pcmk" oder None (Modul nicht geladen)."""
    p=Path("/sys/fs/ocfs2/cluster_stack")
    try:return p.read_text().strip() or None
    except OSError:return None

LOCK_REASON=("Gesperrt: OCFS2 mit O2CB kennt POSIX-Sperren (fcntl) nur auf dem eigenen Knoten. "
             "Der Cluster-Lock von CTDB schützt damit nicht vor Split-Brain, Datenverlust ist möglich. "
             "Nötig ist ein Cluster-Stack mit DLM (OCFS2-Stack \"pcmk\").")

def ensure_cluster_locks():
    # flock() ist unter O2CB clusterweit, fcntl() nicht. CTDB sperrt die
    # Datei hinter "cluster lock" mit fcntl().
    if lock_stack()!="pcmk":raise Error(LOCK_REASON)

def exact_mount(path,uuid):
    p=safe_path(path)
    if not p.is_dir() or p.resolve()!=p or not re.fullmatch(r"[0-9a-fA-F-]{32,36}",uuid):
        raise Error("Select a real canonical OCFS2 mountpoint and UUID.")
    r=run(["findmnt","-J","-M",str(p),"-o","TARGET,FSTYPE,UUID"],check=False)
    try:fs=json.loads(r.stdout)["filesystems"]
    except (ValueError,KeyError):raise Error("Shared mount not verified.") from None
    if r.returncode or len(fs)!=1 or fs[0].get("target")!=str(p) or fs[0].get("fstype")!="ocfs2" or str(fs[0].get("uuid") or "").lower()!=uuid.lower():
        raise Error("Required exact OCFS2 mount/UUID missing; never use a local fallback directory.")
    return p

def status():
    version=samba_version(); role=testparam("server role") if SMB.exists() else None
    shares=[]
    if SMB.exists():
        r=run(["testparm","-s","--section-name=global",str(SMB)],check=False)
        # use original flat sections where available, no secret values.
        try:
            sections=read_sections(SMB.read_text())
            for sec in sections:
                if sec not in ("global","homes","printers","print$","ipc$","netlogon","sysvol"):
                    shares.append({"share":sec,"path":testparam("path",sec),"encryption":testparam("server smb encrypt",sec),
                                   "ca":testparam("continuous availability",sec) if version and version>=(4,25,0) else None})
        except (OSError,Error):pass
    return {"version":version,"role":role,"settings":{k:testparam(k) for k in SETTINGS} if role else {},
            "shares":shares,"packages":{p:version_package(p) for p in SAMBA_PACKAGES+FS_PACKAGES},
            "services":{p:unit(p) for p in ("smbd","winbind","ctdb","o2cb","samba-ad-dc")},
            "ocfs2":mounts(),"o2cb":output(["o2cb","list-clusters"]) if installed("ocfs2-tools") else "Not installed",
            "ctdb_status":output(["ctdb","status"]) if installed("ctdb") else "Not installed",
            "ctdb_ips":output(["ctdb","ip","-v"]) if installed("ctdb") else "Not installed",
            "lock_stack":lock_stack(),"locks_safe":lock_stack()=="pcmk","lock_reason":"" if lock_stack()=="pcmk" else LOCK_REASON,
            "managed_ctdb":STATE.is_file() and not STATE.is_symlink(),
            "persistent_handles_experimental":True}

def version_package(p):return run(["dpkg-query","-W","-f=${Version}",p],check=False).stdout.strip()

def package_plan(data):
    ensure_file_server(allow_missing=True)
    group=data["group"]
    if group=="samba":
        pkgs=SAMBA_PACKAGES;release="trixie-backports"
    elif group=="ocfs2":
        pkgs=FS_PACKAGES;release=None
    else:raise Error("Unknown package group.")
    args,plan,h=apt_preview(pkgs,release)
    if group=="samba":
        # Each Samba binary package must resolve to the same 4.25 release.
        versions=[]
        for p in pkgs:
            m=re.search(r"^Inst "+re.escape(p)+r"(?:\s+\[[^\]]+\])?\s+\(([^\s]+)",plan,re.M)
            v=m[1] if m else version_package(p)
            if not re.match(r"^(?:\d+:)?4\.25\.",v):raise Error("Samba 4.25 from configured backports not available for "+p)
            versions.append(v)
        if len(set(versions))!=1:raise Error("Samba binary versions differ.")
    return {"group":group,"plan":plan,"hash":h}

def package_apply(data):
    plan=package_plan(data)
    if plan["hash"]!=data["hash"] or data.get("maintenance") is not True:
        raise Error("Review exact plan and maintenance window.")
    pkgs=SAMBA_PACKAGES if plan["group"]=="samba" else FS_PACKAGES
    apt_apply(pkgs,"trixie-backports" if plan["group"]=="samba" else None,plan["hash"])
    return status()

def require_stopped():
    ensure_file_server()
    if any(unit(x)!="inactive" for x in ("smbd","ctdb","samba-ad-dc")):
        raise Error("Stop Samba/CTDB on affected nodes before configuration changes.")

def policy_changes(data):
    ensure_file_server()
    scope=data.get("share","").strip().lower()
    if scope:
        safe_name(scope,80)
        if scope in ("global","homes","printers","print$","ipc$","netlogon","sysvol"):
            raise Error("Select ordinary existing disk share.")
        if data.get("ca_disable") is True:
            if not samba_version() or samba_version()<(4,25,0) or testparam("continuous availability",scope) is None:
                raise Error("CA option unavailable.")
            return {scope:{"continuous availability":"no"}}
        if data.get("encryption") not in ("required","desired","if_required"):
            raise Error("Choose encryption policy.")
        return {scope:{"server smb encrypt":data["encryption"]}}
    changes={}
    if data.get("multichannel") in ("yes","no"):changes["server multi channel support"]=data["multichannel"]
    if data.get("encryption") in ("required","desired","if_required"):changes["server smb encrypt"]=data["encryption"]
    if data.get("min_protocol")=="SMB3_00":changes["server min protocol"]="SMB3_00"
    if not changes:raise Error("No supported settings selected.")
    return {"global":changes}

def prepare_changes(changes):
    trusted_file(SMB);old=SMB.read_text();new=edit(old,changes)
    fd,tmp=tempfile.mkstemp(prefix=".ice2k-smb-",dir=SMB.parent)
    try:
        with os.fdopen(fd,"w") as f:f.write(new)
        validate_smb(Path(tmp),changes)
    finally:Path(tmp).unlink(missing_ok=True)
    return {"hash":digest(old),"changes":changes},new

def ca_changes(data):
    ensure_cluster_locks()
    ensure_file_server()
    v=samba_version()
    if not v or v<(4,25,0) or testparam("persistent handles") is None:
        raise Error("Samba 4.25+ and actual persistent handles support required.")
    share=safe_name(data["share"].lower(),80)
    if share in ("global","homes","printers","print$","ipc$","netlogon","sysvol") or data.get("exclusive") is not True or data.get("all_nodes") is not True:
        raise Error("Only explicitly verified SMB-only dedicated disk share and identical node config.")
    mount=exact_mount(data["mount"],data["uuid"])
    path=testparam("path",share)
    if not path or not safe_path(path).is_dir() or not safe_path(path).resolve().is_relative_to(mount) or safe_path(path).resolve()==mount:
        raise Error("Share must be dedicated subdirectory of verified OCFS2 mount.")
    if testparam("clustering")!="Yes" and str(testparam("clustering")).lower()!="yes":
        raise Error("CTDB clustering must already be configured.")
    return {"global":{"persistent handles":"yes"},share:CA_OPTIONS}

def preview(data):
    changes=ca_changes(data) if data.get("ca") is True else policy_changes(data)
    result,_=prepare_changes(changes);return result

def apply_policy(data):
    require_stopped()
    if data.get("maintenance") is not True:raise Error("Approve maintenance and consistent settings.")
    changes=ca_changes(data) if data.get("ca") is True else policy_changes(data)
    result,new=prepare_changes(changes)
    if result["hash"]!=data.get("hash"):raise Error("Configuration changed; review again.")
    backup=atomic_replace(SMB,new,result["hash"],lambda p:validate_smb(p,changes))
    return status()|{"backup":backup}

def ip(s):
    try:a=ipaddress.IPv4Address(s)
    except (ValueError,TypeError) as exc:raise Error("Use IPv4 addresses.") from exc
    if a.is_loopback or a.is_link_local or a.is_unspecified or a.is_multicast or a.is_reserved:raise Error("Use unicast IPv4.")
    return a

def cluster_plan(data):
    cluster=safe_name(data["cluster"],16)
    node_rows=[row.split(",") for row in data["nodes"].split()]
    if not 2<=len(node_rows)<=16 or any(len(row)!=2 for row in node_rows):raise Error("Enter 2–16 hostname,privateIP pairs.")
    names=[safe_name(x[0],63) for x in node_rows];ips=[ip(x[1]) for x in node_rows]
    if len(set(names))!=len(names) or len(set(ips))!=len(ips):raise Error("Duplicate nodes.")
    interface=safe_name(data["interface"],15)
    try:public=[ipaddress.IPv4Interface(x) for x in data["public"].split()]
    except ValueError as exc:raise Error("Public addresses need IPv4/prefix.") from exc
    if not public or len({x.ip for x in public})!=len(public):raise Error("Unique public addresses required.")
    for a in public:
        ip(str(a.ip))
        if not 1<=a.network.prefixlen<=30 or a.ip in (a.network.network_address,a.network.broadcast_address) or any(x in a.network for x in ips):
            raise Error("Public VIPs must be on network separate from private cluster addresses.")
    mount=safe_path(data["mount"])
    if mount==Path("/") or not re.fullmatch("[0-9a-fA-F-]{32,36}",data["uuid"]):raise Error("OCFS2 mount and UUID required.")
    block=f"cluster:\n\tnode_count = {len(names)}\n\tname = {cluster}\n\theartbeat_mode = local\n\n"
    for i,(n,a) in enumerate(zip(names,ips)):
        block+=f"node:\n\tip_port = 7777\n\tip_address = {a}\n\tnumber = {i}\n\tname = {n}\n\tcluster = {cluster}\n\n"
    return {"cluster.conf":block,"nodes":"\n".join(map(str,ips))+"\n",
            "public_addresses":"\n".join(f"{a} {interface}" for a in public)+"\n",
            "ctdb.conf":f"[cluster]\n\tcluster lock = {mount}/.ice2k-ctdb-lock\n",
            "mount":str(mount),"uuid":data["uuid"],"names":names,"private":[str(a) for a in ips],"public":[str(a.ip) for a in public]}
def write_o2cb(data):
    ensure_cluster_locks()
    require_stopped()
    if not installed("ocfs2-tools") or unit("o2cb")=="active" or data.get("confirm") is not True:
        raise Error("Need installed O2CB, stopped services and explicit confirmation.")
    plan=cluster_plan(data)
    if O2CB.exists() or O2CB.is_symlink():raise Error("Existing OCFS2 configuration never overwritten.")
    if output(["hostname"]) not in plan["names"]:raise Error("Exact local hostname must be in cluster.")
    write_new(O2CB,plan["cluster.conf"],0o644)
    return status()

def register_o2cb(data):
    ensure_cluster_locks()
    require_stopped()
    cluster=safe_name(data["cluster"],16)
    if not installed("ocfs2-tools") or not O2CB.is_file() or O2CB.is_symlink() or data.get("confirm") is not True:
        raise Error("Prepare O2CB membership and confirm all nodes first.")
    trusted_file(O2CB)
    if cluster not in output(["o2cb","list-clusters"]).split():
        raise Error("Unknown O2CB cluster.")
    # Do not replace runtime membership if a cluster is already registered.
    active=Path("/sys/kernel/config/cluster")
    if active.is_dir() and any(active.iterdir()):
        raise Error("An O2CB cluster is already registered. No modification.")
    run(["modprobe","ocfs2"])
    run(["o2cb","register-cluster",cluster],timeout=120)
    return status()

def configure_ctdb(data):
    ensure_cluster_locks()
    require_stopped()
    if not all(installed(p) for p in ("ctdb","ocfs2-tools")):
        raise Error("Install matching Samba/CTDB and OCFS2 tools.")
    if data.get("lock_tested") is not True or data.get("all_nodes") is not True:
        raise Error("Confirm same mounted shared OCFS2, cross-node lock test and consistent AD/SID/idmap/config; no competing public IP.")
    if STATE.exists() or STATE.is_symlink():
        raise Error("Existing managed CTDB configuration; no overwrite.")
    plan=cluster_plan(data)
    mount=exact_mount(plan["mount"],plan["uuid"])
    if not O2CB.is_file() or O2CB.is_symlink() or output(["hostname"]) not in plan["names"]:
        raise Error("Prepared O2CB membership required.")
    listed=run(["o2cb","list-nodes",data["cluster"],"--oneline"],check=False)
    if listed.returncode or any(not re.search(r"(?<![\w.-])"+re.escape(n)+r"(?![\w.-])",listed.stdout) for n in plan["names"]+plan["private"]):
        raise Error("O2CB membership not verified.")
    addresses=json.loads(run(["ip","-j","address"]).stdout); allips=set();ifaces=set()
    for dev in addresses:
        ifaces.add(dev["ifname"])
        allips.update(a["local"] for a in dev.get("addr_info",[]) if a.get("family")=="inet")
    if len(allips & set(plan["private"]))!=1 or allips & set(plan["public"]) or data["interface"] not in ifaces:
        raise Error("Exactly one CTDB private address local, public IPs free, client interface present.")
    # Existing customized files are never replaced. Default conffiles may change
    # only when matching dpkg checksum and with a backup.
    previous={key:default_conffile(CTDB/key,"ctdb") for key in ("ctdb.conf","nodes","public_addresses")}
    changes={"global":{"clustering":"yes"}}
    p,new=prepare_changes(changes)
    mount_unit=run(["systemd-escape","--path","--suffix=mount",str(mount)]).stdout.strip()
    # Both processes must stop if the actual mount disappears, and verify
    # FSTYPE/UUID on every service start. No boot-time independent smbd.
    def dropin(unit_name):
        return Path("/etc/systemd/system")/(unit_name+".service.d")/"90-ice2k-ocfs2.conf"
    for u in ("ctdb","smbd"):
        if dropin(u).exists() or dropin(u).is_symlink():raise Error("Existing service mount guard.")
    if unit("ctdb")!="inactive" or unit("smbd")!="inactive":raise Error("Cluster started during preview.")
    lock=mount/".ice2k-ctdb-lock"
    if lock.is_symlink() or lock.exists() and not lock.is_file():raise Error("Invalid mutex file.")
    # systemd-escape ensures a valid unit; helper path installed with package.
    helper=Path(__file__).resolve().with_name("smb_guard.py")
    if not helper.is_file():raise Error("Install console before configuration.")
    root_dir(helper.parent)
    guard=f"[Unit]\nRequiresMountsFor={mount}\nBindsTo={mount_unit}\nAfter={mount_unit}\n[Service]\nExecStartPre=/usr/bin/python3 -I {helper} {mount} {plan['uuid']}\n"
    run(["systemctl","disable","smbd.service","ctdb.service"])
    for k,h in previous.items():
        if h is None:write_new(CTDB/k,plan[k],0o644)
        else:atomic_replace(CTDB/k,plan[k],h)
    backup=atomic_replace(SMB,new,p["hash"],lambda f:validate_smb(f,changes))
    for u in ("ctdb","smbd"):write_new(dropin(u),guard,0o644)
    write_new(STATE,json.dumps({k:plan[k] for k in ("mount","uuid","private","public")},indent=2)+"\n",0o600)
    run(["systemctl","daemon-reload"])
    return status()|{"backup":backup,"message":"Configured only. Start CTDB explicitly on prepared nodes; verify status before enabling Samba event."}

def ctdb_action(action,data):
    ensure_file_server()
    if data.get("confirm") is not True or not STATE.is_file() or STATE.is_symlink():
        raise Error("Only assistant-managed CTDB after confirmation.")
    trusted_file(STATE);state=json.loads(STATE.read_text())
    if action in ("start","samba"):
        ensure_cluster_locks()
        exact_mount(state["mount"],state["uuid"])
        if str(testparam("clustering")).lower()!="yes":raise Error("Samba clustering not configured.")
    if action=="start":
        run(["systemctl","start","ctdb.service"],timeout=180)
    elif action=="samba":
        if data.get("cluster_verified") is not True or unit("ctdb")!="active":
            raise Error("Verify all nodes healthy, share mount/lock and CTDB public IP ownership.")
        health=run(["ctdb","status"],check=False)
        if health.returncode or not re.search(r"Recovery mode:\s*NORMAL\b",health.stdout,re.I) or len(re.findall(r"^pnn:\s*\d+\s+\S+\s+OK\b",health.stdout,re.M))!=len(state["private"]):
            raise Error("CTDB does not report all expected nodes OK and normal recovery mode.")
        # Native CTDB event management; never start an independent Samba.
        run(["ctdb","event","script","enable","legacy","50.samba"])
    elif action=="stop":
        # Stop local SMB first; CTDB removes/reassigns public IPs.
        run(["systemctl","stop","smbd.service"],timeout=180)
        run(["systemctl","stop","ctdb.service"],timeout=180)
    else:raise Error("Unsupported action.")
    return status()
