"""Conservative local Pacemaker/Corosync management; no forced recovery."""
import ipaddress
import hashlib
import fcntl
import os
import shlex
import tempfile
import json
import socket
import re
import subprocess
from pathlib import Path
import xml.etree.ElementTree as ET

PACKAGES = ("pacemaker", "pacemaker-cli-utils", "corosync", "pcs", "resource-agents", "corosync-qdevice")
OPTIONAL = {"witness": ("pcs", "corosync-qnetd"), "ipmi": ("fence-agents-ipmilan",), "vrrp": ("keepalived",)}
FENCE_DIR = Path("/etc/ice2k/cluster-fence")
VRRP_FILE = Path("/etc/keepalived/keepalived.conf")
ENV = {"PATH": "/usr/sbin:/usr/bin:/sbin:/bin", "LC_ALL": "C", "HOME": "/root",
       "DEBIAN_FRONTEND": "noninteractive"}
class Error(ValueError):
    pass

def run(argv, *, check=True, data=None, timeout=60):
    try:
        p = subprocess.run(argv, input=data, stdin=subprocess.DEVNULL if data is None else None,
                           capture_output=True, text=True, errors="replace", timeout=timeout, env=ENV)
    except (OSError, subprocess.TimeoutExpired) as exc:
        raise Error(f"{argv[0]} unavailable or timed out. Refresh before retrying.") from exc
    if check and p.returncode:
        # Never return stdout/stderr of credentials/fencing/CIB operations.
        raise Error(f"{argv[0]} failed (exit {p.returncode}). Refresh before retrying.")
    return p

def name(value, maxlen=63):
    if not isinstance(value, str) or not re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_.-]*", value) or len(value)>maxlen:
        raise Error("Invalid cluster, node or resource name.")
    return value

def nodes(value):
    vals = [name(x, 253) for x in value.split()]
    if not 2 <= len(vals) <= 16 or len({x.lower() for x in vals}) != len(vals) or any(not re.fullmatch(r"[a-zA-Z0-9](?:[a-zA-Z0-9-]*[a-zA-Z0-9])?(?:\.[a-zA-Z0-9](?:[a-zA-Z0-9-]*[a-zA-Z0-9])?)*", x) for x in vals):
        raise Error("Select 2–16 distinct nodes.")
    return vals

def installed(p):
    r = run(["dpkg-query", "-W", "-f=${db:Status-Status}", p], check=False)
    return r.returncode==0 and r.stdout.strip()=="installed"

def unit(u):
    r=run(["systemctl", "is-active", u],check=False)
    return r.stdout.strip() or "unknown"

def prereqs():
    return {"missing":[p for p in PACKAGES if not installed(p)],
            "services":{u:unit(u+".service") for u in ("pcsd","pacemaker","corosync","corosync-qdevice","corosync-qnetd","keepalived","ctdb","o2cb","dlm")}}

def install(expected):
    missing=prereqs()["missing"]
    if missing!=expected:
        raise Error("Packages changed; refresh and approve again.")
    if missing:
        run(["apt-get","update"],timeout=None)
        a=["apt-get","--no-remove","install",*missing]
        plan=run([a[0],"-s",*a[1:]],timeout=180)
        if re.search(r"^Remv |^Purg ", plan.stdout,re.M):
            raise Error("APT would remove existing packages.")
        run([a[0],"-y",*a[1:]],timeout=None)
    return status()

def require_new_node():
    if Path("/etc/corosync/corosync.conf").exists() or any(
        unit(u+".service")!="inactive" for u in ("pacemaker","corosync")
    ):
        raise Error("Existing configuration or non-inactive cluster services; no initialization.")

def password(value):
    if not isinstance(value,str) or not 12<=len(value)<=128 or any(c in value for c in ("\n","\r",":","\0")) or not value.isprintable():
        raise Error("Password: 12–128 printable characters, no colon or control characters.")
    return value

