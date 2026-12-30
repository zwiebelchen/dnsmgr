#!/usr/bin/python3
"""Guarded ONLINE demotion of an ice2k-joined writable Samba DC.

Never removes a dead DC, deletes a domain, transfers/seizes FSMO roles,
restores a DC database or automatically joins the resulting host as member.
"""
import argparse
import datetime
import fcntl
import hashlib
import ipaddress
import json
import os
from pathlib import Path
import re
import shutil
import signal
import socket
import stat
import subprocess
import sys
import tempfile

SAMBA = Path('/var/lib/samba')
MARKER = SAMBA / 'ice2k-demotion'
JOIN = SAMBA / 'ice2k-replica-join'
SMB = Path('/etc/samba/smb.conf')
BIND_LOCAL = Path('/etc/bind/named.conf.local')
BIND_OPTIONS = Path('/etc/bind/named.conf.options')
KRB = Path('/etc/krb5.conf')
SYSTEMD = Path('/etc/systemd/system')
SYSVOL_STATE = Path('/var/lib/ice2k/sysvol')
FQDN = re.compile(r'(?=.{1,253}$)(?:[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?\.)+[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?\Z')
NETBIOS = re.compile(r'[a-z0-9](?:[a-z0-9-]{0,13}[a-z0-9])?\Z')
GUID = re.compile(r'[a-f0-9]{8}(?:-[a-f0-9]{4}){3}-[a-f0-9]{12}\Z')
ACCOUNT = re.compile(r'[A-Za-z0-9_.-][A-Za-z0-9_.@\\-]{0,128}\Z')
DC_UNIT = 'samba-ad-dc.service'
CLASSIC = ('smbd.service', 'nmbd.service', 'winbind.service')
DATA = ('private', 'sysvol', 'bind-dns')


class DemotionError(RuntimeError):
    pass


def need(ok, message):
    if not ok:
        raise DemotionError(message)


def say(message):
    print(message, flush=True)


def run(args, timeout=90, check=True):
    p = subprocess.run([str(a) for a in args], encoding='utf-8', errors='replace',
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                       stdin=subprocess.DEVNULL, timeout=timeout,
                       env={**os.environ, 'LC_ALL':'C.UTF-8', 'PATH':'/usr/sbin:/usr/bin:/sbin:/bin'})
    if check and p.returncode != 0:
        raise DemotionError(f'{args[0]} fehlgeschlagen (Exit {p.returncode}): {p.stdout[-4000:]}')
    return p


def text(args, timeout=90):
    return run(args, timeout).stdout.strip()


def unit_state(unit):
    result=run(['systemctl','show',unit,'--property=LoadState,ActiveState,UnitFileState,Id'],check=False)
    fields = dict(line.split('=',1) for line in result.stdout.splitlines() if '=' in line)
    if fields.get('LoadState')=='not-found': fields.setdefault('UnitFileState','')
    need({'LoadState','ActiveState','UnitFileState','Id'} <= fields.keys() and (result.returncode==0 or fields.get('LoadState')=='not-found'), 'Unvollständiger Dienstzustand: ' + unit)
    return fields


def inactive(unit):
    s = unit_state(unit)
    return s['ActiveState'] in ('inactive','failed') and s['LoadState'] in ('loaded','masked','not-found')


def secure_file(p):
    s = p.lstat()
    need(stat.S_ISREG(s.st_mode) and s.st_uid == 0 and not s.st_mode & 0o022 and p.resolve()==p,
         'Unsichere Konfigurationsdatei: ' + str(p))
    return p.read_bytes()


def backup(path):
    return path.with_name(path.name + '.vor-dcpromo')


def snapshot(path):
    return hashlib.sha256(secure_file(path)).hexdigest()


def sync_dir(path):
    fd=os.open(path, os.O_RDONLY | os.O_DIRECTORY)
    try: os.fsync(fd)
    finally: os.close(fd)


def atomic(path, value, mode=0o600, metadata=None):
    fd,tmp=tempfile.mkstemp(dir=path.parent)
    try:
        with os.fdopen(fd,'wb') as f:
            if metadata is not None:
                st=metadata.stat()
                os.fchown(f.fileno(),st.st_uid,st.st_gid)
                mode=stat.S_IMODE(st.st_mode)
            os.fchmod(f.fileno(),mode)
            if metadata is not None:
                for name in os.listxattr(metadata):
                    os.setxattr(f.fileno(),name,os.getxattr(metadata,name))
            f.write(value); f.flush(); os.fsync(f.fileno())
        os.replace(tmp,path); sync_dir(path.parent)
    finally:
        if os.path.exists(tmp): os.unlink(tmp)


def write_state(phase, **data):
    state_path=MARKER/'state.json'
    old=json.loads(state_path.read_text()) if state_path.exists() else {}
    old.update(data, phase=phase, time=datetime.datetime.now(datetime.timezone.utc).isoformat())
    atomic(state_path, (json.dumps(old, indent=2, ensure_ascii=False)+'\n').encode())


