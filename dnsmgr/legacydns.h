// legacydns.h -- AD-integrierte Zonen einer Domäne im Windows-2000-Modus
//
// Dort liegen sie unter CN=MicrosoftDNS,CN=System. "samba-tool dns" sucht nur
// in den Partitionen DomainDnsZones und ForestDnsZones, die es erst seit
// Server 2003 gibt, und endet mit WERR_DNS_ERROR_DS_UNAVAILABLE. Dieses Skript
// kennt dieselben Unterbefehle und Ausgaben, arbeitet aber direkt mit der
// Datenbank des Domänencontrollers. Läuft als root auf dem Server.
#pragma once

static const char LEGACY_DNS[] = R"PY(
import sys, time
import ldb
from samba.auth import system_session
from samba.samdb import SamDB
from samba.param import LoadParm
from samba.dcerpc import dnsp
from samba.ndr import ndr_pack, ndr_unpack
from samba.dnsserver import record_from_string

class Bad(Exception): pass
lp = LoadParm(); lp.load_default()
db = SamDB(url=lp.samdb_url(), session_info=system_session(lp), lp=lp)
ROOT = 'CN=MicrosoftDNS,CN=System,' + str(db.domain_dn())
T = {'A': dnsp.DNS_TYPE_A, 'AAAA': dnsp.DNS_TYPE_AAAA, 'NS': dnsp.DNS_TYPE_NS, 'CNAME': dnsp.DNS_TYPE_CNAME, 'PTR': dnsp.DNS_TYPE_PTR,
     'MX': dnsp.DNS_TYPE_MX, 'SRV': dnsp.DNS_TYPE_SRV, 'TXT': dnsp.DNS_TYPE_TXT, 'SOA': dnsp.DNS_TYPE_SOA}
N = dict((v, k) for k, v in T.items())
AGING, NOREFRESH, REFRESH = 0x40, 0x10, 0x20

def zone_dn(zone):
    for m in db.search(ROOT, ldb.SCOPE_ONELEVEL, '(objectClass=dnsZone)', ['name']):
        if str(m['name'][0]).lower() == zone.rstrip('.').lower(): return m.dn
    raise Bad('Die Zone "%s" gibt es im Active Directory nicht.' % zone)
def node_dn(z, name):
    dn = ldb.Dn(db, 'DC=x,' + str(z)); dn.set_component(0, 'DC', name); return dn
def nodes(z):
    r = {}
    for m in db.search(z, ldb.SCOPE_ONELEVEL, '(objectClass=dnsNode)', ['name', 'dnsRecord', 'dNSTombstoned']):
        if str(m.get('dNSTombstoned', idx=0)) == 'TRUE': continue
        r[str(m['name'][0])] = [x for x in (ndr_unpack(dnsp.DnssrvRpcRecord, v) for v in m.get('dnsRecord', [])) if x.wType != dnsp.DNS_TYPE_TOMBSTONE]
    return r
def dot(s): return s if s.endswith('.') else s + '.'
def text(r):
    d, t = r.data, N.get(r.wType)
    if t in ('A', 'AAAA'): return str(d)
    if t in ('NS', 'CNAME', 'PTR'): return dot(d)
    if t == 'MX': return '%s (%d)' % (dot(d.nameTarget), d.wPriority)
    if t == 'SRV': return '%s (%d, %d, %d)' % (dot(d.nameTarget), d.wPort, d.wPriority, d.wWeight)
    if t == 'TXT': return ','.join('"%s"' % s for s in d.str)
    if t == 'SOA': return 'serial=%d, refresh=%d, retry=%d, expire=%d, minttl=%d, ns=%s, email=%s' % (d.serial, d.refresh, d.retry, d.expire, d.minimum, dot(d.mname), dot(d.rname))
    return ''
def make(typ, data, serial, ttl):
    if typ not in T or typ == 'SOA': raise Bad('Diesen Typ kann der DNS-Manager hier nicht anlegen: ' + typ)
    s = record_from_string(typ, data).data                # dieselbe Schreibweise wie bei samba-tool
    r = dnsp.DnssrvRpcRecord(); r.wType = T[typ]; r.rank = dnsp.DNS_RANK_ZONE; r.dwSerial = serial; r.dwTtlSeconds = ttl
    if typ in ('A', 'AAAA'): r.data = s
    elif typ in ('NS', 'CNAME', 'PTR'): r.data = s.str.rstrip('.')
    elif typ == 'MX': m = dnsp.mx(); m.wPriority = s.wPreference; m.nameTarget = s.nameExchange.str.rstrip('.'); r.data = m
    elif typ == 'SRV': m = dnsp.srv(); m.wPriority = s.wPriority; m.wWeight = s.wWeight; m.wPort = s.wPort; m.nameTarget = s.nameTarget.str.rstrip('.'); r.data = m
    elif typ == 'TXT': m = dnsp.string_list(); m.count = len(s.str); m.str = [x.str for x in s.str]; r.data = m
    return r
