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




class KeycloakTest(unittest.TestCase):
    def config(self, **kw):
        return keycloak_config(dict(host="sso.example.com", ip="192.0.2.10", port="8443",
            image=KC_IMAGE, pg_image=PG_IMAGE, admin_user="bootstrap-admin",
            admin="long$literal$pass", cert="/tmp/cert", key="/tmp/key", ca="/tmp/ca") | kw)

    def test_compose_production_and_secret(self):
        cfg = self.config()
        compose = keycloak_compose(cfg, "kc@sha256:"+"a"*64, "pg@sha256:"+"b"*64, "dbpass$literal", "project")
        services = compose["services"]
        self.assertNotIn("ports", services["db"])
        self.assertEqual(services["keycloak"]["command"], ["start"])
        self.assertEqual(services["keycloak"]["ports"], ["192.0.2.10:8443:8443/tcp"])
        env=services["keycloak"]["environment"]
        self.assertEqual(env["KC_HTTP_ENABLED"], "false")
        self.assertEqual(env["KC_HOSTNAME"], "https://sso.example.com:8443")
        self.assertEqual(env["KC_BOOTSTRAP_ADMIN_PASSWORD"], "long$$literal$$pass")
        self.assertTrue(all(v["read_only"] for v in services["keycloak"]["volumes"]))
        remove_bootstrap(compose)
        self.assertNotIn("KC_BOOTSTRAP_ADMIN_PASSWORD", env)
        self.assertIn("KC_DB_PASSWORD", env)

    def test_invalid_keycloak(self):
        for kw in [{"port":"0"},{"image":"quay.io/keycloak/keycloak:latest"},
                   {"pg_image":"docker.io/library/postgres:18"},{"ip":"0.0.0.0"}]:
            with self.subTest(kw=kw), self.assertRaises(DeployError):
                self.config(**kw)

    def test_tls_pair_and_name(self):
        import tempfile
        with tempfile.TemporaryDirectory() as tmp:
            cert, key = str(Path(tmp)/"cert"),str(Path(tmp)/"key")
            subprocess.run(["openssl","req","-x509","-newkey","rsa:2048","-nodes","-days","1",
                            "-subj","/CN=sso.example.com","-addext","subjectAltName=DNS:sso.example.com",
                            "-keyout",key,"-out",cert], capture_output=True, check=True)
            validate_tls(self.config(cert=cert,key=key,ca=cert))
            with self.assertRaises(DeployError):
                validate_tls(self.config(host="different.example.com", cert=cert,key=key,ca=cert))

if __name__ == "__main__":
    unittest.main()