def fqdn(value):
    value=value.lower()
    need(FQDN.fullmatch(value), 'Ungültiger FQDN: ' + value)
    return value


def user_name(account, realm, workgroup):
    need(ACCOUNT.fullmatch(account) and not account.startswith('-'), 'Ungültiges Administratorkonto')
    if '@' in account:
        parts=account.split('@')
        need(len(parts)==2 and parts[0] and parts[1].casefold()==realm.casefold() and '\\' not in parts[0], 'Konto muss zur lokalen Domäne gehören')
        return account
    if '\\' in account:
        parts=account.split('\\')
        need(len(parts)==2 and parts[1] and parts[0].casefold()==workgroup.casefold(), 'Konto muss zur lokalen Domäne gehören')
        return parts[1]+'@'+realm
    return account+'@'+realm


def read_auth(path):
    fd=os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
    with os.fdopen(fd,'rb') as f:
        st=os.fstat(f.fileno())
        need(stat.S_ISREG(st.st_mode) and st.st_nlink==1 and not st.st_mode & 0o077 and st.st_size <= 8192,
             'Unsichere Kennwortdatei')
        value=f.read(8193)
    need(len(value)<=8192 and value.startswith(b'password = ') and value.endswith(b'\n'), 'Ungültige Kennwortdatei')
    password=value[11:-1].decode('utf-8')
    need(password and password[0] not in ' \t' and not any(x in password for x in ('\x00','\n','\r')), 'Ungültiges Kennwort')
    return password


def auth_args(user, path):
    return ['-U',user,'-A',str(path),'--use-kerberos=required','--option=client ldap sasl wrapping=seal']


def demote_args(partner,user,path):
    return ['samba-tool','domain','demote','--server='+fqdn(partner),*auth_args(user,path)]


def repl_args(partner,local,nc,user,path):
    return ['samba-tool','drs','replicate',fqdn(partner),fqdn(local),nc,*auth_args(user,path)]


def identity(entry, attr):
    need(attr in entry and len(entry[attr]) == 1, 'AD-Attribut fehlt/mehrdeutig: '+attr)
    return entry[attr][0].decode('utf-8')


def one(db, ldb, base, attrs):
    rows=db.search(base=base,scope=ldb.SCOPE_BASE,attrs=attrs)
    need(len(rows)==1,'AD-Objekt fehlt/mehrdeutig: '+str(base))
    return rows[0]


def dc_details(db, ldb, dn):
    ntds=one(db,ldb,dn,['objectGUID','options','msDS-isRODC','hasMasterNCs','msDS-hasMasterNCs'])
    server=one(db,ldb,ntds.dn.parent(),['serverReference','dNSHostName'])
    computer=one(db,ldb,identity(server,'serverReference'),['dNSHostName','sAMAccountName','userAccountControl','objectGUID'])
    host=fqdn(identity(computer,'dNSHostName'))
    account=identity(computer,'sAMAccountName').lower()
    need(account.endswith('$') and NETBIOS.fullmatch(account[:-1]),'Ungültiges DC-Konto')
    uac=int(identity(computer,'userAccountControl')); options=int(identity(ntds,'options'))
    # UF_SERVER_TRUST_ACCOUNT, UF_PARTIAL_SECRETS_ACCOUNT, UF_ACCOUNTDISABLE
    need(uac & 0x2000 and not uac & (0x04000000|0x2), 'DC ist nicht schreibbar/aktiv: '+host)
    need('msDS-isRODC' not in ntds or identity(ntds,'msDS-isRODC').upper()=='FALSE', 'RODC nicht unterstützt')
    need(not options & 0x6, 'Replikation am DC deaktiviert: '+host)
    return dict(host=host, account=account, dn=str(ntds.dn), guid=bytes(ntds['objectGUID'][0]).hex(),
                computer_guid=bytes(computer['objectGUID'][0]).hex(), gc=bool(options&1),
                ncs=sorted({str(v.decode()).casefold() for a in ('hasMasterNCs','msDS-hasMasterNCs') for v in ntds.get(a,[])}))


def win2k(db,ldb):
    """Windows 2000 compatible domain: level 2000, DNS inside the domain partition."""
    root=one(db,ldb,'',['domainFunctionality','namingContexts'])
    dns=any(v.decode().casefold().startswith('dc=domaindnszones,') for v in root['namingContexts'])
    old=int(identity(root,'domainFunctionality'))==0
    need(old!=dns,'Funktionsebene und DNS-Partitionen passen nicht zusammen')
    return old


