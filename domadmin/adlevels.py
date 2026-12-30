#!/usr/bin/python3
"""Read-only AD inventory and guarded native Samba schema/level operations."""
import argparse
import contextlib
import io
import fcntl
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import stat
import tempfile
import time
import sys

LEVELS = {'2003': 2, '2008': 3, '2008_R2': 4, '2012': 5, '2012_R2': 6, '2016': 7}
SCHEMAS = {'2012': 56, '2012_R2': 69, '2016': 87, '2019': 88}
REQUIRED_SCHEMA = {2: 30, 3: 44, 4: 47, 5: 56, 6: 69, 7: 87}
PROFILE = {'2000': 0, '2003': 2, '2008': 3, '2008_R2': 4, '2012': 5,
           '2012_R2': 6, '2016': 7, '2019': 8, '2022': 9, '2025': 10}
OPERATIONS = ('schema', 'forest-prep', 'domain-prep', 'domain', 'forest', 'dc')
SMB = Path('/etc/samba/smb.conf')
MARKER = Path('/var/lib/samba/ice2k-adlevels-pending.json')
LOCK = Path('/run/lock/ice2k-adlevels.lock')
FQDN = re.compile(r'(?=.{1,253}$)(?:[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?\.)+[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?\Z')


class GuardError(RuntimeError):
    pass


def need(ok, message):
    if not ok:
        raise GuardError(message)


def execute(args, seconds=120):
    result = subprocess.run(args, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                            stderr=subprocess.PIPE, text=True, errors='replace', timeout=seconds,
                            env={**os.environ, 'LC_ALL':'C.UTF-8', 'PATH':'/usr/sbin:/usr/bin:/sbin:/bin'})
    need(result.returncode == 0, f'{args[0]} fehlgeschlagen (Exit {result.returncode}):\n'
         + (result.stdout + result.stderr)[-6000:])
    return result.stdout


def value(row, key, default=None):
    vals = row.get(key, [])
    if not vals and default is not None:
        return default
    need(len(vals) == 1, 'Attribut fehlt/mehrdeutig: ' + key)
    return bytes(vals[0]).decode('utf-8')


def one(db, ldb, dn, attrs):
    rows = db.search(base=dn, scope=ldb.SCOPE_BASE, attrs=attrs)
    need(len(rows) == 1, 'Objekt nicht eindeutig: ' + str(dn))
    return rows[0]


def revision(db, ldb, dn):
    # Older domains may not yet have the update-revision object.
    try:
        return int(value(one(db, ldb, dn, ['revision']), 'revision'))
    except ldb.LdbError as e:
        if e.args[0] == ldb.ERR_NO_SUCH_OBJECT:
            return -1
        raise


