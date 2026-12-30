import copy
import contextlib
import io
import json
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import adlevels as a


def state():
    domain='dc=example,dc=org'
    config='cn=configuration,'+domain
    schema='cn=schema,'+config
    own='cn=ntds settings,cn=dc1,cn=servers,cn=site,cn=sites,'+config
    peer=own.replace('dc1','dc2')
    return dict(domain=domain,config=config,schema_dn=schema,root=domain,own=own,
                host='dc1.example.org',domain_guid='abcd',domain_sid='1234',schema=69,
                dfl=4,ffl=4,mixed=0,domains=[(domain,4)],ncs=[domain,config,schema],
                roles={k:own for k in ('pdc','schema','infrastructure','naming')},
                dcs=[dict(dn=own,host='dc1.example.org',level=7,rodc=False,options=1,uac=8192,
                          guid='00000000-0000-0000-0000-000000000001'),
                     dict(dn=peer,host='dc2.example.org',level=7,rodc=False,options=1,uac=8192,
                          guid='00000000-0000-0000-0000-000000000002')],
                domain_revision=10,forest_revision=15)


class Validation(unittest.TestCase):
    def test_native_commands(self):
        self.assertEqual(a.native_args('schema','2019'),['samba-tool','domain','schemaupgrade','--schema=2019'])
        self.assertEqual(a.native_args('forest-prep','2016')[-2:],['--function-level=2016','--forest-prep'])
        self.assertEqual(a.native_args('domain','2012_R2')[-1],'--domain-level=2012_R2')
        self.assertEqual(a.native_args('forest','2016')[-1],'--forest-level=2016')
        self.assertEqual(a.native_args('dc','2016'),['systemctl','restart','samba-ad-dc'])
        for op,target in [('schema','2025'),('domain','2025'),('schema','--ldf-file=x'),('forest-prep','2008_R2')]:
            with self.assertRaises(a.GuardError): a.native_args(op,target)

    def test_schema_profile_and_no_downgrade(self):
        s=state()
        self.assertEqual(a.validate(s,7,'schema','2019','2025')[-1],'--schema=2019')
        for target,profile in [('2019','2016'),('2012','2025'),('2012_R2','2025')]:
            with self.assertRaises(a.GuardError): a.validate(s,7,'schema',target,profile)

    def test_level_order_and_dc_support(self):
        s=state()
        self.assertEqual(a.validate(s,7,'domain','2012','2012')[-1],'--domain-level=2012')
        with self.assertRaises(a.GuardError): a.validate(s,7,'forest','2012','2025')
        with self.assertRaises(a.GuardError): a.validate(s,7,'domain','2016','2025')  # schema too old
        s['schema']=88
        s['dcs'][1]['level']=6
        with self.assertRaises(a.GuardError): a.validate(s,7,'domain','2016','2025')
        s['dcs'][1]['level']=7
        self.assertEqual(a.validate(s,7,'domain','2016','2025')[-1],'--domain-level=2016')
        s['dfl']=7;s['domains']=[(s['domain'],7)]
        self.assertEqual(a.validate(s,7,'forest','2016','2025')[-1],'--forest-level=2016')

    def test_inconsistent_topology(self):
        for change in (
                lambda s:s['dcs'][1].update(rodc=True),
                lambda s:s['dcs'][1].update(uac=0x04001000),
                lambda s:s['dcs'][1].update(options=2),
                lambda s:s['dcs'][1].update(host=s['host']),
                lambda s:s['dcs'][1].update(guid=s['dcs'][0]['guid']),
                lambda s:s['domains'].append(('dc=other,'+s['domain'],4)),
                lambda s:s['domains'].__setitem__(0,(s['domain'],3)),
                lambda s:s['roles'].update(schema=s['dcs'][1]['dn']),
                lambda s:s.update(mixed=1),
                lambda s:s.update(ffl=0)):
            s=state();change(s)
            with self.assertRaises(a.GuardError): a.validate(s,7,'schema','2019','2025')
        with self.assertRaises(a.GuardError): a.validate(state(),6,'schema','2019','2025')

    def test_dc_local_only(self):
        s=state();s['dcs'][0]['level']=4;s['roles']['schema']=s['dcs'][1]['dn']
        self.assertEqual(a.validate(s,4,'dc','2016','2016'),['systemctl','restart','samba-ad-dc'])
        with self.assertRaises(a.GuardError): a.validate(s,4,'dc','2008_R2','2025')

    def test_dc_config_preserves_other_sections(self):
        original=b'# comment\n[global]\n  realm = EXAMPLE.ORG\n\tad dc functional level = 2008_R2\n[sysvol]\nread only = yes\n'
        out=a.dc_config(original,'2016')
        self.assertEqual(out,original.replace(b'2008_R2',b'2016'))
        self.assertEqual(a.dc_config(b'[global]\nrealm = X\n','2016'),b'[global]\n\tad dc functional level = 2016\nrealm = X\n')
        for bad in (b'[global]\ninclude = /tmp/a\n',b'[global]\n[global]\n',
                    b'[global]\nad dc functional level=2012\nad dc functional level=2016\n',
                    b'[global]\nrealm=X\\\nY\n',b'[global]\n[share]\nad dc functional level=2012\n'):
            with self.assertRaises(a.GuardError): a.dc_config(bad,'2016')

    def test_drs_requires_all_ncs_and_correct_guids(self):
        s=state();a1,a2=s['dcs']
        data={'dsa':{'objectGUID':a1['guid'],'options':1},'repsTo':[],
              'repsFrom':[{'NC dn':nc,'DSA objectGUID':a2['guid'],'is deleted':False,
                          'consecutive failures':0,'last attempt message':'was successful',
                          'last success':'Wed Dec 30 12:00:00 2026'} for nc in s['ncs']]}
        a.drs_health(data,a1,s['dcs'],set(s['ncs']))
        for change in (lambda d:d['repsFrom'].pop(),
                       lambda d:d['repsFrom'][0].update(**{'last success':'NTTIME(0)'}),
                       lambda d:d['repsFrom'][0].update(**{'consecutive failures':1}),
                       lambda d:d['repsFrom'][0].update(**{'is deleted':True}),
                       lambda d:d['dsa'].update(objectGUID=a2['guid'])):
            bad=copy.deepcopy(data);change(bad)
            with self.assertRaises(a.GuardError): a.drs_health(bad,a1,s['dcs'],set(s['ncs']))

    def test_dc_postcondition(self):
        s=state();s['dcs'][0]['level']=4
        after=copy.deepcopy(s);after['dcs'][0]['level']=7
        a.verify_after(s,after,None,'dc','2016')
        after['dcs'][1]['level']=6
        with self.assertRaises(a.GuardError): a.verify_after(s,after,None,'dc','2016')

    def test_fingerprint_and_postcondition(self):
        s=state();n=copy.deepcopy(s);n['schema']=88
        a.verify_after(s,n,None,'schema','2019')
        self.assertNotEqual(a.fingerprint(s,'schema','2019','2025',7),a.fingerprint(n,'schema','2019','2025',7))
        n['ffl']=5
        with self.assertRaises(a.GuardError): a.verify_after(s,n,None,'schema','2019')
        n=copy.deepcopy(s);n['dfl']=5;n['domains']=[(n['domain'],5)]
        a.verify_after(s,n,None,'domain','2012')
        n['domains']=[(n['domain'],4)]
        with self.assertRaises(a.GuardError): a.verify_after(s,n,None,'domain','2012')


