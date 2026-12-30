"""Einstellungen des SMB-Servers. Der Dateiservercluster steht in smbha.py."""
import hashlib
import ipaddress
import json
import os
from pathlib import Path
import re
import tempfile
import sys
try:from hostops import *
except ModuleNotFoundError:
    sys.path.append(str(Path(__file__).resolve().parents[1]/"common/haops"))
    from hostops import *

SMB=Path("/etc/samba/smb.conf")
STATE=Path("/etc/ice2k/smbha.json")
SAMBA_PACKAGES=("samba","samba-common-bin","winbind","ctdb","samba-vfs-modules")
FS_PACKAGES=("ocfs2-tools",)
SUPPORTED_ROLES=("standalone server","member server")
SETTINGS=("server min protocol","server multi channel support","server smb encrypt","clustering","persistent handles")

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
        if unit("samba-ad-dc")=="active":raise Error("Dieser Server ist Domänencontroller und wird hier nicht verwaltet.")
    if not SMB.exists() and allow_missing:return
    role=testparam("server role")
    if role is None or role.lower() not in SUPPORTED_ROLES:
        raise Error("Das geht nur auf Dateiservern, die Mitglied einer Domäne oder eigenständig sind.")

def read_sections(text):
    if "\0" in text or any(line.rstrip().endswith("\\") for line in text.splitlines()):
        raise Error("Die smb.conf enthält fortgesetzte Zeilen und wird nicht geändert.")
    sections={}; current=None
    for i,line in enumerate(text.splitlines()):
        section=re.fullmatch(r"\s*\[([^\[\]]+)\]\s*(?:[#;].*)?",line)
        if section:
            current=section[1].strip().lower()
            if current in sections:raise Error("In der smb.conf kommt ein Abschnitt doppelt vor.")
            sections[current]={"start":i,"params":{}}
        elif line.strip() and not line.lstrip().startswith(("#",";")):
            m=re.fullmatch(r"\s*([^=]+?)\s*=\s*(.*)",line)
            if not m or current is None:raise Error("Die smb.conf enthält unbekannte Zeilen und wird nicht geändert.")
            key=" ".join(m[1].lower().split())
            if key in ("include","config file","config backend","registry shares","copy"):
                raise Error("Die smb.conf bindet andere Quellen ein (include, registry) und wird nicht geändert.")
            if key in sections[current]["params"]:raise Error("In der smb.conf kommt eine Einstellung doppelt vor.")
            sections[current]["params"][key]=(i,m[2])
    if "global" not in sections:raise Error("In der smb.conf fehlt der Abschnitt [global].")
    return sections

def edit(text,changes):
    sections=read_sections(text); lines=text.splitlines()
    for sec,params in changes.items():
        if sec not in sections:raise Error("Diese Freigabe steht nicht in der smb.conf.")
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
        raise Error("Samba lehnt die neue Konfiguration ab. Es wurde nichts geändert.")
    for sec,params in changes.items():
        for key,value in params.items():
            actual=testparam(key,sec if sec!="global" else None,path)
            if actual is None or actual.lower()!=value.lower():
                raise Error("Samba übernimmt diese Einstellung nicht: "+key)

def mounts():
    p=run(["findmnt","-J","-t","ocfs2","-o","TARGET,SOURCE,FSTYPE,UUID"],check=False)
    try:return json.loads(p.stdout).get("filesystems",[]) if p.returncode==0 else []
    except ValueError:return []

