"""IPAM inventory, read-only Kea/DNS adapters and local operator database.

Observed data is never proof an address is free; no DNS/DHCP configuration
writes, network sweeps, automatic reservations or service changes.
"""
import csv
import ipaddress as ip
import json
import os
from pathlib import Path
import re
import socket
import sqlite3
import stat
import subprocess
import time

MAX_FILE = 16 * 1024 * 1024
MAX_REPLY = 32 * 1024 * 1024
MAX_ROWS = 50000
STALE = 900
WORKER = "/usr/lib/ice2k/servermgr/ipamworker.py"


class Error(ValueError):
    pass


def clean(value, size=240):
    return "".join(c for c in str(value or "") if c.isprintable())[:size]


def network(value):
    try:
        return ip.ip_network(value.strip(), strict=True)
    except (AttributeError, ValueError):
        raise Error("Geben Sie ein Netz in CIDR-Schreibweise ein, z.B. 192.168.1.0/24.") from None


def address(value):
    try:
        if "%" in value:
            raise ValueError()
        return ip.ip_network(value, strict=True) if "/" in value else ip.ip_address(value)
    except (TypeError, ValueError):
        raise Error("Die IP-Adresse oder das Präfix ist ungültig.") from None


def bounds(value):
    obj = address(value)
    return (obj.version, int(obj.network_address), int(obj.broadcast_address)) if "/" in value else (obj.version, int(obj), int(obj))


def contains(net, value):
    version, start, end = bounds(value)
    return version == net.version and start <= int(net.broadcast_address) and end >= int(net.network_address)


def record(value, kind, hostname="", identity="", state="", expires=0, subnet="", note=""):
    return {"address":str(address(value)), "kind":kind, "hostname":clean(hostname),
            "identity":clean(identity), "state":clean(state,80), "expires":int(expires or 0),
            "subnet":clean(subnet,40), "note":clean(note,500)}


def pool_range(value, version):
    value = value.strip()
    if "-" in value:
        a,b = (ip.ip_address(x.strip()) for x in value.split("-",1))
    else:
        n = network(value)
        a,b = n.network_address,n.broadcast_address
    if a.version != version or b.version != version or int(a)>int(b):
        raise Error("Ein Adresspool in Kea ist ungültig.")
    return [str(a),str(b)]


def read_regular(path, cap=MAX_FILE):
    fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
    with os.fdopen(fd,"rb") as f:
        info = os.fstat(f.fileno())
        if not stat.S_ISREG(info.st_mode):
            raise Error("Es wurde eine gewöhnliche Datei erwartet.")
        raw = f.read(cap+1)
        if len(raw)>cap:
            raise Error("Die Datei ist für die Bestandsaufnahme zu groß.")
        return raw


def unique(pairs):
    out = {}
    for k,v in pairs:
        if k in out:
            raise Error("Die JSON-Datei enthält einen Schlüssel doppelt.")
        out[k]=v
    return out


def parse_kea(raw, version):
    # Kea comments only outside quoted strings. Includes cannot safely be
    # interpreted here; config-get is authoritative when available.
    pattern = r'"(?:\\.|[^"\\])*"|//[^\n]*|#[^\n]*|/\*[\s\S]*?\*/'
    try:
        s = re.sub(pattern, lambda m:m[0] if m[0].startswith('"') else " ", raw.decode("utf-8"))
        s = re.sub(r'"(?:\\.|[^"\\])*"|,(?=\s*[}\]])', lambda m: m[0] if m[0].startswith('"') else "", s)
        d = json.loads(s,object_pairs_hook=unique)["Dhcp"+str(version)]
        if not isinstance(d,dict):
            raise ValueError()
        return d
    except (KeyError,ValueError,TypeError):
        raise Error("Die Kea-Konfiguration ist kein eigenständiges JSON (eingebundene Dateien oder Kontrollsocket prüfen).") from None


def ident(d,version):
    # Identifiers have explicit types. Prefer stable identifiers comparable
    # between reservations and leases. Do not compare unlike ID types.
    for k in (("duid","hw-address","client-id","flex-id","circuit-id") if version==6 else ("hw-address","client-id","duid","flex-id","circuit-id")):
        if isinstance(d.get(k),str) and d[k]:
            return k+":"+clean(d[k]).lower()
    return ""


