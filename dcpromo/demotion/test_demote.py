import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch, call
import json

import demote as d

LOCAL = dict(host='dc2.example.test',guid='2',dn='CN=NTDS Settings,CN=DC2',gc=True,ncs=['dc=test','cn=config'])
PEER = dict(host='dc1.example.test',guid='1',dn='CN=NTDS Settings,CN=DC1',gc=True,ncs=['dc=test','cn=config'])
ROLES = {'domain':PEER['dn'].casefold()}
NCS = ['dc=test','cn=config']


class Topology(unittest.TestCase):
    def check(self, local=LOCAL, peer=PEER, local_view_peer=PEER, peer_view_local=LOCAL,
              roles=ROLES, remote_roles=ROLES, partitions=NCS):
        return d.validate_topology(local,peer,local_view_peer,peer_view_local,roles,remote_roles,partitions)

    def test_normal(self): self.check()

    def test_self(self):
        with self.assertRaises(d.DemotionError): self.check(peer=LOCAL,local_view_peer=LOCAL)

    def test_metadata_mismatch(self):
        with self.assertRaises(d.DemotionError): self.check(peer_view_local={**LOCAL,'guid':'other'})

    def test_lacks_gc(self):
        peer={**PEER,'gc':False}
        with self.assertRaises(d.DemotionError): self.check(peer=peer,local_view_peer=peer)

    def test_holds_fsmo(self):
        roles={'domain':LOCAL['dn'].casefold()}
        with self.assertRaises(d.DemotionError): self.check(roles=roles,remote_roles=roles)

    def test_fsmo_views_inconsistent(self):
        with self.assertRaises(d.DemotionError): self.check(remote_roles={'domain':'different'})

    def test_no_writable_dns_partition(self):
        with self.assertRaises(d.DemotionError): self.check(partitions=NCS+['dc=dns'])

    def test_argument_planning(self):
        args=d.demote_args('dc1.example.test','admin@example.test','/run/a')
        self.assertEqual(args[:4],['samba-tool','domain','demote','--server=dc1.example.test'])
        self.assertIn('--use-kerberos=required',args)
        self.assertIn('--option=client ldap sasl wrapping=seal',args)
        self.assertNotIn('--remove-other-dead-server',' '.join(args))
        self.assertNotIn('-H',args)
        self.assertIn('/run/a',args)
        self.assertEqual(d.repl_args('dc1.example.test','dc2.example.test','DC=DomainDnsZones,DC=example,DC=test','admin@example.test','/run/a')[3:6],
                         ['dc1.example.test','dc2.example.test','DC=DomainDnsZones,DC=example,DC=test'])
        with self.assertRaises(d.DemotionError): d.demote_args('--bad','a','/run/a')

    def test_domain_user(self):
        self.assertEqual(d.user_name('Administrator','example.test','EXAMPLE'),'Administrator@example.test')
        self.assertEqual(d.user_name('EXAMPLE\\Admin','example.test','EXAMPLE'),'Admin@example.test')
        for bad in ['bad@other.test','other\\admin','-foo','foo%secret','evil\nuser','a@b@c']:
            with self.subTest(bad=bad), self.assertRaises(d.DemotionError): d.user_name(bad,'example.test','EXAMPLE')

    def test_bind_preserves_other_zones_and_options(self):
        a=b'// user zone\\nzone "example.net" { type primary; file "db.external"; };\\n'.replace(b'\\n',b'\n')
        b=b'options {\n  dnssec-validation auto;\n  minimal-responses yes;\n};\n'
        ca=a+b'include "/var/lib/samba/bind-dns/named.conf";\n'
        cb=b.replace(b'};',b'  tkey-gssapi-keytab "/var/lib/samba/bind-dns/dns.keytab";\n};')
        self.assertEqual(d.bind_candidates(ca,cb),(a,b))
        with self.assertRaises(d.DemotionError): d.bind_candidates(a,cb)
        with self.assertRaises(d.DemotionError): d.bind_candidates(ca+ca,cb)
        with self.assertRaises(d.DemotionError): d.bind_candidates(ca+b'include "/var/lib/samba/private/other";\n',cb)

    def test_auth_file(self):
        with tempfile.TemporaryDirectory() as t:
            p=Path(t)/'auth';p.write_text('password = example-pw\n');p.chmod(0o600)
            self.assertEqual(d.read_auth(p),'example-pw')
            p.chmod(0o644)
            with self.assertRaises(d.DemotionError): d.read_auth(p)
            p.chmod(0o600);link=Path(t)/'link';link.symlink_to(p)
            with self.assertRaises(OSError): d.read_auth(link)