def snapshot(db, ldb):
    root = one(db, ldb, '', ['defaultNamingContext','configurationNamingContext',
                            'schemaNamingContext','rootDomainNamingContext','dsServiceName','dnsHostName','namingContexts'])
    domain, config, schema, forest, own, host = [
        value(root, a).casefold() for a in ('defaultNamingContext','configurationNamingContext',
            'schemaNamingContext','rootDomainNamingContext','dsServiceName','dnsHostName')]
    parts = 'CN=Partitions,' + config
    domain_row = one(db, ldb, domain, ['msDS-Behavior-Version','nTMixedDomain','objectGUID','objectSid','fSMORoleOwner'])
    parts_row = one(db, ldb, parts, ['msDS-Behavior-Version','fSMORoleOwner'])
    schema_row = one(db, ldb, schema, ['objectVersion','fSMORoleOwner'])
    crossrefs = db.search(base=parts, scope=ldb.SCOPE_ONELEVEL,
        expression='(&(objectClass=crossRef)(systemFlags:1.2.840.113556.1.4.803:=2))',
        attrs=['nCName','msDS-Behavior-Version'])
    domains = sorted((value(r, 'nCName').casefold(), int(value(r,'msDS-Behavior-Version','0'))) for r in crossrefs)
    roles = {
        'pdc': value(domain_row,'fSMORoleOwner').casefold(),
        'naming': value(parts_row,'fSMORoleOwner').casefold(),
        'schema': value(schema_row,'fSMORoleOwner').casefold(),
        'infrastructure': value(one(db,ldb,'CN=Infrastructure,'+domain,['fSMORoleOwner']),'fSMORoleOwner').casefold()
    }
    dcs = []
    for r in db.search(base='CN=Sites,'+config, scope=ldb.SCOPE_SUBTREE,
                       expression='(objectClass=nTDSDSA)',
                       attrs=['msDS-Behavior-Version','msDS-isRODC','options','objectGUID']):
        server = one(db, ldb, r.dn.parent(), ['dNSHostName','serverReference'])
        host_name=value(server,'dNSHostName','').casefold()
        uac=-1
        try:
            computer=one(db,ldb,value(server,'serverReference'),['dNSHostName','userAccountControl'])
            if value(computer,'dNSHostName').casefold()==host_name:
                uac=int(value(computer,'userAccountControl'))
        except (ldb.LdbError,GuardError,ValueError):
            pass  # display unknown; write guard rejects it
        guid=db.schema_format_value('objectGUID',r['objectGUID'][0])
        if isinstance(guid,bytes): guid=guid.decode('ascii')
        dcs.append({'dn':str(r.dn).casefold(), 'host':host_name, 'uac':uac,
                    'level':int(value(r,'msDS-Behavior-Version','0')),
                    'rodc':value(r,'msDS-isRODC','FALSE').upper() != 'FALSE',
                    'options':int(value(r,'options','0')),
                    'guid':str(guid).lower()})
    return dict(domain=domain, config=config, schema_dn=schema, root=forest, own=own, host=host,
                domain_guid=bytes(domain_row['objectGUID'][0]).hex(), domain_sid=bytes(domain_row['objectSid'][0]).hex(),
                dfl=int(value(domain_row,'msDS-Behavior-Version','0')), mixed=int(value(domain_row,'nTMixedDomain','0')),
                ffl=int(value(parts_row,'msDS-Behavior-Version','0')), schema=int(value(schema_row,'objectVersion')),
                domains=domains, ncs=sorted(bytes(v).decode('utf-8').casefold() for v in root.get('namingContexts',[])), roles=roles, dcs=sorted(dcs,key=lambda d:d['dn']),
                forest_revision=revision(db,ldb,'CN=ActiveDirectoryUpdate,CN=ForestUpdates,'+config),
                domain_revision=revision(db,ldb,'CN=ActiveDirectoryUpdate,CN=DomainUpdates,CN=System,'+domain))


def shared(s):
    return {k:v for k,v in s.items() if k not in ('own','host')}


def local_connection():
    import ldb
    from samba.param import LoadParm
    from samba.auth import system_session
    from samba.samdb import SamDB
    lp = LoadParm()
    lp.load_default()
    need(str(lp.get('server role')).lower() == 'active directory domain controller','Kein Samba AD DC')
    return ldb, lp, SamDB(url=lp.private_path('sam.ldb'), session_info=system_session(lp), lp=lp)


def peer_connection(lp, host):
    from samba.credentials import Credentials, MUST_USE_KERBEROS
    from samba.samdb import SamDB
    from samba import gensec
    need(FQDN.fullmatch(host), 'Ungültiger DC-Hostname')
    creds = Credentials()
    creds.guess(lp)
    creds.set_machine_account(lp)
    creds.set_kerberos_state(MUST_USE_KERBEROS)
    creds.set_gensec_features(creds.get_gensec_features() | gensec.FEATURE_SEAL)
    lp.set('client ldap sasl wrapping','seal')
    return SamDB(url='ldap://'+host, credentials=creds, lp=lp)


def native_args(operation, target):
    need(operation in OPERATIONS, 'Unbekannte Aktion')
    if operation == 'schema':
        need(target in SCHEMAS, 'Nicht unterstützte Schema-Version')
        return ['samba-tool','domain','schemaupgrade','--schema='+target]
    need(target in LEVELS, 'Nicht unterstützte Funktionsebene')
    if operation=='dc':
        return ['systemctl','restart','samba-ad-dc']
    if operation in ('forest-prep','domain-prep'):
        need(LEVELS[target] >= 5, 'Vorbereitung ab 2012')
        return ['samba-tool','domain','functionalprep','--function-level='+target,'--'+operation]
    return ['samba-tool','domain','level','raise','--'+operation+'-level='+target]