def extract_config(d, version):
    scopes,records,warnings = [],[],[]
    key = "subnet"+str(version)

    def reservations(items, sid):
        for r in items:
            values = [r["ip-address"]] if version==4 and r.get("ip-address") else (
                list(r.get("ip-addresses",[]))+list(r.get("prefixes",[])) if version==6 else [])
            for value in values:
                a = address(value)
                if a.version != version:
                    raise Error("Eine Reservierung passt nicht zur Adressfamilie.")
                records.append(record(str(a),"reservation",r.get("hostname"),ident(r,version),"configured",subnet=sid))

    reservations(d.get("reservations",[]),"global")
    all_subnets = [(x,"") for x in d.get(key,[])]
    for shared in d.get("shared-networks",[]):
        all_subnets.extend((x,clean(shared.get("name"))) for x in shared.get(key,[]))
    for s,shared in all_subnets:
        n=network(s["subnet"])
        if n.version != version:
            raise Error("Ein Bereich passt nicht zur Adressfamilie.")
        sid=clean(s.get("id"),40)
        pools=[pool_range(p["pool"],version) for p in s.get("pools",[])]
        pd=[]
        if version==6:
            for p in s.get("pd-pools",[]):
                prefix=network(str(p["prefix"])+"/"+str(p["prefix-len"]))
                length=int(p["delegated-len"])
                if prefix.version!=6 or not prefix.prefixlen<=length<=128:
                    raise Error("Ein Pool für die Präfixdelegation ist ungültig.")
                pd.append({"prefix":str(prefix),"delegated":length})
        scopes.append({"cidr":str(n),"id":sid,"shared":shared,"pools":pools,"pd":pd})
        reservations(s.get("reservations",[]),sid)
    if d.get("hosts-database") or d.get("hosts-databases"):
        warnings.append("Reservierungen aus einer externen Datenbank sind nicht enthalten.")
    if d.get("config-control"):
        warnings.append("Eine externe Konfigurationsdatenbank kann weitere Daten enthalten.")
    if any(s.get("reservations-in-subnet") is False for s,_ in all_subnets):
        warnings.append("Reservierungen können durch die Richtlinie des Servers abgeschaltet sein.")
    if len(scopes)>10000 or len(records)>MAX_ROWS:
        raise Error("Die Konfiguration ist für die Bestandsaufnahme zu groß.")
    return scopes,records,warnings


def control_path(d):
    entries=d.get("control-sockets",[d.get("control-socket")])
    paths=[s.get("socket-name") for s in entries if isinstance(s,dict) and s.get("socket-type")=="unix"]
    if len(paths)!=1 or not isinstance(paths[0],str):
        raise Error("Kea hat keinen eindeutigen lokalen Kontrollsocket.")
    p=Path(paths[0]).resolve()
    if not p.is_relative_to("/run/kea") or not stat.S_ISSOCK(p.stat().st_mode):
        raise Error("Der Kontrollsocket von Kea muss unter /run/kea liegen.")
    return p


def command(path, name, args=None):
    if name not in ("config-get","lease4-get-page","lease6-get-page"):
        raise Error("Es sind nur lesende Kea-Befehle zugelassen.")
    request={"command":name}
    if args is not None:
        request["arguments"]=args
    raw=bytearray()
    until=time.monotonic()+12
    with socket.socket(socket.AF_UNIX,socket.SOCK_STREAM) as conn:
        conn.settimeout(8)
        conn.connect(str(path))
        conn.sendall(json.dumps(request).encode())
        while len(raw)<MAX_FILE:
            conn.settimeout(max(.01,until-time.monotonic()))
            if time.monotonic()>=until:
                break
            block=conn.recv(65536)
            if not block:
                break
            raw.extend(block)
            try:
                reply=json.loads(raw)
            except ValueError:
                continue
            if isinstance(reply,list) and len(reply)==1:
                reply=reply[0]
            if not isinstance(reply,dict):
                break
            if reply.get("result")==0 or (name.startswith("lease") and reply.get("result")==3):
                return reply
            raise Error("Kea hat "+name+" abgelehnt. Prüfen Sie den Kontrollsocket und das Modul lease_cmds.")
    raise Error("Die Antwort von Kea ist ungültig, zu groß oder unvollständig.")


def lease_record(d, version, now, history=False):
    a=address(d["ip-address"])
    if a.version!=version:
        raise Error("Ein Lease passt nicht zur Adressfamilie.")
    lease_type=d.get("type","IA_NA")
    value=str(a)
    if version==6 and lease_type in ("IA_PD",2,"2"):
        value=str(network(str(a)+"/"+str(d["prefix-len"])))
    lifetime=int(d.get("valid-lft",0))
    expires=int(d.get("expire",int(d.get("cltt",0))+lifetime))
    state=int(d.get("state",0))
    if lifetime<=0:
        return None
    status="declined" if state==1 else "reclaimed" if state==2 else (
        "unknown" if state!=0 else "active" if expires>now else "expired")
    return record(value,"lease-history" if history else "lease",d.get("hostname"),ident(d,version),
                  status,expires,d.get("subnet-id"))


def paged_leases(path, version, now, call=command):
    rows, seen, cursors = [],set(),{"start"}
    cursor="start"
    deadline=time.monotonic()+70
    while time.monotonic()<deadline:
        reply=call(path,"lease"+str(version)+"-get-page",{"from":cursor,"limit":500})
        args=reply.get("arguments",{})
        page=args.get("leases",[])
        if reply.get("result")==3 and not page:
            return rows,True
        if not isinstance(page,list) or len(page)>500 or args.get("count",len(page))!=len(page):
            raise Error("Kea hat eine ungültige Lease-Liste geliefert.")
        for raw in page:
            row=lease_record(raw,version,now)
            if row:
                key=(row["address"],row["identity"],row["subnet"])
                if key not in seen:
                    seen.add(key)
                    rows.append(row)
        if len(page)<500:
            return rows,True
        cursor=str(ip.ip_address(page[-1]["ip-address"]))
        if cursor in cursors:
            return rows,False
        cursors.add(cursor)
        if len(cursors)>MAX_ROWS//500 or len(rows)>=MAX_ROWS:
            return rows[:MAX_ROWS],False
    return rows,False