def roles(db,ldb,domain,config,schema,forest):
    paths=[str(domain),f'CN=RID Manager$,CN=System,{domain}',f'CN=Infrastructure,{domain}',
           f'CN=Partitions,{config}',str(schema)]
    if not win2k(db,ldb):
        paths+=[f'CN=Infrastructure,DC=DomainDnsZones,{domain}',f'CN=Infrastructure,DC=ForestDnsZones,{forest}']
    result={}
    for path in paths:
        r=one(db,ldb,path,['fSMORoleOwner'])
        owner=identity(r,'fSMORoleOwner')
        one(db,ldb,owner,['objectGUID'])
        result[path.casefold()]=owner.casefold()
    # Include other FSMO owner records discovered by Samba's forest-wide search.
    found=db.search(expression='(fSMORoleOwner=*)',controls=['search_options:1:2'],attrs=['fSMORoleOwner'])
    for row in found:
        result[str(row.dn).casefold()]=identity(row,'fSMORoleOwner').casefold()
    return result


def validate_topology(local, peer, local_view_peer, peer_view_local, local_roles, peer_roles, partitions):
    need(local['host']!=peer['host'] and local['guid']!=peer['guid'], 'Partner ist der lokale DC')
    need(local_view_peer==peer and peer_view_local==local, 'DC-Metadaten stimmen auf beiden Servern nicht überein')
    need(peer['gc'],'Verbleibender DC muss Global Catalog sein')
    need(local_roles and local_roles==peer_roles,'FSMO-Ansichten unterscheiden sich; Replikation prüfen')
    need(local['dn'].casefold() not in local_roles.values(),'Lokaler DC hält noch FSMO-Rollen; zuerst regulär übertragen')
    need(partitions and set(partitions)<=set(peer['ncs']) and set(partitions)<=set(local['ncs']),
         'Partner hält nicht alle schreibbaren lokalen Namenskontexte')


def sam_connect(partner, account, password):
    import ldb
    from samba.param import LoadParm
    from samba.auth import system_session
    from samba.samdb import SamDB
    from samba.credentials import Credentials, MUST_USE_KERBEROS
    lp=LoadParm(); lp.load_default()
    need(str(lp.get('server role')).lower()=='active directory domain controller','Kein Samba AD DC')
    realm=fqdn(str(lp.get('realm')).lower()); workgroup=str(lp.get('workgroup'))
    user=user_name(account,realm,workgroup)
    lp.set('client ldap sasl wrapping','seal')
    local=SamDB(url=lp.private_path('sam.ldb'),session_info=system_session(lp),lp=lp)
    creds=Credentials(); creds.guess(lp); creds.parse_string(user); creds.set_password(password)
    creds.set_kerberos_state(MUST_USE_KERBEROS)
    peer=SamDB(url='ldap://'+partner,credentials=creds,lp=lp)
    return ldb,lp,local,peer,user,realm


def ad_plan(partner, account, password):
    ldb,lp,local,peer,user,realm=sam_connect(partner,account,password)
    host=fqdn(local.host_dns_name()); need(host.endswith('.'+realm),'Lokaler DC-FQDN passt nicht zur Domäne')
    own_guid=str(local.get_ntds_GUID()).lower(); need(GUID.fullmatch(own_guid),'Lokale NTDS-GUID ungültig')
    domain=local.domain_dn(); config=local.get_config_basedn(); schema=local.get_schema_basedn(); forest=local.get_root_basedn()
    root=one(peer,ldb,'',['defaultNamingContext','configurationNamingContext','schemaNamingContext','rootDomainNamingContext','dsServiceName','dnsHostName','namingContexts'])
    need(fqdn(identity(root,'dnsHostName'))==partner,'LDAP-Partner meldet anderen Hostnamen')
    need(all(identity(root,a).casefold()==str(d).casefold() for a,d in [('defaultNamingContext',domain),('configurationNamingContext',config),('schemaNamingContext',schema),('rootDomainNamingContext',forest)]),'Partner gehört nicht zur selben Domäne/Gesamtstruktur')
    local_domain=one(local,ldb,domain,['objectSid','objectGUID']); remote_domain=one(peer,ldb,domain,['objectSid','objectGUID'])
    need(all(bytes(local_domain[k][0])==bytes(remote_domain[k][0]) for k in ('objectSid','objectGUID')),'Domänen-SID/GUID stimmt nicht überein')
    own=local.search(base=config,scope=ldb.SCOPE_SUBTREE,expression='(objectGUID='+own_guid+')',attrs=['objectGUID'])
    need(len(own)==1,'Lokales NTDS-Objekt nicht eindeutig')
    own_dn=str(own[0].dn); peer_dn=identity(root,'dsServiceName')
    a=dc_details(local,ldb,own_dn); b=dc_details(peer,ldb,peer_dn)
    need(a['host']==host and b['host']==partner,'DC-Identität stimmt nicht überein')
    # This project provisions single-domain forests; do not simplify a multidomain topology.
    need(str(domain).casefold()==str(forest).casefold(),'Nur Gesamtstruktur-Stammdomäne unterstützt')
    part_objs=local.search(base='CN=Partitions,'+str(config),scope=ldb.SCOPE_ONELEVEL,expression='(&(objectClass=crossRef)(systemFlags:1.2.840.113556.1.4.803:=2))',attrs=['nCName'])
    need({identity(e,'nCName').casefold() for e in part_objs}=={str(domain).casefold()},'Mehrdomänen-Gesamtstruktur nicht unterstützt')
    local_root=one(local,ldb,'',['namingContexts'])
    ncs=sorted(str(v.decode()) for v in local_root['namingContexts'])
    legacy=win2k(local,ldb); need(legacy==win2k(peer,ldb),'Partner arbeitet in einem anderen Domänenmodus')
    required={str(domain).casefold(),str(config).casefold(),str(schema).casefold()}
    if not legacy: required|={f'DC=DomainDnsZones,{domain}'.casefold(),f'DC=ForestDnsZones,{forest}'.casefold()}
    need(required<=set(p.casefold() for p in ncs),'Erforderliche AD-/DNS-Partitionen fehlen')
    local_roles=roles(local,ldb,domain,config,schema,forest)
    remote_roles=roles(peer,ldb,domain,config,schema,forest)
    validate_topology(a,b,dc_details(local,ldb,peer_dn),dc_details(peer,ldb,own_dn),local_roles,remote_roles,[p.casefold() for p in ncs])
    return dict(local=a,peer=b,user=user,realm=realm,domain=str(domain),config=str(config),schema=str(schema),forest=str(forest),ncs=ncs,roles=local_roles,domain_guid=bytes(local_domain['objectGUID'][0]).hex(),domain_sid=bytes(local_domain['objectSid'][0]).hex(),ntds_guid=own_guid)