class Workflow(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.marker=Path(self.temp.name)/'pending.json'
        self.s=state();self.after=copy.deepcopy(self.s);self.after['schema']=88
        self.cmd=a.native_args('schema','2019')
        self.token=a.fingerprint(self.s,'schema','2019','2025',7)
        for key,val in [('MARKER',self.marker),('LOCK',Path(self.temp.name)/'lock')]:
            patcher=patch.object(a,key,val);patcher.start();self.addCleanup(patcher.stop)
        for key,val in [('inspect',(self.s,7,self.cmd,None,None)),('local_connection',(None,None,None)),('snapshot',self.after)]:
            patcher=patch.object(a,key,return_value=val);patcher.start();self.addCleanup(patcher.stop)
        p=patch.object(a.os,'geteuid',return_value=0);p.start();self.addCleanup(p.stop)
        real_fstat=os.fstat
        def root_fstat(fd):
            st=list(real_fstat(fd));st[4]=0;return os.stat_result(st)
        p=patch.object(a.os,'fstat',side_effect=root_fstat);p.start();self.addCleanup(p.stop)
        self.exec=patch.object(a,'execute',return_value='OK');self.run=self.exec.start();self.addCleanup(self.exec.stop)

    def call(self,action,extra=()):
        with patch.object(a.sys,'argv',['adlevels',action,'--operation=schema','--target=2019','--profile=2025',*extra]),contextlib.redirect_stdout(io.StringIO()) as out:
            a.main()
        return out.getvalue()

    def args(self,token=None):
        return ['--verified-backup','--confirm-host='+self.s['host'],'--expect='+(token or self.token)]

    def test_check_readonly(self):
        out=self.call('check')
        self.assertIn('ICE2K_PLAN='+self.token,out)
        self.run.assert_not_called()
        self.assertFalse(self.marker.exists())

    def test_missing_or_changed_attestation(self):
        with self.assertRaises(a.GuardError): self.call('apply')
        with self.assertRaises(a.GuardError): self.call('apply',self.args('0'*64))
        self.run.assert_not_called();self.assertFalse(self.marker.exists())

    def test_success_and_failure_marker(self):
        self.call('apply',self.args())
        self.run.assert_called_once_with(self.cmd,1800);self.assertFalse(self.marker.exists())
        self.run.side_effect=a.GuardError('native failure')
        with self.assertRaises(a.GuardError): self.call('apply',self.args())
        self.assertTrue(self.marker.exists())
        self.assertEqual(json.loads(self.marker.read_text())['target'],'2019')

    def test_bad_readback_keeps_marker(self):
        self.after['schema']=69
        with self.assertRaises(a.GuardError): self.call('apply',self.args())
        self.assertTrue(self.marker.exists())


if __name__=='__main__':
    unittest.main()