def history_leases(d, version, now):
    db=d.get("lease-database",{})
    if db.get("type","memfile")!="memfile" or db.get("persist",True) is False:
        raise Error("Kea speichert keine Lease-Datei; dafür ist die Lease-Schnittstelle nötig.")
    p=Path(db.get("name","/var/lib/kea/kea-leases"+str(version)+".csv"))
    if not p.is_absolute() or not p.resolve().is_relative_to("/var/lib/kea") or p.is_symlink():
        raise Error("Lease-Dateien außerhalb von /var/lib/kea werden nicht gelesen.")
    seen={}
    total=0
    files=0
    for suffix in (".2",".1",""):
        try:
            raw=read_regular(Path(str(p)+suffix))
        except FileNotFoundError:
            continue
        files+=1
        total+=len(raw)
        if total>MAX_FILE:
            raise Error("Die Lease-Datei ist zu groß.")
        for r in csv.DictReader(raw.decode("utf-8").splitlines()):
            # Latest record wins, including deletion (valid_lifetime=0).
            # Concurrent LFC means this is never an authoritative snapshot.
            a=str(address(r["address"]))
            if "/" in a:
                raise Error("Die Lease-Datei enthält eine ungültige Adresse.")
            lt=r.get("lease_type","0")
            pl=r.get("prefix_len","128")
            key=(a,lt,pl) if version==6 else (a,)
            seen[key]={"ip-address":a,"type":lt,"prefix-len":pl,
                "valid-lft":r.get("valid_lifetime",0),"expire":r.get("expire",0),
                "state":r.get("state") or 0,"subnet-id":r.get("subnet_id"),
                "hostname":r.get("hostname"),"hw-address":r.get("hwaddr"),
                "duid":r.get("duid"),"client-id":r.get("client_id")}
            if len(seen)>MAX_ROWS:
                raise Error("Die Lease-Datei enthält zu viele Einträge.")
    if not files:
        raise Error("Es gibt keine lesbare Lease-Datei.")
    return [x for x in (lease_record(r,version,now,True) for r in seen.values()) if x]


def collect_family(version, now):
    result={"version":version,"config":"unavailable","leases":"unavailable","scopes":[],"records":[],"warnings":[]}
    try:
        d=parse_kea(read_regular(Path("/etc/kea/kea-dhcp"+str(version)+".conf")),version)
    except FileNotFoundError:
        result["config"]="absent"
        return result
    except (OSError,ValueError):
        result["warnings"].append("Die lokale Kea-Konfiguration ist nicht lesbar.")
        return result
    path=None
    try:
        path=control_path(d)
        live=command(path,"config-get")["arguments"]["Dhcp"+str(version)]
        if not isinstance(live,dict):
            raise Error("Die laufende Konfiguration ist ungültig.")
        d=live
        result["config"]="live"
    except (OSError,ValueError,KeyError,TypeError):
        result["config"]="file"
        result["warnings"].append("Die Konfiguration stammt aus der Datei; ob der Dienst sie verwendet, ist nicht geprüft.")
    try:
        result["scopes"],result["records"],warnings=extract_config(d,version)
        result["warnings"].extend(warnings)
    except (ValueError,KeyError,TypeError,AttributeError):
        result["config"]="unavailable"
        result["warnings"].append("Bereiche oder Reservierungen haben ein nicht unterstütztes Format.")
    if path:
        try:
            rows,complete=paged_leases(path,version,now)
            result["records"].extend(rows)
            result["leases"]="live" if complete else "partial"
            if not complete:
                result["warnings"].append("Die Lease-Liste ist unvollständig.")
            return result
        except (OSError,ValueError,KeyError,TypeError,AttributeError):
            result["warnings"].append("Aktuelle Leases sind nicht abrufbar; das Modul lease_cmds oder der Kontrollsocket fehlt.")
    try:
        result["records"].extend(history_leases(d,version,now))
        result["leases"]="history"
        result["warnings"].append("Der Verlauf aus der Lease-Datei ist nur ungefähr.")
    except (OSError,ValueError,KeyError,TypeError,AttributeError):
        result["warnings"].append("Leases sind nicht lesbar; es kann trotzdem welche geben.")
    return result


def kea_snapshot():
    now=int(time.time())
    families=[collect_family(v,now) for v in (4,6)]
    return {"time":now,"families":families,"records":[],"warnings":[]}


def dns_name(value):
    name=value.strip().lower().rstrip(".")
    if len(name)>253 or not re.fullmatch(r"[a-z0-9_](?:[a-z0-9_-]{0,61}[a-z0-9_])?(?:\.[a-z0-9_](?:[a-z0-9_-]{0,61}[a-z0-9_])?)*",name):
        raise Error("Geben Sie einen DNS-Namen ein.")
    return name+"."