class Execution(unittest.TestCase):
    def setUp(self):
        tmp=tempfile.TemporaryDirectory();self.addCleanup(tmp.cleanup)
        self.marker=Path(tmp.name)/'marker'
        self.samba=Path(tmp.name)
        self.plan={'ad':{'local':LOCAL,'peer':PEER,'ncs':NCS,'user':'a@example.test'},'infra':{'files':{},'bind_unit':'named.service'}}
        self.order=[]
        def mk(name,result=None):
            def func(*args,**kwargs): self.order.append(name);return result
            return func
        for attribute,value in [('MARKER',self.marker),('SAMBA',self.samba)]:
            p=patch.object(d,attribute,value);p.start();self.addCleanup(p.stop)
        self.mock_text=patch.object(d,'text',side_effect=mk('command','OK')).start()
        self.addCleanup(patch.stopall)
        self.preflight=patch.object(d,'preflight',side_effect=mk('preflight',self.plan)).start()
        self.guard=patch.object(d,'guards',side_effect=mk('guard')).start()
        self.stop=patch.object(d,'stop_services',side_effect=mk('stop')).start()
        self.verify=patch.object(d,'verify_post',side_effect=mk('verify')).start()
        self.restore=patch.object(d,'restore_local',side_effect=mk('restore')).start()
        self.reload=patch.object(d,'run',side_effect=mk('reload')).start()
        patch.object(d.signal,'alarm').start()
        patch.object(d,'say').start()

    def go(self,attest=True,host='dc2.example.test'):
        d.execute(self.plan,PEER['host'],'a','secret','/run/auth',host,attest)

    def test_success(self):
        self.go()
        self.assertEqual(self.order,['command','command','preflight','guard','command','stop','verify','restore','reload'])
        self.assertEqual(json.loads((self.marker/'state.json').read_text())['phase'],'complete')
        self.assertFalse((self.marker/'pending').exists())
        self.assertIn('demote',self.mock_text.call_args.args[0])

    def test_attestation_before_mutation(self):
        for attest,host in [(False,LOCAL['host']),(True,PEER['host'])]:
            with self.assertRaises(d.DemotionError): self.go(attest,host)
        self.assertFalse(self.marker.exists());self.assertEqual(self.order,[])

    def test_replication_failure_before_marker(self):
        self.mock_text.side_effect=d.DemotionError('replication error')
        with self.assertRaises(d.DemotionError): self.go()
        self.assertFalse(self.marker.exists());self.stop.assert_not_called()

    def test_recheck_topology_change(self):
        self.preflight.side_effect=None;self.preflight.return_value={'changed':True}
        with self.assertRaises(d.DemotionError): self.go()
        self.assertFalse(self.marker.exists());self.guard.assert_not_called()

    def test_demote_failure_retains_marker_stops_services(self):
        self.mock_text.side_effect=['replicated','replicated',d.DemotionError('partial mutation')]
        with self.assertRaises(d.DemotionError): self.go()
        self.stop.assert_called_once();self.verify.assert_not_called();self.restore.assert_not_called()
        self.assertTrue((self.marker/'pending').exists())
        self.assertEqual(json.loads((self.marker/'state.json').read_text())['phase'],'demote_started')

    def test_partner_verify_failure_no_local_reconfigure(self):
        self.verify.side_effect=d.DemotionError('NTDS object still exists')
        with self.assertRaises(d.DemotionError): self.go()
        self.stop.assert_called_once();self.restore.assert_not_called()
        self.assertTrue((self.marker/'pending').exists())
        self.assertEqual(json.loads((self.marker/'state.json').read_text())['phase'],'remote_command_ok')

    def test_restore_failure_retains_offline_marker(self):
        self.restore.side_effect=d.DemotionError('changed config')
        with self.assertRaises(d.DemotionError): self.go()
        self.assertTrue((self.marker/'pending').exists())
        self.assertEqual(json.loads((self.marker/'state.json').read_text())['phase'],'remote_verified')

    def test_guard_failure_never_demotes(self):
        self.guard.side_effect=d.DemotionError('guard failed')
        with self.assertRaises(d.DemotionError): self.go()
        self.assertTrue((self.marker/'pending').exists())
        self.assertEqual(self.mock_text.call_count,2);self.stop.assert_not_called()
        self.assertEqual(json.loads((self.marker/'state.json').read_text())['phase'],'prepared')


if __name__=='__main__': unittest.main()
