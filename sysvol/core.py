"""Strict filesystem-only SYSVOL transport. No archive extractall, shell or AD writes."""
import base64
import ctypes
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import stat
import struct
import zipfile

MAX_BYTES = 512 * 1024 * 1024
MAX_ENTRIES = 20000
MAX_MANIFEST = 32 * 1024 * 1024
MAX_XATTR = 65536


class SyncError(RuntimeError):
    pass


def require(ok, message):
    if not ok:
        raise SyncError(message)


def canonical(value):
    return json.dumps(value, sort_keys=True, ensure_ascii=True, separators=(',', ':')).encode()


def digest(value):
    return hashlib.sha256(canonical(value)).hexdigest()


def b64(value):
    return base64.b64encode(value).decode('ascii')


def unb64(value):
    return base64.b64decode(value, validate=True)


def hash_file(path):
    with os.fdopen(os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK), 'rb') as f:
        require(stat.S_ISREG(os.fstat(f.fileno()).st_mode), 'Keine gewöhnliche Datei')
        return hashlib.file_digest(f, 'sha256').hexdigest()


def scan(root):
    root = Path(root)
    device = root.lstat().st_dev
    # mountinfo also detects same-device bind mounts, unlike st_dev alone.
    mounts = set()
    for line in Path('/proc/self/mountinfo').read_text().splitlines():
        mount = re.sub(r'\\([0-7]{3})', lambda m: chr(int(m.group(1), 8)), line.split()[4])
        mounts.add(mount)
    result, total = {}, 0

    def visit(path, name):
        nonlocal total
        st = path.lstat()
        require(st.st_dev == device and str(path.absolute()) not in mounts, 'In SYSVOL ist ein anderes Dateisystem eingehängt: ' + name)
        directory = stat.S_ISDIR(st.st_mode)
        require(directory or (stat.S_ISREG(st.st_mode) and st.st_nlink == 1),
                'Unsupported symlink, hardlink or special file: ' + name)
        require(not st.st_mode & (stat.S_ISUID | (0 if directory else stat.S_ISGID | stat.S_ISVTX)),
                'Unsupported special mode: ' + name)
        entry = dict(kind='dir' if directory else 'file', uid=st.st_uid, gid=st.st_gid,
                     mode=stat.S_IMODE(st.st_mode), mtime=st.st_mtime_ns,
                     xattrs={k: b64(os.getxattr(path, k, follow_symlinks=False))
                             for k in sorted(os.listxattr(path, follow_symlinks=False))})
        if not directory:
            total += st.st_size
            require(total <= MAX_BYTES, 'SYSVOL ist größer als 512 MB.')
            entry.update(size=st.st_size, sha256=hash_file(path))
        result[name] = entry
        require(len(result) <= MAX_ENTRIES, 'SYSVOL enthält zu viele Dateien.')
        if directory:
            for child in sorted(path.iterdir()):
                visit(child, child.name if name == '.' else name + '/' + child.name)
        after = path.lstat()
        require((st.st_ino, st.st_mode, st.st_uid, st.st_gid, st.st_size, st.st_mtime_ns, st.st_ctime_ns) ==
                (after.st_ino, after.st_mode, after.st_uid, after.st_gid, after.st_size, after.st_mtime_ns, after.st_ctime_ns),
                'SYSVOL changed while reading: ' + name)
    visit(root, '.')
    validate_entries(result)
    return result