def prepare(data):
    require_new_node()
    if prereqs()["missing"]:
        raise Error("Install prerequisite packages first.")
    # Existing cluster node is never reset. Password is written on stdin.
    run(["chpasswd"],data="hacluster:"+password(data["password"])+"\n")
    run(["systemctl","enable","--now","pcsd.service"],timeout=180)
    return status()

def setup(data):
    require_new_node()
    if prereqs()["missing"] or unit("pcsd.service")!="active":
        raise Error("Prepare this node first.")
    hosts=nodes(data["nodes"]); cluster=name(data["name"])
    if len(hosts)==2 and data.get("witness_planned") is not True:
        raise Error("Two nodes require an independently planned witness; workload activation is blocked until connected.")
    # Refuse aliases of the same host, ambiguous addresses and a list without
    # the local node. This is DNS validation, not cryptographic node identity.
    addresses = []
    for host in hosts:
        try:
            ips={r[4][0] for r in socket.getaddrinfo(host,None,socket.AF_INET)}
        except OSError as exc:
            raise Error("All node names must resolve to one dedicated IPv4 address.") from exc
        if len(ips)!=1 or ipaddress.IPv4Address(next(iter(ips))).is_loopback:
            raise Error("All node names must resolve to one dedicated non-loopback IPv4 address.")
        addresses.append(next(iter(ips)))
    local={a["local"] for dev in json.loads(run(["ip","-j","address"]).stdout)
           for a in dev.get("addr_info",[]) if a.get("family")=="inet"}
    if len(set(addresses))!=len(hosts) or len(set(addresses)&local)!=1:
        raise Error("Node addresses must be distinct and include exactly one local node.")
    # PCS refuses existing remote cluster configuration without --force.
    # getpass reads stdin when there is no tty. Do not pass password as argv.
    run(["pcs","host","auth",*hosts,"-u","hacluster"], data=password(data["password"])+"\n", timeout=180)
    # No --force, no fencing/quorum policy changes, no resources created.
    run(["pcs","cluster","setup",cluster,*hosts,"--start","--enable"],timeout=300)
    return status()

def yes(v):
    return str(v).lower() in ("true","yes","1","on")

def parse_status(monitor,cib):
    root=ET.fromstring(monitor); conf=ET.fromstring(cib)
    dc=root.find("./summary/current_dc")
    ns=[]
    for n in root.findall("./nodes/node"):
        ns.append({"name":n.get("name",""),"online":yes(n.get("online")),"standby":yes(n.get("standby")),
                   "maintenance":yes(n.get("maintenance")),"unclean":yes(n.get("unclean"))})
    resources=[]
    for r in root.findall("./resources//resource"):
        resources.append({"id":r.get("id",""),"agent":r.get("resource_agent",""),"role":r.get("role",""),
                          "active":yes(r.get("active")),"failed":yes(r.get("failed")),
                          "pending":bool(r.get("pending")) and r.get("pending") not in ("false","none",""),
                          "managed":yes(r.get("managed","true")),"blocked":yes(r.get("blocked")),
                          "nodes":", ".join(n.get("name","") for n in r.findall("node"))})
    props={}
    for n in conf.findall("./configuration/crm_config/cluster_property_set/nvpair"):
        props.setdefault(n.get("name"),[]).append(n.get("value"))
    def allprop(k,default,pred):
        return all(pred(v) for v in props.get(k,[default]))
    fence=conf.findall("./configuration/resources//primitive[@class='stonith']")
    # Configuration is NOT evidence that fencing actually works.
    stonith=allprop("stonith-enabled","true",yes)
    quorum_policy=allprop("no-quorum-policy","stop",lambda v:v in ("stop","demote"))
    maintenance=not allprop("maintenance-mode","false",lambda v:not yes(v))
    primitives=conf.findall("./configuration/resources//primitive")
    simple={r.get("id",""):("vip" if r.get("class")=="ocf" and r.get("provider")=="heartbeat" and r.get("type")=="IPaddr2" else "service")
            for r in conf.findall("./configuration/resources/primitive")
            if r.get("class")=="systemd" and r.get("type") in STATELESS or
               r.get("class")=="ocf" and r.get("provider")=="heartbeat" and r.get("type")=="IPaddr2"}
    constraints=[{"id":x.get("id",""),"type":x.tag,"resource":x.get("rsc",x.get("first","")),
                  "target":x.get("with-rsc",x.get("then",x.get("node",""))),"score":x.get("score","")}
                 for x in conf.findall("./configuration/constraints/*")]
    return {"simple":simple,"constraints":constraints,"workload_ids":[r.get("id","") for r in primitives if r.get("class")!="stonith"],
            "quorate":dc is not None and yes(dc.get("with_quorum")) and yes(dc.get("present")),
            "stonith_enabled":stonith,"fence_devices":[r.get("id","") for r in fence],
            "quorum_policy_safe":quorum_policy,"maintenance":maintenance,
            "nodes":ns,"resources":resources,"failures":bool(root.findall("./failures/failure"))}