def validate(s, configured, operation, target, profile):
    cmd = native_args(operation,target)
    need(profile in PROFILE, 'Unbekanntes Werkzeugprofil')
    target_level = 8 if operation=='schema' and target=='2019' else LEVELS[target]
    need(PROFILE[profile] >= target_level, 'Ziel liegt oberhalb des Werkzeugprofils')
    need(s['domain']==s['root'] and s['domains']==[(s['domain'],s['dfl'])],
         'Nur konsistente Ein-Domänen-Gesamtstruktur; keine automatische Änderung einer anderen Domäne')
    need(2 <= s['ffl'] <= s['dfl'] <= 7 and s['mixed']==0,
         '2000-/Mixed-Modus zuerst über dcpromo modernisieren; unbekannte Ebene gesperrt')
    dcs=s['dcs']
    own=[d for d in dcs if d['dn']==s['own'] and d['host']==s['host']]
    need(len(own)==1 and 1<=len(dcs)<=32 and len({d['host'] for d in dcs})==len(dcs)
         and len({d['guid'] for d in dcs})==len(dcs), 'DC-Inventar unvollständig/mehrdeutig')
    need(all(FQDN.fullmatch(d['host']) and not d['rodc'] and not d['options']&6
             and 0<=d['uac']<=0xffffffff and d['uac']&0x2000 and not d['uac']&(0x04000000|2)
             and s['dfl']<=d['level']<=7 for d in dcs),
         'RODC, unbekannte DC-Ebene oder deaktivierte Replikation: Schreibworkflow gesperrt')
    need(configured==own[0]['level'], 'Konfigurierte und veröffentlichte DC-Funktionsebene unterscheiden sich; keine implizite DC-Anhebung')
    need(set(s['roles'].values()) <= {d['dn'] for d in dcs}, 'FSMO-Ansicht nicht vollständig')
    if operation=='dc':
        need(configured<LEVELS[target], 'DC-Ziel muss höher sein als die lokale Ebene')
        return cmd
    role={'schema':'schema','forest-prep':'schema','domain-prep':'infrastructure','domain':'pdc','forest':'naming'}[operation]
    need(s['roles'][role]==s['own'], 'Aktion auf zuständigem FSMO-Betriebsmaster ausführen: '+s['roles'][role])
    if operation=='schema':
        need(s['schema'] in {30,31,44,47,56,69,87,88} and s['schema']<SCHEMAS[target],
             'Schema-Ziel ist nicht höher oder Ausgangsschema unbekannt')
    else:
        n=LEVELS[target]
        need(s['schema']>=REQUIRED_SCHEMA[n] and s['schema']<=88, 'Schema zuerst auf passenden Stand aktualisieren')
        if operation=='domain':
            need(s['dfl']<n<=min(d['level'] for d in dcs), 'Ziel muss höher sein und von allen DCs unterstützt werden')
        if operation=='forest':
            need(s['ffl']<n<=s['dfl'], 'Gesamtstruktur erst nach Domäne anheben')
        if operation.endswith('-prep'):
            need(n>=s['dfl'], 'Keine Vorbereitung unterhalb der aktuellen Domänenebene')
    return cmd


def prepared(db, target, scope):
    from samba.forest_update import ForestUpdate, ForestUpdateException
    from samba.domain_update import DomainUpdate, DomainUpdateException
    from samba.dsdb import DS_DOMAIN_FUNCTION_2008, DS_DOMAIN_FUNCTION_2008_R2
    try:
        if scope=='forest':
            u=ForestUpdate(db, fix=False)
            u.check_updates_iterator([11,54,79,80,81,82,83])
            u.check_updates_functional_level(target,DS_DOMAIN_FUNCTION_2008_R2,update_revision=True)
        else:
            DomainUpdate(db,fix=False).check_updates_functional_level(target,DS_DOMAIN_FUNCTION_2008,update_revision=True)
        return True
    except (ForestUpdateException,DomainUpdateException):
        return False