def local_addresses():
    rows=json.loads(text(['ip','-j','address','show']))
    return {str(ipaddress.ip_address(a['local'])) for row in rows for a in row.get('addr_info',[]) if 'local' in a}


def resolver_check(partner):
    addresses={str(ipaddress.ip_address(x[4][0])) for x in socket.getaddrinfo(partner,None,type=socket.SOCK_STREAM)}
    own=local_addresses()
    need(addresses and not addresses & own and not any(ipaddress.ip_address(a).is_loopback for a in addresses),'Partner löst auf eigene/Loopback-Adresse auf')
    nameservers=[]
    for line in Path('/etc/resolv.conf').read_text().splitlines():
        fields=line.split('#',1)[0].split()
        if len(fields)>=2 and fields[0]=='nameserver': nameservers.append(str(ipaddress.ip_address(fields[1])))
    need(nameservers and set(nameservers)<=addresses,'Vor Herabstufung DNS-Resolver ausschließlich auf den ausgewählten Partner-DC einstellen (keine lokale DNS-Adresse)')
    return nameservers


def sysvol_check():
    need(not (SYSVOL_STATE/'pending.json').exists(),'Unterbrochene SYSVOL-Transaktion zuerst klären')
    source=SYSVOL_STATE/'source.json'
    need(not source.exists() or json.loads(source.read_text()) is False,'SYSVOL-Quelle zuerst sperren und Partner auf neuen PDC umstellen')
    s=unit_state('ice2k-sysvol.timer')
    need(s['ActiveState'] in ('inactive','failed') and s['UnitFileState'] not in ('enabled','enabled-runtime','linked','linked-runtime'), 'SYSVOL-Timer zuerst deaktivieren')
    need(inactive('ice2k-sysvol.service'),'SYSVOL-Synchronisation läuft noch')


def bind_candidates(local,options):
    """Remove only the exact directives inserted by dcpromo, never restore old zone files wholesale."""
    include=re.compile(rb'^\s*include\s+"/var/lib/samba/bind-dns/named\.conf"\s*;\s*(?://[^\n]*)?$')
    keytab=re.compile(rb'^\s*tkey-gssapi-keytab\s+"/var/lib/samba/bind-dns/dns\.keytab"\s*;\s*(?://[^\n]*)?$')
    def remove(data, pattern):
        lines=data.splitlines(keepends=True)
        indexes=[i for i,line in enumerate(lines) if pattern.fullmatch(line.rstrip(b'\r\n'))]
        need(len(indexes)==1,'BIND9-DLZ-Direktive nicht genau einmal gefunden; manuell prüfen')
        return b''.join(line for i,line in enumerate(lines) if i not in indexes)
    a,b=remove(local,include),remove(options,keytab)
    # Refuse extra references instead of silently breaking customized BIND layouts.
    for data in (a,b):
        need(b'/var/lib/samba/bind-dns' not in data and b'/var/lib/samba/private' not in data,'Weitere Samba-Datenpfade in BIND-Konfiguration; manuell prüfen')
    return a,b


ALT_PORT=re.compile(rb'^\s*listen-on\s+port\s+5353\s*\{\s*127\.0\.0\.1;\s*\}\s*;')
LISTEN=re.compile(rb'^\s*listen-on(?:-v6)?\b')

