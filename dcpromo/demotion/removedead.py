#!/usr/bin/python3
"""Remove a permanently failed DC from the directory, run on a surviving DC.

Refuses while the other DC still answers: that one must be demoted regularly.
Seizes its FSMO roles for this server, removes its metadata and DNS records.
"""
import argparse
import datetime
import os
import re
import signal
import socket
import sys

from demote import DemotionError, need, say, run, text, fqdn, one, identity, remove_dns_account

PORTS = (389, 445, 88, 135)
ROLE_NAMES = (('pdc', 'PDC-Emulator'), ('rid', 'RID-Master'), ('infrastructure', 'Infrastrukturmaster'),
              ('schema', 'Schemamaster'), ('naming', 'Domänennamen-Betriebsmaster'),
              ('domaindns', 'Domänen-DNS'), ('forestdns', 'Gesamtstruktur-DNS'))


def open_local():
    import ldb
    from samba.auth import system_session
    from samba.param import LoadParm
    from samba.samdb import SamDB
    lp = LoadParm(); lp.load_default()
    need(str(lp.get('server role')).lower() == 'active directory domain controller', 'Kein Samba AD DC')
    db = SamDB(url=lp.private_path('sam.ldb'), session_info=system_session(lp), lp=lp)
    need(not db.am_rodc(), 'Auf einem schreibgeschützten Domänencontroller nicht möglich')
    return ldb, db


def role_paths(db):
    domain, config, schema, forest = (str(x) for x in (db.domain_dn(), db.get_config_basedn(), db.get_schema_basedn(), db.get_root_basedn()))
    return dict(pdc=domain, rid='CN=RID Manager$,CN=System,' + domain, infrastructure='CN=Infrastructure,' + domain,
                schema=schema, naming='CN=Partitions,' + config,
                domaindns='CN=Infrastructure,DC=DomainDnsZones,' + domain, forestdns='CN=Infrastructure,DC=ForestDnsZones,' + forest)


def roles_of(ldb, db, ntds_dn):
    result = []
    for role, _ in ROLE_NAMES:
        try:
            rows = db.search(base=role_paths(db)[role], scope=ldb.SCOPE_BASE, attrs=['fSMORoleOwner'])
        except ldb.LdbError as ex:
            need(ex.args[0] == ldb.ERR_NO_SUCH_OBJECT, 'Rolle nicht lesbar: ' + role)
            continue  # no DNS partitions in a Windows 2000 compatible domain
        if rows and 'fSMORoleOwner' in rows[0] and str(rows[0]['fSMORoleOwner'][0]).split(';')[-1].casefold() == ntds_dn.casefold():
            result.append(role)
    return result


def controllers(ldb, db):
    """All DCs except this one, from the local configuration partition."""
    me = str(db.get_dsServiceName()).casefold()
    result = []
    for row in db.search(base=db.get_config_basedn(), expression='(objectClass=nTDSDSA)', attrs=['objectGUID', 'msDS-isRODC']):
        if str(row.dn).casefold() == me:
            continue
        server = one(db, ldb, row.dn.parent(), ['cn', 'dNSHostName', 'serverReference'])
        name = identity(server, 'cn')
        host = identity(server, 'dNSHostName').lower() if 'dNSHostName' in server else name.lower() + '.' + db.domain_dns_name().lower()
        result.append(dict(host=host, name=name, dn=str(row.dn), server=str(server.dn), guid=str(db.schema_format_value('objectGUID', row['objectGUID'][0]).decode()),
                           computer=identity(server, 'serverReference') if 'serverReference' in server else '', roles=roles_of(ldb, db, str(row.dn)),
                           rodc='msDS-isRODC' in row and str(row['msDS-isRODC'][0]).upper() == 'TRUE'))
    return sorted(result, key=lambda x: x['host'])


def reachable(host, timeout=3):
    """Returns 'address:port' of the first answer, '' if nothing answers."""
    try:
        addresses = sorted({x[4][0] for x in socket.getaddrinfo(host, None, type=socket.SOCK_STREAM)})
    except OSError:
        return ''
    for address in addresses:
        for port in PORTS:
            try:
                with socket.create_connection((address, port), timeout):
                    return f'{address}:{port}'
            except OSError:
                pass
    return ''


def last_success(ldb, db, guid):
    """Last successful inbound replication from this DC, None if unknown."""
    from samba.dcerpc import drsblobs
    from samba.ndr import ndr_unpack
    newest = 0
    for base in (db.domain_dn(), db.get_config_basedn()):
        for value in one(db, ldb, base, ['repsFrom']).get('repsFrom', []):
            entry = ndr_unpack(drsblobs.repsFromToBlob, value)
            if str(entry.ctr.source_dsa_obj_guid).casefold() == guid.casefold():
                newest = max(newest, entry.ctr.last_success)
    return datetime.datetime.fromtimestamp(newest / 10**7 - 11644473600) if newest else None


def find(ldb, db, host):
    found = [x for x in controllers(ldb, db) if x['host'] == host]
    need(len(found) == 1, 'Kein anderer Domänencontroller mit diesem Namen im Verzeichnis: ' + host)
    return found[0]


