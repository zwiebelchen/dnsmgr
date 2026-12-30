#!/usr/bin/python3
"""Root-only SYSVOL control plane, invoked by i2ksudo, systemd or a forced SSH command."""
import argparse
import datetime
import fcntl
import json
import os
from pathlib import Path
import re
import resource
import shutil
import stat
import subprocess
import sys
import tempfile

import core
from core import SyncError, require

STATE = Path('/var/lib/ice2k/sysvol')
LIVE = Path('/var/lib/samba/sysvol')
TIMER = 'ice2k-sysvol.timer'
HOST = re.compile(r'(?=.{1,253}$)(?:[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?\.)+[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?\Z')
KEY = re.compile(r'ssh-ed25519 ([A-Za-z0-9+/]+={0,2})(?: [^\r\n]*)?\Z')
LABEL = re.compile(r'[a-zA-Z0-9][a-zA-Z0-9_.-]{0,62}\Z')


def run(args, timeout=60, check=True):
    p = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
                       stdin=subprocess.DEVNULL, timeout=timeout,
                       env={**os.environ, 'LC_ALL': 'C.UTF-8', 'PATH': '/usr/sbin:/usr/bin:/sbin:/bin:/usr/local/sbin:/usr/local/bin'})
    if check and p.returncode:
        raise SyncError(f'{args[0]} ist fehlgeschlagen: {(p.stderr or p.stdout).strip()[-3000:]}')
    return p.stdout.strip() if check else p


def secure_dir(p):
    p.mkdir(mode=0o700, parents=True, exist_ok=True)
    s = p.lstat()
    require(stat.S_ISDIR(s.st_mode) and s.st_uid == 0 and not s.st_mode & 0o077 and p.resolve() == p,
            'Der Ordner muss root gehören und darf für andere nicht zugänglich sein: ' + str(p))
    for parent in p.parents:
        st = parent.stat()
        require(st.st_uid == 0 and not st.st_mode & 0o022, 'Ein übergeordneter Ordner ist für andere beschreibbar: ' + str(parent))


def read(name, default=None):
    p = STATE / name
    if not p.exists():
        return default
    return json.loads(p.read_text())


def write(name, value):
    p = STATE / name
    fd, tmp = tempfile.mkstemp(dir=STATE)
    try:
        with os.fdopen(fd, 'wb') as f:
            f.write(core.canonical(value) + b'\n')
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp, p)
        sync_dir(STATE)
    finally:
        if os.path.exists(tmp):
            os.unlink(tmp)


def sync_dir(path):
    fd = os.open(path, os.O_DIRECTORY | os.O_RDONLY)
    try:
        os.fsync(fd)
    finally:
        os.close(fd)


def remove_state(name):
    (STATE / name).unlink(missing_ok=True)
    sync_dir(STATE)


def now():
    return datetime.datetime.now(datetime.timezone.utc).isoformat(timespec='seconds')


def record(state, message, **extra):
    write('status.json', dict(time=now(), state=state, message=message, **extra))