def bind_legacy(options, original):
    """Windows 2000 mode: BIND was moved to port 5353 of the loopback address.
    Give it back port 53 with the listen-on lines it had before dcpromo."""
    lines=options.splitlines(keepends=True)
    moved=[i for i,line in enumerate(lines) if ALT_PORT.match(line)]
    need(len(moved)==1,'BIND-Umstellung auf Port 5353 nicht genau einmal gefunden; manuell prüfen')
    before=[line for line in original.splitlines(keepends=True) if LISTEN.match(line)]
    result=[]
    for i,line in enumerate(lines):
        if i==moved[0]: result+=before
        elif not LISTEN.match(line): result.append(line)
    return b''.join(result)


def legacy_dns():
    """Samba's own DNS server is in use (no BIND9-DLZ)"""
    return any(line.strip().replace(' ','').casefold()=='dnsforwarder=127.0.0.1:5353' for line in SMB.read_text().splitlines())


def local_plan(partner):
    need(not MARKER.exists() and not MARKER.is_symlink(),'Herabstufungsmarker vorhanden – frühere Herabstufung klären, keine Wiederholung')
    need(JOIN.is_dir() and not JOIN.is_symlink() and JOIN.stat().st_uid==0,'Nur mit dcpromo zusätzlich beigetretene DCs unterstützt')
    need(SAMBA.resolve()==SAMBA and SAMBA.stat().st_uid==0,'Unerwarteter Samba-Datenpfad')
    legacy=legacy_dns()
    for name in DATA:
        p=SAMBA/name
        if legacy and name=='bind-dns' and not p.exists(): continue
        need(p.is_dir() and p.resolve()==p and p.stat().st_dev==SAMBA.stat().st_dev and not os.path.ismount(p),'Unerwartetes/extern gemountetes Samba-Verzeichnis: '+str(p))
    # Guard against nested bind mounts, including same-device mountpoints.
    for line in Path('/proc/self/mountinfo').read_text().splitlines():
        mp=re.sub(r'\\([0-7]{3})',lambda m:chr(int(m.group(1),8)),line.split()[4])
        need(not any(mp==str(SAMBA/n) or mp.startswith(str(SAMBA/n)+'/') for n in DATA),'Mountpoint in AD-Daten: '+mp)
    need((SAMBA/'private/sam.ldb').is_file(),'Lokale AD-Datenbank fehlt')
    files=[SMB,backup(SMB),BIND_LOCAL,BIND_OPTIONS]
    if legacy: files.append(backup(BIND_OPTIONS))
    for path in (KRB,backup(KRB)):
        if path.exists(): files.append(path)
    raw={str(p):secure_file(p) for p in files}
    need('standalone server' in [line.strip().lower() for line in text(['testparm','-s','--parameter-name=server role',str(backup(SMB))]).splitlines()],'Ursprüngliche smb.conf ist kein eigenständiger Server')
    if legacy: bind_legacy(raw[str(BIND_OPTIONS)],raw[str(backup(BIND_OPTIONS))])
    else: bind_candidates(raw[str(BIND_LOCAL)],raw[str(BIND_OPTIONS)])
    help_text=text(['samba-tool','domain','demote','--help'])
    need('--server' in help_text and '--use-kerberos' in help_text,'Installierte Samba-Version bietet benötigte Online-Demote-Optionen nicht')
    check=text(['named-checkconf','-p','-x'])
    need(legacy or '/var/lib/samba/bind-dns' in check,'BIND9-DLZ nicht nachweisbar')
    # Service IDs are obtained from systemd, not guessed from aliases.
    dc=unit_state(DC_UNIT); named=unit_state('named.service')
    if named['LoadState']=='not-found': named=unit_state('bind9.service')
    need(dc['Id']==DC_UNIT and dc['ActiveState']=='active','Samba AD-Dienst läuft nicht')
    need(named['Id'] in ('named.service','bind9.service') and named['ActiveState']=='active','BIND9-Dienst läuft nicht')
    need(all(inactive(unit) for unit in CLASSIC),'Klassische Samba-Dienste noch aktiv; zuerst prüfen')
    for unit in (DC_UNIT,named['Id']):
        guard=SYSTEMD/(unit+'.d')/'ice2k-demotion.conf'
        need(not guard.exists() and not guard.is_symlink(),'Vorhandene Demote-Startsperre: '+str(guard))
    sysvol_check()
    return dict(files={str(p):hashlib.sha256(raw[str(p)]).hexdigest() for p in files},bind_unit=named['Id'],resolvers=resolver_check(partner))


def healthy(host,user,authfile):
    result=text(['samba-tool','drs','showrepl',host,'--summary',*auth_args(user,authfile)],timeout=120)
    need('[ALL GOOD]' in result,'Replikationsdiagnose nicht fehlerfrei: '+host+'\n'+result[-3000:])
    say(host+': '+result)


