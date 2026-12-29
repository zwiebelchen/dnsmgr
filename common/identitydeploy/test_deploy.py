import subprocess
import unittest
from pathlib import Path
from unittest.mock import patch

from deploycore import *


class FreeIPATest(unittest.TestCase):
    def conf(self, **kw):
        return ipa_config(dict(host="ipa.lab.example", domain="lab.example", ad_domain="ad.example",
                               ip="192.0.2.10", image=IPA_IMAGE, dns=True,
                               admin="password-very-long!", dm="different-Pass!12") | kw)

    def test_quadlet(self):
        cfg = self.conf()
        unit = ipa_quadlet(cfg, "quay.io/freeipa/freeipa-server@sha256:" + "a"*64, Path("/var/lib/ice2k/identity/freeipa"))
        self.assertIn("ReadOnly=true", unit)
        self.assertIn("DNS=127.0.0.1", unit)
        self.assertIn("PublishPort=192.0.2.10:53:53/udp", unit)
        self.assertNotIn(cfg["admin"], unit)
        self.assertNotIn("Privileged", unit)
        self.assertNotIn("network=host", unit.lower())
        self.assertNotIn("PublishPort=192.0.2.10:445", unit)

    def test_options_are_xargs_safe(self):
        cfg = self.conf(admin="test-Pass'\\\"$!22")
        args = subprocess.run(["xargs", "-n1", "printf", "%s\\n"], input=ipa_options(cfg), text=True,
                              capture_output=True, check=True).stdout.splitlines()
        self.assertIn("--admin-password=" + cfg["admin"], args)
        self.assertIn("--no-ntp", args)
        self.assertNotIn("--hostname", args)

    def test_validation(self):
        for kw in [{"host": "ipa.ad.example"}, {"ad_domain": "lab.example"}, {"ip": "0.0.0.0"},
                   {"ip": "127.0.0.1"}, {"image": "evil.invalid/foo:latest"}, {"admin": "short"},
                   {"dm": "password\nnewvalue"}]:
            with self.subTest(kw=kw), self.assertRaises(DeployError):
                self.conf(**kw)
        self.assertNotIn((53, "tcp"), ipa_ports(False))

    def test_engine_plan_no_replace(self):
        with patch("deploycore.Path.is_file", return_value=True), patch("deploycore.run") as call, patch("deploycore.installed",return_value=True):
            call.return_value.returncode = 1
            r = engine_status("keycloak")
            self.assertEqual(r["packages"], ["docker-compose-plugin"])
            self.assertFalse(r["running"])


if __name__ == "__main__":
    unittest.main()
