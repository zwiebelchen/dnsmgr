import json
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch, Mock
import ipamcore as c
from catalog import BY_ID
import rolescore as roles


class KeaTests(unittest.TestCase):
    def test_shared_network_reservations_pools_and_pd(self):
        d={"reservations":[{"duid":"00:01","ip-addresses":["2001:db8:1::a"]}],
           "shared-networks":[{"name":"office","subnet6":[
             {"subnet":"2001:db8:1::/64","id":9,
              "pools":[{"pool":"2001:db8:1::100 - 2001:db8:1::200"}],
              "pd-pools":[{"prefix":"2001:db8:2::","prefix-len":48,"delegated-len":56}],
              "reservations":[{"duid":"00:02","prefixes":["2001:db8:2:100::/56"],"hostname":"router"}]}]}],
           "hosts-database":{"password":"secret"}}
        scopes,rows,warnings=c.extract_config(d,6)
        self.assertEqual(scopes[0]["pd"],[{"prefix":"2001:db8:2::/48","delegated":56}])
        self.assertEqual(scopes[0]["shared"],"office")
        self.assertEqual(rows[1]["address"],"2001:db8:2:100::/56")
        self.assertEqual(rows[1]["identity"],"duid:00:02")
        self.assertNotIn("secret",json.dumps([scopes,rows,warnings]))
        self.assertTrue(warnings)

    def test_disk_parse(self):
        raw=b'{"Dhcp4":{/* comment */"subnet4":[{"subnet":"192.0.2.0/24","id":2,"pools":[{"pool":"192.0.2.0/25"}]}],// x\n"note":"http://x/#y"}}'
        d=c.parse_kea(raw,4)
        self.assertEqual(d["note"],"http://x/#y")
        scopes,rows,warnings=c.extract_config(d,4)
        self.assertEqual(scopes[0]["pools"],[["192.0.2.0","192.0.2.127"]])
        with self.assertRaises(c.Error):c.parse_kea(b'{"Dhcp4":{},"Dhcp4":{}}',4)
        with self.assertRaises(c.Error):c.parse_kea(b'{"Dhcp4":<?include "somefile"?>}',4)

    def test_pages_use_last_not_largest(self):
        first=[{"ip-address":f"10.0.{i//256}.{i%256}","valid-lft":500,"cltt":1000,
                "hw-address":"ab:cd","state":0,"subnet-id":1} for i in range(500)]
        first.reverse()
        reply=Mock(side_effect=[{"result":0,"arguments":{"count":500,"leases":first}},
             {"result":0,"arguments":{"count":1,"leases":[{"ip-address":"10.1.1.1","valid-lft":60,"cltt":1000,"state":1}]}}])
        rows,complete=c.paged_leases(Path("/run/kea/socket"),4,1010,reply)
        self.assertTrue(complete)
        self.assertEqual(len(rows),501)
        self.assertEqual(reply.call_args_list[1].args[2]["from"],first[-1]["ip-address"])
        self.assertEqual(rows[-1]["state"],"declined")

    def test_cursor_repeat_partial_and_pd(self):
        row={"ip-address":"2001:db8:1::","type":"IA_PD","prefix-len":64,"valid-lft":120,
             "cltt":1000,"duid":"00:01","hw-address":"aa:aa","state":0}
        reply=Mock(return_value={"result":0,"arguments":{"count":500,"leases":[row]*500}})
        rows,complete=c.paged_leases(Path("/run/kea/socket"),6,1010,reply)
        self.assertFalse(complete)
        self.assertEqual(rows[0]["address"],"2001:db8:1::/64")
        self.assertEqual(rows[0]["identity"],"duid:00:01")
        self.assertIsNone(c.lease_record(dict(row,**{"valid-lft":0}),6,1000))

    def test_file_fallback_not_live(self):
        raw=json.dumps({"Dhcp4":{"subnet4":[]}}).encode()
        with patch.object(c,"read_regular",return_value=raw),patch.object(c,"control_path",side_effect=c.Error("none")),patch.object(c,"history_leases",return_value=[]):
            f=c.collect_family(4,1000)
        self.assertEqual((f["config"],f["leases"]),("file","history"))
        self.assertTrue(f["warnings"])

    def test_memfile_tombstone(self):
        header="address,hwaddr,client_id,valid_lifetime,expire,subnet_id,state,hostname\n"
        old=header+"192.0.2.1,aa:bb,,100,2000,5,0,old\n192.0.2.2,aa:cc,,100,2000,5,0,keep\n"
        new=header+"192.0.2.1,aa:bb,,0,2000,5,0,old\n"
        def read(p):
            if str(p).endswith(".2"):return old.encode()
            if str(p).endswith(".1"):raise FileNotFoundError()
            return new.encode()
        with patch.object(c,"read_regular",side_effect=read):
            rows=c.history_leases({},4,1000)
        self.assertEqual([x["address"] for x in rows],["192.0.2.2"])
        self.assertEqual(rows[0]["kind"],"lease-history")

    def test_command_allowlist(self):
        with self.assertRaises(c.Error):c.command("/tmp/socket","config-set",{})