def status():
    env=prereqs()
    env["optional"]={k:[p for p in v if not installed(p)] for k,v in OPTIONAL.items()}
    env["vrrp_managed"]=managed_vrrp()
    if env["missing"]:
        return env | {"cluster":None,"message":"Cluster prerequisites missing."}
    a=run(["crm_mon","--one-shot","--output-as=xml","--inactive"],check=False)
    b=run(["cibadmin","--query"],check=False)
    if a.returncode or b.returncode:
        return env | {"cluster":None,"message":"Cluster state unavailable; not assumed safe."}
    try:
        c=parse_status(a.stdout,b.stdout)
        c["witness"]=witness_status()
        return env | {"cluster":c}
    except (ET.ParseError,ValueError):
        return env | {"cluster":None,"message":"Unrecognized cluster status; not assumed safe."}

def safe_cluster(data):
    c=status()["cluster"]
    if not c or not c["quorate"] or not c["stonith_enabled"] or not c["fence_devices"] or not c["quorum_policy_safe"] or c["maintenance"]:
        raise Error("Changes blocked: working quorum, enabled/configured fencing and safe quorum policy required.")
    # For two data nodes, require a connected third vote and no 2Node override.
    if not any(r["id"] in c["fence_devices"] and r["active"] and not r["failed"] for r in c["resources"]):
        raise Error("No active healthy fencing device visible in the cluster status.")
    if not sufficient_votes(c) or any(n["unclean"] for n in c["nodes"]) or data.get("fencing_tested") is not True:
        raise Error("Three nodes or a verified connected two-node witness, no unclean node and fencing test confirmation required.")
    return c

def node_action(action,data):
    c=safe_cluster(data); n=name(data["node"],253)
    found=next((x for x in c["nodes"] if x["name"]==n),None)
    if not found or not found["online"] or found["maintenance"]:
        raise Error("Selected node is not an online cluster member or is in maintenance.")
    if action=="standby" and not any(x["name"]!=n and x["online"] and not x["standby"] and not x["maintenance"] for x in c["nodes"]):
        raise Error("No other eligible online node.")
    run(["pcs","node",action,n],timeout=180)
    return status()

def vip_args(data):
    ident=name(data["id"])
    try:
        ip=ipaddress.IPv4Address(data["ip"]); prefix=int(data["prefix"])
    except (ValueError,TypeError) as exc:
        raise Error("Enter IPv4 and prefix length.") from exc
    if not 1<=prefix<=30 or ip.is_loopback or ip.is_unspecified or ip.is_link_local or ip.is_multicast or ip.is_reserved:
        raise Error("Use a non-loopback unicast IPv4 address and prefix 1–30.")
    net=ipaddress.IPv4Network(f"{ip}/{prefix}",strict=False)
    if ip in (net.network_address,net.broadcast_address):
        raise Error("VIP cannot be network/broadcast address.")
    return ["pcs","resource","create",ident,"ocf:heartbeat:IPaddr2",f"ip={ip}",f"cidr_netmask={prefix}",
            "op","monitor","interval=30s","--disabled"]

def create_vip(data):
    safe_cluster(data)
    if data.get("address_verified") is not True:
        raise Error("Verify the IP is unused on all nodes and in the network.")
    run(vip_args(data),timeout=180)
    return status()

