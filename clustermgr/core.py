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
        raise Error(f"{argv[0]} fehlt oder hat nicht rechtzeitig geantwortet. Aktualisieren Sie die Anzeige, bevor Sie es erneut versuchen.") from exc
    if check and p.returncode:
        # Never return stdout/stderr of credentials/fencing/CIB operations.
        raise Error(f"{argv[0]} ist fehlgeschlagen (Code {p.returncode}). Aktualisieren Sie die Anzeige, bevor Sie es erneut versuchen.")
    return p

def name(value, maxlen=63):
    if not isinstance(value, str) or not re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_.-]*", value) or len(value)>maxlen:
        raise Error("Der Name ist ungültig. Erlaubt sind Buchstaben, Ziffern, Punkt, Bindestrich und Unterstrich.")
    return value

def nodes(value):
    vals = [name(x, 253) for x in value.split()]
    if not 2 <= len(vals) <= 16 or len({x.lower() for x in vals}) != len(vals) or any(not re.fullmatch(r"[a-zA-Z0-9](?:[a-zA-Z0-9-]*[a-zA-Z0-9])?(?:\.[a-zA-Z0-9](?:[a-zA-Z0-9-]*[a-zA-Z0-9])?)*", x) for x in vals):
        raise Error("Geben Sie 2 bis 16 verschiedene Knoten an.")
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
        raise Error("Der Paketbestand hat sich geändert. Aktualisieren Sie die Anzeige, und bestätigen Sie erneut.")
    if missing:
        run(["apt-get","update"],timeout=None)
        a=["apt-get","--no-remove","install",*missing]
        plan=run([a[0],"-s",*a[1:]],timeout=180)
        if re.search(r"^Remv |^Purg ", plan.stdout,re.M):
            raise Error("APT würde vorhandene Pakete entfernen. Der Vorgang wird nicht ausgeführt.")
        run([a[0],"-y",*a[1:]],timeout=None)
    return status()

def require_new_node():
    if Path("/etc/corosync/corosync.conf").exists() or any(
        unit(u+".service")!="inactive" for u in ("pacemaker","corosync")
    ):
        raise Error("Auf diesem Server gibt es schon eine Clusterkonfiguration oder laufende Clusterdienste. Sie bleiben unverändert.")

def password(value):
    if not isinstance(value,str) or not 12<=len(value)<=128 or any(c in value for c in ("\n","\r",":","\0")) or not value.isprintable():
        raise Error("Das Kennwort muss 12 bis 128 Zeichen lang sein und darf keinen Doppelpunkt enthalten.")
    return value

def prepare(data):
    require_new_node()
    if prereqs()["missing"]:
        raise Error("Installieren Sie zuerst die benötigten Pakete.")
    # Existing cluster node is never reset. Password is written on stdin.
    run(["chpasswd"],data="hacluster:"+password(data["password"])+"\n")
    run(["systemctl","enable","--now","pcsd.service"],timeout=180)
    return status()

def setup(data):
    require_new_node()
    if prereqs()["missing"] or unit("pcsd.service")!="active":
        raise Error("Bereiten Sie diesen Knoten zuerst vor.")
    hosts=nodes(data["nodes"]); cluster=name(data["name"])
    if len(hosts)==2 and data.get("witness_planned") is not True:
        raise Error("Ein Cluster mit zwei Knoten braucht einen unabhängigen Zeugen. Bis er verbunden ist, bleiben Dienste gesperrt.")
    # Refuse aliases of the same host, ambiguous addresses and a list without
    # the local node. This is DNS validation, not cryptographic node identity.
    addresses = []
    for host in hosts:
        try:
            ips={r[4][0] for r in socket.getaddrinfo(host,None,socket.AF_INET)}
        except OSError as exc:
            raise Error("Jeder Knotenname muss im DNS zu genau einer IPv4-Adresse führen.") from exc
        if len(ips)!=1 or ipaddress.IPv4Address(next(iter(ips))).is_loopback:
            raise Error("Jeder Knotenname muss zu genau einer IPv4-Adresse führen, nicht zu 127.x.x.x.")
        addresses.append(next(iter(ips)))
    local={a["local"] for dev in json.loads(run(["ip","-j","address"]).stdout)
           for a in dev.get("addr_info",[]) if a.get("family")=="inet"}
    if len(set(addresses))!=len(hosts) or len(set(addresses)&local)!=1:
        raise Error("Die Knoten brauchen verschiedene Adressen, und genau einer davon muss dieser Server sein.")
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
        return env | {"cluster":None,"message":"Die Clusterpakete sind nicht vollständig installiert."}
    a=run(["crm_mon","--one-shot","--output-as=xml","--inactive"],check=False)
    b=run(["cibadmin","--query"],check=False)
    if a.returncode or b.returncode:
        return env | {"cluster":None,"message":"Der Clusterstatus ist nicht abrufbar. Auf diesem Server läuft noch kein Cluster, oder die Dienste sind beendet."}
    try:
        c=parse_status(a.stdout,b.stdout)
        c["witness"]=witness_status()
        return env | {"cluster":c}
    except (ET.ParseError,ValueError):
        return env | {"cluster":None,"message":"Der Clusterstatus hat ein unbekanntes Format."}