class DnsTests(unittest.TestCase):
    def test_axfr_requires_both_soa(self):
        soa="example.org.  3600 IN SOA ns.example.org. hostmaster.example.org. 1 2 3 4 5"
        body=soa+"\nweb.example.org. 3600 IN A 192.0.2.5\nweb.example.org. 3600 IN AAAA 2001:db8::5\n"+soa
        rows,_=c.parse_dns(body,"example.org")
        self.assertEqual([r["address"] for r in rows],["192.0.2.5","2001:db8::5"])
        with self.assertRaises(c.Error):c.parse_dns(body.rsplit("\n",1)[0],"example.org")
        with self.assertRaises(c.Error):c.parse_dns(";; status: REFUSED","example.org")

    def test_ptr_and_forward(self):
        v4="5.2.0.192.in-addr.arpa."
        v6=c.ip.ip_address("2001:db8::5").reverse_pointer+"."
        self.assertEqual(c.dns_record(v4,"PTR","test.example.org.")["address"],"192.0.2.5")
        self.assertEqual(c.dns_record(v6,"PTR","test.example.org.")["address"],"2001:db8::5")
        responses=[
            ";; ->>HEADER<<- opcode: QUERY, status: NOERROR, id: 1\n"+v4+" 10 IN PTR web.example.org.",
            ";; status: NOERROR\nweb.example.org. 10 IN A 192.0.2.5",
            ";; status: NOERROR"]
        call=Mock(side_effect=responses)
        result=c.dns_snapshot(c.source_config("dns-ip","192.0.2.53","192.0.2.5"),call)
        self.assertEqual([r["kind"] for r in result["records"]],["dns-ptr","dns-a"])
        self.assertIn("@192.0.2.53",call.call_args_list[0].args[0])
        self.assertIn("PTR",call.call_args_list[0].args[0])

    def test_errors_and_injection(self):
        for kind,target,param in [("dns-zone","-f","example.org"),("dns-zone","192.0.2.1","+trace"),
              ("dns-ip","192.0.2.1","192.0.2.0/24"),("kea-ssh","root@host;cmd",""),("kea-ssh","x@host:99999","")]:
            with self.subTest(kind=kind,target=target,param=param),self.assertRaises(c.Error):c.source_config(kind,target,param)
        with self.assertRaises(c.Error):c.parse_dns(";; status: SERVFAIL")
        with self.assertRaises(c.Error):c.parse_dns("")