# Scoped extensions: no arbitrary agent, shell, configuration path or PCS command.
STATELESS={"apache2","nginx","haproxy","caddy"}

def optional_install(data):
    group=data.get("group")
    if group not in OPTIONAL:
        raise Error("Invalid prerequisite group.")
    missing=[p for p in OPTIONAL[group] if not installed(p)]
    if missing!=data.get("packages"):
        raise Error("Package plan changed. Refresh and approve again.")
    if missing:
        run(["apt-get","update"],timeout=None)
        a=["apt-get","--no-remove","install",*missing]
        plan=run([a[0],"-s",*a[1:]],timeout=180)
        if re.search(r"^Remv |^Purg ",plan.stdout,re.M):
            raise Error("APT would remove existing packages.")
        run([a[0],"-y",*a[1:]],timeout=None)
    return status()

def witness_status():
    q=run(["corosync-quorumtool","-s"],check=False)
    if q.returncode:
        return {"configured":False,"connected":False,"summary":"Quorum status unavailable"}
    flags=re.search(r"^Flags:\s*(.*)$",q.stdout,re.M)
    flags=flags.group(1).split() if flags else []
    v=re.search(r"^Expected votes:\s*(\d+)\s*$",q.stdout,re.M)
    configured="Qdevice" in flags
    # Votequorum can have a Qdevice configured but absent. Check connection
    # and vote count independently, refuse two_node mode.
    d=run(["corosync-qdevice-tool","-s"],check=False) if configured else None
    connected=bool(d and not d.returncode and re.search(r"^\s*State:\s*Connected\s*$",d.stdout,re.M|re.I)
                   and v and int(v.group(1))==3 and "2Node" not in flags
                   and re.search(r"^\s*Algorithm:\s*(?:Fifty-Fifty split|ffsplit)(?: \(KAP Tie-breaker\))?\s*$",d.stdout,re.M|re.I)
                   and re.search(r"^\s*TLS active:\s*Yes \(client certificate sent\)\s*$",d.stdout,re.M|re.I))
    return {"configured":configured,"connected":connected,
            "summary":("QDevice connected (3 votes)" if connected else
                       "QDevice unverified/disconnected" if configured else "No QDevice")}

def sufficient_votes(c):
    return len(c["nodes"])>=3 or (len(c["nodes"])==2 and c.get("witness",{}).get("connected") is True)

def setup_witness(data):
    if data.get("independent") is not True or any(not installed(p) for p in OPTIONAL["witness"]):
        raise Error("Install PCS/QNetd and confirm independent witness host.")
    if Path("/etc/corosync/corosync.conf").exists() or Path("/etc/corosync/qnetd/nssdb").exists() or unit("corosync-qnetd.service")=="active":
        raise Error("Existing cluster or QNetd configuration; not overwritten.")
    run(["chpasswd"],data="hacluster:"+password(data["password"])+"\n")
    run(["systemctl","enable","--now","pcsd.service"],timeout=180)
    run(["pcs","qdevice","setup","model","net","--enable","--start"],timeout=300)
    return status()

def idle_cluster(*, need_votes=True):
    c=status().get("cluster")
    if not c or not c["quorate"] or not c["stonith_enabled"] or not c["quorum_policy_safe"] or c["maintenance"]:
        raise Error("Need quorum, enabled STONITH, safe quorum policy and normal cluster mode.")
    if need_votes and not sufficient_votes(c):
        raise Error("Need three nodes or a verified independent witness.")
    if not all(n["online"] and not n["unclean"] for n in c["nodes"]):
        raise Error("All members must be online and clean.")
    if any(r["id"] not in c["fence_devices"] and r["active"] for r in c["resources"]):
        raise Error("Stop workloads before changing quorum or fencing setup.")
    return c