def drs_health(data, dc, dcs, ncs):
    need(data['dsa']['objectGUID'].lower()==dc['guid'], 'DRS-GUID stimmt nicht überein')
    need(not int(data['dsa']['options'])&6, 'DRS-Replikation deaktiviert')
    incoming=set()
    known={d['guid'] for d in dcs if d!=dc}
    for direction in ('repsFrom','repsTo'):
        for link in data[direction]:
            need(link.get('is deleted') is False and link['DSA objectGUID'].lower() in known
                 and link['consecutive failures']==0 and link['last attempt message']=='was successful'
                 and isinstance(link['last success'],str) and re.search(r'\b20[0-9]{2}\b',link['last success'])
                 and not any(x in link['last success'].lower() for x in ('nttime(0)','never','1601')),
                 'Fehlgeschlagene, unbekannte oder nie erfolgreiche Replikation: '+dc['host'])
            if direction=='repsFrom':
                incoming.add(link['NC dn'].casefold())
    if len(dcs)>1:
        need(ncs<=incoming, 'Nicht alle AD-Partitionen haben eingehende Replikation: '+dc['host'])


def secure_config(path=SMB):
    need(path.resolve()==path, 'smb.conf darf kein Symlink sein')
    fd=os.open(path,os.O_RDONLY|os.O_NOFOLLOW|os.O_NONBLOCK)
    with os.fdopen(fd,'rb') as f:
        st=os.fstat(f.fileno())
        need(stat.S_ISREG(st.st_mode) and st.st_uid==0 and not st.st_mode&0o022 and st.st_nlink==1
             and st.st_size<=1024*1024,'Unsichere oder zu große smb.conf')
        return f.read(),st


def dc_config(raw,target):
    # Conservative edit of ordinary Samba config; reject includes, registry
    # configurations, continuations and ambiguous global definitions.
    need(target in LEVELS,'Unbekannte DC-Funktionsebene')
    data=raw.decode('utf-8')
    need('\x00' not in data,'Ungültige smb.conf')
    lines=data.splitlines(keepends=True)
    sections=[]
    pos=[]
    section=''
    for i,line in enumerate(lines):
        t=line.strip()
        if not t or t.startswith(('#',';')): continue
        need(not t.endswith('\\'),'Mehrzeilige smb.conf-Zeilen werden nicht geändert')
        if t.startswith('['):
            need(t.endswith(']'),'Unbekannter smb.conf-Abschnitt')
            section=t[1:-1].strip().lower()
            if section=='global': sections.append(i)
            continue
        if '=' not in t: raise GuardError('Unbekannte smb.conf-Zeile')
        key=' '.join(t.split('=',1)[0].split()).lower()
        need(key not in ('include','config backend','registry shares','config file'),
             'Externe/Registry-Samba-Konfiguration nicht unterstützt')
        if key=='ad dc functional level':
            need(section=='global','DC-Ebene außerhalb [global]')
            pos.append(i)
    need(len(sections)==1 and len(pos)<=1,'[global]/DC-Ebene nicht eindeutig')
    entry='\tad dc functional level = '+target+'\n'
    if pos: lines[pos[0]]=entry
    else:
        n=sections[0]
        if not lines[n].endswith('\n'): lines[n]+='\n'
        lines.insert(n+1,entry)
    return ''.join(lines).encode('utf-8')


def staged_config(data,st):
    fd,name=tempfile.mkstemp(prefix='.ice2k-adlevels-',dir=SMB.parent)
    try:
        with os.fdopen(fd,'wb') as f:
            os.fchown(f.fileno(),st.st_uid,st.st_gid)
            os.fchmod(f.fileno(),stat.S_IMODE(st.st_mode))
            for attr in os.listxattr(SMB):
                os.setxattr(f.fileno(),attr,os.getxattr(SMB,attr))
            f.write(data); f.flush(); os.fsync(f.fileno())
        return Path(name)
    except Exception:
        os.unlink(name)
        raise


def check_config(candidate,target):
    got=execute(['testparm','-s','--parameter-name=ad dc functional level',str(candidate)]).strip()
    need(got.replace(' ','_')==target,'testparm bestätigt Ziel-DC-Ebene nicht')
    role=execute(['testparm','-s','--parameter-name=server role',str(candidate)]).strip()
    need(role.casefold()=='active directory domain controller','testparm bestätigt AD-DC-Rolle nicht')