def dc(receiver=False):
    # Use Samba's own Python bindings and read the local database; no AD writes.
    import ldb
    from samba.param import LoadParm
    from samba.auth import system_session
    from samba.samdb import SamDB
    lp = LoadParm()
    lp.load_default()
    require(str(lp.get('server role')).lower() == 'active directory domain controller', 'Dieser Server ist kein Domänencontroller.')
    realm = str(lp.get('realm')).lower()
    local = str(lp.get('netbios name')).lower() + '.' + realm
    require(HOST.fullmatch(local), 'Der Name dieses Domänencontrollers ist ungültig.')
    require(lp.get('path', 'sysvol') == str(LIVE) and
            Path(lp.get('path', 'netlogon')) == LIVE / realm / 'scripts', 'SYSVOL und NETLOGON müssen an den üblichen Orten liegen.')
    require(LIVE.is_dir() and LIVE.resolve() == LIVE and not os.path.ismount(LIVE),
            'SYSVOL muss ein gewöhnlicher Ordner sein, kein Link und kein eigenes Dateisystem.')
    for section in ('sysvol', 'netlogon'):
        require(not lp.get('posix:eadb', section) and not lp.get('xattr_tdb:file', section) and
                'xattr_tdb' not in (lp.get('vfs objects', section) or []), 'Berechtigungen in einer eigenen Datenbank (posix:eadb, xattr_tdb) werden nicht unterstützt.')
        if receiver:
            require(lp.get('read only', section) is True, 'Die Freigaben SYSVOL und NETLOGON müssen hier schreibgeschützt sein (read only = yes).')
    sam = SamDB(url=lp.private_path('sam.ldb'), session_info=system_session(lp), lp=lp)
    require(sam.host_dns_name().lower() == local, 'Der Servername im Active Directory passt nicht zur Konfiguration.')
    domain = sam.domain_dn()
    sid = str(sam.get_domain_sid())
    owner = sam.search(base=domain, scope=ldb.SCOPE_BASE, attrs=['fSMORoleOwner'])[0]['fSMORoleOwner'][0].decode()
    server = ldb.Dn(sam, owner).parent()
    server_obj = sam.search(base=server, scope=ldb.SCOPE_BASE, attrs=['dNSHostName', 'serverReference'])[0]
    if 'dNSHostName' not in server_obj:
        server_obj = sam.search(base=server_obj['serverReference'][0].decode(), scope=ldb.SCOPE_BASE, attrs=['dNSHostName'])[0]
    pdc = server_obj['dNSHostName'][0].decode().lower()
    require(HOST.fullmatch(pdc), 'Der PDC-Emulator ist nicht feststellbar.')
    if receiver:
        require(local != pdc, 'Der PDC-Emulator ist die Quelle und kann nicht empfangen.')
    policies = sam.search(base='CN=Policies,CN=System,' + str(domain), scope=ldb.SCOPE_ONELEVEL,
                          expression='(objectClass=groupPolicyContainer)', attrs=['cn', 'versionNumber'])
    gpos = {row['cn'][0].decode().lower(): int(row['versionNumber'][0]) if 'versionNumber' in row else 0 for row in policies}
    require(gpos, 'Im Active Directory wurden keine Gruppenrichtlinien gefunden.')
    return dict(realm=realm, local=local, sid=sid, pdc=pdc, gpos=gpos)


def mapping(entries):
    result = {}
    ids = core.identities(entries)
    require(len(ids) <= 256, 'SYSVOL enthält zu viele verschiedene Besitzer.')
    for kind, ident in ids:
        # Root is invariant; other numeric IDs must resolve to the same SID on both DCs.
        if ident == 0:
            value = 'root'
        else:
            value = run(['wbinfo', '--' + kind + '-to-sid', str(ident)], timeout=15)
            require(re.fullmatch(r'S-1-(?:[0-9]+-)*[0-9]+', value) and not value.startswith('S-1-22-'),
                    f'Zu {kind} {ident} gibt es keine eindeutige SID.')
        result[f'{kind}:{ident}'] = value
    return result


