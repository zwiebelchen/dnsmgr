"""Conservative local Pacemaker/Corosync management; no forced recovery."""
import ipaddress
import json
import socket
import re
import subprocess
from pathlib import Path
import xml.etree.ElementTree as ET

PACKAGES = ("pacemaker", "pacemaker-cli-utils", "corosync", "pcs", "resource-agents")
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
    if not 3 <= len(vals) <= 16 or len({x.lower() for x in vals}) != len(vals) or any(not re.fullmatch(r"[a-zA-Z0-9](?:[a-zA-Z0-9-]*[a-zA-Z0-9])?(?:\.[a-zA-Z0-9](?:[a-zA-Z0-9-]*[a-zA-Z0-9])?)*", x) for x in vals):
        raise Error("Select 3–16 distinct nodes. Two-node quorum/qdevice setup is not yet supported.")
    return vals

def installed(p):
    r = run(["dpkg-query", "-W", "-f=${db:Status-Status}", p], check=False)
    return r.returncode==0 and r.stdout.strip()=="installed"

def unit(u):
    r=run(["systemctl", "is-active", u],check=False)
    return r.stdout.strip() or "unknown"

def prereqs():
    return {"missing":[p for p in PACKAGES if not installed(p)],
            "services":{u:unit(u+".service") for u in ("pcsd","pacemaker","corosync","keepalived","ctdb","o2cb","dlm")}}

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
    return prereqs()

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
    return prereqs()

def setup(data):
    require_new_node()
    if prereqs()["missing"] or unit("pcsd.service")!="active":
        raise Error("Prepare this node first.")
    hosts=nodes(data["nodes"]); cluster=name(data["name"])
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
    return {"quorate":dc is not None and yes(dc.get("with_quorum")) and yes(dc.get("present")),
            "stonith_enabled":stonith,"fence_devices":[r.get("id","") for r in fence],
            "quorum_policy_safe":quorum_policy,"maintenance":maintenance,
            "nodes":ns,"resources":resources}

def status():
    env=prereqs()
    if env["missing"]:
        return env | {"cluster":None,"message":"Cluster prerequisites missing."}
    a=run(["crm_mon","--one-shot","--output-as=xml","--inactive"],check=False)
    b=run(["cibadmin","--query"],check=False)
    if a.returncode or b.returncode:
        return env | {"cluster":None,"message":"Cluster state unavailable; not assumed safe."}
    try:
        return env | {"cluster":parse_status(a.stdout,b.stdout)}
    except (ET.ParseError,ValueError):
        return env | {"cluster":None,"message":"Unrecognized cluster status; not assumed safe."}

def safe_cluster(data):
    c=status()["cluster"]
    if not c or not c["quorate"] or not c["stonith_enabled"] or not c["fence_devices"] or not c["quorum_policy_safe"] or c["maintenance"]:
        raise Error("Changes blocked: working quorum, enabled/configured fencing and safe quorum policy required.")
    # Conservative pilot: three or more configured nodes, no unclean nodes.
    if not any(r["id"] in c["fence_devices"] and r["active"] and not r["failed"] for r in c["resources"]):
        raise Error("No active healthy fencing device visible in the cluster status.")
    if len(c["nodes"])<3 or any(n["unclean"] for n in c["nodes"]) or data.get("fencing_tested") is not True:
        raise Error("Three or more nodes, no unclean node and explicit fencing test confirmation required.")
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
