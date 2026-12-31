import copy
import pathlib
import tempfile
import unittest
from unittest.mock import patch, Mock
import keaops as k

LIB = "/usr/lib/x86_64-linux-gnu/kea/hooks/libdhcp_ping_check.so"


class PingTests(unittest.TestCase):
    def config(self):
        return {"Dhcp4": {"subnet4": [{"id": 1, "subnet": "192.0.2.0/24"}],
                         "hooks-libraries": [{"library": "/usr/lib/kea/hooks/libdhcp_lease_cmds.so"}],
                         "lease-database": {"type": "memfile"}}}

    def test_comments_and_strings(self):
        parsed = k.parse(b'{"Dhcp4": {/* comment */ "x": "https://host/#x", #comment\n "subnet4": [] // x\n}}')
        self.assertEqual(parsed["Dhcp4"]["x"], "https://host/#x")

    def test_packaged_example(self):
        raw = b'''{ // Beispiel
"Dhcp4": {"interfaces-config": {"interfaces": [ ]}, "option-data": [{"name": "x", "data": "a\\\\,]"},],
 "subnet4": [{"id": 1, "subnet": "192.0.2.0/24"}],
 // "maxver": 8
}}'''
        parsed = k.parse(raw)
        self.assertEqual(parsed["Dhcp4"]["option-data"][0]["data"], "a\\,]")
        clean = k.without_example(parsed, "Dhcp4")["Dhcp4"]
        self.assertEqual(clean["subnet4"], [])
        self.assertNotIn("option-data", clean)
        own = {"Dhcp4": {"interfaces-config": {"interfaces": ["eth0"]}, "subnet4": [{"subnet": "192.0.2.0/24"}]}}
        self.assertIs(k.without_example(own, "Dhcp4"), own)

    def test_duplicate_and_include_rejected(self):
        for raw in (b'{"Dhcp4":{"x":1,"x":2}}', b'{"Dhcp4": <?include "x"?>}'):
            with self.assertRaises(k.Error):
                k.parse(raw)

    def test_inserts_only_ping_hook(self):
        c = self.config()
        old = copy.deepcopy(c)
        k.configure_ping(c, LIB, True, 2, 250)
        entry = c["Dhcp4"]["hooks-libraries"].pop()
        self.assertEqual(entry, {"library": LIB, "parameters": {
            "enable-ping-check": True, "min-ping-requests": 2, "reply-timeout": 250}})
        self.assertEqual(c, old)

    def test_existing_settings_preserved(self):
        c = self.config()
        d = c["Dhcp4"]["hooks-libraries"]
        d.append({"library": LIB, "parameters": {"ping-cltt-secs": 120}})
        k.configure_ping(c, LIB, True, 3, 500)
        k.configure_ping(c, LIB, False, 3, 500)
        self.assertEqual(len(d), 2)
        self.assertEqual(d[-1]["parameters"]["ping-cltt-secs"], 120)
        self.assertFalse(d[-1]["parameters"]["enable-ping-check"])

    def test_scope_override_not_overwritten(self):
        c = self.config()
        uc = {"ping-check": {"enable-ping-check": True}}
        c["Dhcp4"]["shared-networks"] = [{"name": "a", "subnet4": [{
            "subnet": "198.51.100.0/24", "user-context": uc}]}]
        k.configure_ping(c, LIB, True, 2, 250)
        self.assertEqual(k.overrides(c["Dhcp4"]), ["198.51.100.0/24"])
        with self.assertRaises(k.Error):
            k.configure_ping(c, LIB, False, 2, 250)
        self.assertTrue(uc["ping-check"]["enable-ping-check"])

    def test_invalid_inputs(self):
        for req, timeout in [(0, 100), (6, 100), (1, 49), (1, 2001), (True, 100)]:
            with self.assertRaises(k.Error):
                k.configure_ping(self.config(), LIB, True, req, timeout)
        with self.assertRaises(k.Error):
            k.configure_ping(self.config(), None, True, 1, 100)

    def test_duplicated_hook_rejected(self):
        c = self.config()
        c["Dhcp4"]["hooks-libraries"] += [{"library": LIB}, {"library": LIB}]
        with self.assertRaises(k.Error):
            k.configure_ping(c, LIB, True, 1, 100)

    def test_noop_disable(self):
        c = self.config()
        self.assertFalse(k.configure_ping(c, None, False, 1, 100))
        self.assertEqual(c, self.config())

    def test_apt_refuses_ha(self):
        c = self.config()
        c["Dhcp4"]["hooks-libraries"].append({"library": "/x/libdhcp_ha.so"})
        with patch.object(k, "read_config", return_value=(b"{}", c, None)), patch.object(k, "run") as run:
            with self.assertRaises(k.Error):
                k.apt_plan()
            run.assert_not_called()

    def test_apt_refuses_removal_and_no_3x(self):
        for preview in ("Remv other [1]\nInst kea-common [2] (3.0)", "Inst kea-common [2] (2.6.4)"):
            def run(args, **kw):
                return Mock(returncode=1, stdout="") if args[0] == "dpkg-query" else Mock(stdout=preview)
            with patch.object(k, "read_config", return_value=(b"{}", self.config(), None)), patch.object(k, "run", side_effect=run):
                with self.assertRaises(k.Error):
                    k.apt_plan()

    def test_apt_plan_token(self):
        def run(args, **kw):
            return Mock(returncode=1, stdout="") if args[0] == "dpkg-query" else Mock(stdout="Inst kea-common [2.6.3] (3.0.3-1~bpo13+1 Debian:13/stable-backports)\n")
        with patch.object(k, "read_config", return_value=(b"{}", self.config(), None)), patch.object(k, "run", side_effect=run):
            args, preview, token = k.apt_plan()
            self.assertIn("--no-remove", args)
            self.assertIn("trixie-backports", args)
            self.assertEqual(len(token), 64)

    def test_transaction_rejects_bad_config(self):
        with tempfile.TemporaryDirectory() as d:
            conf = pathlib.Path(d) / "kea.conf"
            conf.write_bytes(b"old")
            temp = pathlib.Path(d) / "candidate"
            temp.write_bytes(b"new")
            with patch.object(k, "CONF", conf), patch.object(k, "write_temp", return_value=temp), patch.object(k, "run", side_effect=k.Error("bad config")), patch.object(k, "backup") as backup:
                with self.assertRaises(k.Error):
                    k.apply_config(b"old", self.config(), None)
                self.assertEqual(conf.read_bytes(), b"old")
                self.assertFalse(temp.exists())
                backup.assert_not_called()

    def test_failed_restart_restores_original(self):
        with tempfile.TemporaryDirectory() as d:
            conf = pathlib.Path(d) / "kea.conf"
            conf.write_bytes(b"old")
            def write(data, info):
                name = pathlib.Path(d) / ("backup-temp" if data == b"old" else "new-temp")
                name.write_bytes(data)
                return name
            with patch.object(k, "CONF", conf), patch.object(k, "write_temp", side_effect=write), patch.object(k, "read_config", return_value=(b"old", self.config(), None)), patch.object(k, "installed_and_running", return_value=True), patch.object(k, "backup", return_value="backup"), patch.object(k, "run", side_effect=[Mock(), k.Error("restart error"), Mock(returncode=0)]):
                with self.assertRaisesRegex(k.Error, "wiederhergestellt"):
                    k.apply_config(b"old", self.config(), None)
                self.assertEqual(conf.read_bytes(), b"old")