def local_ids(source):
    """Samba allocates numeric IDs per DC. Resolve the source SIDs to the IDs of
    this DC, without changing idmap.ldb. Returns (kind, source id) -> local id."""
    require(isinstance(source, dict) and 0 < len(source) <= 256, 'Die Zuordnung der Besitzer ist ungültig.')
    result = {}
    for key, sid in source.items():
        require(isinstance(key, str) and re.fullmatch(r'[ug]id:[0-9]{1,10}', key) and isinstance(sid, str), 'Die Zuordnung der Besitzer ist ungültig.')
        kind, ident = key.split(':')
        if sid == 'root':
            require(ident == '0', 'Die Zuordnung der Besitzer ist ungültig.')
            result[kind, 0] = 0
            continue
        require(ident != '0' and re.fullmatch(r'S-1-(?:[0-9]+-)*[0-9]+', sid) and not sid.startswith('S-1-22-'), 'Die Zuordnung der Besitzer ist ungültig.')
        value = run(['wbinfo', '--sid-to-' + kind, sid], timeout=15)
        require(re.fullmatch(r'[1-9][0-9]{0,9}', value) and int(value) < 2**32-1, f'Zu {sid} gibt es hier keine {kind}.')
        require(run(['wbinfo', '--' + kind + '-to-sid', value], timeout=15) == sid, f'Zu {sid} gibt es hier keine eindeutige {kind}.')
        result[kind, int(ident)] = int(value)
    return result


def localize(root, entries, ids):
    """Give the staged tree the numeric IDs of this DC. Samba itself stores the
    NT ACL, because its xattr contains a hash over the POSIX ACL. The security
    descriptor must be identical afterwards. Deterministic: same source, same result."""
    if all(ident == local for (_, ident), local in ids.items()):
        return entries
    from samba.auth import system_session
    from samba.dcerpc import xattr, security
    from samba.ntacls import setntacl
    from samba.ndr import ndr_pack, ndr_unpack
    from samba.param import LoadParm
    from samba.samba3 import param as s3param, passdb
    from samba.samdb import SamDB
    from samba.auth_util import system_session_unix
    lp = LoadParm()
    lp.load_default()
    s3 = s3param.get_context()
    s3.load(lp.configfile)
    sam = SamDB(url=lp.private_path('sam.ldb'), session_info=system_session(lp), lp=lp)
    s3.set('passdb backend', 'samba_dsdb:%s' % sam.url)
    passdb.reload_static_pdb()
    accounts = passdb.PDB(s3.get('passdb backend'))  # keep referenced while smbd maps SIDs
    session = system_session_unix()
    sid = security.dom_sid(str(sam.get_domain_sid()))
    name = 'security.NTACL'
    for rel, e in sorted(entries.items(), key=lambda t: t[0].count('/'), reverse=True):
        path = Path(root) / rel
        for attr in ('system.posix_acl_access', 'system.posix_acl_default'):
            if attr in e['xattrs']:
                core.translate_acl(e['xattrs'][attr], ids)  # validates before changing anything
        os.chown(path, ids['uid', e['uid']], ids['gid', e['gid']], follow_symlinks=False)
        os.chmod(path, e['mode'], follow_symlinks=False)
        for attr in ('system.posix_acl_access', 'system.posix_acl_default'):
            if attr in e['xattrs']:
                os.setxattr(path, attr, core.unb64(core.translate_acl(e['xattrs'][attr], ids)), follow_symlinks=False)
        if name in e['xattrs']:
            source = ndr_unpack(xattr.NTACL, core.unb64(e['xattrs'][name]))
            require(source.version in (1, 2, 3, 4), 'Unbekannte Version der Berechtigungen: ' + rel)
            sd = source.info if source.version == 1 else source.info.sd
            wanted = sd.as_sddl(sid)
            setntacl(lp, str(path), wanted, str(sid), session, use_ntvfs=False, skip_invalid_chown=True,
                     passdb=accounts, service='sysvol')
            stored = ndr_unpack(xattr.NTACL, os.getxattr(path, name, follow_symlinks=False))
            result = stored.info if stored.version == 1 else stored.info.sd
            require(result.as_sddl(sid) == wanted, 'Die Berechtigungen ließen sich hier nicht genau übernehmen: ' + rel)
            if stored.version == 4:
                # Samba records the current time here; use the file time for repeatable previews.
                stored.info.time = e['mtime'] // 100 + 116444736000000000
                os.setxattr(path, name, ndr_pack(stored), follow_symlinks=False)
        os.utime(path, ns=(e['mtime'], e['mtime']), follow_symlinks=False)
    result = core.scan(root)
    for rel, e in entries.items():
        n = result.get(rel, {})
        require(all(n.get(k) == e.get(k) for k in ('kind', 'size', 'sha256', 'mtime')), 'Der Inhalt hat sich beim Übernehmen geändert: ' + rel)
    require(len(result) == len(entries), 'Der Ordner hat sich beim Übernehmen geändert.')
    return result