def preflight(partner,account,password,authfile):
    partner=fqdn(partner)
    infra=local_plan(partner)
    ad=ad_plan(partner,account,password)
    healthy(ad['local']['host'],ad['user'],authfile)
    healthy(partner,ad['user'],authfile)
    # Prove local configuration wasn't edited during network calls.
    need(infra==local_plan(partner),'Lokale Konfiguration/Dienstzustand während Prüfung verändert')
    return dict(ad=ad,infra=infra)


def remove_dns_account(db,ldb,domain,host,name):
    """BIND9-DLZ service account dns-<server>. If it stays behind it keeps the SPN
    DNS/<host>, and a new DC with the same name cannot join."""
    rows=db.search(base=domain,scope=ldb.SCOPE_SUBTREE,expression='(&(objectClass=user)(sAMAccountName=dns-%s))'%ldb.binary_encode(name),attrs=['servicePrincipalName'])
    for row in rows:
        spns=[v.decode().casefold() for v in row.get('servicePrincipalName',[])]
        if spns and all(s=='dns/'+host.casefold() for s in spns):
            db.delete(row.dn); say('DNS-Dienstkonto entfernt: '+str(row.dn))


def verify_post(partner,account,password,plan):
    # Samba's local database is deliberately not authoritative after demote.
    import ldb
    from samba.param import LoadParm
    from samba.credentials import Credentials,MUST_USE_KERBEROS
    from samba.samdb import SamDB
    lp=LoadParm(); lp.load_default(); lp.set('client ldap sasl wrapping','seal')
    creds=Credentials(); creds.guess(lp); creds.parse_string(plan['user']); creds.set_password(password); creds.set_kerberos_state(MUST_USE_KERBEROS)
    peer=SamDB(url='ldap://'+partner,credentials=creds,lp=lp)
    root=one(peer,ldb,'',['defaultNamingContext','dnsHostName','dsServiceName'])
    need(identity(root,'defaultNamingContext').casefold()==plan['domain'].casefold() and fqdn(identity(root,'dnsHostName'))==partner,'Falscher verbleibender DC')
    domain=one(peer,ldb,plan['domain'],['objectSid','objectGUID'])
    need(bytes(domain['objectSid'][0]).hex()==plan['domain_sid'] and bytes(domain['objectGUID'][0]).hex()==plan['domain_guid'],'Domänenidentität nach Demote stimmt nicht')
    newpeer=dc_details(peer,ldb,identity(root,'dsServiceName'))
    need(newpeer['guid']==plan['peer']['guid'] and newpeer['host']==partner and newpeer['gc'],'Verbleibender DC nicht eindeutig bestätigt')
    own=peer.search(base=plan['config'],scope=ldb.SCOPE_SUBTREE,expression='(objectGUID='+plan['ntds_guid']+')',attrs=['objectGUID'])
    need(not own,'Lokales NTDS-Objekt noch auf Partner vorhanden')
    # Graceful demotion turns the DC's account into a workstation/member account.
    rows=peer.search(base=plan['domain'],scope=ldb.SCOPE_SUBTREE,expression='(&(objectClass=computer)(sAMAccountName='+plan['local']['account']+'))',attrs=['objectGUID','userAccountControl'])
    need(len(rows)==1 and bytes(rows[0]['objectGUID'][0]).hex()==plan['local']['computer_guid'],'Ehemaliges Computerkonto nicht eindeutig bestätigt')
    uac=int(identity(rows[0],'userAccountControl'))
    need(uac&0x1000 and not uac&0x2000,'Computerkonto weiterhin als DC markiert')
    say('Partner bestätigt: NTDS-Objekt entfernt, Computerkonto ist kein DC mehr.')
    remove_dns_account(peer,ldb,plan['domain'],plan['local']['host'],plan['local']['account'][:-1])
    # Samba leaves an empty server object that still references the computer account.
    # At functional level 2000 deleting that account later would crash Samba.
    try:
        server=str(ldb.Dn(peer,plan['local']['dn']).parent())
        if not peer.search(base=server,scope=ldb.SCOPE_ONELEVEL,attrs=['cn']):
            peer.delete(server); say('Leeres Serverobjekt am Standort entfernt.')
    except ldb.LdbError as ex:
        if ex.args[0]!=ldb.ERR_NO_SUCH_OBJECT:
            say('Achtung: Leeres Serverobjekt in "Standorte und Dienste" von Hand löschen, bevor das Computerkonto gelöscht wird: '+str(ex))