def dns_server(value):
    obj=address(value.strip())
    if "/" in str(obj) or obj.is_multicast or obj.is_unspecified:
        raise Error("Geben Sie die IP-Adresse eines DNS-Servers ein.")
    return str(obj)


def run_command(args, timeout=30):
    """Bound memory and wall time even if a remote source returns huge output."""
    import selectors
    proc=None
    raw=bytearray()
    deadline=time.monotonic()+timeout
    try:
        proc=subprocess.Popen(args,stdin=subprocess.DEVNULL,stdout=subprocess.PIPE,stderr=subprocess.DEVNULL)
        with selectors.DefaultSelector() as sel:
            sel.register(proc.stdout,selectors.EVENT_READ)
            while True:
                left=deadline-time.monotonic()
                if left<=0 or not sel.select(left):
                    raise Error("Zeitüberschreitung bei: "+Path(args[0]).name)
                chunk=os.read(proc.stdout.fileno(),65536)
                if not chunk:break
                raw.extend(chunk)
                if len(raw)>MAX_REPLY:
                    raise Error("Zu viel Ausgabe von: "+Path(args[0]).name)
        if proc.wait(timeout=max(.01,deadline-time.monotonic())):
            raise Error("Fehlgeschlagen oder abgelehnt: "+Path(args[0]).name)
        return raw.decode("utf-8",errors="replace")
    except (OSError,subprocess.TimeoutExpired):
        raise Error("Nicht vorhanden oder Zeitüberschreitung: "+Path(args[0]).name) from None
    finally:
        if proc is not None:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
            proc.stdout.close()


def dig(server,name,typ,runner=run_command):
    if typ not in ("A","AAAA","PTR","AXFR"):
        raise Error("Diese DNS-Abfrage wird nicht unterstützt.")
    server=dns_server(server)
    name=dns_name(name)
    return runner(["/usr/bin/dig","-r","@"+server,name,typ,"+tcp","+time=5","+tries=1",
                   "+noall","+answer","+comments","+stats"],timeout=20)


def dns_record(owner, typ, data):
    if typ in ("A","AAAA"):
        a=ip.ip_address(data)
        if a.version!=(4 if typ=="A" else 6):
            raise Error("Ein DNS-Eintrag passt nicht zur Adressfamilie.")
        return record(str(a),"dns-"+typ.lower(),owner.rstrip("."),state="observed")
    if typ=="PTR":
        n=owner.lower().rstrip(".")
        if n.endswith(".in-addr.arpa"):
            a=ip.IPv4Address(".".join(reversed(n[:-13].split("."))))
        elif n.endswith(".ip6.arpa"):
            digits=n[:-9].split(".")
            if len(digits)!=32 or any(not re.fullmatch("[0-9a-f]",x) for x in digits):
                raise Error("Ein IPv6-Reverseeintrag wird nicht unterstützt.")
            a=ip.IPv6Address(int("".join(reversed(digits)),16))
        else:
            raise Error("Ein PTR-Eintrag hat keine vollständige Reverse-Adresse.")
        return record(str(a),"dns-ptr",data.rstrip("."),state="observed")
    return None


def parse_dns(text, zone=None):
    lines=[]
    statuses=re.findall(r"status:\s*([A-Z]+)",text)
    if statuses and any(s not in ("NOERROR","NXDOMAIN") for s in statuses):
        raise Error("Die DNS-Abfrage wurde abgelehnt oder ist fehlgeschlagen.")
    for line in text.splitlines():
        if line.startswith(";") or not line.strip():
            continue
        fields=line.split(None,4)
        if len(fields)==5 and fields[2]=="IN":
            lines.append((fields[0].lower(),fields[3],fields[4]))
    if zone:
        # A successful AXFR starts and ends with the same zone SOA, not
        # merely a few transferred records. Reject failed/partial transfers.
        if len(lines)<2 or lines[0]!=lines[-1] or lines[0][:2]!=(dns_name(zone),"SOA"):
            raise Error("Die Zonenübertragung wurde abgelehnt oder ist unvollständig. Fragen Sie einzelne Adressen ab.")
    elif not statuses:
        raise Error("Der DNS-Server hat keinen Status geliefert.")
    out=[]
    for owner,typ,data in lines:
        if typ not in ("A","AAAA","PTR"):
            continue
        try:
            r=dns_record(owner,typ,data)
        except (Error,ValueError):
            # Unsupported reverse zone constructs should not be misinterpreted.
            continue
        if r:
            out.append(r)
        if len(out)>MAX_ROWS:
            raise Error("Die Zone enthält zu viele Einträge.")
    return out,statuses