def check_gpt(root, entries, identity):
    import configparser
    folded = {k.casefold(): k for k in entries}
    for guid, version in identity['gpos'].items():
        rel = identity['realm'] + '/policies/' + guid + '/gpt.ini'
        require(rel in folded, 'Es fehlt GPT.INI zu ' + guid)
        data = (Path(root) / folded[rel]).read_bytes()
        require(len(data) <= 65536, 'Eine GPT.INI ist zu groß.')
        if data.startswith((b'\xff\xfe', b'\xfe\xff')):
            text = data.decode('utf-16')
        else:
            text = data.decode('utf-8-sig')
        parser = configparser.ConfigParser(interpolation=None)
        parser.read_string(text)
        general = next((section for section in parser.sections() if section.lower() == 'general'), 'General')
        require((parser.getint(general, 'Version') & 0xFFFFFFFF) == (version & 0xFFFFFFFF),
                'GPT.INI und Active Directory haben verschiedene Versionen bei ' + guid)
    # A directory for a deleted/not-yet-replicated GPO must not be propagated either.
    prefix = identity['realm'] + '/policies/'
    for p in folded:
        if p.startswith(prefix) and '/' not in p[len(prefix):] and re.fullmatch(r'\{[a-f0-9-]+\}', p[len(prefix):]):
            require(p[len(prefix):] in identity['gpos'], 'SYSVOL enthält eine Gruppenrichtlinie, die es im Active Directory nicht gibt: ' + p)


def acl_check():
    run(['samba-tool', 'ntacl', 'sysvolcheck'], timeout=180)


def export():
    require(read('source.json', False) is True, 'Dieser Domänencontroller ist nicht als Quelle freigegeben.')
    ident = dc()
    require(ident['local'] == ident['pdc'], 'Nur der PDC-Emulator darf SYSVOL senden.')
    acl_check()
    entries = core.scan(LIVE)
    core.layout(entries, ident['realm'])
    check_gpt(LIVE, entries, ident)
    ids = mapping(entries)
    # Build in root-only state and recheck before writing even the first byte to SSH.
    with tempfile.TemporaryFile(dir=STATE) as archive:
        core.pack(LIVE, archive, entries, ident, ids)
        require(dc() == ident and mapping(entries) == ids, 'Das Active Directory hat sich während der Übertragung geändert.')
        acl_check()
        archive.seek(0)
        shutil.copyfileobj(archive, sys.stdout.buffer, length=1024*1024)
        sys.stdout.buffer.flush()


def key_value(text):
    match = KEY.fullmatch(text.strip())
    require(match, 'Geben Sie genau einen öffentlichen Schlüssel an, der mit ssh-ed25519 beginnt.')
    # OpenSSH ed25519 blob: 4-byte length, algorithm, 4-byte length, 32 bytes.
    raw = core.unb64(match.group(1))
    require(len(raw) == 51 and raw[:19] == b'\x00\x00\x00\x0bssh-ed25519\x00\x00\x00\x20', 'Der Schlüssel ist ungültig.')
    return 'ssh-ed25519 ' + match.group(1)


def ensure_key():
    key = STATE / 'id_ed25519'
    if not key.exists():
        run(['ssh-keygen', '-q', '-t', 'ed25519', '-N', '', '-C', 'ice2k-sysvol', '-f', str(key)])
    s = key.lstat()
    require(stat.S_ISREG(s.st_mode) and s.st_uid == 0 and not s.st_mode & 0o077, 'Der private Schlüssel ist für andere zugänglich.')
    return key_value(run(['ssh-keygen', '-y', '-f', str(key)]))