def validate_entries(entries):
    require(isinstance(entries, dict) and 1 <= len(entries) <= MAX_ENTRIES, 'Invalid entry count')
    folded, total = set(), 0
    for name, e in entries.items():
        require(isinstance(name, str) and len(name) <= 4096 and '\\' not in name and
                not any(ord(c) < 32 or ord(c) == 127 for c in name), 'Invalid SYSVOL path')
        path = PurePosixPath(name)
        require(name == '.' or (not path.is_absolute() and str(path) == name and
                                 all(p not in ('.', '..') for p in path.parts)), 'Unsafe SYSVOL path')
        require(name.casefold() not in folded, 'Zwei Namen unterscheiden sich nur in Groß- und Kleinschreibung: ' + name)
        folded.add(name.casefold())
        require(isinstance(e, dict) and e.get('kind') in ('dir', 'file'), 'Invalid entry')
        keys = {'kind', 'uid', 'gid', 'mode', 'mtime', 'xattrs'}
        require(set(e) == keys | ({'size', 'sha256'} if e['kind'] == 'file' else set()), 'Invalid entry fields')
        for k, limit in [('uid', 2**32-2), ('gid', 2**32-2), ('mode', 0o3777 if e['kind'] == 'dir' else 0o777), ('mtime', 2**63-1)]:
            require(type(e[k]) is int and 0 <= e[k] <= limit, 'Invalid metadata: ' + k)
        require(isinstance(e['xattrs'], dict), 'Invalid extended attributes')
        for k, v in e['xattrs'].items():
            # Linux xattrs relevant to Samba; do not install file capabilities or other privileged attrs.
            require(k.startswith('user.') or k in ('security.NTACL', 'security.selinux',
                    'system.posix_acl_access', 'system.posix_acl_default'), 'Unsupported xattr: ' + k)
            require(len(k) <= 255 and isinstance(v, str) and len(v) <= 4*((MAX_XATTR+2)//3)
                    and len(unb64(v)) <= MAX_XATTR, 'Invalid xattr value')
        if name != '.':
            require(entries.get(str(path.parent), {}).get('kind') == 'dir', 'Missing parent: ' + name)
        if e['kind'] == 'file':
            require(type(e['size']) is int and 0 <= e['size'] <= MAX_BYTES and
                    isinstance(e['sha256'], str) and re.fullmatch('[a-f0-9]{64}', e['sha256']), 'Invalid file metadata')
            total += e['size']
    require(entries.get('.', {}).get('kind') == 'dir' and total <= MAX_BYTES, 'Invalid root or total size')


def identities(entries):
    """All numeric owners and named Linux ACL entries; compare SID mappings before copying."""
    result = set()
    for e in entries.values():
        result.update((('uid', e['uid']), ('gid', e['gid'])))
        for name in ('system.posix_acl_access', 'system.posix_acl_default'):
            if name not in e['xattrs']:
                continue
            raw = unb64(e['xattrs'][name])
            require(len(raw) >= 4 and (len(raw)-4) % 8 == 0 and struct.unpack_from('<I', raw)[0] == 2, 'Invalid POSIX ACL')
            for tag, perm, ident in struct.iter_unpack('<HHI', raw[4:]):
                require(tag in (1, 2, 4, 8, 16, 32) and 0 <= perm <= 7, 'Invalid POSIX ACL entry')
                if tag in (2, 8):
                    result.add(('uid' if tag == 2 else 'gid', ident))
    return sorted(result)


def translate_acl(value, ids):
    """Replace the numeric IDs in one base64 POSIX ACL xattr. ids: (kind, id) -> local id."""
    raw = unb64(value)
    require(len(raw) >= 4 and (len(raw)-4) % 8 == 0 and struct.unpack_from('<I', raw)[0] == 2, 'Invalid POSIX ACL')
    named = {2: 'uid', 8: 'gid'}
    rows = [(tag, perm, ids[named[tag], i] if tag in named else i) for tag, perm, i in struct.iter_unpack('<HHI', raw[4:])]
    used = [(tag, i) for tag, perm, i in rows if tag in named]
    require(len(used) == len(set(used)), 'Verschiedene Konten der Quelle haben hier dieselbe ID.')
    return b64(raw[:4] + b''.join(struct.pack('<HHI', *row) for row in sorted(rows, key=lambda x: (x[0], x[2]))))


def layout(entries, realm):
    names = {p.casefold(): e for p, e in entries.items()}
    for p in (realm, realm + '/policies', realm + '/scripts'):
        require(names.get(p.casefold(), {}).get('kind') == 'dir', 'In SYSVOL fehlt der Ordner ' + p)


def pack(root, output, entries, identity, mapping):
    manifest = dict(version=1, identity=identity, mapping=mapping, entries=entries)
    data = canonical(manifest)
    require(len(data) <= MAX_MANIFEST, 'Das Inhaltsverzeichnis ist zu groß.')
    with zipfile.ZipFile(output, 'w', compression=zipfile.ZIP_STORED) as z:
        z.writestr('manifest.json', data)
        for i, (name, e) in enumerate(sorted(entries.items())):
            if e['kind'] == 'file':
                with os.fdopen(os.open(Path(root) / name, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK), 'rb') as src, z.open('files/' + str(i), 'w') as dest:
                    require(stat.S_ISREG(os.fstat(src.fileno()).st_mode), 'Source is not a regular file')
                    remaining = e['size']
                    while remaining:
                        chunk = src.read(min(remaining, 1024*1024))
                        require(chunk, 'Eine Datei wurde während der Übertragung geändert.')
                        dest.write(chunk)
                        remaining -= len(chunk)
                    require(not src.read(1), 'Eine Datei wurde während der Übertragung geändert.')
    require(scan(root) == entries, 'SYSVOL wurde während der Übertragung geändert. Versuchen Sie es später noch einmal.')


def unpack(archive, root, validate_identity):
    """Extract only regular files to a private, empty directory after validating manifest."""
    root = Path(root)
    require(root.is_dir() and not any(root.iterdir()), 'Staging directory not empty')
    with zipfile.ZipFile(archive) as z:
        names = z.namelist()
        require(len(names) <= MAX_ENTRIES+1 and len(names) == len(set(names)) and 'manifest.json' in names,
                'Invalid archive members')
        info = z.getinfo('manifest.json')
        require(info.file_size <= MAX_MANIFEST and info.compress_type == zipfile.ZIP_STORED, 'Invalid manifest size/type')
        manifest = json.loads(z.read(info))
        require(isinstance(manifest, dict) and set(manifest) == {'version', 'identity', 'mapping', 'entries'}
                and manifest['version'] == 1, 'Unknown SYSVOL protocol')
        entries = manifest['entries']
        validate_entries(entries)
        validate_identity(manifest)
        files = {f'files/{i}': (name, e) for i, (name, e) in enumerate(sorted(entries.items())) if e['kind'] == 'file'}
        require(set(names) == set(files) | {'manifest.json'}, 'Unexpected archive contents')
        for name, e in sorted(entries.items(), key=lambda t: (0 if t[0] == '.' else t[0].count('/')+1, t[0])):
            if name != '.' and e['kind'] == 'dir':
                (root / name).mkdir(mode=0o700)
        for member, (name, e) in files.items():
            info = z.getinfo(member)
            require(info.compress_type == zipfile.ZIP_STORED and info.file_size == e['size'], 'Unexpected file size/type')
            with z.open(info) as src, open(root / name, 'xb') as dest:
                shutil.copyfileobj(src, dest, length=1024*1024)
            require(hash_file(root / name) == e['sha256'], 'Die Prüfsumme stimmt nicht: ' + name)
        # Apply dirs from bottom up, preserve exact xattrs including POSIX ACLs and Samba NTACL.
        for name, e in sorted(entries.items(), key=lambda t: (0 if t[0] == '.' else t[0].count('/')+1, t[0]), reverse=True):
            path = root / name
            os.chown(path, e['uid'], e['gid'], follow_symlinks=False)
            os.chmod(path, e['mode'], follow_symlinks=False)
            for attr in os.listxattr(path, follow_symlinks=False):
                if attr not in e['xattrs']:
                    os.removexattr(path, attr, follow_symlinks=False)
            for attr, value in e['xattrs'].items():
                os.setxattr(path, attr, unb64(value), follow_symlinks=False)
            os.utime(path, ns=(e['mtime'], e['mtime']), follow_symlinks=False)
        require(scan(root) == entries, 'Das Dateisystem kann die Berechtigungen nicht genau speichern.')
    return manifest


def changes(old, new):
    return dict(added=sorted(new.keys()-old.keys()), deleted=sorted(old.keys()-new.keys()),
                modified=sorted(p for p in old.keys() & new.keys() if old[p] != new[p]))


def approval(old, new, source):
    return digest([digest(old), digest(new), source])


def exchange(a, b):
    """Linux atomic directory swap. Never fall back to a non-atomic destructive copy."""
    libc = ctypes.CDLL(None, use_errno=True)
    try:
        fn = libc.renameat2
    except AttributeError as ex:
        raise SyncError('Das Dateisystem unterstützt den Austausch der Ordner nicht (renameat2).') from ex
    fn.argtypes = [ctypes.c_int, ctypes.c_char_p, ctypes.c_int, ctypes.c_char_p, ctypes.c_uint]
    fn.restype = ctypes.c_int
    if fn(-100, os.fsencode(a), -100, os.fsencode(b), 2) != 0:
        err = ctypes.get_errno()
        raise OSError(err, os.strerror(err))