def attach_witness(data):
    c=idle_cluster(need_votes=False)
    if len(c["nodes"])!=2 or c.get("witness",{}).get("configured") or data.get("independent") is not True:
        raise Error("Select an independent, prepared witness for an empty two-node cluster.")
    host=nodes("dummy.invalid "+data["host"])[1]
    try:
        witness={x[4][0] for x in socket.getaddrinfo(host,None,socket.AF_INET)}
        members={x[4][0] for n in c["nodes"] for x in socket.getaddrinfo(n["name"],None,socket.AF_INET)}
    except OSError as exc:
        raise Error("Names must resolve on the management network.") from exc
    if len(witness)!=1 or witness & members or any(ipaddress.ip_address(x).is_loopback for x in witness):
        raise Error("Witness must have its own address, separate failure domain.")
    run(["pcs","host","auth",host,"-u","hacluster"],data=password(data["password"])+"\n",timeout=180)
    run(["pcs","quorum","device","add","model","net","host="+host,"algorithm=ffsplit"],timeout=300)
    return status()

def root_dir(path):
    path.mkdir(parents=True,exist_ok=True,mode=0o700)
    for p in (path,*path.parents):
        if p.is_symlink() or p.stat().st_uid!=0 or p.stat().st_mode & 0o022:
            raise Error("Unsafe directory ownership.")

def exclusive(path,content,mode):
    root_dir(path.parent)
    fd=os.open(path,os.O_WRONLY|os.O_CREAT|os.O_EXCL|os.O_NOFOLLOW,mode)
    with os.fdopen(fd,"w") as f:
        f.write(content)

def fence_secret(data):
    ident=name(data["id"])
    secret=password(data["password"])
    if not installed("fence-agents-ipmilan"):
        raise Error("Install IPMI agent first.")
    # Same path and secret must be staged on EVERY cluster node.
    exclusive(FENCE_DIR/(ident+".sh"),"#!/bin/sh\nprintf '%s\\n' "+shlex.quote(secret)+"\n",0o700)
    return status()

def fence_args(data):
    ident=name(data["id"]); node=name(data["node"],253); user=name(data["user"])
    try: ip=ipaddress.IPv4Address(data["ip"])
    except (ValueError,TypeError) as exc: raise Error("Select BMC IPv4.") from exc
    if ip.is_loopback or ip.is_unspecified or ip.is_multicast or ip.is_link_local or ip.is_reserved:
        raise Error("BMC must have a dedicated unicast address.")
    return ["pcs","stonith","create",ident,"fence_ipmilan","ip="+str(ip),"username="+user,
            "password_script="+str(FENCE_DIR/(ident+".sh")),"lanplus=1","cipher=17",
            "pcmk_host_list="+node,"pcmk_host_check=static-list","op","monitor","interval=60s"]

def add_fence(data):
    c=idle_cluster()
    args=fence_args(data); ident=data["id"]; node=data["node"]
    if node not in {n["name"] for n in c["nodes"]} or data.get("all_secrets_staged") is not True:
        raise Error("Select real member and confirm identical secret script exists on all nodes.")
    path=FENCE_DIR/(ident+".sh")
    if not path.is_file() or path.is_symlink() or path.stat().st_uid!=0 or path.stat().st_mode & 0o077:
        raise Error("Stage protected local IPMI password first.")
    if ident in c["fence_devices"] or ident in c["workload_ids"]:
        raise Error("Resource ID already exists.")
    run(args,timeout=180)
    # No force or direct fencing. Monitor-only configuration.
    return status()

def test_fence(data):
    c=idle_cluster()
    node=name(data["node"],253)
    found=next((x for x in c["nodes"] if x["name"]==node),None)
    local=run(["crm_node","-n"]).stdout.strip()
    if not local or node==local or not found or data.get("confirm")!=node:
        raise Error("Type exact peer name. Workloads must be stopped; local fencing is blocked.")
    if not c["fence_devices"]:
        raise Error("No fencing device configured.")
    run(["pcs","stonith","fence",node],timeout=300)
    return status()

def service_resource(data):
    c=safe_cluster(data)
    ident=name(data["id"]); service=data["service"]
    if service not in STATELESS or ident in c["workload_ids"] or ident in c["fence_devices"] or data.get("standalone_disabled") is not True:
        raise Error("Select a supported stateless service and verify independent startup is disabled on all nodes.")
    run(["pcs","resource","create",ident,"systemd:"+service,"op","monitor","interval=30s","--disabled"],timeout=180)
    return status()