def timer_active():
    return run(['systemctl', 'is-enabled', TIMER], check=False).returncode == 0


def stop_timer():
    run(['systemctl', 'disable', '--now', TIMER])


def configure(host, hostkey):
    host = host.lower()
    require(HOST.fullmatch(host), 'Geben Sie den vollständigen Namen des PDC-Emulators an, keine IP-Adresse.')
    local = dc(receiver=True)
    require(host == local['pdc'], 'Quelle kann nur der PDC-Emulator sein: ' + local['pdc'])
    require(read('source.json', False) is not True, 'Sperren Sie zuerst die Quelle auf diesem Server.')
    require(not read('pending.json'), 'Eine Übernahme wurde unterbrochen. Stellen Sie sie zuerst wieder her.')
    key = key_value(hostkey)
    ensure_key()
    existing = read('config.json')
    cfg = dict(host=host, key=key)
    if cfg != existing:
        stop_timer()
        write('config.json', cfg)
        record('configured', 'Die Quelle ist eingerichtet. Prüfen und übernehmen Sie die Änderungen, bevor Sie den Zeitplan einschalten.')
    return {'source': host, 'public_key': ensure_key()}


def source_mode(enabled):
    if enabled:
        ident = dc()
        require(ident['local'] == ident['pdc'], 'Quelle kann nur der PDC-Emulator sein.')
        require(not timer_active() and not read('pending.json'), 'Schalten Sie zuerst den Zeitplan aus, und schließen Sie eine unterbrochene Übernahme ab.')
        acl_check()
    write('source.json', bool(enabled))
    return {'source_enabled': bool(enabled)}


def authorize(label, key=None):
    require(LABEL.fullmatch(label), 'Der Name des Mitglieds ist ungültig.')
    if key is not None:
        require(read('source.json', False) and dc()['local'] == dc()['pdc'], 'Geben Sie zuerst die Quelle auf dem PDC-Emulator frei.')
        key = key_value(key)
    sshdir = Path('/root/.ssh')
    secure_dir(sshdir)
    path = sshdir / 'authorized_keys'
    lines = []
    if path.exists() or path.is_symlink():
        st = path.lstat()
        require(stat.S_ISREG(st.st_mode) and st.st_uid == 0 and not st.st_mode & 0o022, 'Die Datei authorized_keys ist für andere beschreibbar.')
        lines = path.read_text().splitlines()
    marker = ' ice2k-sysvol:' + label
    lines = [line for line in lines if not line.endswith(marker) or not line.startswith('restrict,command=')]
    if key is not None:
        # Refuse the same key in any other entry, especially an unrestricted one.
        require(not any(key.split()[1] in line.split() for line in lines), 'Dieser Schlüssel ist schon zugelassen. Jedes Mitglied braucht einen eigenen.')
        script = str(Path(__file__).resolve())
        require(re.fullmatch(r'/[A-Za-z0-9_./-]+', script), 'Das Programm liegt an einem unzulässigen Ort.')
        lines.append(f'restrict,command="/usr/bin/python3 -Es {script} export" {key}{marker}')
    fd, tmp = tempfile.mkstemp(dir=sshdir)
    try:
        with os.fdopen(fd, 'w') as f:
            f.write('\n'.join(lines) + '\n')
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp, path)
        sync_dir(sshdir)
    finally:
        if os.path.exists(tmp):
            os.unlink(tmp)
    return {'partner': label, 'authorized': key is not None}


def partners():
    path = Path('/root/.ssh/authorized_keys')
    if not path.is_file() or path.is_symlink():
        return []
    return sorted(line.rsplit(' ice2k-sysvol:', 1)[1] for line in path.read_text().splitlines()
                  if line.startswith('restrict,command=') and ' ice2k-sysvol:' in line)