def configure_dc(s,target,cmd):
    raw,st=secure_config()
    need(hashlib.sha256(raw).hexdigest()==s['smb_hash'],'smb.conf inzwischen geändert')
    candidate=staged_config(dc_config(raw,target),st)
    try:
        check_config(candidate,target)
        # Keep a separate root-only copy (not an AD database rollback).
        backup=MARKER.with_name('ice2k-adlevels-smb.conf-'+str(time.time_ns()))
        fd=os.open(backup,os.O_WRONLY|os.O_CREAT|os.O_EXCL|os.O_NOFOLLOW,0o600)
        with os.fdopen(fd,'wb') as f:
            f.write(raw); f.flush(); os.fsync(f.fileno())
        sync_directory(backup.parent)
        print('smb.conf-Sicherung: '+str(backup),flush=True)
        need(secure_config()[0]==raw,'smb.conf inzwischen geändert')
        os.replace(candidate,SMB)
        sync_directory(SMB.parent)
        print(execute(cmd,300))
        execute(['systemctl','is-active','--quiet','samba-ad-dc'])
    finally:
        if candidate.exists(): candidate.unlink()


def sync_directory(path):
    fd=os.open(path,os.O_RDONLY|os.O_DIRECTORY)
    try: os.fsync(fd)
    finally: os.close(fd)


def fingerprint(s, operation, target, profile, configured):
    return hashlib.sha256(json.dumps([s,operation,target,profile,configured],sort_keys=True).encode()).hexdigest()


def inspect(args, health=True):
    from samba.functional_level import dc_level_from_lp
    ldb, lp, db = local_connection()
    s = snapshot(db,ldb)
    configured=dc_level_from_lp(lp)
    need(not db.am_rodc(),'Kein schreibbarer DC')
    version=execute(['samba-tool','--version']).strip()
    match=re.search(r'\b(\d+)\.(\d+)\.',version)
    need(match and tuple(map(int,match.groups())) >= (4,25), 'Zum Heraufstufen und Vorbereiten wird Samba 4.25 oder neuer benötigt.')
    cmd=validate(s,configured,args.operation,args.target,args.profile)
    if args.operation!='dc':
        execute(cmd[:3]+['--help'],30)
    if args.operation=='schema':
        import shutil
        import samba.ms_schema_markdown
        need(shutil.which('patch') is not None, 'Paket patch fehlt')
    need(not MARKER.exists(), 'Ungeklärter vorheriger AD-Vorgang: '+str(MARKER))
    required={s['domain'],s['config'],s['schema_dn']}
    need(required<=set(s['ncs']), 'Erforderliche AD-Namenskontexte fehlen')
    ncs=set(s['ncs'])
    need(len(s['dcs'])==1 or all(d['host'].endswith('.'+s['host'].split('.',1)[1]) for d in s['dcs']),
         'DC-Namen passen nicht zur lokalen Domäne')
    if args.operation not in ('schema','dc') and LEVELS[args.target]>=5:
        target=LEVELS[args.target]
        if args.operation.endswith('-prep'):
            need(not prepared(db,target,args.operation.split('-')[0]), 'Vorbereitung bereits nachweislich vollständig')
        else:
            need(all(prepared(db,target,scope) for scope in ('forest','domain')),
                 'Native Forest-/Domain-Prep-Prüfung nicht vollständig; zuerst gesondert vorbereiten')
    for dc in s['dcs']:
        if dc['dn']!=s['own']:
            peer=peer_connection(lp,dc['host'])
            p=snapshot(peer,ldb)
            need(p['own']==dc['dn'] and p['host']==dc['host'] and shared(p)==shared(s),
                 'AD-Ansichten unterscheiden sich: '+dc['host'])
            if args.operation in ('domain','forest') and LEVELS[args.target]>=5:
                need(all(prepared(peer,LEVELS[args.target],scope) for scope in ('forest','domain')),
                     'Vorbereitung auf Partner noch nicht bestätigt: '+dc['host'])
        if health:
            raw=execute(['samba-tool','drs','showrepl',dc['host'],'--json','-P','--use-kerberos=required'])
            drs_health(json.loads(raw),dc,s['dcs'],ncs)
    if health:
        execute(['samba-tool','dbcheck','--cross-ncs'],300)  # never --fix
    if args.operation=='dc':
        need(Path(lp.configfile)==SMB, 'Nur Standard-smb.conf wird geändert')
        raw,st=secure_config()
        candidate=staged_config(dc_config(raw,args.target),st)
        try: check_config(candidate,args.target)
        finally: candidate.unlink()
        s['smb_hash']=hashlib.sha256(raw).hexdigest()
    elif args.operation in ('schema','forest-prep','domain-prep'):
        need(str(lp.get('dsdb:schema update allowed')).lower() not in ('no','false','0'), 'Schema-Änderungen in smb.conf explizit gesperrt')
    return s,configured,cmd,db,ldb