def change_resource(action,data):
    c=safe_cluster(data)
    ident=name(data["id"])
    if ident not in c["simple"] or action not in ("enable","disable"):
        raise Error("Only simple IPaddr2/stateless systemd resources are managed here.")
    if data.get("dependencies_verified") is not True:
        raise Error("Confirm dependencies and no competing owner.")
    run(["pcs","resource",action,ident,"--wait=60"],timeout=120)
    return status()

def constraint(data):
    c=safe_cluster(data)
    a=name(data["first"]); b=name(data["second"]); kind=data["kind"]
    if a==b or a not in c["simple"] or b not in c["simple"]:
        raise Error("Choose two distinct simple resources.")
    if kind=="order":
        args=["pcs","constraint","order","start",a,"then","start",b,"kind=Mandatory"]
    elif kind=="colocation":
        args=["pcs","constraint","colocation","add",b,"with",a,"INFINITY"]
    else: raise Error("Unknown constraint.")
    run(args,timeout=180)
    return status()

def vrrp_config(data):
    if data.get("stateless") is not True or data.get("ip_verified") is not True:
        raise Error("Only independent stateless VIPs with verified unused address.")
    interface=name(data["interface"],15)
    try:
        source=ipaddress.IPv4Address(data["source"]);peer=ipaddress.IPv4Address(data["peer"])
        vip=ipaddress.IPv4Interface(data["vip"]);vrid=int(data["vrid"]);priority=int(data["priority"])
    except (ValueError,TypeError) as exc:raise Error("Invalid VRRP network settings.") from exc
    if not 1<=vrid<=255 or not 1<=priority<=254 or len({source,peer,vip.ip})!=3 or not 1<=vip.network.prefixlen<=30 or any(
        ip.is_loopback or ip.is_multicast or ip.is_unspecified or ip.is_link_local or ip.is_reserved or ip not in vip.network or ip in (vip.network.network_address,vip.network.broadcast_address)
        for ip in (source,peer,vip.ip)):
        raise Error("Unique unicast source/peer/VIP in one subnet; VRID 1–255, priority 1–254.")
    service=data["service"]
    if service not in STATELESS:raise Error("Select independent stateless web/proxy service.")
    return f"""# Managed by ice2k-clustermgr
global_defs {{
    enable_script_security
    script_user root
}}
vrrp_script ice2k_service {{
    script "/usr/bin/systemctl is-active --quiet {service}.service"
    interval 2
    timeout 2
    fall 2
    rise 2
    weight 0
}}
vrrp_instance ICE2K_VIP {{
    state BACKUP
    interface {interface}
    virtual_router_id {vrid}
    priority {priority}
    advert_int 1
    nopreempt
    unicast_src_ip {source}
    unicast_peer {{
        {peer}
    }}
    virtual_ipaddress {{
        {vip} dev {interface}
    }}
    track_script {{
        ice2k_service
    }}
}}
"""

def managed_vrrp():
    try:
        return VRRP_FILE.is_file() and not VRRP_FILE.is_symlink() and VRRP_FILE.read_text().startswith("# Managed by ice2k-clustermgr\n")
    except OSError:
        return False

def create_vrrp(data):
    config=vrrp_config(data)
    if not installed("keepalived") or VRRP_FILE.exists() or VRRP_FILE.is_symlink() or unit("keepalived.service")=="active":
        raise Error("Install Keepalived, use unconfigured host; existing settings never overwritten.")
    ips=json.loads(run(["ip","-j","address"]).stdout)
    local={a["local"] for dev in ips for a in dev.get("addr_info",[]) if a.get("family")=="inet" and dev.get("ifname")==data["interface"]}
    if data["source"] not in local or str(ipaddress.IPv4Interface(data["vip"]).ip) in {a["local"] for dev in ips for a in dev.get("addr_info",[]) if a.get("family")=="inet"}:
        raise Error("Source must be configured on selected interface; VIP not already local.")
    root_dir(VRRP_FILE.parent)
    fd,tmp=tempfile.mkstemp(prefix=".ice2k-vrrp-",dir=VRRP_FILE.parent)
    try:
        with os.fdopen(fd,"w") as f:f.write(config)
        run(["keepalived","--config-test","--use-file",tmp])
        exclusive(VRRP_FILE,config,0o600)
    finally:
        Path(tmp).unlink(missing_ok=True)
    return status()