def fetch(cfg, archive):
    key = STATE / 'id_ed25519'
    ensure_key()
    with tempfile.NamedTemporaryFile(dir=STATE, mode='w') as hosts, tempfile.TemporaryFile(dir=STATE) as errors:
        hosts.write(cfg['host'] + ' ' + cfg['key'] + '\n')
        hosts.flush()
        args = ['/usr/bin/ssh', '-F', '/dev/null', '-T', '-o', 'BatchMode=yes', '-o', 'IdentitiesOnly=yes',
                '-o', 'StrictHostKeyChecking=yes', '-o', 'UserKnownHostsFile=' + hosts.name,
                '-o', 'GlobalKnownHostsFile=/dev/null', '-o', 'HostKeyAlgorithms=ssh-ed25519',
                '-o', 'ConnectTimeout=15', '-o', 'ServerAliveInterval=15', '-o', 'ServerAliveCountMax=2',
                '-o', 'ClearAllForwardings=yes', '-i', str(key), 'root@' + cfg['host'], 'ice2k-sysvol-export']
        def limit():
            bound = core.MAX_BYTES + core.MAX_MANIFEST + 16*1024*1024
            resource.setrlimit(resource.RLIMIT_FSIZE, (bound, bound))
        p = subprocess.run(args, stdin=subprocess.DEVNULL, stdout=archive, stderr=errors,
                           timeout=600, preexec_fn=limit)
        errors.seek(0)
        require(p.returncode == 0, 'Die Übertragung über SSH ist fehlgeschlagen: ' + errors.read(4096).decode(errors='replace'))
        archive.seek(0)


def check_manifest(manifest, local, cfg):
    i = manifest['identity']
    require(isinstance(i, dict) and set(i) == set(local) and i['local'] == cfg['host'] and
            i['pdc'] == cfg['host'] == local['pdc'] and i['realm'] == local['realm'] and i['sid'] == local['sid'],
            'Die Quelle gehört zu einer anderen Domäne oder ist nicht mehr der PDC-Emulator.')
    require(i['gpos'] == local['gpos'], 'Die Gruppenrichtlinien im Active Directory sind noch nicht repliziert. Warten Sie ab.')
    core.layout(manifest['entries'], local['realm'])
    require(set(manifest['mapping']) == {f'{kind}:{ident}' for kind, ident in core.identities(manifest['entries'])},
            'Die Zuordnung der Besitzer ist unvollständig.')


def check_transaction():
    require(not read('pending.json'), 'Eine Übernahme wurde unterbrochen. Stellen Sie sie zuerst wieder her.')


def stage_for_sync(cfg, local, folder):
    target = folder / 'tree'
    target.mkdir(mode=0o700)
    with tempfile.TemporaryFile(dir=STATE) as archive:
        fetch(cfg, archive)
        manifest = core.unpack(archive, target, lambda m: check_manifest(m, local, cfg))
    check_gpt(target, manifest['entries'], local)
    return target, localize(target, manifest['entries'], local_ids(manifest['mapping']))


def safe_backup(path):
    p = Path(path)
    require(p.parent == LIVE.parent and p.name.startswith('.ice2k-sysvol-') and p.is_dir() and
            not p.is_symlink() and p.stat().st_uid == 0 and not p.stat().st_mode & 0o077,
            'Die Sicherung ist unerwartet verändert und bleibt erhalten: ' + str(p))
    return p


