"""DRBD 9 local storage replica inventory and cautious configuration."""
import ipaddress,json,os,re,stat,sys,tempfile
from pathlib import Path
if not Path(__file__).with_name("hostops.py").exists():sys.path.append(str(Path(__file__).resolve().parents[1]/"common/haops"))
from hostops import Error,run,output,installed,version,safe_name,safe_path,root_dir,trusted_file,digest,write_new,apt_preview,apt_apply,unit
CONF=Path("/etc/drbd.d")
STATE=Path("/var/lib/ice2k/drbdmgr")
PACKAGES=["drbd-utils","lvm2"]
def kernel_version():
    # Version of running module if present; never infer it from utilities.
    p=Path("/sys/module/drbd/version")
    v=p.read_text().strip() if p.is_file() else output(["modinfo","-F","version","drbd"])
    m=re.match(r"^(\d+)\.(\d+)\.(\d+)",v)
    return tuple(map(int,m.groups())) if m else None
def require9():
    k=kernel_version()
    if not k or k<(9,0,18):raise Error("DRBD kernel 9.0.18+ required for quorum/tiebreaker; install compatible module independently. No automatic DKMS/repository.")
    if not installed("drbd-utils"):raise Error("Install DRBD utilities.")
def parse_status(raw):
    rows=json.loads(raw)
    if not isinstance(rows,list):raise Error("Unrecognized DRBD output.")
    out=[]
    for r in rows:
        if not isinstance(r,dict) or not isinstance(r.get("name"),str):raise Error("Unrecognized DRBD resource.")
        out.append({"name":r["name"],"role":r.get("role"),"suspended":r.get("suspended"),
          "devices":[{k:d.get(k) for k in ("volume","minor","disk-state","client","quorum","size","read","written")} for d in r.get("devices",[])],
          "connections":[{k:c.get(k) for k in ("name","peer-node-id","connection-state","peer-role")}|
            {"peer_devices":[{k:d.get(k) for k in ("volume","replication-state","peer-disk-state","peer-client","out-of-sync","percent-in-sync")} for d in c.get("peer-devices",[])]} for c in r.get("connections",[])]})
    return out
def runtime():
    p=run(["drbdsetup","status","--json","--statistics"],check=False)
    if p.returncode:raise Error("DRBD 9 runtime status unavailable; load compatible module and refresh.")
    return parse_status(p.stdout)
def status():
    k=kernel_version(); resources=None; message=""
    if k and k>=(9,0,18) and installed("drbd-utils"):
        try:resources=runtime()
        except (Error,ValueError,TypeError):message="DRBD 9 status unavailable."
    else:message="Missing or older kernel module: read-only."
    proc=Path("/proc/drbd")
    return {"kernel": ".".join(map(str,k)) if k else None,"utilities":version("drbd-utils"),"resources":resources,
            "legacy":proc.read_text()[:10000] if resources is None and proc.is_file() else None,
            "configurations":sorted(p.stem for p in CONF.glob("*.res")),"drbd_service":unit("drbd"),"message":message}
def package_plan():
    _,p,h=apt_preview(PACKAGES)
    return {"plan":p,"hash":h}
def package_apply(d):
    if d.get("maintenance") is not True:raise Error("Maintenance confirmation required.")
    apt_apply(PACKAGES,None,d["hash"]);return status()
def ip(s):
    try:a=ipaddress.IPv4Address(s)
    except ValueError as e:raise Error("Use unicast IPv4.") from e
    if a.is_loopback or a.is_link_local or a.is_multicast or a.is_reserved or a.is_unspecified:raise Error("Use unicast IPv4.")
    return str(a)
def lv_path(s):
    p=safe_path(s)
    # Dedicated LVs only, not whole disks, multipath LUNs, /dev/mapper aliases or arbitrary files.
    if len(p.parts)!=4 or p.parts[:2]!=("/","dev") or p.parts[2] in ("disk","mapper","block","char"):
        raise Error("Use a dedicated local LVM volume /dev/VG/LV.")
    safe_name(p.parts[2]);safe_name(p.parts[3]);return str(p)
