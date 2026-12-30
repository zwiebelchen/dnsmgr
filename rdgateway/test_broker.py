import base64
from concurrent.futures import ThreadPoolExecutor
import hashlib
import hmac
import json
from pathlib import Path
import tempfile
import unittest
from urllib.parse import parse_qs, urlsplit
from unittest.mock import patch

from brokercore import Directory, Unavailable, identity_key, signed_link, ssh_sessions
from broker import configure
from core import build_config

A, B = "a.example.org:3389", "b.example.org:3390"


class BrokerTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.path = Path(self.temp.name) / "db"
        self.directory = Directory(self.path, [A, B])
        self.ready = {A: True, B: True}

    def test_persistent_affinity_and_load(self):
        self.assertEqual(self.directory.assign("one", self.ready), A)
        self.assertEqual(self.directory.assign("two", self.ready), B)
        self.assertEqual(Directory(self.path, [A, B]).assign("one", self.ready), A)
        self.assertEqual(len(self.directory.list()), 2)

    def test_drain_and_unavailable(self):
        self.directory.assign("one", self.ready)
        self.directory.drain(A, True)
        self.assertEqual(self.directory.assign("one", self.ready), A)
        self.assertEqual(self.directory.assign("new", self.ready), B)
        with self.assertRaises(Unavailable):
            self.directory.assign("one", {A: False, B: True})
        self.assertEqual(self.directory.release("one"), True)
        self.assertEqual(self.directory.assign("one", self.ready), B)

    def test_failover_only_when_allowed(self):
        self.directory.assign("one", self.ready)
        self.assertEqual(self.directory.assign("one", {A: False, B: True}, failover=True), B)
        # Danach bleibt der Benutzer auf dem neuen Host
        self.assertEqual(self.directory.assign("one", self.ready, failover=True), B)
        self.assertEqual(len(self.directory.list()), 1)
        with self.assertRaises(Unavailable):
            self.directory.assign("one", {A: False, B: False}, failover=True)
        self.assertEqual(self.directory.list()[0]["target"], B)

    def test_removed_host_does_not_move(self):
        self.directory.assign("one", self.ready)
        with self.assertRaises(Unavailable):
            Directory(self.path, [B]).assign("one", {B: True})

    def test_concurrent_assignments(self):
        with ThreadPoolExecutor(max_workers=8) as pool:
            result = list(pool.map(lambda i: self.directory.assign("same", self.ready), range(16)))
        self.assertEqual(set(result), {A})
        self.assertEqual(len(self.directory.list()), 1)

    def test_signed_deployment_broker_config(self):
        path = Path(self.temp.name)
        cfg, _ = build_config("gw.example.org", 443, [A, B], "https://idp.example.org/realms/lab",
                              "gateway", "secret", signed=True)
        (path / "rdpgw.yaml").write_text(json.dumps(cfg))
        self.assertEqual(cfg["Server"]["HostSelection"], "signed")
        with self.assertRaises(ValueError):
            configure(path, "127.0.0.1", "443", "broker", "secret")
        with self.assertRaises(ValueError):
            configure(path, "127.0.0.1", "8443", "gateway", "secret")
        self.assertEqual(configure(path, "127.0.0.1", "8443", "broker", "secret"),
                         "https://gw.example.org:8443/callback")
        self.assertEqual((path / "broker.json").stat().st_mode & 0o777, 0o600)
        with self.assertRaises(FileExistsError):
            configure(path, "127.0.0.1", "8443", "broker", "newsecret")

    def test_jwt(self):
        key = "a" * 64
        token = parse_qs(urlsplit(signed_link("gw.example.org", A, key, 100)).query)["host"][0]
        head, body, signature = token.split(".")
        expected = base64.urlsafe_b64encode(hmac.new(key.encode(),
            f"{head}.{body}".encode(), hashlib.sha256).digest()).rstrip(b"=").decode()
        self.assertEqual(signature, expected)
        claims = json.loads(base64.urlsafe_b64decode(body + "=" * (-len(body) % 4)))
        self.assertEqual(claims, {"iss": "ice2k-connection-broker", "sub": A, "iat": 100, "exp": 400})
        self.assertNotEqual(identity_key("https://idp1", "same"), identity_key("https://idp2", "same"))

    def test_read_only_inventory(self):
        with patch("brokercore.subprocess.run") as run:
            run.return_value.stdout = b'[{"user":"test","uid":1001,"connected":false}]'
            result = ssh_sessions(A, "railmon")
            self.assertEqual(result["sessions"][0]["user"], "test")
            cmd = run.call_args.args[0]
            self.assertIn("StrictHostKeyChecking=yes", cmd)
            self.assertEqual(cmd[-3:], ["-n", "/usr/local/bin/weston-rail-sessions", "--json"])
            run.return_value.stdout = b"bad"
            self.assertIn("error", ssh_sessions(A, "railmon"))


if __name__ == "__main__":
    unittest.main()