def synchronize(mode, token=None):
    check_transaction()
    require(not read('source.json', False), 'Dieser Server ist Quelle und kann nicht zugleich empfangen.')
    cfg = read('config.json')
    require(cfg, 'Geben Sie zuerst die Quelle an.')
    local = dc(receiver=True)
    require(cfg['host'] == local['pdc'], 'Der PDC-Emulator hat gewechselt. Geben Sie die neue Quelle an.')
    baseline = read('baseline.json')
    old = core.scan(LIVE)
    if baseline:
        require(core.digest(old) == baseline['digest'], 'SYSVOL wurde auf diesem Server geändert (Konflikt). Es wird nichts überschrieben.')
    if mode == 'auto':
        require(baseline and baseline['source'] == cfg, 'Die erste Übernahme müssen Sie selbst bestätigen.')
    folder = Path(tempfile.mkdtemp(prefix='.ice2k-sysvol-', dir=LIVE.parent))
    kept = False
    try:
        target, new = stage_for_sync(cfg, local, folder)
        delta = core.changes(old, new)
        approval = core.approval(old, new, cfg)
        result = dict(approval=approval, initial=not bool(baseline), source=cfg['host'],
                      counts={k: len(v) for k, v in delta.items()})
        if mode == 'preview':
            result['changes'] = delta  # Never hide paths behind a truncation before approval.
            return result
        if mode == 'apply':
            require(token == approval, 'Inzwischen hat sich etwas geändert. Suchen Sie noch einmal nach Änderungen.')
        else:
            require(not delta['deleted'], 'Auf der Quelle wurde etwas gelöscht. Löschungen müssen Sie selbst bestätigen.')
        require(core.scan(LIVE) == old and dc(receiver=True) == local, 'SYSVOL oder Active Directory haben sich inzwischen geändert.')
        if old == new:
            acl_check()
            write('baseline.json', dict(digest=core.digest(new), source=cfg, backup=baseline.get('backup') if baseline else None,
                                            backup_digest=baseline.get('backup_digest') if baseline else None))
            record('ok', 'SYSVOL ist auf dem neuesten Stand.', counts=result['counts'])
            return result
        # All staged contents and metadata must be durable before committing the swap.
        os.sync()
        write('pending.json', dict(folder=str(folder), old=core.digest(old), new=core.digest(new), source=cfg, time=now(), previous_baseline=baseline))
        kept = True
        try:
            core.exchange(LIVE, target)
        except OSError:
            remove_state('pending.json')
            kept = False
            raise
        sync_dir(LIVE.parent)
        sync_dir(folder)
        try:
            require(core.scan(target) == old, 'SYSVOL wurde beim Übernehmen geändert.')
            require(core.scan(LIVE) == new and dc(receiver=True) == local, 'SYSVOL oder Active Directory haben sich beim Übernehmen geändert.')
            acl_check()
        except Exception as ex:
            # Keep both directory trees if rollback is interrupted or fails.
            core.exchange(LIVE, target)
            sync_dir(LIVE.parent)
            sync_dir(folder)
            remove_state('pending.json')
            # Keep the rejected tree too; administrators may inspect it or recover a concurrent edit.
            raise SyncError('Die Prüfung nach dem Übernehmen ist fehlgeschlagen; der alte Stand ist wiederhergestellt. Der abgelehnte Stand liegt in ' + str(target) + ': ' + str(ex))
        write('baseline.json', dict(digest=core.digest(new), source=cfg, backup=str(folder), backup_digest=core.digest(old)))
        remove_state('pending.json')
        record('ok', 'SYSVOL ist übernommen.', counts=result['counts'], backup=str(target))
        if baseline and baseline.get('backup'):
            # Only remove the previous managed backup, after a new successful transaction.
            try:
                previous = safe_backup(baseline['backup'])
                require(baseline.get('backup_digest') == core.digest(core.scan(previous / 'tree')), 'Die vorige Sicherung wurde verändert.')
                shutil.rmtree(previous)
            except Exception as ex:
                record('ok', 'SYSVOL ist übernommen; die vorige Sicherung bleibt erhalten: ' + str(ex), counts=result['counts'], backup=str(target))
        return result
    finally:
        if not kept:
            shutil.rmtree(folder)