def dns_snapshot(source, runner=run_command):
    now=int(time.time())
    srv=source["target"]
    warnings=[]
    if source["kind"]=="dns-zone":
        records,_=parse_dns(dig(srv,source["param"],"AXFR",runner),source["param"])
    else:
        obj=ip.ip_address(source["param"])
        records,_=parse_dns(dig(srv,obj.reverse_pointer,"PTR",runner))
        # Verify the forward records explicitly, not just reverse resolution.
        names={r["hostname"] for r in records if r["kind"]=="dns-ptr"}
        if source.get("extra"):
            names.add(source["extra"])
        if len(names)>10:
            raise Error("Zu viele PTR-Ziele; prüfen Sie die DNS-Konfiguration.")
        for name in sorted(names):
            try:
                for typ in ("A","AAAA"):
                    rows,_=parse_dns(dig(srv,name,typ,runner))
                    records.extend(rows)
            except Error:
                warnings.append("Keine Vorwärtsauflösung für "+clean(name))
        if not records:
            warnings.append("Keine DNS-Einträge gefunden; die Adresse kann trotzdem belegt sein.")
    return {"time":now,"families":[],"records":records,"warnings":warnings}


def source_config(kind,target="",param="",extra=""):
    if kind=="kea-local":
        return {"id":"kea-local","kind":kind,"target":"localhost","param":"","extra":""}
    if kind=="kea-ssh":
        # Strict, explicit SSH user and DNS name or IPv4, port optional.
        m=re.fullmatch(r"([a-zA-Z0-9_][a-zA-Z0-9_.-]{0,63})@([a-zA-Z0-9][a-zA-Z0-9.-]{0,252})(?::([0-9]{1,5}))?",target.strip())
        if not m or not 1<=int(m[3] or 22)<=65535:
            raise Error("Geben Sie den Server als benutzer@rechner oder benutzer@rechner:anschluss ein.")
        host=m[2].lower()
        target=m[1]+"@"+host+":"+str(int(m[3] or 22))
        return {"id":kind+":"+target,"kind":kind,"target":target,"param":"","extra":""}
    if kind not in ("dns-zone","dns-ip"):
        raise Error("Unbekannte Art der Quelle.")
    target=dns_server(target)
    if kind=="dns-zone":
        param=dns_name(param)
        extra=""
    else:
        obj=address(param.strip())
        if "/" in str(obj):
            raise Error("Geben Sie eine einzelne IP-Adresse ein.")
        param=str(obj)
        extra=dns_name(extra) if extra.strip() else ""
    return {"id":kind+":"+target+":"+param,"kind":kind,"target":target,"param":param,"extra":extra}


def refresh_source(source, local_worker=None, runner=run_command):
    if source["kind"].startswith("dns-"):
        return dns_snapshot(source,runner)
    if source["kind"]=="kea-local":
        if local_worker is None:
            raise Error("Für lokale Kea-Daten muss ice2k-servermgr installiert sein.")
        return local_worker()
    target,port=source["target"].rsplit(":",1)
    # No password stored, no auto host-key acceptance, no port forwarding.
    remote=("/usr/bin/python3 -I "+WORKER if target.startswith("root@") else
            "/usr/bin/sudo -n -- /usr/bin/python3 -I "+WORKER)
    raw=runner(["/usr/bin/ssh","-o","BatchMode=yes","-o","StrictHostKeyChecking=yes",
                "-o","ClearAllForwardings=yes","-o","ConnectTimeout=8","-p",port,
                "--",target,remote],timeout=180)
    return json.loads(raw)


def validate_snapshot(data):
    """Normalize external observations; only a bounded, known schema is saved."""
    if not isinstance(data,dict):
        raise Error("Die Antwort der Quelle ist ungültig.")
    families=data.get("families",[])
    if not isinstance(families,list) or len(families)>2:
        raise Error("Die Antwort der Quelle ist ungültig (Adressfamilie).")
    result={"time":int(time.time()),"families":[],"records":[],"warnings":[]}

    def safe_rows(rows):
        if not isinstance(rows,list) or len(rows)>2*MAX_ROWS:
            raise Error("Die Quelle liefert zu viele Einträge.")
        result=[]
        for r in rows:
            if r["kind"] not in ("reservation","lease","lease-history","dns-a","dns-aaaa","dns-ptr"):
                raise Error("Die Quelle liefert eine unbekannte Art von Eintrag.")
            result.append(record(r["address"],r["kind"],r.get("hostname"),r.get("identity"),
                                 r.get("state"),r.get("expires"),r.get("subnet"),r.get("note")))
        return result

    result["records"]=safe_rows(data.get("records",[]))
    result["warnings"]=[clean(x,500) for x in data.get("warnings",[])[:100]]
    versions=set()
    for f in families:
        version=int(f["version"])
        if version not in (4,6) or version in versions or f["config"] not in ("live","file","absent","unavailable") or f["leases"] not in ("live","history","partial","unavailable"):
            raise Error("Ungültiger Status von Kea.")
        versions.add(version)
        scopes=[]
        if len(f["scopes"])>10000:
            raise Error("Die Quelle liefert zu viele Bereiche.")
        for s in f["scopes"]:
            n=network(s["cidr"])
            if n.version!=version:
                raise Error("Ein Bereich passt nicht zur Adressfamilie.")
            pools=[pool_range(a+" - "+b,version) for a,b in s["pools"]]
            pd=[]
            for p in s["pd"]:
                prefix=network(p["prefix"])
                length=int(p["delegated"])
                if version!=6 or prefix.version!=6 or not prefix.prefixlen<=length<=128:
                    raise Error("Ein Pool für die Präfixdelegation ist ungültig.")
                pd.append({"prefix":str(prefix),"delegated":length})
            scopes.append({"cidr":str(n),"id":clean(s["id"],40),"shared":clean(s["shared"]),
                           "pools":pools,"pd":pd})
        result["families"].append({"version":version,"config":f["config"],"leases":f["leases"],
            "scopes":scopes,"records":safe_rows(f["records"]),
            "warnings":[clean(x,500) for x in f["warnings"][:100]]})
    return result