def find(all_, name):
    for k in all_:
        if k.lower() == name.lower(): return k
    return None
def store(z, name, recs, new):
    dn = node_dn(z, name)
    v = [ndr_pack(r) for r in recs]
    if not v and name != '@': db.delete(dn); return
    old = db.search(z, ldb.SCOPE_ONELEVEL, '(&(objectClass=dnsNode)(name=%s))' % ldb.binary_encode(name), ['dNSTombstoned'])
    m = ldb.Message(old[0].dn if old else dn)
    if not old:
        m['objectClass'] = ['top', 'dnsNode']; m['dnsRecord'] = v
        db.add(m); return
    m['dnsRecord'] = ldb.MessageElement(v, ldb.FLAG_MOD_REPLACE, 'dnsRecord')
    if 'dNSTombstoned' in old[0]: m['dNSTombstoned'] = ldb.MessageElement([], ldb.FLAG_MOD_REPLACE, 'dNSTombstoned')
    db.modify(m)
# Seriennummer der Zone erhoehen; Kopien auf anderen Servern merken es daran
def bump(z, all_):
    for r in all_.get('@', []):
        if r.wType == dnsp.DNS_TYPE_SOA:
            d = r.data; d.serial = (d.serial + 1) & 0xffffffff; r.data = d; r.dwSerial = d.serial
            store(z, '@', all_['@'], False); return d.serial
    return 1
def same(r, typ, rec): return r.wType == T[typ] and text(r).lower() == text(rec).lower()

def change(zone, name, typ, old, new):
    typ = typ.upper(); z = zone_dn(zone)
    db.transaction_start()
    try:
        all_ = nodes(z); serial = bump(z, all_)
        key = find(all_, name); recs = all_[key] if key else []
        ttl = 900
        if old is not None:
            o = make(typ, old, 0, 0); hit = [r for r in recs if same(r, typ, o)]
            if not hit: raise Bad('Der Eintrag wurde nicht gefunden.')
            recs.remove(hit[0]); ttl = hit[0].dwTtlSeconds
        if new is not None:
            n = make(typ, new, serial, ttl)
            if any(same(r, typ, n) for r in recs): raise Bad('Der Eintrag ist schon vorhanden.')
            if recs and (typ == 'CNAME' or any(r.wType == dnsp.DNS_TYPE_CNAME for r in recs)): raise Bad('Neben einem Alias (CNAME) darf es unter demselben Namen keinen anderen Eintrag geben.')
            recs.append(n)
        store(z, key or name, recs, not key)
    except BaseException: db.transaction_cancel(); raise
    db.transaction_commit()

def props(z):
    m = db.search(z, ldb.SCOPE_BASE, attrs=['dNSProperty'])[0]
    return [ndr_unpack(dnsp.DnsProperty, v) for v in m.get('dNSProperty', [])]
# Der DNS-Dienst merkt sich die Liste der Zonen; Eintraege liest er jedes Mal
# (eigener Prozess: Das Modul irpc stuerzt beim Beenden ab, wenn die Datenbank noch offen ist)
RELOAD = "from samba.param import LoadParm; from samba.dcerpc import irpc; lp = LoadParm(); lp.load_default(); irpc.irpc('irpc:dnssrv', lp).dnssrv_reload_dns_zones(); print('ok', flush=True)"
def reload_zones():
    import subprocess
    return subprocess.run([sys.executable, '-c', RELOAD], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL).stdout.strip() == b'ok'