def safe_cluster(data):
    c=status()["cluster"]
    if not c or not c["quorate"] or not c["stonith_enabled"] or not c["fence_devices"] or not c["quorum_policy_safe"] or c["maintenance"]:
        raise Error("Änderungen sind gesperrt. Nötig sind Quorum, eingerichtetes und eingeschaltetes Fencing sowie eine sichere Quorumrichtlinie.")
    # For two data nodes, require a connected third vote and no 2Node override.
    if not any(r["id"] in c["fence_devices"] and r["active"] and not r["failed"] for r in c["resources"]):
        raise Error("Es ist kein funktionierendes Fencing-Gerät aktiv.")
    if not sufficient_votes(c) or any(n["unclean"] for n in c["nodes"]) or data.get("fencing_tested") is not True:
        raise Error("Nötig sind drei Knoten oder zwei mit verbundenem Zeugen, kein Knoten im unklaren Zustand und ein bestätigter Fencing-Test.")
    return c

def node_action(action,data):
    c=safe_cluster(data); n=name(data["node"],253)
    found=next((x for x in c["nodes"] if x["name"]==n),None)
    if not found or not found["online"] or found["maintenance"]:
        raise Error("Der Knoten ist nicht online oder wird gerade gewartet.")
    if action=="standby" and not any(x["name"]!=n and x["online"] and not x["standby"] and not x["maintenance"] for x in c["nodes"]):
        raise Error("Kein anderer Knoten kann die Dienste übernehmen.")
    run(["pcs","node",action,n],timeout=180)
    return status()

def vip_args(data):
    ident=name(data["id"])
    try:
        ip=ipaddress.IPv4Address(data["ip"]); prefix=int(data["prefix"])
    except (ValueError,TypeError) as exc:
        raise Error("Geben Sie eine IPv4-Adresse und die Präfixlänge ein.") from exc
    if not 1<=prefix<=30 or ip.is_loopback or ip.is_unspecified or ip.is_link_local or ip.is_multicast or ip.is_reserved:
        raise Error("Verwenden Sie eine gewöhnliche IPv4-Adresse und ein Präfix von 1 bis 30.")
    net=ipaddress.IPv4Network(f"{ip}/{prefix}",strict=False)
    if ip in (net.network_address,net.broadcast_address):
        raise Error("Netz- und Broadcastadresse sind nicht möglich.")
    return ["pcs","resource","create",ident,"ocf:heartbeat:IPaddr2",f"ip={ip}",f"cidr_netmask={prefix}",
            "op","monitor","interval=30s","--disabled"]

def create_vip(data):
    safe_cluster(data)
    if data.get("address_verified") is not True:
        raise Error("Bestätigen Sie, dass die Adresse im Netz und auf allen Knoten frei ist.")
    run(vip_args(data),timeout=180)
    return status()

# Scoped extensions: no arbitrary agent, shell, configuration path or PCS command.
STATELESS={"apache2","nginx","haproxy","caddy"}

