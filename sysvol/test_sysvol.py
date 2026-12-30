import io
import json
import os
from pathlib import Path
import shutil
import struct
import tempfile
import unittest
from unittest.mock import patch
import zipfile

import core
import ctl

REALM = 'example.test'
GUID = '{12345678-1234-1234-1234-123456789abc}'
IDENT = dict(realm=REALM, local='dc2.example.test', pdc='dc1.example.test', sid='S-1-5-21-1-2-3', gpos={GUID: 1})
CFG = dict(host=IDENT['pdc'], key='test')


def tree(root):
    p = root / REALM
    (p / 'scripts').mkdir(parents=True)
    (p / 'Policies' / GUID).mkdir(parents=True)
    (p / 'Policies' / GUID / 'GPT.INI').write_text('[General]\nVersion=1\n')
    (p / 'scripts' / 'logon.cmd').write_text('echo hi\n')
    os.setxattr(p / 'scripts' / 'logon.cmd', 'user.NTACL', b'\x00\x01test\xff')


class TreeTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.a, self.b = self.root / 'a', self.root / 'b'
        self.a.mkdir(); self.b.mkdir(); tree(self.a)

    def tearDown(self): self.tmp.cleanup()

    def pack(self):
        archive = io.BytesIO()
        entries = core.scan(self.a)
        core.pack(self.a, archive, entries, IDENT, {})
        return archive, entries

    def test_roundtrip_binary_xattr_file_and_mode(self):
        archive, entries = self.pack()
        res = core.unpack(archive, self.b, lambda m: None)
        self.assertEqual(res['entries'], entries)
        self.assertEqual(core.scan(self.b), entries)
        self.assertEqual(os.getxattr(self.b / REALM / 'scripts/logon.cmd', 'user.NTACL'), b'\x00\x01test\xff')

    def test_symlink_rejected(self):
        (self.a / 'evil').symlink_to('/etc/passwd')
        with self.assertRaises(core.SyncError): core.scan(self.a)

    def test_hardlink_rejected(self):
        os.link(self.a / REALM / 'scripts/logon.cmd', self.a / 'duplicate')
        with self.assertRaises(core.SyncError): core.scan(self.a)

    def test_traversal_and_case_collision(self):
        entries = core.scan(self.a)
        file = entries[REALM + '/scripts/logon.cmd']
        for path in ('../escape', '/etc/test', REALM + '/scripts/LOGON.CMD', 'bad\\name', REALM + '//file'):
            with self.subTest(path=path), self.assertRaises(core.SyncError): core.validate_entries({**entries, path: file})

    def test_unsupported_privileged_attributes(self):
        entries = core.scan(self.a)
        entries['.']['xattrs']['security.capability'] = 'AAAA'
        with self.assertRaises(core.SyncError): core.validate_entries(entries)

    def test_zip_extra_member_rejected(self):
        archive, entries = self.pack()
        with zipfile.ZipFile(archive, 'a') as z: z.writestr('../evil', b'x')
        with self.assertRaises(core.SyncError): core.unpack(archive, self.b, lambda _: None)

    def test_wrong_hash_rejected(self):
        archive, entries = self.pack()
        broken = io.BytesIO()
        with zipfile.ZipFile(archive) as src, zipfile.ZipFile(broken,'w') as dst:
            for name in src.namelist():
                value = src.read(name)
                if name.startswith('files/') and value: value = b'x'*len(value)
                dst.writestr(name, value)
        with self.assertRaises(core.SyncError): core.unpack(broken, self.b, lambda _: None)

    def test_source_change_after_snapshot_rejected(self):
        entries = core.scan(self.a)
        (self.a / REALM / 'scripts/logon.cmd').write_text('changed')
        with self.assertRaises(core.SyncError): core.pack(self.a, io.BytesIO(), entries, IDENT, {})

    def test_gpt_versions(self):
        ctl.check_gpt(self.a, core.scan(self.a), IDENT)
        with self.assertRaises(core.SyncError): ctl.check_gpt(self.a, core.scan(self.a), {**IDENT, 'gpos': {GUID: 2}})

    def test_identity_acl_named_id(self):
        entries = core.scan(self.a)
        entries['.']['xattrs']['system.posix_acl_access'] = core.b64(struct.pack('<IHHIHHI', 2, 2, 7, 3000010, 8, 5, 3000011))
        ids = core.identities(entries)
        self.assertIn(('uid', 3000010), ids); self.assertIn(('gid', 3000011), ids)

    def test_exchange(self):
        (self.b/'other').write_text('old')
        core.exchange(self.a,self.b)
        self.assertTrue((self.a/'other').exists()); self.assertTrue((self.b / REALM).exists())

    def test_source_identity_mismatches(self):
        m = dict(identity={**IDENT,'local':IDENT['pdc']}, mapping={}, entries=core.scan(self.a))
        m['mapping'] = {f'{k}:{i}':'root' for k, i in core.identities(m['entries'])}
        ctl.check_manifest(m, IDENT, CFG)
        for change in ({'sid':'S-1-2'}, {'gpos':{GUID:2}}, {'pdc':'dc3.example.test'}):
            with self.subTest(change=change), self.assertRaises(core.SyncError):
                ctl.check_manifest({**m,'identity':{**m['identity'], **change}},IDENT,CFG)
        with self.assertRaises(core.SyncError):  # every ID needs its SID
            ctl.check_manifest({**m,'mapping':{}}, IDENT, CFG)

    def test_translate_acl(self):
        acl = lambda *rows: core.b64(struct.pack('<I',2)+b''.join(struct.pack('<HHI',*r) for r in rows))
        none = 0xffffffff
        ids = {('uid',30):70, ('uid',31):60, ('gid',30):70}
        self.assertEqual(core.translate_acl(acl((1,7,none),(2,5,30),(2,7,31),(4,5,none),(8,5,30),(16,7,none),(32,0,none)), ids),
                         acl((1,7,none),(2,7,60),(2,5,70),(4,5,none),(8,5,70),(16,7,none),(32,0,none)))
        with self.assertRaises(core.SyncError): core.translate_acl(acl((2,5,30),(2,7,31)), {('uid',30):7,('uid',31):7})
        with self.assertRaises(KeyError): core.translate_acl(acl((2,5,99),), ids)

    def test_local_ids(self):
        table = {'--sid-to-uid S-1-5-18':'3000007','--uid-to-sid 3000007':'S-1-5-18'}
        with patch.object(ctl,'run',side_effect=lambda a, **k: table[' '.join(a[1:])]):
            self.assertEqual(ctl.local_ids({'uid:0':'root','uid:3000002':'S-1-5-18'}), {('uid',0):0,('uid',3000002):3000007})
            table['--uid-to-sid 3000007'] = 'S-1-5-11'
            with self.assertRaises(core.SyncError): ctl.local_ids({'uid:3000002':'S-1-5-18'})
        for bad in ({}, {'uid:5':'root'}, {'uid:0':'S-1-5-18'}, {'uid:5':'S-1-22-1-5'}, {'x:5':'S-1-5-18'}):
            with self.subTest(bad=bad), self.assertRaises(core.SyncError): ctl.local_ids(bad)


class TransactionTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(); self.addCleanup(self.tmp.cleanup)
        root = Path(self.tmp.name)
        self.live = root / 'sysvol'; self.live.mkdir(); tree(self.live)
        self.state = root/'state'; self.state.mkdir()
        self.source = root/'source'; shutil.copytree(self.live,self.source,copy_function=shutil.copy2)
        # copytree preserves user xattrs and mtime; create an updated source.
        (self.source / REALM / 'scripts' / 'logon.cmd').write_text('echo new\n')
        def stage(cfg, local, folder):
            target = folder/'tree'; shutil.copytree(self.source,target,copy_function=shutil.copy2)
            return target, core.scan(target)
        self.acl = patch.object(ctl,'acl_check'); self.acl_mock=self.acl.start(); self.addCleanup(self.acl.stop)
        for name, value in [('LIVE', self.live), ('STATE', self.state)]:
            p=patch.object(ctl,name,value); p.start(); self.addCleanup(p.stop)
        for p in (patch.object(ctl,'dc',return_value=IDENT), patch.object(ctl,'stage_for_sync',side_effect=stage), patch.object(os,'sync')):
            p.start(); self.addCleanup(p.stop)
        ctl.write('config.json',CFG)

    def test_initial_preview_only_and_approved_swap(self):
        original=core.scan(self.live)
        with self.assertRaises(core.SyncError): ctl.synchronize('auto')
        preview=ctl.synchronize('preview')
        self.assertEqual(core.scan(self.live),original)
        with self.assertRaises(core.SyncError): ctl.synchronize('apply','invalid')
        ctl.synchronize('apply',preview['approval'])
        self.assertEqual(core.scan(self.live),core.scan(self.source))
        backup=Path(ctl.read('baseline.json')['backup'])/'tree'
        self.assertEqual(core.scan(backup),original)
        self.assertIsNone(ctl.read('pending.json'))

    def test_conflict_blocks_and_automatic_deletion_needs_approval(self):
        ctl.synchronize('apply',ctl.synchronize('preview')['approval'])
        file = self.source / REALM / 'scripts/logon.cmd'; file.unlink()
        with self.assertRaisesRegex(core.SyncError,'Löschungen'): ctl.synchronize('auto')
        self.assertTrue((self.live/REALM/'scripts/logon.cmd').exists())
        (self.live / REALM / 'scripts/logon.cmd').write_text('local edit')
        with self.assertRaisesRegex(core.SyncError,'Konflikt'): ctl.synchronize('preview')

    def test_acl_error_rolls_back(self):
        original=core.scan(self.live)
        token=ctl.synchronize('preview')['approval']
        self.acl_mock.side_effect=core.SyncError('ACL mismatch')
        with self.assertRaisesRegex(core.SyncError,'wiederhergestellt'): ctl.synchronize('apply',token)
        self.assertEqual(core.scan(self.live),original)
        self.assertIsNone(ctl.read('pending.json'))
        self.assertIsNone(ctl.read('baseline.json'))

    def test_pending_blocks(self):
        ctl.write('pending.json',{'folder':'recovery'})
        with self.assertRaisesRegex(core.SyncError,'unterbrochen'): ctl.synchronize('preview')

    def test_interrupted_swap_recovery(self):
        old = core.scan(self.live)
        folder = self.live.parent / '.ice2k-sysvol-recovery'; folder.mkdir()
        target = folder / 'tree'; shutil.copytree(self.source, target, copy_function=shutil.copy2)
        new = core.scan(target)
        ctl.write('pending.json',{'folder':str(folder),'old':core.digest(old),'new':core.digest(new),'previous_baseline':None})
        core.exchange(self.live,target)
        with patch.object(ctl,'stop_timer'), patch.object(ctl,'safe_backup',return_value=folder):
            ctl.recover()
        self.assertEqual(core.scan(self.live),old)
        self.assertEqual(core.scan(target),new)
        self.assertIsNone(ctl.read('pending.json'))

    def test_interrupted_swap_changed_tree_blocks(self):
        old=core.scan(self.live)
        folder=self.live.parent/'.ice2k-sysvol-recovery'; folder.mkdir()
        target=folder/'tree'; shutil.copytree(self.source,target,copy_function=shutil.copy2)
        ctl.write('pending.json',{'folder':str(folder),'old':core.digest(old),'new':core.digest(core.scan(target)),'previous_baseline':None})
        (target/REALM/'scripts/logon.cmd').write_text('unexpected change')
        with patch.object(ctl,'stop_timer'), patch.object(ctl,'safe_backup',return_value=folder), self.assertRaises(core.SyncError): ctl.recover()
        self.assertEqual(core.scan(self.live),old)
        self.assertTrue(ctl.read('pending.json'))

    def test_preview_stale_source(self):
        token=ctl.synchronize('preview')['approval']
        (self.source/REALM/'scripts/logon.cmd').write_text('newer')
        with self.assertRaisesRegex(core.SyncError,'noch einmal nach Änderungen'): ctl.synchronize('apply',token)

    def test_valid_key(self):
        raw=b'\x00\x00\x00\x0bssh-ed25519\x00\x00\x00\x20'+bytes(range(32))
        public='ssh-ed25519 '+core.b64(raw)
        self.assertEqual(ctl.key_value(public+' label'),public)
        for key in ('ssh-ed25519 AAAA','ssh-ed25519 '+core.b64(raw)+'\nmalicious', 'ssh-rsa AAAA'):
            with self.assertRaises(core.SyncError): ctl.key_value(key)


if __name__ == '__main__': unittest.main()