def make_plan(d):
    name=safe_name(d["name"],32)
    if not re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_-]*",name):raise Error("Simple resource name required.")
    if not re.fullmatch(r"[0-9]{1,5}",str(d["minor"])) or not 0<=int(d["minor"])<=4095:raise Error("DRBD minor 0–4095.")
    if not re.fullmatch(r"[0-9]{1,5}",str(d["port"])) or not 1024<=int(d["port"])<=65535:raise Error("TCP port 1024–65535.")
    if not re.fullmatch(r"[0-9]{1,18}",str(d["bytes"])) or int(d["bytes"])<128*1024*1024:raise Error("Exact backing LV size in bytes (minimum 128 MiB).")
    rows=[x.split(",") for x in d["nodes"].split()]
    if len(rows)!=3 or any(len(x)!=3 for x in rows):raise Error("Three hostname,IP,/dev/VG/LV (or none) triples required.")
    nodes=[{"name":safe_name(n,63),"ip":ip(a),"disk":None if disk=="none" else lv_path(disk)} for n,a,disk in rows]
    if len({n["name"] for n in nodes})!=3 or len({n["ip"] for n in nodes})!=3 or sum(n["disk"] is not None for n in nodes) not in (2,3):raise Error("Three unique nodes; two or three dedicated data volumes.")
    text=f"resource {name} {{\n  options {{ auto-promote no; quorum majority; on-no-quorum io-error; on-no-data-accessible io-error; }}\n  net {{ protocol C; allow-two-primaries no; }}\n"
    for i,n in enumerate(nodes):
        text+=f"  on {n['name']} {{\n    node-id {i};\n    device /dev/drbd{int(d['minor'])};\n    disk {n['disk'] or 'none'};\n    address ipv4 {n['ip']}:{int(d['port'])};\n"
        if n["disk"]:text+="    meta-disk internal;\n"
        text+="  }\n"
    text+="  connection-mesh { hosts "+" ".join(n["name"] for n in nodes)+"; }\n}\n"
    return {"name":name,"minor":int(d["minor"]),"size":int(d["bytes"]),"nodes":nodes,"config":text,"hash":digest(text)}
def local_node(plan):
    h=output(["hostname"]);node=next((x for x in plan["nodes"] if x["name"]==h),None)
    if not node:raise Error("Exact local hostname must be in plan.")
    interfaces=json.loads(run(["ip","-j","address"]).stdout)
    ips={a["local"] for i in interfaces for a in i.get("addr_info",[]) if a.get("family")=="inet"}
    if node["ip"] not in ips:raise Error("Replication address is not local.")
    return node
def blank_lv(path,size):
    p=Path(lv_path(path))
    if not p.is_block_device():raise Error("Backing LV is not an existing block device.")
    dev=p.resolve()
    data=json.loads(run(["lsblk","-J","-b","-o","PATH,TYPE,SIZE,FSTYPE,MOUNTPOINTS,RO",str(dev)]).stdout)["blockdevices"]
    if len(data)!=1:raise Error("Ambiguous backing device.")
    x=data[0]
    if x.get("type")!="lvm" or x.get("children") or x.get("fstype") or any(x.get("mountpoints") or []) or x.get("ro") not in (0,False) or int(x.get("size",0))!=size:
        raise Error("LV is not unused writable LVM of exact size.")
    st=dev.stat()
    holders=Path(f"/sys/dev/block/{os.major(st.st_rdev)}:{os.minor(st.st_rdev)}/holders")
    if not holders.is_dir() or any(holders.iterdir()):raise Error("Backing volume has holders or unknown use.")
    for line in Path("/proc/swaps").read_text().splitlines()[1:]:
        if line.split() and Path(line.split()[0]).resolve()==dev:raise Error("Backing LV is swap.")
    sig=json.loads(run(["wipefs","-n","-J",str(dev)]).stdout)
    if sig.get("signatures")!=[]:raise Error("Existing signature: no automatic modification.")
    return str(dev)
def ensure_inactive(plan):
    if any(r["name"]==plan["name"] or any(d.get("minor")==plan["minor"] for d in r["devices"]) for r in runtime()):
        raise Error("Resource or minor already active.")
    if Path(f"/dev/drbd{plan['minor']}").exists():raise Error("DRBD device already exists.")
def validate_config(plan):
    with tempfile.TemporaryDirectory() as tmp:
        f=Path(tmp)/"candidate.res";f.write_text(plan["config"])
        run(["drbdadm","-c",str(f),"dump",plan["name"]])
def preview(d):
    require9();p=make_plan(d);local=local_node(p);ensure_inactive(p)
    if local["disk"]:blank_lv(local["disk"],p["size"])
    validate_config(p);return p
def create(d):
    if d.get("independent") is not True or d.get("all_nodes") is not True or d.get("confirm")!=d.get("name"):raise Error("Confirm independent local LVs, exact size/plan and type resource name.")
    p=preview(d)
    if p["hash"]!=d.get("hash"):raise Error("Plan changed.")
    if unit("drbd")!="inactive" or run(["systemctl","is-enabled","drbd.service"],check=False).stdout.strip() not in ("disabled","masked"):
        raise Error("Disable independent DRBD service before writing resource.")
    target=CONF/(p["name"]+".res");record=STATE/(p["name"]+".json")
    if target.exists() or target.is_symlink() or record.exists() or record.is_symlink():raise Error("Existing resource/record never overwritten.")
    # Validate that adding the resource to the installed configuration will not
    # collide with any other resource; standalone parse alone is insufficient.
    existing=output(["drbdadm","dump","all"])
    if existing.startswith("Unavailable") or re.search(r"\bresource\s+"+re.escape(p["name"])+r"\b|\bminor\s+"+str(p["minor"])+r"\b|/dev/drbd"+str(p["minor"])+r"\b",existing):
        raise Error("Existing global configuration unavailable or name/minor collision.")
    write_new(target,p["config"],0o600)
    # No disk or runtime mutation; report partial setup on failure.
    try:run(["drbdadm","dump",p["name"]])
    except Error:
        target.unlink();raise
    write_new(record,json.dumps(p,indent=2)+"\n",0o600)
    return status()