def guards(plan):
    for unit,target in [(DC_UNIT,MARKER),(plan['infra']['bind_unit'],MARKER/'pending')]:
        p=SYSTEMD/(unit+'.d')/'ice2k-demotion.conf'
        p.parent.mkdir(parents=True,exist_ok=True)
        need(p.parent.resolve()==p.parent and not p.exists() and not p.is_symlink(),'Startsperre kann nicht sicher angelegt werden: '+str(p))
        fd=os.open(p,os.O_WRONLY|os.O_CREAT|os.O_EXCL|os.O_NOFOLLOW,0o644)
        with os.fdopen(fd,'w') as f:
            f.write('[Unit]\n# ice2k: keep demoted/uncertain DC offline\nConditionPathExists=!'+str(target)+'\n');f.flush();os.fsync(f.fileno())
        sync_dir(p.parent)
    run(['systemctl','daemon-reload'])
    for unit in (DC_UNIT,plan['infra']['bind_unit']):
        need('ice2k-demotion.conf' in text(['systemctl','show',unit,'--property=DropInPaths']),'Startsperre nicht geladen: '+unit)


def stop_services(plan):
    failures=[]
    for unit in (DC_UNIT,plan['infra']['bind_unit'],*CLASSIC):
        try:
            # Always try stop and disable independently even after an error.
            before=unit_state(unit)
            if before['LoadState']=='not-found': continue
            if before['ActiveState'] not in ('inactive','failed'):
                run(['systemctl','stop',unit],check=False)
            if before['UnitFileState'] in ('enabled','enabled-runtime','linked','linked-runtime','alias'):
                run(['systemctl','disable',unit],check=False)
            after=unit_state(unit)
            if after['ActiveState'] not in ('inactive','failed') or after['UnitFileState'] in ('enabled','enabled-runtime','linked','linked-runtime','alias'):
                failures.append(unit+' aktiv/aktiviert')
        except Exception as ex: failures.append(unit+': '+str(ex))
    need(not failures,'Dienste nicht sicher gestoppt/deaktiviert: '+', '.join(failures)+'; Server sofort isolieren')


def restore_local(plan):
    # Never delete a DB. The marker is on the same filesystem and root-only.
    archive=MARKER/'retired-data'; archive.mkdir(mode=0o700)
    # Compare all preflight files again before changing local config. If user edits
    # occurred during AD work, keep everything offline and require manual recovery.
    for name,h in plan['infra']['files'].items():
        need(snapshot(Path(name))==h,'Konfigurationsdatei während Herabstufung geändert: '+name)
    if legacy_dns(): a,b=secure_file(BIND_LOCAL),bind_legacy(secure_file(BIND_OPTIONS),secure_file(backup(BIND_OPTIONS)))
    else: a,b=bind_candidates(secure_file(BIND_LOCAL),secure_file(BIND_OPTIONS))
    atomic(BIND_LOCAL,a,metadata=BIND_LOCAL); atomic(BIND_OPTIONS,b,metadata=BIND_OPTIONS)
    expanded=text(['named-checkconf','-p','-x'])
    need('/var/lib/samba/bind-dns' not in expanded and '/var/lib/samba/private' not in expanded,'Weitere AD-Datenpfade in aktiver BIND-Konfiguration')
    atomic(SMB,secure_file(backup(SMB)),metadata=backup(SMB))
    need('standalone server' in [line.strip().lower() for line in text(['testparm','-s','--parameter-name=server role']).splitlines()],'Wiederhergestellte smb.conf ist kein eigenständiger Server')
    if backup(KRB).exists(): atomic(KRB,secure_file(backup(KRB)),metadata=backup(KRB))
    for name in DATA:
        if not (SAMBA/name).exists(): continue
        os.rename(SAMBA/name,archive/name)
        sync_dir(SAMBA); sync_dir(archive)
    # Prepare a new empty local private state directory for optional manual standalone setup.
    (SAMBA/'private').mkdir(mode=0o700); sync_dir(SAMBA)
    need(not (SAMBA/'private/sam.ldb').exists(),'AD-Datenbank noch aktiv')
    say('Alte AD-Daten erhalten: '+str(archive))
    say('Standalone-Konfiguration wiederhergestellt; BIND bedient wieder allein Port 53. Dienste bleiben bis zur lokalen Prüfung aus.')