def vrrp_action(action,data):
    if not managed_vrrp() or action not in ("start","stop") or data.get("confirm") is not True:
        raise Error("Only assistant-managed configuration and explicit confirmation.")
    if action=="start":
        run(["keepalived","--config-test","--use-file",str(VRRP_FILE)])
    run(["systemctl",action,"keepalived.service"],timeout=180)
    return status()


# Rolling node maintenance: only the local cluster member, one at a time.
# Never change cluster quorum/fencing policy, perform a distribution upgrade,
# automatically advance to a second node, or implicitly rejoin after an error.
UPGRADE_ARGS=["apt-get","--no-remove","-o","APT::Get::Upgrade-Allow-New=false","upgrade"]
REBOOT_REQUIRED=Path("/run/reboot-required")

def rolling_node():
    return name(run(["crm_node","-n"]).stdout.strip(),253)

def rolling_votes(c):
    q=run(["corosync-quorumtool","-s"]).stdout
    def number(key):
        m=re.search(r"^"+re.escape(key)+r":\s*(\d+)\s*$",q,re.M)
        if not m:raise Error("Cannot verify projected quorum votes.")
        return int(m.group(1))
    flags=re.search(r"^Flags:\s*(.*)$",q,re.M)
    if not flags or "2Node" in flags.group(1).split():raise Error("Nonstandard or unknown quorum mode.")
    expected=number("Expected votes"); total=number("Total votes"); quorum=number("Quorum")
    witness=c.get("witness",{}).get("connected") is True
    # Support standard one-vote data nodes only; membership listing verifies
    # vote weights independently rather than inferring them from node count.
    membership=run(["corosync-quorumtool","-l"]).stdout
    votes=[int(m.group(1)) for m in re.finditer(r"^\s*(?:0x[0-9a-fA-F]+|\d+)\s+(\d+)\s+.+$",membership,re.M)]
    count=len(c["nodes"])+(1 if witness else 0)
    if expected!=count or total!=count or len(votes)!=count or any(v!=1 for v in votes) or total-1<quorum:
        raise Error("Projected quorum or standard one-vote membership could not be verified. No update.")

def rolling_check(data,drained):
    c=safe_cluster(data);n=rolling_node()
    if data.get("node")!=n or data.get("workloads_verified") is not True:
        raise Error("Confirm local node and verify independent HA services, capacity and backups.")
    local=next((x for x in c["nodes"] if x["name"]==n),None)
    if not local or local["standby"] is not drained or any(not x["online"] or x["unclean"] or x["maintenance"] or (x["name"]!=n and x["standby"]) for x in c["nodes"]):
        raise Error("All members must be online and clean; only the selected local node may be in standby.")
    if c.get("failures") or any(r["failed"] or r.get("pending") or r.get("blocked") or (r["active"] and not r.get("managed",True)) for r in c["resources"]):
        raise Error("Resource failures, pending operations or unmanaged/blocked resources require investigation.")
    rolling_votes(c)
    if drained:
        active=[r for r in c["resources"] if r["active"]]
        if any(not r["nodes"] or n in r["nodes"].split(", ") for r in active):
            raise Error("Drain incomplete or active resource placement unknown.")
        if not any(r["id"] in c["fence_devices"] for r in active):
            raise Error("No active peer fencing resource.")
    return n

def rolling_status():
    env=status()
    try:local=rolling_node()
    except Error:local=""
    env["rolling"]={"node":local,"reboot_required":REBOOT_REQUIRED.exists()}
    return env