def show(s, configured=None):
    print('Domäne: '+s['domain']+'\nGesamtstruktur: '+s['root']+'\nLokaler DC: '+s['host'])
    labels={0:'2000',1:'2003 interim',**{v:k.replace('_',' ') for k,v in LEVELS.items()}}
    label=lambda n: labels.get(n,'unbekannt ('+str(n)+')')
    schema_labels={13:'2000',30:'2003',31:'2003 R2',44:'2008',47:'2008 R2',56:'2012',69:'2012 R2',87:'2016',88:'2019'}
    print(f"Schema-Version: {s['schema']} ({schema_labels.get(s['schema'],'unbekannt')}) | Domänenebene: {label(s['dfl'])} | Gesamtstruktur: {label(s['ffl'])}")
    print('Mixed-Modus: '+str(s['mixed'])+' | Forest-/Domain-Prep-Revision: '+str(s['forest_revision'])+'/'+str(s['domain_revision']))
    if configured is not None:
        print('Konfigurierte lokale DC-Ebene: '+label(configured))
    print('\nDomänen (crossRef):')
    for dn,level in s['domains']:
        print('  '+dn+' – '+label(level))
    print('\nDCs (lokale Verzeichnisansicht, keine Live-Erreichbarkeitsaussage):')
    for dc in s['dcs']:
        print('  '+(dc['host'] or dc['dn'])+' – '+label(dc['level'])+(' – RODC' if dc['rodc'] else ''))
    print('\nFSMO:')
    for role,owner in s['roles'].items():
        print('  '+role+': '+owner)
    if MARKER.exists():
        print('\nACHTUNG: ungeklärter Vorgang '+str(MARKER)+'; keine weiteren Schreibaktionen.')


def schema_search(db, ldb, query, kind):
    need(0<len(query)<=128 and not any(ord(c)<32 for c in query),'Suchbegriff 1–128 Zeichen')
    q=ldb.binary_encode(query)
    cls={'classes':'classSchema','attributes':'attributeSchema','all':'*'}[kind]
    base='(|(objectClass=classSchema)(objectClass=attributeSchema))' if cls=='*' else '(objectClass='+cls+')'
    attrs=['ldapDisplayName','attributeID','governsID','attributeSyntax','oMSyntax','isSingleValued',
           'isDefunct','systemOnly','subClassOf','mustContain','systemMustContain',
           'mayContain','systemMayContain','searchFlags','rangeLower','rangeUpper','linkID','description']
    rows=db.search(base=db.get_schema_basedn(),scope=ldb.SCOPE_ONELEVEL,
                   expression='(&'+base+'(|(ldapDisplayName=*'+q+'*)(attributeID='+q+')(governsID='+q+')))',attrs=attrs)
    print(f'{len(rows)} Treffer; Anzeige maximal 200. Nur Lesen.\n')
    for row in sorted(rows,key=lambda r:value(r,'ldapDisplayName','').casefold())[:200]:
        for name in attrs:
            vals=row.get(name,[])
            if vals:
                print(name+': '+', '.join(bytes(v).decode('utf-8','replace')[:200] for v in vals[:40]) + (' …' if len(vals)>40 else ''))
        print()


