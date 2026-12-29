import subprocess
import unittest
from setupcore import plan, SetupError, STEPS

class SetupTests(unittest.TestCase):
    def make(self, step="install", **kwargs):
        args = dict(ipa_host="ipa1.ipa.example.org", ipa_domain="ipa.example.org",
                    ad_host="dc1.ad.example.org", ad_domain="ad.example.org", login="operator")
        args.update(kwargs)
        return plan(step, **args)

    def test_all_scripts_parse(self):
        for step in STEPS:
            p = self.make(step)
            self.assertEqual(subprocess.run(["sh", "-n"], input=p.script, text=True).returncode, 0)
            self.assertIn("StrictHostKeyChecking=yes", p.ssh_args())
            self.assertIn("ForwardAgent=no", p.ssh_args())
            self.assertEqual(p.host, "dc1.ad.example.org" if step in ("check-ad", "trust") else "ipa1.ipa.example.org")

    def test_install_guard_and_interactive(self):
        p = self.make()
        self.assertIn("sudo test ! -e /var/lib/samba/private/sam.ldb", p.script)
        self.assertIn("sudo test ! -e /etc/krb5.keytab", p.script)
        self.assertIn("sudo dnf install ipa-server ipa-server-dns", p.script)
        self.assertIn("--setup-dns", p.script)
        self.assertNotIn("--unattended", p.script)
        self.assertNotIn("--password", p.script)
        self.assertNotIn("--setup-dns", self.make(dns=False).script)

    def test_inspect_no_write(self):
        self.assertFalse(self.make("inspect").changes)
        self.assertNotIn("dnf install", self.make("inspect").script)
        self.assertFalse(self.make("check-ipa").changes)
        self.assertFalse(self.make("check-ad").changes)

    def test_prepare_only_ipa(self):
        p = self.make("prepare")
        self.assertTrue(p.changes)
        self.assertIn("sudo ipactl status", p.script)
        self.assertIn("sudo ipa-adtrust-install", p.script)
        self.assertNotIn("samba-tool domain trust create", p.script)

    def test_trust_direction(self):
        p = self.make("trust")
        self.assertTrue(p.changes)
        self.assertIn("active directory domain controller", p.script)
        self.assertIn("--type=forest --direction=incoming --create-location=both", p.script)
        self.assertIn("-U admin@IPA.EXAMPLE.ORG", p.script)
        self.assertIn("_ldap._tcp.dc._msdcs.ad.example.org", p.script)
        self.assertNotIn("--direction=both", p.script)

    def test_fetch_explicit(self):
        self.assertTrue(self.make("fetch").changes)
        self.assertIn("ipa trust-fetch-domains ad.example.org", self.make("fetch").script)
        self.assertNotIn("trust-fetch-domains", self.make("verify").script)
        self.assertIn("KRB5CCNAME", self.make("verify").script)
        self.assertFalse(self.make("verify").changes)

    def test_invalid_inputs(self):
        for bad in (dict(login="-oProxyCommand=x"), dict(admin="admin%password"),
                    dict(ipa_host="ipa.example.org; id"), dict(ad_domain="ipa.example.org"),
                    dict(ad_domain="x.ipa.example.org", ad_host="dc.x.ipa.example.org"),
                    dict(ipa_host="ipa.ad.example.org"), dict(ipa_domain="1.2.3.4")):
            with self.subTest(bad=bad), self.assertRaises(SetupError):
                self.make(**bad)
        with self.assertRaises(SetupError):
            self.make("run-shell")