class StoreTests(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory()
        self.path=Path(self.temp.name)/"ipam.sqlite3"
        self.store=c.Store(self.path)

    def tearDown(self):
        self.store.close()
        self.temp.cleanup()

    def test_crud_persistence_and_no_silent_overwrite(self):
        self.store.save_network("2001:db8::/64","LAN","Berlin","12")
        self.store.save_manual("2001:db8::/64","2001:db8::2","static","server.example.org")
        with self.assertRaises(c.Error):
            self.store.save_manual("2001:db8::/64","2001:0db8:0:0:0:0:0:2","planned")
        with self.assertRaises(c.Error):self.store.delete_network("2001:db8::/64")
        with self.assertRaises(c.Error):self.store.save_manual("2001:db8::/64","2001:db8:1::1","static")
        self.store.save_manual("2001:db8::/64","2001:db8::2","planned",replace=True)
        other=c.Store(self.path)
        try:
            self.assertEqual(other.manuals()[0]["kind"],"planned")
            self.assertEqual(other.networks()[0]["vlan"],"12")
        finally:other.close()
        self.store.delete_manual("2001:db8::2")
        self.store.delete_network("2001:db8::/64")
        self.assertEqual(self.store.networks(),[])

    def test_refresh_failure_stale_and_preserves(self):
        s=c.source_config("dns-ip","192.0.2.53","192.0.2.5")
        self.store.add_source(s)
        self.store.result(s["id"],{"families":[],"records":[c.record("192.0.2.5","dns-a","web")],"warnings":[]})
        self.store.result(s["id"],error="failure")
        scopes,rows,details=self.store.observed()
        self.assertTrue(rows[0]["stale"])
        self.assertEqual(rows[0]["address"],"192.0.2.5")
        self.assertIn("failure",next(d["note"] for d in details if d["id"]==s["id"]))

    def test_scope_import_preserves_metadata(self):
        self.store.save_network("192.0.2.0/24","LAN")
        self.assertEqual(self.store.import_scopes([{"cidr":"192.0.2.0/24","shared":"new"},{"cidr":"192.0.3.0/24","shared":"new"}]),1)
        self.assertEqual(self.store.networks()[0]["label"],"LAN")

    def test_ssh_fixed_command(self):
        s=c.source_config("kea-ssh","admin@server.example.com:2222")
        call=Mock(return_value='{"families":[],"records":[]}')
        c.refresh_source(s,runner=call)
        argv=call.call_args.args[0]
        self.assertIn("StrictHostKeyChecking=yes",argv)
        self.assertIn("BatchMode=yes",argv)
        self.assertEqual(argv[-2],"admin@server.example.com")
        self.assertEqual(argv[-1],"/usr/bin/sudo -n -- /usr/bin/python3 -I "+c.WORKER)


class ReconcileTests(unittest.TestCase):
    def test_same_ha_identifiers_and_mismatch(self):
        def row(kind,identity,source,hostname="",state="active"):
            return c.record("192.0.2.5",kind,hostname,identity,state,2000)|{"source":source,"time":1000,"stale":False}
        rows=[row("lease","hw-address:aa:bb","primary"),row("lease","hw-address:aa:bb","secondary")]
        self.assertFalse(c.reconcile(rows,[],1000)[0]["flags"])
        rows.append(row("reservation","hw-address:aa:cc","primary"))
        self.assertTrue(all("different DHCP identifiers" in r["flags"] for r in c.reconcile(rows,[],1000)))
        rows[-1]["stale"]=True
        self.assertNotIn("different DHCP identifiers",c.reconcile(rows,[],1000)[0]["flags"])

    def test_candidates_and_static_pool_warning(self):
        scopes=[{"cidr":"192.0.2.0/24","pools":[["192.0.2.2","192.0.2.200"]],"pd":[]}]
        r=c.record("192.0.2.5","static")|{"source":"manual","time":0,"stale":False}
        self.assertIn("documented address in DHCP pool",c.reconcile([r],scopes)[0]["flags"])
        self.assertEqual(c.unobserved("192.0.2.0/24",[r],scopes,3),["192.0.2.1","192.0.2.201","192.0.2.202"])
        pd=[{"cidr":"2001:db8::/64","pools":[],"pd":[{"prefix":"2001:db8::/64","delegated":80}]}]
        self.assertEqual(c.unobserved("2001:db8::/63",[],pd,2),["2001:db8:0:1::","2001:db8:0:1::1"])
        self.assertEqual(c.unobserved("2001:db8::/32",[],[],2),["2001:db8::1","2001:db8::2"])

    def test_scope_usage_per_source_no_double_count(self):
        scope={"cidr":"192.0.2.0/24","id":"5","pools":[["192.0.2.10","192.0.2.20"],["192.0.2.15","192.0.2.25"]],
               "pd":[],"source":"primary","stale":False,"lease_quality":"live"}
        one=c.record("192.0.2.11","lease",state="active",expires=2000,subnet="5")|{"source":"primary","stale":False}
        rows=[one,one,one|{"source":"secondary"},one|{"address":"192.0.2.30"}]
        self.assertEqual(c.scope_usage(scope,rows,1000),{"used":1,"capacity":16,"pd":[],"verified":True})
        self.assertFalse(c.scope_usage(scope|{"lease_quality":"history"},rows,1000)["verified"])

    def test_csv_formula_escaping(self):
        r=c.record("192.0.2.5","static",note="=1+1")
        self.assertEqual(c.csv_rows([r])[1][-1],"'=1+1")

    def test_role_existing_package_from_2012(self):
        item=BY_ID["ipam"]
        self.assertFalse(item.visible("srv08r2"))
        self.assertTrue(item.visible("srv12"))
        self.assertEqual((item.tool,item.manager),("servermgr","ice2k-servermgr"))
        inv=roles.Inventory(frozenset({"ice2k-servermgr"}),{},frozenset({"servermgr"}),"",True,True,True)
        plan=roles.plan("srv12",["ipam"],inv)
        self.assertEqual(plan.packages,())
        self.assertEqual(plan.setups,("ipam",))


if __name__=="__main__":
    unittest.main()