def schema_list(db, ldb):
    """Alle Klassen und Attribute für das Schema-Snap-In; nur lesen."""
    attrs=['ldapDisplayName','cn','description','adminDescription','attributeID','governsID','attributeSyntax','oMSyntax','isSingleValued','isDefunct',
           'objectClassCategory','subClassOf','mustContain','systemMustContain','mayContain','systemMayContain','auxiliaryClass','systemAuxiliaryClass',
           'possSuperiors','systemPossSuperiors','searchFlags','rangeLower','rangeUpper','isMemberOfPartialAttributeSet','systemFlags']
    out={'classes':[],'attributes':[]}
    for kind,cls in (('classes','classSchema'),('attributes','attributeSchema')):
        for row in db.search(base=db.get_schema_basedn(),scope=ldb.SCOPE_ONELEVEL,expression='(objectClass='+cls+')',attrs=attrs):
            get=lambda k:[bytes(v).decode('utf-8','replace') for v in row.get(k,[])]
            one_=lambda k:(get(k) or [''])[0]
            flag=lambda k:one_(k).upper()=='TRUE'
            r={'name':one_('ldapDisplayName'),'cn':one_('cn'),'description':one_('adminDescription') or one_('description'),'oid':one_('governsID') or one_('attributeID'),
               'defunct':flag('isDefunct'),'system':bool(int(one_('systemFlags') or 0)&16)}
            if kind=='classes':
                r.update(category=int(one_('objectClassCategory') or 0),parent=one_('subClassOf'),must=sorted(get('mustContain')+get('systemMustContain')),
                         may=sorted(get('mayContain')+get('systemMayContain')),auxiliary=sorted(get('auxiliaryClass')+get('systemAuxiliaryClass')),
                         superiors=sorted(get('possSuperiors')+get('systemPossSuperiors')))
            else:
                r.update(syntax=one_('attributeSyntax'),om=one_('oMSyntax'),single=flag('isSingleValued'),flags=int(one_('searchFlags') or 0),
                         lower=one_('rangeLower'),upper=one_('rangeUpper'),gc=flag('isMemberOfPartialAttributeSet'))
            out[kind].append(r)
        out[kind].sort(key=lambda r:r['name'].casefold())
    return out