def plan(ldb, db, host):
    target = find(ldb, db, host)
    answer = reachable(host)
    need(not answer, f'{host} antwortet noch ({answer}). Er ist nicht ausgefallen: dcpromo dort starten und regulär herabstufen.')
    need(re.fullmatch(r'[A-Za-z0-9-]{1,15}', target['name']), 'Ungültiger Servername')
    others = [x['host'] for x in controllers(ldb, db) if x['host'] != host]
    alive = [x for x in others if reachable(x)]
    last = last_success(ldb, db, target['guid'])
    say(f'Ausgefallen: {host} (antwortet auf keinem der Ports {", ".join(map(str, PORTS))})')
    say('Zuletzt von ihm repliziert: ' + (last.strftime('%d.%m.%Y %H:%M') if last else 'unbekannt') + '. Spätere Änderungen, die nur er kannte, gehen verloren.')
    names = dict(ROLE_NAMES)
    say('Seine Betriebsmasterrollen: ' + (', '.join(names[r] for r in target['roles']) + ' -- dieser Server übernimmt sie.' if target['roles'] else 'keine'))
    for other in others:
        say(f'Weiterer Domänencontroller: {other} ' + ('(erreichbar, erfährt die Änderung über die Replikation)' if other in alive else '(antwortet nicht!)'))
    return target


def execute(ldb, db, target):
    failed = []
    for role in target['roles']:
        say(f'Übernehme Rolle {dict(ROLE_NAMES)[role]}...')
        p = run(['samba-tool', 'fsmo', 'seize', '--force', '--role=' + role], timeout=300, check=False)
        say(p.stdout.strip())
    left = roles_of(ldb, db, target['dn'])
    need(not left, 'Rollen konnten nicht übernommen werden: ' + ', '.join(left) + '. Es wurde noch nichts entfernt.')
    level = int(str(one(db, ldb, '', ['domainFunctionality'])['domainFunctionality'][0]))
    if level < 2 and target['computer']:
        # Functional level 2000: Samba panics (linked_attributes.c) when it deletes
        # a computer object while a server object still links to it.
        msg = ldb.Message(); msg.dn = ldb.Dn(db, target['server'])
        msg['serverReference'] = ldb.MessageElement([], ldb.FLAG_MOD_DELETE, 'serverReference')
        db.modify(msg)
    say('Entferne Metadaten und DNS-Einträge...')
    say(text(['samba-tool', 'domain', 'demote', '--remove-other-dead-server=' + target['name']], timeout=600))
    if target['computer']:
        rows = []
        try:
            rows = db.search(base=target['computer'], scope=ldb.SCOPE_BASE, attrs=['userAccountControl', 'objectClass'])
        except ldb.LdbError as ex:
            need(ex.args[0] == ldb.ERR_NO_SUCH_OBJECT, 'Computerkonto nicht lesbar: ' + str(ex))
        if rows:
            need(int(str(rows[0]['userAccountControl'][0])) & 0x2000, 'Computerkonto ist unerwartet kein DC-Konto; nicht gelöscht')
            db.delete(target['computer'], ['tree_delete:0'])
            say('Computerkonto gelöscht: ' + target['computer'])
    remove_dns_account(db, ldb, db.domain_dn(), target['host'], target['name'])
    # Leftover server object: harmless in dssite, but it blocks nothing and names a dead machine
    try:
        if not db.search(base=target['server'], scope=ldb.SCOPE_ONELEVEL, attrs=['cn']):
            db.delete(target['server'])
    except ldb.LdbError as ex:
        if ex.args[0] != ldb.ERR_NO_SUCH_OBJECT:
            failed.append('Serverobjekt: ' + str(ex))
    need(all(x['guid'] != target['guid'] for x in controllers(ldb, db)), 'NTDS-Objekt ist noch vorhanden')
    need(not db.search(base=db.domain_dn(), expression='(&(objectClass=computer)(sAMAccountName=%s$)(userAccountControl:1.2.840.113556.1.4.803:=8192))' % ldb.binary_encode(target['name']), attrs=['cn']), 'DC-Computerkonto ist noch vorhanden')
    domain = db.domain_dns_name().lower()
    for query in ('_ldap._tcp.' + domain, '_kerberos._tcp.' + domain, '_ldap._tcp.dc._msdcs.' + domain):
        p = run(['host', '-W', '3', '-t', 'SRV', query, '127.0.0.1'], timeout=30, check=False)
        if target['host'] + '.' in p.stdout.lower():
            failed.append('DNS-Eintrag: ' + query)
    say('Verzeichnis bestätigt: ' + target['host'] + ' ist kein Domänencontroller mehr.')
    for item in failed:
        say('Achtung, bitte von Hand entfernen: ' + item)
    if 'pdc' in target['roles']:
        say('Dieser Server ist jetzt PDC-Emulator und damit die Quelle für SYSVOL: In smb.conf bei [sysvol] und [netlogon]\n'
            '"read only = no" setzen, Samba neu laden und in der SYSVOL-Verwaltung die Quelle freigeben.')
    say('AUSTRAGEN ABGESCHLOSSEN. Den ausgefallenen Server nicht wieder einschalten, sondern neu aufsetzen.')


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('action', choices=['list', 'check', 'apply'])
    p.add_argument('--host', default='')
    p.add_argument('--confirm-host', default='')
    p.add_argument('--verified-backup', action='store_true')
    a = p.parse_args()
    need(os.geteuid() == 0, 'Root-Rechte erforderlich')
    ldb, db = open_local()
    if a.action == 'list':
        for x in controllers(ldb, db):
            print('dc=%s|%s' % (x['host'], ','.join(list(x['roles']) + (['rodc'] if x['rodc'] else []))))
        return
    host = fqdn(a.host)
    signal.alarm(1800)
    target = plan(ldb, db, host)
    if a.action == 'check':
        say('PRÜFUNG ERFOLGREICH -- nichts geändert.')
        return
    need(a.verified_backup and a.confirm_host.casefold() == host, 'Name des ausgefallenen Servers und Sicherung müssen bestätigt werden')
    execute(ldb, db, target)


if __name__ == '__main__':
    try:
        main()
    except (Exception, KeyboardInterrupt) as ex:
        print('FEHLER: ' + str(ex), file=sys.stderr, flush=True)
        sys.exit(1)