def db_path():
    root=Path(os.environ.get("XDG_DATA_HOME") or Path.home()/".local/share")/"ice2k"/"ipam"
    root.mkdir(parents=True,exist_ok=True,mode=0o700)
    if root.is_symlink() or root.stat().st_uid!=os.getuid() or root.stat().st_mode & 0o077:
        raise Error("Der IPAM-Ordner muss Ihnen gehören und darf für andere nicht zugänglich sein.")
    return root/"inventory.sqlite3"


class Store:
    def __init__(self,path=None):
        path=Path(path) if path is not None else db_path()
        fd=os.open(path,os.O_CREAT|os.O_RDWR|os.O_NOFOLLOW|os.O_NONBLOCK,0o600)
        try:
            info=os.fstat(fd)
            if not stat.S_ISREG(info.st_mode) or info.st_uid!=os.getuid() or info.st_mode & 0o077:
                raise Error("Die IPAM-Datenbank muss Ihnen gehören und darf für andere nicht zugänglich sein.")
        finally:
            os.close(fd)
        self.db=sqlite3.connect(path,timeout=10)
        self.db.row_factory=sqlite3.Row
        self.db.execute("PRAGMA foreign_keys=ON")
        with self.db:
            self.db.executescript("""
                CREATE TABLE IF NOT EXISTS networks(
                    cidr TEXT PRIMARY KEY,label TEXT NOT NULL,site TEXT NOT NULL,
                    vlan TEXT NOT NULL,note TEXT NOT NULL);
                CREATE TABLE IF NOT EXISTS manual(
                    address TEXT PRIMARY KEY,cidr TEXT NOT NULL REFERENCES networks(cidr) ON DELETE RESTRICT,
                    kind TEXT NOT NULL,hostname TEXT NOT NULL,identity TEXT NOT NULL,note TEXT NOT NULL);
                CREATE TABLE IF NOT EXISTS sources(
                    id TEXT PRIMARY KEY,kind TEXT NOT NULL,target TEXT NOT NULL,param TEXT NOT NULL,
                    extra TEXT NOT NULL,snapshot TEXT NOT NULL DEFAULT '',error TEXT NOT NULL DEFAULT '',
                    attempt INTEGER NOT NULL DEFAULT 0);
            """)
        if not self.sources():
            self.add_source(source_config("kea-local"))

    def close(self):
        self.db.close()

    def networks(self):
        return [dict(x) for x in self.db.execute("SELECT * FROM networks")]

    def save_network(self,cidr,label="",site="",vlan="",note="",*,replace=False):
        cidr=str(network(cidr))
        if vlan and (not vlan.isdecimal() or not 1<=int(vlan)<=4094):
            raise Error("Die VLAN-Nummer muss zwischen 1 und 4094 liegen oder leer sein.")
        with self.db:
            self.db.execute("BEGIN IMMEDIATE")
            if not replace and self.db.execute("SELECT 1 FROM networks WHERE cidr=?",(cidr,)).fetchone():
                raise Error("Dieses Netz ist schon eingetragen. Verwenden Sie \"Eigenschaften\".")
            self.db.execute("""INSERT INTO networks VALUES (?,?,?,?,?) ON CONFLICT(cidr) DO UPDATE SET
                label=excluded.label,site=excluded.site,vlan=excluded.vlan,note=excluded.note""",
                (cidr,clean(label),clean(site),str(int(vlan)) if vlan else "",clean(note,500)))

    def delete_network(self,cidr):
        with self.db:
            if self.db.execute("SELECT 1 FROM manual WHERE cidr=?",(cidr,)).fetchone():
                raise Error("In diesem Netz sind noch Adressen eingetragen. Entfernen Sie diese zuerst.")
            self.db.execute("DELETE FROM networks WHERE cidr=?",(cidr,))

    def import_scopes(self,scopes):
        count=0
        with self.db:
            for s in scopes:
                n=str(network(s["cidr"]))
                count+=self.db.execute("INSERT OR IGNORE INTO networks VALUES (?,?,?,?,?)",
                                       (n,clean(s.get("shared")),"","","Imported Kea scope")).rowcount
        return count

    def manuals(self):
        return [dict(x) for x in self.db.execute("SELECT * FROM manual")]

    def save_manual(self,cidr,value,kind,hostname="",identity="",note="",*,replace=False):
        n=network(cidr)
        a=address(value.strip())
        if "/" in str(a) or a.version!=n.version or a not in n:
            raise Error("Geben Sie eine einzelne Adresse aus dem gewählten Netz ein.")
        if n.version==4 and n.prefixlen<=30 and a in (n.network_address,n.broadcast_address):
            raise Error("Netz- und Broadcastadresse lassen sich nicht vergeben.")
        if kind not in ("static","planned","excluded"):
            raise Error("Wählen Sie die Art der Adresse aus.")
        if hostname.strip():
            hostname=dns_name(hostname).rstrip(".")
        if not self.db.execute("SELECT 1 FROM networks WHERE cidr=?",(str(n),)).fetchone():
            raise Error("Legen Sie zuerst das Netz an.")
        with self.db:
            self.db.execute("BEGIN IMMEDIATE")
            if not replace and self.db.execute("SELECT 1 FROM manual WHERE address=?",(str(a),)).fetchone():
                raise Error("Diese Adresse ist schon eingetragen. Verwenden Sie \"Eigenschaften\".")
            self.db.execute("""INSERT INTO manual VALUES (?,?,?,?,?,?) ON CONFLICT(address) DO UPDATE SET
                cidr=excluded.cidr,kind=excluded.kind,hostname=excluded.hostname,
                identity=excluded.identity,note=excluded.note""",
                (str(a),str(n),kind,hostname,clean(identity),clean(note,500)))

    def delete_manual(self,value):
        with self.db:
            self.db.execute("DELETE FROM manual WHERE address=?",(str(ip.ip_address(value)),))

    def sources(self):
        return [dict(x) for x in self.db.execute("SELECT * FROM sources ORDER BY id")]

    def add_source(self,source):
        s=source_config(source["kind"],source["target"],source["param"],source["extra"])
        with self.db:
            self.db.execute("""INSERT INTO sources(id,kind,target,param,extra) VALUES (?,?,?,?,?)
                ON CONFLICT(id) DO UPDATE SET extra=excluded.extra,
                snapshot=CASE WHEN sources.extra!=excluded.extra THEN '' ELSE sources.snapshot END""",
                tuple(s[k] for k in ("id","kind","target","param","extra")))

    def delete_source(self,ident):
        with self.db:
            self.db.execute("DELETE FROM sources WHERE id=?",(ident,))

    def result(self,ident,data=None,error=""):
        with self.db:
            if data is not None:
                normalized=validate_snapshot(data)
                self.db.execute("UPDATE sources SET snapshot=?,error='',attempt=? WHERE id=?",
                                (json.dumps(normalized,ensure_ascii=False),int(time.time()),ident))
            else:
                # A failed refresh never erases previous observations.
                self.db.execute("UPDATE sources SET error=?,attempt=? WHERE id=?",
                                (clean(error,500),int(time.time()),ident))

    def observed(self,now=None):
        return observations(self.sources(),self.manuals(),now)