def managed(name):
    name=safe_name(name,32);file=CONF/(name+".res");record=STATE/(name+".json")
    trusted_file(file);trusted_file(record)
    p=json.loads(record.read_text())
    if p["name"]!=name or p["hash"]!=digest(file.read_text()) or p["config"]!=file.read_text():raise Error("Managed file changed.")
    return p,file
def metadata(d):
    require9();p,file=managed(d["name"]);local=local_node(p);ensure_inactive(p)
    if not local["disk"]:raise Error("Diskless witness needs no metadata.")
    if d.get("confirm")!=p["name"] or d.get("empty") is not True:raise Error("Type resource name and confirm fresh unused local LV; metadata write.")
    blank_lv(local["disk"],p["size"])
    run(["drbdadm","-c",str(file),"create-md",p["name"]],timeout=180)
    return status()
def start_secondary(d):
    require9();p,file=managed(d["name"]);local_node(p);ensure_inactive(p)
    if d.get("confirm")!=p["name"] or d.get("ready") is not True:raise Error("Confirm metadata prepared on data nodes and no competing owner.")
    run(["drbdadm","-c",str(file),"up",p["name"]],timeout=180)
    return status()
def load_module(d):
    require9()
    if d.get("confirm") is not True:raise Error("Confirm loading the compatible module.")
    run(["modprobe","drbd"]);return status()
def stop_secondary(d):
    require9();p,file=managed(d["name"])
    if d.get("confirm")!=p["name"] or d.get("ready") is not True:raise Error("Confirm no workload or cluster owner on any node.")
    r=next((x for x in runtime() if x["name"]==p["name"]),None)
    if not r or r["role"]!="Secondary" or any(c["peer-role"]=="Primary" or c["connection-state"]=="Connected" and c["peer-role"]!="Secondary" for c in r["connections"]):
        raise Error("Only local Secondary with no visible Primary and known connected peer roles can be stopped.")
    run(["drbdadm","-c",str(file),"down",p["name"]],timeout=180);return status()
def cluster_config(d):
    require9();p,file=managed(d["name"]);local_node(p)
    ident=safe_name(d["id"],32)
    if d.get("fencing_tested") is not True or d.get("all_nodes") is not True or d.get("confirm")!=ident:
        raise Error("Confirm tested fencing, synchronized data, identical DRBD files, exclusive Pacemaker ownership and type resource ID.")
    # Reuse installed cluster manager's read-only worker; no copied safety rules or
    # importing untrusted source directories into the privileged process.
    worker=Path("/usr/lib/ice2k/clustermgr/worker.py");trusted_file(worker)
    r=run(["/usr/bin/python3","-I",str(worker)],data=json.dumps({"action":"status","data":{}}),timeout=120)
    reply=json.loads(r.stdout);c=reply.get("result",{}).get("cluster")
    if not reply.get("ok") or not c or not c.get("quorate") or not c.get("stonith_enabled") or not c.get("quorum_policy_safe") or c.get("maintenance"):
        raise Error("Quorate fenced Pacemaker cluster with safe policy required.")
    if {n["name"] for n in c["nodes"]}!={n["name"] for n in p["nodes"]} or not all(n["online"] and not n["unclean"] and not n["standby"] for n in c["nodes"]):
        raise Error("All three DRBD participants must be online clean Pacemaker members.")
    if not any(r["id"] in c["fence_devices"] and r["active"] and not r["failed"] for r in c["resources"]):
        raise Error("No active healthy fencing device.")
    if any(x in c["workload_ids"]+c["fence_devices"] for x in (ident,ident+"-clone")):raise Error("Resource ID collision.")
    if unit("drbd")!="inactive":raise Error("Independent drbd.service must be stopped.")
    if run(["systemctl","is-enabled","drbd.service"],check=False).stdout.strip() not in ("disabled","masked"):raise Error("Disable independent DRBD service.")
    ensure_inactive(p)
    # Atomic PCS creation, disabled; no filesystem mount, promotion or enable.
    run(cluster_args(ident,p["name"]),timeout=180)
    return status()
def cluster_args(ident,name):
    return ["pcs","resource","create",safe_name(ident,32),"ocf:linbit:drbd","drbd_resource="+safe_name(name,32),
            "drbdconf=/etc/drbd.d/"+name+".res","op","start","interval=0s","timeout=40s","stop","interval=0s","timeout=100s",
            "monitor","interval=29s","timeout=20s","role=Promoted","monitor","interval=31s","timeout=20s","role=Unpromoted",
            "promotable","promoted-max=1","promoted-node-max=1","clone-max=3","clone-node-max=1","notify=true","--disabled"]