def exact_mount(path,uuid):
    p=safe_path(path)
    if not p.is_dir() or p.resolve()!=p or not re.fullmatch(r"[0-9a-fA-F-]{32,36}",uuid):
        raise Error("Geben Sie Ordner und UUID des OCFS2-Dateisystems an.")
    r=run(["findmnt","-J","-M",str(p),"-o","TARGET,FSTYPE,UUID"],check=False)
    try:fs=json.loads(r.stdout)["filesystems"]
    except (ValueError,KeyError):raise Error("Das OCFS2-Dateisystem ließ sich nicht prüfen.") from None
    if r.returncode or len(fs)!=1 or fs[0].get("target")!=str(p) or fs[0].get("fstype")!="ocfs2" or str(fs[0].get("uuid") or "").lower()!=uuid.lower():
        raise Error("In diesem Ordner ist das angegebene OCFS2-Dateisystem nicht eingehängt.")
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
            "ocfs2":mounts(),"o2cb":output(["o2cb","list-clusters"]) if installed("ocfs2-tools") else "Nicht installiert",
            "ctdb_status":output(["ctdb","status"]) if installed("ctdb") else "Nicht installiert",
            "ctdb_ips":output(["ctdb","ip","-v"]) if installed("ctdb") else "Nicht installiert",
            "managed_ctdb":STATE.is_file() and not STATE.is_symlink()}

def version_package(p):return run(["dpkg-query","-W","-f=${Version}",p],check=False).stdout.strip()

def require_stopped():
    ensure_file_server()
    if any(unit(x)!="inactive" for x in ("smbd","ctdb","samba-ad-dc")):
        raise Error("Samba und CTDB müssen dafür beendet sein.")

def policy_changes(data):
    ensure_file_server()
    scope=data.get("share","").strip().lower()
    if scope:
        safe_name(scope,80)
        if scope in ("global","homes","printers","print$","ipc$","netlogon","sysvol"):
            raise Error("Wählen Sie eine gewöhnliche Dateifreigabe.")
        if data.get("encryption") not in ("required","desired","if_required"):
            raise Error("Wählen Sie eine Verschlüsselung.")
        return {scope:{"server smb encrypt":data["encryption"]}}
    changes={}
    if data.get("multichannel") in ("yes","no"):changes["server multi channel support"]=data["multichannel"]
    if data.get("encryption") in ("required","desired","if_required"):changes["server smb encrypt"]=data["encryption"]
    if data.get("min_protocol")=="SMB3_00":changes["server min protocol"]="SMB3_00"
    if not changes:raise Error("Es wurde nichts geändert.")
    return {"global":changes}

def prepare_changes(changes):
    trusted_file(SMB);old=SMB.read_text();new=edit(old,changes)
    fd,tmp=tempfile.mkstemp(prefix=".ice2k-smb-",dir=SMB.parent)
    try:
        with os.fdopen(fd,"w") as f:f.write(new)
        validate_smb(Path(tmp),changes)
    finally:Path(tmp).unlink(missing_ok=True)
    return {"hash":digest(old),"changes":changes},new

def preview(data):
    changes=policy_changes(data)
    result,_=prepare_changes(changes);return result

def apply_policy(data):
    # Auf Wunsch Samba für die Änderung kurz beenden; nie bei einem Cluster
    if data.get("restart") is True and unit("smbd")=="active" and unit("ctdb")!="active" and unit("samba-ad-dc")!="active":
        ensure_file_server()
        run(["systemctl","stop","smbd.service"],timeout=180)
        try:result=apply_policy({k:v for k,v in data.items() if k!="restart"})
        finally:run(["systemctl","start","smbd.service"],timeout=180)
        return result|status()
    require_stopped()
    if data.get("maintenance") is not True:raise Error("Die Bestätigung fehlt.")
    changes=policy_changes(data)
    result,new=prepare_changes(changes)
    if result["hash"]!=data.get("hash"):raise Error("Die smb.conf wurde inzwischen geändert. Versuchen Sie es noch einmal.")
    backup=atomic_replace(SMB,new,result["hash"],lambda p:validate_smb(p,changes))
    return status()|{"backup":backup}

def ip(s):
    try:a=ipaddress.IPv4Address(s)
    except (ValueError,TypeError) as exc:raise Error("Geben Sie IPv4-Adressen an.") from exc
    if a.is_loopback or a.is_link_local or a.is_unspecified or a.is_multicast or a.is_reserved:raise Error("Eine IPv4-Adresse ist ungültig.")
    return a