def recover():
    # The only automatic recovery operation is reverting to the exact original tree.
    # Never discard either tree, never guess which tree was authoritative.
    stop_timer()
    pending = read('pending.json')
    require(pending, 'Es wurde keine Übernahme unterbrochen.')
    folder = safe_backup(pending['folder'])
    tree = folder / 'tree'
    live_digest, other_digest = core.digest(core.scan(LIVE)), core.digest(core.scan(tree))
    require((live_digest, other_digest) in ((pending['old'], pending['new']), (pending['new'], pending['old'])),
            'Seit der Unterbrechung wurde etwas geändert. Die Wiederherstellung geht nur von Hand.')
    if live_digest == pending['new']:
        core.exchange(LIVE, tree)
        sync_dir(LIVE.parent)
        sync_dir(folder)
    if pending['previous_baseline'] is None:
        remove_state('baseline.json')
    else:
        write('baseline.json', pending['previous_baseline'])
    remove_state('pending.json')
    record('recovered', 'Der alte Stand ist wiederhergestellt. Der Zeitplan bleibt ausgeschaltet.', backup=str(tree))
    return {'recovered': True, 'retained': str(tree)}


def status():
    result = dict(source_enabled=read('source.json', False), config=read('config.json'),
                  baseline=read('baseline.json'), pending=read('pending.json'), last=read('status.json'),
                  timer=timer_active(), timer_running=run(['systemctl', 'is-active', TIMER], check=False).returncode == 0, partners=partners(), public_key=ensure_key())
    hostkey = Path('/etc/ssh/ssh_host_ed25519_key.pub')
    result['host_key'] = key_value(hostkey.read_text()) if hostkey.is_file() else ''
    try:
        result['dc'] = dc()
    except Exception as ex:
        result['dc_error'] = str(ex)
    return result


def enable_timer():
    check_transaction()
    local = dc(receiver=True)
    cfg, baseline = read('config.json'), read('baseline.json')
    require(cfg and baseline and cfg == baseline['source'] and cfg['host'] == local['pdc'] and
            not read('source.json', False) and core.digest(core.scan(LIVE)) == baseline['digest'],
            'Übernehmen Sie zuerst die Änderungen. Danach lässt sich der Zeitplan einschalten.')
    acl_check()
    run(['systemctl', 'enable', '--now', TIMER])
    return {'timer': True}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=['status','source-enable','source-disable','authorize','revoke','configure',
                                           'preview','apply','auto','enable','disable','recover','export'])
    parser.add_argument('values', nargs='*')
    a = parser.parse_args()
    lengths = {'configure': 2, 'authorize': 2, 'revoke': 1, 'apply': 1}
    require(len(a.values) == lengths.get(a.action, 0), 'Die Zahl der Angaben stimmt nicht.')
    require(os.geteuid() == 0, 'Dafür sind Root-Rechte nötig.')
    secure_dir(STATE)
    with open(STATE / 'lock', 'a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        try:
            if a.action == 'export':
                export()
                return
            if a.action == 'status': result = status()
            elif a.action in ('source-enable','source-disable'): result = source_mode(a.action == 'source-enable')
            elif a.action == 'authorize': result = authorize(*a.values)
            elif a.action == 'revoke': result = authorize(a.values[0])
            elif a.action == 'configure': result = configure(*a.values)
            elif a.action in ('preview','apply','auto'): result = synchronize(a.action, *a.values)
            elif a.action == 'enable': result = enable_timer()
            elif a.action == 'recover': result = recover()
            elif a.action == 'disable': stop_timer(); result = {'timer': False}
            print(json.dumps(result, ensure_ascii=False))
        except Exception as ex:
            if a.action in ('preview','apply','auto'):
                record('blocked' if isinstance(ex, SyncError) else 'error', str(ex))
            raise


if __name__ == '__main__':
    try:
        main()
    except Exception as ex:
        print(str(ex), file=sys.stderr)
        sys.exit(1)