def observations(sources,manuals,now=None):
    now=int(time.time()) if now is None else now
    scopes,rows,details=[],[],[]
    for s in sources:
        name=s["id"]
        if not s.get("snapshot"):
            details.append({"id":name,"status":"unread","time":0,"note":s.get("error","")})
            continue
        data=json.loads(s["snapshot"])
        ts=data["time"]
        stale=bool(s.get("error")) or now-ts>STALE
        notes=list(data["warnings"])
        quality=[]
        for f in data["families"]:
            status=f"IPv{f['version']}: {f['config']} / {f['leases']}"
            quality.append(status)
            notes.extend(f"IPv{f['version']}: "+x for x in f["warnings"])
            for sc in f["scopes"]:
                scopes.append(sc|{"source":name,"stale":stale or f["config"]!="live",
                                  "lease_quality":f["leases"],"time":ts})
            for r in f["records"]:
                rows.append(r|{"source":name,"time":ts,"stale":stale or
                    (f["config"]!="live" if r["kind"]=="reservation" else f["leases"]!="live")})
        for r in data["records"]:
            rows.append(r|{"source":name,"time":ts,"stale":stale})
        details.append({"id":name,"status":("stale; " if stale else "")+
            ("; ".join(quality) if quality else "DNS observed"),
            "time":ts,"note":"; ".join(([s["error"]] if s.get("error") else [])+notes)})
    for m in manuals:
        rows.append(record(m["address"],m["kind"],m["hostname"],m["identity"],"documented",
                           note=m["note"])|{"source":"manual","time":0,"stale":False})
    return scopes,rows,details


def pool_intervals(scopes):
    intervals=[]
    for s in scopes:
        n=network(s["cidr"])
        for a,b in s["pools"]:
            intervals.append((n.version,int(ip.ip_address(a)),int(ip.ip_address(b))))
        for p in s["pd"]:
            intervals.append(bounds(p["prefix"]))
    return intervals