class HATests(unittest.TestCase):
    def config(self):
        return {"Dhcp4": {"subnet4": [{"id": 1, "subnet": "192.0.2.0/24",
                                      "pools": [{"pool": "192.0.2.10 - 192.0.2.19",
                                                 "option-data": [{"name": "routers", "data": "192.0.2.1"}]}]}],
                         "lease-database": {"type": "memfile"}}}

    def setup(self, config, role="primary", mode="hot-standby"):
        return k.configure_ha(config, "/x/libdhcp_ha.so", "/x/libdhcp_lease_cmds.so",
                              "node1", "node2", "192.0.2.1", "192.0.2.2", 8005,
                              role, mode, True, "/etc/kea/ca.crt", "/etc/kea/cert.crt", "/etc/kea/key.pem")

    def test_hot_standby(self):
        a, b = self.config(), self.config()
        self.assertEqual(self.setup(a), self.setup(b, "partner"))
        d = a["Dhcp4"]
        self.assertEqual(d["subnet4"], self.config()["Dhcp4"]["subnet4"])
        self.assertEqual(d["hooks-libraries"][0]["library"], "/x/libdhcp_lease_cmds.so")
        ha = d["hooks-libraries"][1]["parameters"]["high-availability"][0]
        self.assertEqual(ha["this-server-name"], "node1")
        self.assertEqual(ha["peers"][1]["role"], "standby")
        self.assertTrue(ha["require-client-certs"])
        self.assertTrue(ha["restrict-commands"])
        self.assertTrue(ha["peers"][0]["url"].startswith("https://"))
        self.assertEqual(b["Dhcp4"]["hooks-libraries"][1]["parameters"]["high-availability"][0]["this-server-name"], "node2")

    def test_load_balancing_pool_split(self):
        a, b = self.config(), self.config()
        self.assertEqual(self.setup(a, mode="load-balancing"), self.setup(b, "partner", "load-balancing"))
        p, q = a["Dhcp4"]["subnet4"][0]["pools"]
        self.assertEqual(p["pool"], "192.0.2.10 - 192.0.2.14")
        self.assertEqual(q["pool"], "192.0.2.15 - 192.0.2.19")
        self.assertEqual(p["client-classes"], ["HA_node1"])
        self.assertEqual(q["client-classes"], ["HA_node2"])
        self.assertEqual(p["option-data"], q["option-data"])

    def test_unsafe_pool_rejected(self):
        for key in ("id", "client-classes"):
            c = self.config()
            c["Dhcp4"]["subnet4"][0]["pools"][0][key] = 4
            with self.assertRaises(k.Error):
                self.setup(c, mode="load-balancing")

    def test_existing_ha_refused(self):
        c = self.config()
        self.setup(c)
        with self.assertRaises(k.Error):
            self.setup(c)

    def test_nonmemfile_refused(self):
        c = self.config()
        c["Dhcp4"]["lease-database"]["type"] = "mysql"
        with self.assertRaises(k.Error):
            self.setup(c)

    def test_existing_custom_hooks_refused(self):
        c = self.config()
        c["Dhcp4"]["hooks-libraries"] = [{"library": "/x/libdhcp_other.so"}]
        with self.assertRaises(k.Error):
            self.setup(c)

    def test_fingerprint_detects_changes(self):
        a, b = self.config(), self.config()
        b["Dhcp4"]["subnet4"][0]["id"] = 2
        self.assertNotEqual(self.setup(a), self.setup(b))

    def test_status_omits_secrets(self):
        a = self.config()
        self.setup(a)
        with patch.object(k, "local_command", return_value={"arguments": {"high-availability": []}}):
            value = k.ha_status(a["Dhcp4"])
        self.assertTrue(value["configured"])
        self.assertNotIn("key.pem", str(value))

    def state(self, local="hot-standby", peer="hot-standby", interrupted=False, in_touch=True):
        return {"relationships": 1, "peers": [{}, {}], "runtime": [{"ha-servers": {
            "local": {"state": local}, "remote": {"last-state": peer,
                    "age": 1, "in-touch": in_touch, "communication-interrupted": interrupted}}}]}

    def test_no_forced_failover(self):
        for state in (self.state(interrupted=True), self.state(in_touch=False), self.state(peer="partner-down")):
            with patch.object(k, "ha_status", return_value=state), patch.object(k, "local_command") as cmd:
                with self.assertRaises(k.Error):
                    k.maintenance({})
                cmd.assert_not_called()

    def test_maintenance_start_verified(self):
        with patch.object(k, "ha_status", side_effect=[self.state(), self.state("partner-in-maintenance","in-maintenance")]), patch.object(k, "local_command") as cmd:
            k.maintenance({})
            cmd.assert_called_once_with({}, "ha-maintenance-start")

    def test_maintenance_cancel(self):
        with patch.object(k, "ha_status", side_effect=[self.state("partner-in-maintenance","in-maintenance"), self.state()]), patch.object(k, "local_command") as cmd:
            k.maintenance({}, True)
            cmd.assert_called_once_with({}, "ha-maintenance-cancel")