def optional_install(data):
    group=data.get("group")
    if group not in OPTIONAL:
        raise Error("Unbekannte Paketgruppe.")
    missing=[p for p in OPTIONAL[group] if not installed(p)]
    if missing!=data.get("packages"):
        raise Error("Der Paketbestand hat sich geändert. Aktualisieren Sie die Anzeige, und bestätigen Sie erneut.")
    if missing:
        run(["apt-get","update"],timeout=None)
        a=["apt-get","--no-remove","install",*missing]
        plan=run([a[0],"-s",*a[1:]],timeout=180)
        if re.search(r"^Remv |^Purg ",plan.stdout,re.M):
            raise Error("APT würde vorhandene Pakete entfernen. Der Vorgang wird nicht ausgeführt.")
        run([a[0],"-y",*a[1:]],timeout=None)
    return status()

def witness_status():
    q=run(["corosync-quorumtool","-s"],check=False)
    if q.returncode:
        return {"configured":False,"connected":False,"summary":"Quorumstatus nicht abrufbar"}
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
            "summary":("Zeuge verbunden (3 Stimmen)" if connected else
                       "Zeuge eingerichtet, aber nicht verbunden" if configured else "Kein Zeuge")}

def sufficient_votes(c):
    return len(c["nodes"])>=3 or (len(c["nodes"])==2 and c.get("witness",{}).get("connected") is True)

def setup_witness(data):
    if data.get("independent") is not True or any(not installed(p) for p in OPTIONAL["witness"]):
        raise Error("Installieren Sie zuerst die Pakete für den Zeugen, und bestätigen Sie, dass dieser Server kein Clusterknoten ist.")
    if Path("/etc/corosync/corosync.conf").exists() or Path("/etc/corosync/qnetd/nssdb").exists() or unit("corosync-qnetd.service")=="active":
        raise Error("Auf diesem Server gibt es schon eine Cluster- oder Zeugenkonfiguration. Sie bleibt unverändert.")
    run(["chpasswd"],data="hacluster:"+password(data["password"])+"\n")
    run(["systemctl","enable","--now","pcsd.service"],timeout=180)
    run(["pcs","qdevice","setup","model","net","--enable","--start"],timeout=300)
    return status()

def idle_cluster(*, need_votes=True):
    c=status().get("cluster")
    if not c or not c["quorate"] or not c["stonith_enabled"] or not c["quorum_policy_safe"] or c["maintenance"]:
        raise Error("Nötig sind Quorum, eingeschaltetes Fencing, eine sichere Quorumrichtlinie und kein Wartungsmodus.")
    if need_votes and not sufficient_votes(c):
        raise Error("Nötig sind drei Knoten oder zwei mit verbundenem Zeugen.")
    if not all(n["online"] and not n["unclean"] for n in c["nodes"]):
        raise Error("Alle Knoten müssen online und in klarem Zustand sein.")
    if any(r["id"] not in c["fence_devices"] and r["active"] for r in c["resources"]):
        raise Error("Beenden Sie zuerst alle Dienste im Cluster.")
    return c

def attach_witness(data):
    c=idle_cluster(need_votes=False)
    if len(c["nodes"])!=2 or c.get("witness",{}).get("configured") or data.get("independent") is not True:
        raise Error("Ein Zeuge lässt sich nur mit einem leeren Cluster aus zwei Knoten verbinden, der noch keinen hat.")
    host=nodes("dummy.invalid "+data["host"])[1]
    try:
        witness={x[4][0] for x in socket.getaddrinfo(host,None,socket.AF_INET)}
        members={x[4][0] for n in c["nodes"] for x in socket.getaddrinfo(n["name"],None,socket.AF_INET)}
    except OSError as exc:
        raise Error("Die Namen müssen im Verwaltungsnetz auflösbar sein.") from exc
    if len(witness)!=1 or witness & members or any(ipaddress.ip_address(x).is_loopback for x in witness):
        raise Error("Der Zeuge braucht eine eigene Adresse und darf kein Clusterknoten sein.")
    run(["pcs","host","auth",host,"-u","hacluster"],data=password(data["password"])+"\n",timeout=180)
    run(["pcs","quorum","device","add","model","net","host="+host,"algorithm=ffsplit"],timeout=300)
    return status()

def root_dir(path):
    path.mkdir(parents=True,exist_ok=True,mode=0o700)
    for p in (path,*path.parents):
        if p.is_symlink() or p.stat().st_uid!=0 or p.stat().st_mode & 0o022:
            raise Error("Ein Ordner gehört nicht root oder ist für andere beschreibbar.")

