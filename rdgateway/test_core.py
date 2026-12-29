import os
from pathlib import Path
import subprocess
import tempfile
import unittest

from core import build_config, build_compose, compose_command, destinations, issuer_url, write_bundle


class GatewayTest(unittest.TestCase):
    def config(self, **kw):
        return build_config("gw.example.org", 443, ["host.example.org:3390"],
                            "https://idp.example.org/realms/lab", "gateway", "s3cret", **kw)

    def test_strict_templates(self):
        config, rdp = self.config(alias="dia")
        self.assertEqual(config["Server"]["Hosts"], ["host.example.org:3390"])
        self.assertEqual(config["Server"]["Authentication"], ["openid"])
        self.assertEqual(config["Server"]["HostSelection"], "unsigned")
        self.assertTrue(config["Security"]["VerifyClientIp"])
        self.assertTrue(config["Caps"]["TokenAuth"])
        self.assertTrue(config["Caps"]["DisableRedirect"])
        self.assertIn("authentication level:i:1", rdp)
        self.assertIn("remoteapplicationprogram:s:||dia", rdp)
        self.assertFalse(config["Client"]["RdpOverridableKeys"])
        self.assertNotEqual(config["Server"]["SessionKey"], self.config()[0]["Server"]["SessionKey"])

    def test_bad_values(self):
        for hosts in [[], ["*"], ["host.local:0"], ["host.local:3389\nfoo"],
                      ["host.local", "HOST.LOCAL:3389"], ["127.0.0.1:3389"],
                      ["{{ preferred_username }}.example.org"], ["host.local:65536"]]:
            with self.subTest(hosts=hosts), self.assertRaises(ValueError):
                destinations(hosts)
        for url in ["http://idp.example.org", "https://x@y.example.org",
                    "https://idp.example.org?bad", "https://idp.example.org/#x"]:
            with self.assertRaises(ValueError):
                issuer_url(url)
        with self.assertRaises(ValueError):
            self.config(alias="dia\nfull address:s:bad")

    def test_compose(self):
        cfg = build_compose("127.0.0.1", 8443, 1000, 1000)["services"]["gateway"]
        self.assertEqual(cfg["ports"], ["127.0.0.1:8443:9443/tcp"])
        self.assertEqual(cfg["cap_drop"], ["ALL"])
        self.assertTrue(cfg["read_only"])
        self.assertTrue(all(v["read_only"] for v in cfg["volumes"]))
        with self.assertRaises(ValueError):
            build_compose("0.0.0.0", 443, 0, 0)

    def test_private_export_and_no_overwrite(self):
        with tempfile.TemporaryDirectory() as d:
            base = Path(d)
            cert, key = base / "cert.pem", base / "key.pem"
            subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes",
                            "-days", "1", "-subj", "/CN=gw.example.org",
                            "-addext", "subjectAltName=DNS:gw.example.org",
                            "-out", str(cert), "-keyout", str(key)], check=True,
                           capture_output=True)
            config, defaults = self.config()
            compose = build_compose("127.0.0.1", 443, 1000, 1000)
            target = base / "deployment"
            write_bundle(target, config, defaults, compose, cert, key)
            self.assertEqual(target.stat().st_mode & 0o777, 0o700)
            for p in target.iterdir():
                self.assertEqual(p.stat().st_mode & 0o777, 0o600)
            self.assertEqual(compose_command(target, "start")[-2:], ["up", "-d"])
            with self.assertRaises(FileExistsError):
                write_bundle(target, config, defaults, compose, cert, key)
            config["Server"]["GatewayAddress"] = "other.example.org"
            with self.assertRaises(ValueError):
                write_bundle(base / "new", config, defaults, compose, cert, key)
            self.assertFalse((base / "new").exists())


if __name__ == "__main__":
    unittest.main()