class IPv6Tests(unittest.TestCase):
    def config(self):
        return {"lease-database": {"type": "memfile"}, "subnet6": [],
                "interfaces-config": {"interfaces": ["eth0"]}}

    def add(self, d, prefix="2001:db8:1::/64", first="2001:db8:1::10", last="2001:db8:1::ff",
            pd="2001:db8:1200::/48", delegated="56", dns="2001:db8::53", search="example.org"):
        k.v6_add(d, prefix, first, last, pd, delegated, dns, search, "3600")

    def test_parse_family_isolated(self):
        self.assertIn("Dhcp6", k.parse(b'{"Dhcp6":{}}', "Dhcp6"))
        with self.assertRaises(k.Error):
            k.parse(b'{"Dhcp6":{}}')

    def test_scope_and_pd(self):
        d = self.config()
        self.add(d)
        s = d["subnet6"][0]
        self.assertEqual(s["id"], 1)
        self.assertEqual(s["pd-pools"], [{"prefix":"2001:db8:1200::", "prefix-len":48, "delegated-len":56}])
        self.assertEqual(s["option-data"][0]["name"], "dns-servers")
        self.assertEqual(s["preferred-lifetime"], 1800)
        self.assertEqual(d["interfaces-config"]["interfaces"], ["eth0"])

    def test_scope_invalid(self):
        for args in ({"prefix":"fe80::/64"}, {"first":"2001:db8:2::1"},
                     {"last":""}, {"pd":"2001:db8:1::/64"}, {"delegated":"47"},
                     {"dns":"::"}, {"search":"a..b"}, {"prefix":"2001:db8:1::1/64"}):
            with self.subTest(args=args), self.assertRaises(ValueError):
                self.add(self.config(), **args)

    def test_overlapping(self):
        d = self.config()
        self.add(d)
        with self.assertRaises(k.Error):
            self.add(d)
        with self.assertRaises(k.Error):
            self.add(d, "2001:db8:2::/64", "2001:db8:2::10", "2001:db8:2::ff")
        self.assertEqual(len(d["subnet6"]), 1)

    def test_advanced_readonly(self):
        for key in ("shared-networks", "hooks-libraries", "hosts-database", "client-classes"):
            d = self.config()
            d[key] = [1]
            with self.assertRaises(k.Error):
                self.add(d)

    def test_reservation(self):
        d = self.config()
        self.add(d)
        k.v6_reserve(d, "1", "00:01:02", "2001:db8:1::100")
        self.assertEqual(d["subnet6"][0]["reservations"][0]["ip-addresses"], ["2001:db8:1::100"])
        for duid, addr in (("bad","2001:db8:1::101"), ("00:01:03", "2001:db8:1::20"),
                           ("00:01:02", "2001:db8:1::101"), ("00:01:03", "2001:db8:1::100")):
            with self.assertRaises(k.Error):
                k.v6_reserve(d, "1", duid, addr)

    def test_options_preserve_other_options(self):
        d = self.config()
        self.add(d)
        s = d["subnet6"][0]
        s["option-data"].append({"name": "ntp-server", "data": "example"})
        k.v6_edit_options(d, "1", "2001:db8::54", "", "7200")
        self.assertEqual(s["option-data"], [{"name":"ntp-server","data":"example"},
                                             {"name":"dns-servers","data":"2001:db8::54"}])
        self.assertEqual(s["valid-lifetime"],7200)

    def test_apt_refuses_upgrades(self):
        with patch.object(k, "v6_installed", return_value=False), patch.object(k, "run",
            side_effect=[Mock(returncode=0, stdout="3.0.3"), Mock(stdout="Inst kea-common [3.0.3] (3.0.4)\nInst kea-dhcp6-server (3.0.4)")]):
            with self.assertRaises(k.Error):
                k.v6_install_plan()

    def test_apt_same_version(self):
        with patch.object(k, "v6_installed", return_value=False), patch.object(k, "run",
            side_effect=[Mock(returncode=0, stdout="3.0.3"), Mock(stdout="Inst kea-dhcp6-server (3.0.3)")]):
            args, _, rev = k.v6_install_plan()
            self.assertIn("kea-dhcp6-server=3.0.3", args)
            self.assertEqual(len(rev), 64)

    def test_history_blocks_removal(self):
        with tempfile.TemporaryDirectory() as t:
            p = pathlib.Path(t) / "leases.csv"
            p.write_text("address,duid\n2001:db8::1,ab:cd:ef\n")
            with patch.object(k, "v6_memfile", return_value=p):
                with self.assertRaises(k.Error):
                    k.v6_memfile_empty(self.config())
                self.assertEqual(k.v6_history(self.config())["records"][0]["address"], "2001:db8::1")


if __name__ == "__main__":
    unittest.main()