def exclusive(path,content,mode):
    root_dir(path.parent)
    fd=os.open(path,os.O_WRONLY|os.O_CREAT|os.O_EXCL|os.O_NOFOLLOW,mode)
    with os.fdopen(fd,"w") as f:
        f.write(content)

def fence_secret(data):
    ident=name(data["id"])
    secret=password(data["password"])
    if not installed("fence-agents-ipmilan"):
        raise Error("Installieren Sie zuerst den IPMI-Agenten.")
    # Same path and secret must be staged on EVERY cluster node.
    exclusive(FENCE_DIR/(ident+".sh"),"#!/bin/sh\nprintf '%s\\n' "+shlex.quote(secret)+"\n",0o700)
    return status()

def fence_args(data):
    ident=name(data["id"]); node=name(data["node"],253); user=name(data["user"])
    try: ip=ipaddress.IPv4Address(data["ip"])
    except (ValueError,TypeError) as exc: raise Error("Geben Sie die IPv4-Adresse des BMC ein.") from exc
    if ip.is_loopback or ip.is_unspecified or ip.is_multicast or ip.is_link_local or ip.is_reserved:
        raise Error("Der BMC braucht eine gewöhnliche eigene IPv4-Adresse.")
    return ["pcs","stonith","create",ident,"fence_ipmilan","ip="+str(ip),"username="+user,
            "password_script="+str(FENCE_DIR/(ident+".sh")),"lanplus=1","cipher=17",
            "pcmk_host_list="+node,"pcmk_host_check=static-list","op","monitor","interval=60s"]

def add_fence(data):
    c=idle_cluster()
    args=fence_args(data); ident=data["id"]; node=data["node"]
    if node not in {n["name"] for n in c["nodes"]} or data.get("all_secrets_staged") is not True:
        raise Error("Wählen Sie einen Clusterknoten, und bestätigen Sie, dass das Kennwort auf allen Knoten hinterlegt ist.")
    path=FENCE_DIR/(ident+".sh")
    if not path.is_file() or path.is_symlink() or path.stat().st_uid!=0 or path.stat().st_mode & 0o077:
        raise Error("Hinterlegen Sie zuerst das IPMI-Kennwort auf diesem Knoten.")
    if ident in c["fence_devices"] or ident in c["workload_ids"]:
        raise Error("Diesen Namen gibt es im Cluster schon.")
    run(args,timeout=180)
    # No force or direct fencing. Monitor-only configuration.
    return status()

def test_fence(data):
    c=idle_cluster()
    node=name(data["node"],253)
    found=next((x for x in c["nodes"] if x["name"]==node),None)
    local=run(["crm_node","-n"]).stdout.strip()
    if not local or node==local or not found or data.get("confirm")!=node:
        raise Error("Der Test gilt nur einem anderen Knoten, und alle Dienste müssen beendet sein.")
    if not c["fence_devices"]:
        raise Error("Es ist kein Fencing-Gerät eingerichtet.")
    run(["pcs","stonith","fence",node],timeout=300)
    return status()

def service_resource(data):
    c=safe_cluster(data)
    ident=name(data["id"]); service=data["service"]
    if service not in STATELESS or ident in c["workload_ids"] or ident in c["fence_devices"] or data.get("standalone_disabled") is not True:
        raise Error("Wählen Sie einen unterstützten Dienst mit neuem Namen, und schalten Sie seinen eigenen Autostart auf allen Knoten ab.")
    run(["pcs","resource","create",ident,"systemd:"+service,"op","monitor","interval=30s","--disabled"],timeout=180)
    return status()

def change_resource(action,data):
    c=safe_cluster(data)
    ident=name(data["id"])
    if ident not in c["simple"] or action not in ("enable","disable"):
        raise Error("Hier lassen sich nur Clusteradressen und einfache Dienste schalten.")
    if data.get("dependencies_verified") is not True:
        raise Error("Bestätigen Sie, dass Abhängigkeiten geprüft sind.")
    run(["pcs","resource",action,ident,"--wait=60"],timeout=120)
    return status()