def scope_usage(scope,rows,now=None):
    """Count observed active leases once per source/address, even with HA peers.

    Address capacity is the union of configured pools; PD capacity is per
    configured prefix pool. Only display verified utilization if both
    running config and complete live lease enumeration were observed.
    """
    now=int(time.time()) if now is None else now
    intervals=[]
    for a,b in sorted((int(ip.ip_address(a)),int(ip.ip_address(b))) for a,b in scope["pools"]):
        if intervals and a<=intervals[-1][1]+1:
            intervals[-1]=(intervals[-1][0],max(intervals[-1][1],b))
        else:
            intervals.append((a,b))
    n=network(scope["cidr"])
    active={r["address"] for r in rows if r["source"]==scope["source"] and
            r["subnet"]==scope["id"] and r["kind"] in ("lease","lease-history") and
            r["state"]=="active" and r["expires"]>now}
    addresses={int(ip.ip_address(a)) for a in active if "/" not in a and
               ip.ip_address(a).version==n.version}
    capacity=sum(b-a+1 for a,b in intervals)
    used=sum(any(a<=x<=b for a,b in intervals) for x in addresses)
    pd=[]
    for p in scope["pd"]:
        prefix=network(p["prefix"])
        leased=sum(network(a).prefixlen==p["delegated"] and network(a).subnet_of(prefix)
                   for a in active if "/" in a and network(a).version==6)
        pd.append((p["prefix"],leased,2**(p["delegated"]-prefix.prefixlen)))
    verified=not scope.get("stale",True) and scope.get("lease_quality")=="live"
    return {"used":used,"capacity":capacity,"pd":pd,"verified":verified}


def reconcile(rows,scopes,now=None):
    """Conservative review flags, not proof of an actual collision."""
    now=int(time.time()) if now is None else now
    pools=pool_intervals(scopes)
    groups={}
    for r in rows:
        groups.setdefault(r["address"],[]).append(r)
    # Merge pool intervals, enabling scalable membership checks.
    import bisect
    indexes={}
    for version in (4,6):
        intervals=[]
        for _,a,b in sorted(x for x in pools if x[0]==version):
            if intervals and a<=intervals[-1][1]+1:
                intervals[-1]=(intervals[-1][0],max(intervals[-1][1],b))
            else:
                intervals.append((a,b))
        indexes[version]=([a for a,b in intervals],intervals)
    result=[]
    # Index known forward addresses per DNS name, without requiring every PTR
    # or alias to have a reverse entry.
    forwards={}
    for r in rows:
        if r["kind"] in ("dns-a","dns-aaaa") and not r["stale"]:
            forwards.setdefault((r["hostname"].lower(),bounds(r["address"])[0]),set()).add(r["address"])
    for value,group in groups.items():
        v,a,b=bounds(value)
        starts,intervals=indexes[v]
        i=bisect.bisect_right(starts,b)-1
        in_pool=i>=0 and intervals[i][1]>=a
        # Compare only the same identifier types; a MAC and a DUID cannot
        # establish a conflict. Repeated HA peer leases with same ID are fine.
        ids={}
        for r in group:
            active=r["kind"]=="lease" and r["state"]=="active" and r["expires"]>now
            if (r["kind"]=="reservation" or active) and not r["stale"] and ":" in r["identity"]:
                typ,ident_value=r["identity"].split(":",1)
                ids.setdefault(typ,set()).add(ident_value)
        conflict=any(len(values)>1 for values in ids.values())
        manual=any(r["kind"] in ("static","planned","excluded") for r in group)
        dhcp=any(r["kind"]=="reservation" or (r["kind"]=="lease" and r["state"]=="active" and r["expires"]>now) for r in group)
        for r in group:
            flags=[]
            if r["stale"]:
                flags.append("unverified/stale")
            if conflict:
                flags.append("different DHCP identifiers")
            if r["kind"] in ("static","planned","excluded") and in_pool:
                flags.append("documented address in DHCP pool")
            if manual and dhcp:
                flags.append("manual/DHCP overlap")
            if r["kind"]=="dns-ptr":
                known=forwards.get((r["hostname"].lower(),v))
                if known and value not in known:
                    flags.append("PTR/forward discrepancy")
            if r["kind"]=="lease" and r["state"]=="active" and r["expires"]<=now:
                flags.append("lease has since expired")
            result.append(r|{"flags":"; ".join(flags)})
    return result


def unobserved(cidr,rows,scopes,limit=20):
    """Interval arithmetic, never enumerate an entire IPv6 address space."""
    n=network(cidr)
    low,high=int(n.network_address),int(n.broadcast_address)
    if n.version==4 and n.prefixlen<=30:
        low+=1
        high-=1
    elif n.version==6 and n.prefixlen<=126:
        low+=1
    blocked=pool_intervals(scopes)+[bounds(r["address"]) for r in rows]
    blocked=sorted((max(a,low),min(b,high)) for v,a,b in blocked if v==n.version and a<=high and b>=low)
    result=[]
    cls=ip.IPv4Address if n.version==4 else ip.IPv6Address
    current=low
    for a,b in blocked+[(high+1,high+1)]:
        while current<a and len(result)<limit:
            result.append(str(cls(current)))
            current+=1
        if len(result)>=limit:
            break
        current=max(current,b+1)
    return result


def csv_rows(rows):
    # Prevent formula injection when opening an exported inventory in a spreadsheet.
    def safe(v):
        s=str(v)
        return "'"+s if s.startswith(("=","+","-","@","\t","\r")) else s
    fields=("address","kind","hostname","identity","source","state","expires","subnet","flags","note")
    return [fields]+[tuple(safe(r.get(k,"")) for k in fields) for r in rows]