def main(a):
    c = a[0]
    if c == 'zonelist':
        for m in db.search(ROOT, ldb.SCOPE_ONELEVEL, '(objectClass=dnsZone)', ['name']):
            print('  pszZoneName                 : %s\n  dwDpFlags                   : DNS_DP_LEGACY' % m['name'][0])
    elif c == 'query':
        zone, path = a[2], '' if a[3] == '@' else a[3].lower()
        all_ = nodes(zone_dn(zone)); kids = {}
        for n in all_:
            l = n.lower()
            if l == '@' or l == path: continue
            if path and not l.endswith('.' + path): continue
            rest = n[:-len(path) - 1] if path else n
            k = rest.split('.')[-1]; kids.setdefault(k.lower(), [k, 0]); kids[k.lower()][1] += '.' in rest
        def show(label, recs, children):
            print('  Name=%s, Records=%d, Children=%d' % (label, len(recs), children))
            for r in recs:
                if r.wType in N: print('    %s: %s (flags=%x, serial=%d, ttl=%d)' % (N[r.wType], text(r), r.rank, r.dwSerial, r.dwTtlSeconds))
        me = find(all_, path or '@')
        if me is None and not kids: raise Bad('Der Name wurde nicht gefunden.')
        show('', all_[me] if me else [], len(kids))
        for k in sorted(kids):
            f = find(all_, k + ('.' + path if path else ''))
            show(kids[k][0], all_[f] if f else [], kids[k][1])
    elif c == 'add': change(a[2], a[3], a[4], None, a[5])
    elif c == 'delete': change(a[2], a[3], a[4], a[5], None)
    elif c == 'update': change(a[2], a[3], a[4], a[5], a[6])
    elif c == 'zonecreate':
        if any(x.startswith('--') for x in a[3:]): raise Bad('Eine Domäne im Windows-2000-Modus kann Zonen nur in der Domäne speichern, nicht in der Gesamtstruktur.')
        zone = a[2].rstrip('.')
        try: zone_dn(zone)
        except Bad: pass
        else: raise Bad('Die Zone "%s" ist schon vorhanden.' % zone)
        realm = lp.get('realm').lower(); own = zone_dn(realm); host = '%s.%s' % (lp.get('netbios name').lower(), realm)
        # Rechte und Eigenschaften wie bei der Zone der Domaene
        t = db.search(own, ldb.SCOPE_BASE, attrs=['dNSProperty', 'nTSecurityDescriptor'])[0]
        dn = ldb.Dn(db, 'DC=x,' + ROOT); dn.set_component(0, 'DC', zone)
        m = ldb.Message(dn); m['objectClass'] = ['top', 'dnsZone']
        m['dNSProperty'] = [bytes(v) for v in t['dNSProperty']]; m['nTSecurityDescriptor'] = bytes(t['nTSecurityDescriptor'][0])
        s = dnsp.DnssrvRpcRecord(); s.wType = dnsp.DNS_TYPE_SOA; s.rank = dnsp.DNS_RANK_ZONE; s.dwSerial = 1; s.dwTtlSeconds = 3600
        d = dnsp.soa(); d.serial, d.refresh, d.retry, d.expire, d.minimum, d.mname, d.rname = 1, 900, 600, 86400, 3600, host, 'hostmaster.' + realm; s.data = d
        db.transaction_start()
        try: db.add(m); store(dn, '@', [s, make('NS', host + '.', 1, 3600)], True)
        except BaseException: db.transaction_cancel(); raise
        db.transaction_commit()
        if not reload_zones(): raise Bad('Die Zone ist angelegt, Samba muss dafür aber neu starten: systemctl restart samba-ad-dc')
    elif c == 'zonedelete':
        z = zone_dn(a[2]); realm = lp.get('realm').lower()
        if a[2].rstrip('.').lower() in (realm, '_msdcs.' + realm): raise Bad('Die Zone der Domäne lässt sich nicht löschen.')
        db.delete(z, ['tree_delete:1']); reload_zones()
    elif c == 'zoneinfo':
        v = {AGING: 0, NOREFRESH: 168, REFRESH: 168}
        for p in props(zone_dn(a[2])):
            if p.id in v: v[p.id] = p.data
        print('  fAging                      : %s\n  dwNoRefreshInterval         : %d\n  dwRefreshInterval           : %d' % ('TRUE' if v[AGING] else 'FALSE', v[NOREFRESH], v[REFRESH]))
    elif c == 'zoneoptions':
        o = dict(x[2:].split('=', 1) for x in a[3:] if x.startswith('--') and '=' in x)
        want = {AGING: int(o['aging']), NOREFRESH: int(o['norefreshinterval']), REFRESH: int(o['refreshinterval'])}
        z = zone_dn(a[2]); ps = [p for p in props(z) if p.id not in want]
        for i, val in want.items(): p = dnsp.DnsProperty(); p.version = 1; p.id = i; p.data = val; ps.append(p)
        m = ldb.Message(z); m['dNSProperty'] = ldb.MessageElement([ndr_pack(p) for p in ps], ldb.FLAG_MOD_REPLACE, 'dNSProperty'); db.modify(m)
    else: raise Bad('Unbekannter Befehl ' + c)
try: main(sys.argv[1:])
except Bad as e: print(e); sys.exit(1)
except Exception as e: print('Fehler beim Zugriff auf das Active Directory: %s' % (e,)); sys.exit(1)
)PY";