def constraint(data):
    c=safe_cluster(data)
    a=name(data["first"]); b=name(data["second"]); kind=data["kind"]
    if a==b or a not in c["simple"] or b not in c["simple"]:
        raise Error("Wählen Sie zwei verschiedene Dienste oder Clusteradressen.")
    if kind=="order":
        args=["pcs","constraint","order","start",a,"then","start",b,"kind=Mandatory"]
    elif kind=="colocation":
        args=["pcs","constraint","colocation","add",b,"with",a,"INFINITY"]
    else: raise Error("Unbekannte Art der Abhängigkeit.")
    run(args,timeout=180)
    return status()

def vrrp_config(data):
    if data.get("stateless") is not True or data.get("ip_verified") is not True:
        raise Error("Bestätigen Sie, dass die Adresse frei ist und nur zustandslose Dienste betroffen sind.")
    interface=name(data["interface"],15)
    try:
        source=ipaddress.IPv4Address(data["source"]);peer=ipaddress.IPv4Address(data["peer"])
        vip=ipaddress.IPv4Interface(data["vip"]);vrid=int(data["vrid"]);priority=int(data["priority"])
    except (ValueError,TypeError) as exc:raise Error("Die Netzwerkangaben sind ungültig.") from exc
    if not 1<=vrid<=255 or not 1<=priority<=254 or len({source,peer,vip.ip})!=3 or not 1<=vip.network.prefixlen<=30 or any(
        ip.is_loopback or ip.is_multicast or ip.is_unspecified or ip.is_link_local or ip.is_reserved or ip not in vip.network or ip in (vip.network.network_address,vip.network.broadcast_address)
        for ip in (source,peer,vip.ip)):
        raise Error("Eigene Adresse, Partner und gemeinsame Adresse müssen verschieden sein und im selben Netz liegen; Gruppe 1 bis 255, Priorität 1 bis 254.")
    service=data["service"]
    if service not in STATELESS:raise Error("Wählen Sie einen der angebotenen Dienste.")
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
        raise Error("Keepalived fehlt, läuft schon oder ist schon eingerichtet. Vorhandene Einstellungen bleiben unverändert.")
    ips=json.loads(run(["ip","-j","address"]).stdout)
    local={a["local"] for dev in ips for a in dev.get("addr_info",[]) if a.get("family")=="inet" and dev.get("ifname")==data["interface"]}
    if data["source"] not in local or str(ipaddress.IPv4Interface(data["vip"]).ip) in {a["local"] for dev in ips for a in dev.get("addr_info",[]) if a.get("family")=="inet"}:
        raise Error("Die eigene Adresse muss auf der Schnittstelle liegen, die gemeinsame darf noch nicht vergeben sein.")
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
        raise Error("Nur eine hier angelegte Konfiguration lässt sich schalten.")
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
        if not m:raise Error("Die Stimmen nach dem Ausfall dieses Knotens lassen sich nicht berechnen.")
        return int(m.group(1))
    flags=re.search(r"^Flags:\s*(.*)$",q,re.M)
    if not flags or "2Node" in flags.group(1).split():raise Error("Der Quorummodus ist unbekannt oder ungewöhnlich.")
    expected=number("Expected votes"); total=number("Total votes"); quorum=number("Quorum")
    witness=c.get("witness",{}).get("connected") is True
    # Support standard one-vote data nodes only; membership listing verifies
    # vote weights independently rather than inferring them from node count.
    membership=run(["corosync-quorumtool","-l"]).stdout
    votes=[int(m.group(1)) for m in re.finditer(r"^\s*(?:0x[0-9a-fA-F]+|\d+)\s+(\d+)\s+.+$",membership,re.M)]
    count=len(c["nodes"])+(1 if witness else 0)
    if expected!=count or total!=count or len(votes)!=count or any(v!=1 for v in votes) or total-1<quorum:
        raise Error("Ohne diesen Knoten bliebe kein sicheres Quorum. Die Wartung wird nicht begonnen.")