def rolling_drain(data):
    n=rolling_check(data,False)
    run(["crm_standby","--node",n,"--lifetime","forever","--update","on"],timeout=180)
    return rolling_status()

def rolling_plan(data):
    n=rolling_check(data,True)
    p=run([UPGRADE_ARGS[0],"-s",*UPGRADE_ARGS[1:]],timeout=180)
    if re.search(r"^(Remv|Purg)\s",p.stdout,re.M):
        raise Error("APT would remove packages.")
    # Do not silently allow cluster-stack major upgrades. Check exact version
    # pairs for currently installed core packages; routine same-major updates
    # still require separately attested upstream mixed-version compatibility.
    for line in p.stdout.splitlines():
        if line.startswith("Inst "):
            pkg=line.split()[1].split(":")[0]
            m=re.match(r"^Inst\s+\S+\s+\[([^\]]+)\]\s+\((\S+)",line)
            if not m:raise Error("Plan contains a new package or unknown version pair.")
            if re.match(r"^(?:pacemaker|corosync|pcs$|resource-agents|fence-agents|libpacemaker|libcrm|libcib|libpe-|libstonith|libqb|libknet|libcmap|libcpg|libvotequorum|libquorum)",pkg):
                def major(v):
                    m=re.match(r"^(?:\d+:)?(\d+)",v)
                    return m.group(1) if m else None
                old,new=map(major,m.groups())
                if not old or old!=new:raise Error("Cluster-stack major version change blocked; use a separately tested migration procedure.")
    env=rolling_status()
    env["rolling"].update({"node":n,"plan":p.stdout,"hash":hashlib.sha256(p.stdout.encode()).hexdigest()})
    return env

def rolling_upgrade(data):
    n=rolling_check(data,True)
    if data.get("confirm")!=n or data.get("compatibility_verified") is not True:
        raise Error("Review compatibility of mixed package versions, test on staging and type exact local node.")
    p=rolling_plan(data)["rolling"]
    if data.get("hash")!=p["hash"]:raise Error("APT plan changed. Review again.")
    # Recheck cluster after the simulation, immediately before starting APT.
    rolling_check(data,True)
    run([UPGRADE_ARGS[0],"-y","-o","Dpkg::Options::=--force-confdef","-o","Dpkg::Options::=--force-confold",*UPGRADE_ARGS[1:]],timeout=None)
    return rolling_status()

def rolling_refresh(data):
    rolling_check(data,True)
    run(["apt-get","update"],timeout=None)
    return rolling_status()

def rolling_reboot(data):
    n=rolling_check(data,True)
    if data.get("confirm")!=n:raise Error("Type exact local node to reboot.")
    result=rolling_status()
    run(["systemctl","--no-block","reboot"],timeout=15)
    return result

def rolling_rejoin(data):
    n=rolling_check(data,True)
    if data.get("confirm")!=n or data.get("health_verified") is not True or REBOOT_REQUIRED.exists():
        raise Error("Complete required reboot and validate updated services, storage and cluster before rejoin.")
    if run(["dpkg","--audit"]).stdout.strip():raise Error("Incomplete package transactions; resolve before rejoin.")
    run(["crm_standby","--node",n,"--lifetime","forever","--update","off"],timeout=180)
    return rolling_status()

def rolling_action(action,data):
    if action=="rolling-status":return rolling_status()
    actions={"rolling-drain":rolling_drain,"rolling-refresh":rolling_refresh,
             "rolling-plan":rolling_plan,"rolling-upgrade":rolling_upgrade,
             "rolling-reboot":rolling_reboot,"rolling-rejoin":rolling_rejoin}
    if action not in actions:raise Error("Unknown rolling action.")
    p=Path("/run/ice2k-cluster/rolling.lock");root_dir(p.parent)
    fd=os.open(p,os.O_CREAT|os.O_RDWR|os.O_NOFOLLOW,0o600)
    try:
        try:fcntl.flock(fd,fcntl.LOCK_EX|fcntl.LOCK_NB)
        except BlockingIOError:raise Error("Another local rolling maintenance action is running.") from None
        return actions[action](data)
    finally:os.close(fd)