def execute(plan,partner,account,password,authfile,confirm,attested):
    ad=plan['ad']
    need(attested and confirm.casefold()==ad['local']['host'],'Externe Sicherung / SYSVOL / lokale Anmeldung und lokaler FQDN müssen ausdrücklich bestätigt werden')
    say('Repliziere alle lokalen AD- und DNS-Partitionen regulär zum verbleibenden DC...')
    for nc in ad['ncs']:
        say(text(repl_args(partner,ad['local']['host'],nc,ad['user'],authfile),timeout=180))
    signal.alarm(900)
    need(preflight(partner,account,password,authfile)==plan,'Topologie oder Konfiguration verändert; neue Prüfung erforderlich')
    signal.alarm(0)
    MARKER.mkdir(mode=0o700); sync_dir(SAMBA)
    atomic(MARKER/'pending',b'Online demotion pending\n')
    write_state('prepared',plan=plan)
    cfg_dir=MARKER/'configuration';cfg_dir.mkdir(mode=0o700)
    for name,h in plan['infra']['files'].items():
        p=Path(name);data=secure_file(p)
        need(hashlib.sha256(data).hexdigest()==h,'Konfiguration während Sicherung verändert: '+name)
        atomic(cfg_dir/(p.name+'-'+hashlib.sha256(name.encode()).hexdigest()[:12]),data)
    guards(plan)
    say('Persistente Startsperren eingerichtet. Reguläre Samba-Herabstufung beginnt...')
    write_state('demote_started')
    try:
        out=text(demote_args(partner,ad['user'],authfile),timeout=1800)
        say(out)
        write_state('remote_command_ok')
    except (Exception,KeyboardInterrupt) as ex:
        say('Samba-Demote fehlgeschlagen oder unterbrochen: '+str(ex))
        raise
    finally:
        # Even a failed command may already have changed AD metadata. Do not retry,
        # restart or restore the old DC automatically. Both units remain guarded.
        stop_services(plan)
    signal.alarm(300)
    verify_post(partner,account,password,ad)
    signal.alarm(0)
    write_state('remote_verified')
    restore_local(plan)
    write_state('complete')
    (MARKER/'pending').unlink(); sync_dir(MARKER)
    run(['systemctl','daemon-reload'])
    say('HERABSTUFUNG ABGESCHLOSSEN. Domäne bleibt erhalten. Lokale Dienste sind gestoppt; Konfiguration/Anmeldung prüfen.')


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('action',choices=['check','apply'])
    p.add_argument('--partner',required=True);p.add_argument('--account',required=True);p.add_argument('--auth-file',required=True)
    p.add_argument('--confirm-host',default='');p.add_argument('--verified-backup-and-sysvol',action='store_true')
    a=p.parse_args()
    a.partner=fqdn(a.partner)
    need(os.geteuid()==0,'Root-Rechte erforderlich')
    # Bound all preflight operations including Python LDAP connection attempts.
    def interrupt(sig,frame): raise DemotionError('Vorgang unterbrochen; bei Marker beide DCs prüfen, alten DC isolieren')
    signal.signal(signal.SIGTERM,interrupt);signal.signal(signal.SIGALRM,interrupt)
    password=read_auth(a.auth_file)
    sysvol_lock=None
    if SYSVOL_STATE.is_dir():
        st=SYSVOL_STATE.lstat()
        need(stat.S_ISDIR(st.st_mode) and st.st_uid==0 and not st.st_mode&0o077 and SYSVOL_STATE.resolve()==SYSVOL_STATE,
             'Unsicheres SYSVOL-Zustandsverzeichnis')
        fd=os.open(SYSVOL_STATE/'lock',os.O_RDWR|os.O_CREAT|os.O_NOFOLLOW,0o600)
        sysvol_lock=os.fdopen(fd,'a')
        st=os.fstat(fd)
        need(stat.S_ISREG(st.st_mode) and st.st_uid==0 and not st.st_mode&0o022,'Unsichere SYSVOL-Sperrdatei')
        try: fcntl.flock(fd,fcntl.LOCK_EX|fcntl.LOCK_NB)
        except BlockingIOError: raise DemotionError('SYSVOL-Vorgang läuft; zuerst abschließen')
    # Copy the user-owned authentication input to a fresh root-only file, so
    # subsequent Samba commands cannot race a replaced frontend file.
    with tempfile.TemporaryDirectory(prefix='ice2k-demote-auth-',dir='/run') as temp:
        auth=Path(temp)/'auth';atomic(auth,('password = '+password+'\n').encode())
        signal.alarm(900)
        plan=preflight(a.partner,a.account,password,auth)
        signal.alarm(0)
        say('Lokal: '+plan['ad']['local']['host']+'; verbleibt: '+plan['ad']['peer']['host'])
        say('Domäne: '+plan['ad']['realm']+'; alle FSMO-Rollen liegen auf anderen DCs.')
        say('Replikationspartitionen:\n'+'\n'.join(plan['ad']['ncs']))
        say('Plan: reguläres Samba-Demote, danach Dienste aus, alte Daten gesichert, standalone-Konfiguration; kein Löschen der Domäne.')
        if a.action=='check':
            say('PRÜFUNG ERFOLGREICH – keine Herabstufung durchgeführt.')
            return
        execute(plan,a.partner,a.account,password,auth,a.confirm_host,a.verified_backup_and_sysvol)


if __name__=='__main__':
    try: main()
    except (Exception,KeyboardInterrupt) as ex:
        print('FEHLER: '+str(ex),file=sys.stderr,flush=True)
        if MARKER.exists():
            print('Startsperre/Status unter '+str(MARKER)+' prüfen. Keine Wiederholung, keine alte DC-Datenbank starten. Bei Unsicherheit Alt-DC isolieren.',file=sys.stderr)
        sys.exit(1)
