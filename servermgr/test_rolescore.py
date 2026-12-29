import os
import tempfile
import unittest
from unittest.mock import patch
from pathlib import Path
from catalog import ITEMS, BY_ID, VERSIONS, visible
import rolescore as c

def inv(packages=(), units=None, tools=(), role="", okay=True, apt=True):
    return c.Inventory(frozenset(packages), units or {}, frozenset(tools), role, okay, True, apt)

class CatalogueTests(unittest.TestCase):
    def test_ids_parents_versions(self):
        self.assertEqual(len(BY_ID), len(ITEMS))
        for version in VERSIONS:
            shown = {i.id for i in visible(version)}
            for i in visible(version):
                self.assertIn(i.since, VERSIONS)
                self.assertTrue(not i.parent or i.parent in shown)
                if i.removable:
                    self.assertTrue(i.manager.startswith("ice2k-"))
                    self.assertFalse(i.packages)
        self.assertNotIn("adfs", {i.id for i in visible("srv03")})
        self.assertIn("adfs", {i.id for i in visible("srv03r2")})
        self.assertNotIn("containers", {i.id for i in visible("srv12r2")})
        self.assertIn("containers", {i.id for i in visible("srv16")})
        self.assertNotIn("dmsa", {i.id for i in visible("srv22")})
        self.assertIn("dmsa", {i.id for i in visible("srv25")})
        self.assertNotIn("app", {i.id for i in visible("srv16")})

    def test_edition_consistent(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "edition"
            p.write_text("windows=srv03\ntools=srv08r2\n")
            self.assertEqual(c.edition(p, {}), "srv08r2")
            self.assertEqual(c.edition(p, {"ICE2K_TOOLS":"2025"}), "srv25")
            self.assertEqual(c.edition(p, {"ICE2K_TOOLS":"invalid"}), "srv08r2")
            p.write_text("windows=2k\n")
            self.assertEqual(c.edition(p, {"ICE2K_WINDOWS":"Windows Server 2012 R2"}), "srv12r2")
            self.assertEqual(c.edition(p, {}), "2k")
        self.assertIsNone(c.parse_version("2028"))
        self.assertEqual(c.parse_version("win2k3r2"), "srv03r2")

    def test_real_states_not_inferred(self):
        self.assertEqual(c.state(BY_ID["ca"], inv(["openssl"])), "setup")
        self.assertEqual(c.state(BY_ID["ad"], inv(["samba"], role="standalone server")), "setup")
        self.assertEqual(c.state(BY_ID["ad"], inv(role="active directory domain controller")), "configured")
        self.assertEqual(c.state(BY_ID["dns"], inv(role="active directory domain controller")), "configured")
        self.assertEqual(c.state(BY_ID["print"], inv(["cups"], {"cups.service":"active"})), "running")
        self.assertEqual(c.state(BY_ID["print"], inv(["cups"])), "partial")
        self.assertEqual(c.state(BY_ID["print"], inv(["cups","ice2k-printmgr"])), "installed")
        self.assertEqual(c.state(BY_ID["dns"], inv(okay=False)), "unknown")

    def test_package_parser(self):
        self.assertEqual(c.parse_packages("libfoo:amd64\tinstalled\nbar\tconfig-files\nfoo\tinstalled\n"), {"foo","libfoo"})
        raw = "Id=named.service\nNames=named.service bind9.service\nLoadState=loaded\nActiveState=active\n\nId=no.service\nLoadState=not-found\nActiveState=inactive"
        self.assertEqual(c.parse_units(raw), {"named.service":"active","bind9.service":"active"})

class PlanTests(unittest.TestCase):
    def test_container_engine_install_is_separate(self):
        for version,role in (("srv16","containers"),("srv19","wac"),("srv16","jit"),("srv19","migration")):
            p=c.plan(version,[role],inv())
            self.assertEqual(set(p.packages),{"ice2k-cli","ice2k-wac"})
            self.assertEqual(p.setups,(role,))

    def test_add_packages_and_parent(self):
        p = c.plan("srv12", ["ftp", "print"], inv())
        self.assertEqual(set(p.items), {"ftp","web","print"})
        self.assertEqual(set(p.packages), {"apache2","proftpd-core","ice2k-inetmgr","cups","ice2k-printmgr"})
        self.assertIn("--no-remove", c.apply_args(p))
        self.assertIn("--no-install-recommends", c.apply_args(p))
        self.assertEqual(c.plan("srv12", ["ftp"], inv(["apache2","proftpd-core"], tools=["inetmgr"])).packages, ())

    def test_sensitive_roles_delegate(self):
        p = c.plan("srv08r2", ["ad","dns","dhcp"], inv())
        self.assertEqual(set(p.packages), {"ice2k-dcpromo","ice2k-dnsmgr","ice2k-dhcpmgr"})
        self.assertEqual(set(p.setups), {"ad","dns","dhcp"})
        self.assertNotIn("samba", c.apply_args(p))
        self.assertNotIn("kea-dhcp4-server", c.apply_args(p))
        self.assertNotIn("bind9", c.apply_args(p))

    def test_freeipa_only_installs_console(self):
        for version in VERSIONS:
            p = c.plan(version, ["freeipa"], inv())
            self.assertEqual(p.packages, ("ice2k-ipamgr",))
            self.assertEqual(p.setups, ("freeipa",))
            self.assertNotIn("freeipa-server", c.apply_args(p))
            self.assertEqual(c.state(BY_ID["freeipa"], inv(["ice2k-ipamgr"], tools=["ipamgr"])), "setup")

    def test_clustering_delegates(self):
        for version in ("srv08","srv08r2","srv12","srv12r2","srv16","srv19","srv22","srv25"):
            p=c.plan(version,["clustering"],inv())
            self.assertEqual(p.packages,("ice2k-clustermgr",))
            self.assertEqual(p.setups,("clustering",))

    def test_smb3_delegates(self):
        p=c.plan("srv12",["smb3"],inv())
        self.assertIn("ice2k-compmgmt",p.packages)
        self.assertIn("ice2k-cli",p.packages)
        self.assertIn("smb3",p.setups)
        self.assertNotIn("ctdb",p.packages)

    def test_replica_delegates(self):
        for v in ("srv16","srv19","srv22","srv25"):
            p=c.plan(v,["replica"],inv())
            self.assertIn("ice2k-diskmgmt",p.packages)
            self.assertIn("ice2k-cli",p.packages)
            self.assertIn("replica",p.setups)
            self.assertNotIn("drbd-utils",p.packages)
        with self.assertRaises(c.PlanError):c.plan("srv12r2",["replica"],inv())

    def test_hidden_and_external_rejected(self):
        for version, ids in [("srv03", ["adfs"]), ("srv03r2", ["clustering"]), ("srv08", ["adrms"]), ("srv25", [";evil"]), ("srv22", ["task"])]:
            with self.assertRaises(c.PlanError):
                c.plan(version, ids, inv())
        for i in (inv(okay=False), inv(apt=False)):
            with self.assertRaises(c.PlanError):
                c.plan("srv25", ["gpmc"], i)

    def test_remove_limits(self):
        ad = c.plan("srv25", ["ad"], inv(["ice2k-dcpromo"]), "remove")
        self.assertEqual(ad.packages, ())
        self.assertEqual(ad.setups, ("ad",))
        with self.assertRaises(c.PlanError):
            c.plan("srv25", ["web"], inv(["apache2"]), "remove")
        p = c.plan("srv25", ["perf"], inv(["ice2k-perfmon"]), "remove")
        self.assertEqual(c.apply_args(p), ["dpkg", "--remove", "ice2k-perfmon"])
        self.assertTrue(c.verify_simulation(p, 0, "Remv ice2k-perfmon [1]"))
        for output in ["Remv ice2k-perfmon [1]\nRemv ice2k-server-tools [1]",
                       "Remv ice2k-perfmon [1]\nInst other (1 stable)", ""]:
            with self.assertRaises(c.PlanError):
                c.verify_simulation(p, 0, output)

    def test_add_simulation_fail_closed(self):
        p = c.plan("srv08", ["web"], inv())
        for rc, out in [(100, "unavailable"), (0, "Remv samba [1]")]:
            with self.assertRaises(c.PlanError):
                c.verify_simulation(p, rc, out)
        self.assertEqual(c.verify_simulation(p, 0, "Inst apache2 (1 stable)"), ("Inst apache2 (1 stable)",))

    def test_empty_plan_and_nonroot(self):
        p = c.plan("srv25", ["dns"], inv(tools=["dnsmgr"]))
        self.assertEqual(c.simulate(p)[0], ())
        self.assertEqual(c.elevated_args(p), [])
        p = c.plan("srv25", ["web"], inv())
        with patch("rolescore.os.geteuid", return_value=1000):
            with self.assertRaises(c.PlanError):
                c.elevated_args(p, lambda _: None)
            args = c.elevated_args(p, lambda name: "/usr/bin/" + name)
            self.assertEqual(args[:4], ["/usr/bin/i2ksudo","/usr/bin/env","DEBIAN_FRONTEND=noninteractive","/usr/bin/apt-get"])
        with patch("rolescore.os.geteuid", return_value=0):
            with self.assertRaises(c.PlanError):
                c.elevated_args(p)