def rolling_check(data,drained):
    c=safe_cluster(data);n=rolling_node()
    if data.get("node")!=n or data.get("workloads_verified") is not True:
        raise Error("Bestätigen Sie den lokalen Knoten sowie Sicherung, Kapazität und die übrigen Dienste.")
    local=next((x for x in c["nodes"] if x["name"]==n),None)
    if not local or local["standby"] is not drained or any(not x["online"] or x["unclean"] or x["maintenance"] or (x["name"]!=n and x["standby"]) for x in c["nodes"]):
        raise Error("Alle Knoten müssen online und in klarem Zustand sein; nur dieser Knoten darf angehalten sein.")
    if c.get("failures") or any(r["failed"] or r.get("pending") or r.get("blocked") or (r["active"] and not r.get("managed",True)) for r in c["resources"]):
        raise Error("Im Cluster gibt es Fehler, laufende Vorgänge oder nicht verwaltete Dienste. Klären Sie das zuerst.")
    rolling_votes(c)
    if drained:
        active=[r for r in c["resources"] if r["active"]]
        if any(not r["nodes"] or n in r["nodes"].split(", ") for r in active):
            raise Error("Auf diesem Knoten laufen noch Dienste.")
        if not any(r["id"] in c["fence_devices"] for r in active):
            raise Error("Auf den anderen Knoten ist kein Fencing-Gerät aktiv.")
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
        raise Error("APT würde Pakete entfernen. Das Update wird nicht ausgeführt.")
    # Do not silently allow cluster-stack major upgrades. Check exact version
    # pairs for currently installed core packages; routine same-major updates
    # still require separately attested upstream mixed-version compatibility.
    for line in p.stdout.splitlines():
        if line.startswith("Inst "):
            pkg=line.split()[1].split(":")[0]
            m=re.match(r"^Inst\s+\S+\s+\[([^\]]+)\]\s+\((\S+)",line)
            if not m:raise Error("Das Update enthält neue Pakete oder unklare Versionen.")
            if re.match(r"^(?:pacemaker|corosync|pcs$|resource-agents|fence-agents|libpacemaker|libcrm|libcib|libpe-|libstonith|libqb|libknet|libcmap|libcpg|libvotequorum|libquorum)",pkg):
                def major(v):
                    m=re.match(r"^(?:\d+:)?(\d+)",v)
                    return m.group(1) if m else None
                old,new=map(major,m.groups())
                if not old or old!=new:raise Error("Das Update wechselt die Hauptversion der Clusterdienste. Das ist hier nicht möglich.")
    env=rolling_status()
    env["rolling"].update({"node":n,"plan":p.stdout,"hash":hashlib.sha256(p.stdout.encode()).hexdigest()})
    return env

def rolling_upgrade(data):
    n=rolling_check(data,True)
    if data.get("confirm")!=n or data.get("compatibility_verified") is not True:
        raise Error("Bestätigen Sie, dass gemischte Paketversionen geprüft sind, und geben Sie den Knotennamen genau ein.")
    p=rolling_plan(data)["rolling"]
    if data.get("hash")!=p["hash"]:raise Error("Die Updateliste hat sich geändert. Prüfen Sie sie erneut.")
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
    if data.get("confirm")!=n:raise Error("Geben Sie den Knotennamen genau ein.")
    result=rolling_status()
    run(["systemctl","--no-block","reboot"],timeout=15)
    return result

def rolling_rejoin(data):
    n=rolling_check(data,True)
    if data.get("confirm")!=n or data.get("health_verified") is not True or REBOOT_REQUIRED.exists():
        raise Error("Starten Sie den Knoten zuerst neu, falls nötig, und prüfen Sie Dienste, Speicher und Cluster.")
    if run(["dpkg","--audit"]).stdout.strip():raise Error("Ein Paketvorgang ist unvollständig. Beheben Sie das zuerst.")
    run(["crm_standby","--node",n,"--lifetime","forever","--update","off"],timeout=180)
    return rolling_status()

def rolling_action(action,data):
    if action=="rolling-status":return rolling_status()
    actions={"rolling-drain":rolling_drain,"rolling-refresh":rolling_refresh,
             "rolling-plan":rolling_plan,"rolling-upgrade":rolling_upgrade,
             "rolling-reboot":rolling_reboot,"rolling-rejoin":rolling_rejoin}
    if action not in actions:raise Error("Unbekannter Schritt.")
    p=Path("/run/ice2k-cluster/rolling.lock");root_dir(p.parent)
    fd=os.open(p,os.O_CREAT|os.O_RDWR|os.O_NOFOLLOW,0o600)
    try:
        try:fcntl.flock(fd,fcntl.LOCK_EX|fcntl.LOCK_NB)
        except BlockingIOError:raise Error("Auf diesem Knoten läuft schon ein Wartungsschritt.") from None
        return actions[action](data)
    finally:os.close(fd)