def verify_after(before, after, db, operation, target):
    # Verify only the intended change; never claim replication has converged.
    expected_dcs=[dict(d) for d in before['dcs']]
    if operation=='dc':
        for d in expected_dcs:
            if d['dn']==before['own']: d['level']=LEVELS[target]
    need(all(before[k]==after[k] for k in ('domain','root','config','schema_dn','own','host','domain_guid','domain_sid','roles','ncs'))
         and after['dcs']==expected_dcs and after['domains']==[(after['domain'],after['dfl'])],
         'Topologie/FSMO nach Änderung nicht identisch')
    if operation=='dc':
        need(all(after[k]==before[k] for k in ('schema','dfl','ffl','domain_revision','forest_revision')),
             'DC-Fähigkeit geändert, aber weitere AD-Werte unerwartet verändert')
    elif operation=='schema':
        need(after['schema']==SCHEMAS[target] and all(after[k]==before[k] for k in ('dfl','ffl','domain_revision','forest_revision')),
             'Schema-Rückleseprüfung fehlgeschlagen')
    elif operation.endswith('-prep'):
        need(after['schema']==before['schema'] and after['dfl']==before['dfl'] and after['ffl']==before['ffl']
             and after[('domain' if operation=='forest-prep' else 'forest')+'_revision']==before[('domain' if operation=='forest-prep' else 'forest')+'_revision']
             and prepared(db,LEVELS[target],operation.split('-')[0]), 'Prep-Rückleseprüfung fehlgeschlagen')
    else:
        key='dfl' if operation=='domain' else 'ffl'
        other='ffl' if key=='dfl' else 'dfl'
        need(after[key]==LEVELS[target] and all(after[k]==before[k] for k in (other,'schema','domain_revision','forest_revision')),
             'Funktionsebenen-Rückleseprüfung fehlgeschlagen')


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('action',choices=['status','search','check','apply','json','schema'])
    parser.add_argument('--operation',choices=OPERATIONS)
    parser.add_argument('--target')
    parser.add_argument('--profile',choices=PROFILE)
    parser.add_argument('--query')
    parser.add_argument('--kind',choices=['all','classes','attributes'],default='all')
    parser.add_argument('--expect')
    parser.add_argument('--confirm-host')
    parser.add_argument('--verified-backup',action='store_true')
    args=parser.parse_args()
    need(os.geteuid()==0,'Root-Rechte erforderlich')
    if args.action in ('status','search','json','schema'):
        ldb,lp,db=local_connection()
        if args.action=='schema':
            print(json.dumps(schema_list(db,ldb),ensure_ascii=False))
            return
        if args.action=='json':
            try:
                from samba.functional_level import dc_level_from_lp
                configured=dc_level_from_lp(lp)
            except (ImportError,RuntimeError,KeyError):
                configured=None
            s=snapshot(db,ldb)
            s['configured'],s['pending']=configured,MARKER.exists()
            s['own_roles']=[r for r,o in s['roles'].items() if o==s['own']]
            for scope in ('forest','domain'):
                try:
                    with contextlib.redirect_stdout(io.StringIO()): s[scope+'_prepared']=bool(prepared(db,7,scope))
                except Exception: s[scope+'_prepared']=False
            print(json.dumps(s,ensure_ascii=False,default=str))
            return
        if args.action=='search':
            schema_search(db,ldb,args.query or '',args.kind)
        else:
            try:
                from samba.functional_level import dc_level_from_lp
                configured=dc_level_from_lp(lp)
            except (ImportError,RuntimeError,KeyError):
                configured=None
            show(snapshot(db,ldb),configured)
            print('\nSamba: '+execute(['samba-tool','--version']).strip())
        return
    need(args.operation and args.target and args.profile,'Aktion/Ziel/Profil fehlt')
    if args.action=='check':
        s,configured,cmd,_,_=inspect(args)
        show(s,configured)
        if args.operation=='dc':
            print('\nLokale smb.conf: ad dc functional level = '+args.target+'; Sicherung und lokaler Dienstneustart. Keine entfernte Änderung.')
        print('\nVorprüfung erfolgreich. Keine AD-/dauerhafte Konfigurationsänderung.\nBefehl: '+' '.join(cmd))
        print('ICE2K_PLAN='+fingerprint(s,args.operation,args.target,args.profile,configured))
        return
    need(args.verified_backup and args.expect and args.confirm_host,
         'Bestätigung und geprüfte Vorprüfung/Sicherung fehlen')
    # Serialize local mutations and retain a marker even if the native operation fails.
    fd=os.open(LOCK,os.O_CREAT|os.O_RDWR|os.O_NOFOLLOW,0o600)
    with os.fdopen(fd,'w') as lock:
        st=os.fstat(lock.fileno())
        need(stat.S_ISREG(st.st_mode) and st.st_uid==0 and not st.st_mode & 0o077 and st.st_nlink==1, 'Unsichere Sperrdatei')
        fcntl.flock(lock,fcntl.LOCK_EX|fcntl.LOCK_NB)
        s,configured,cmd,_,_=inspect(args)
        need(args.expect==fingerprint(s,args.operation,args.target,args.profile,configured)
             and args.confirm_host==s['host'],'Zustand oder Bestätigung geändert; erneut vorprüfen')
        fd=os.open(MARKER,os.O_WRONLY|os.O_CREAT|os.O_EXCL|os.O_NOFOLLOW,0o600)
        with os.fdopen(fd,'w') as marker:
            json.dump({'operation':args.operation,'target':args.target,'before':s},marker,indent=2)
            marker.flush()
            os.fsync(marker.fileno())
        sync_directory(MARKER.parent)
        if args.operation=='dc': configure_dc(s,args.target,cmd)
        else: print(execute(cmd,1800))
        ldb,lp,db=local_connection()
        if args.operation=='dc':
            from samba.functional_level import dc_level_from_lp
            need(dc_level_from_lp(lp)==LEVELS[args.target],'Lokale Konfiguration nach Neustart nicht bestätigt')
        after=snapshot(db,ldb)
        if args.operation=='dc':
            for _ in range(10):
                own=[d for d in after['dcs'] if d['dn']==after['own']]
                if len(own)==1 and own[0]['level']==LEVELS[args.target]: break
                time.sleep(2)
                ldb,_,db=local_connection()
                after=snapshot(db,ldb)
        verify_after(s,after,db,args.operation,args.target)
        MARKER.unlink()
        sync_directory(MARKER.parent)
        show(after)
        print('\nLokaler Sollzustand bestätigt. Replikation auf allen DCs separat abwarten und erneut vorprüfen.')


if __name__=='__main__':
    try:
        main()
    except Exception as e:
        print('ABBRUCH: '+str(e),file=sys.stderr)
        if MARKER.exists():
            print('Ungeklärter AD-Vorgang: '+str(MARKER)+'. Nicht blind wiederholen.',file=sys.stderr)
        sys.exit(1)
