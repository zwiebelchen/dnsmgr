"""Portal boundary tests (run when Debian Flask/Authlib dependencies are present)."""
import importlib.util
import json
from pathlib import Path
import tempfile
import time
import unittest
from unittest.mock import patch

from broker import configure, create_app
from core import build_config

HAS_DEPS = all(importlib.util.find_spec(m) for m in ("flask", "authlib", "requests"))
URL = "https://gw.example.org:8443"


@unittest.skipUnless(HAS_DEPS, "requires python3-flask, python3-authlib and python3-requests")
class PortalTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        path = Path(temp.name)
        cfg, _ = build_config("gw.example.org", 443, ["a.example.org"], "https://idp.example.org/realms/lab",
                              "gateway", "secret", signed=True)
        (path / "rdpgw.yaml").write_text(json.dumps(cfg))
        configure(path, "127.0.0.1", "8443", "broker", "secret")
        self.app = create_app(path)
        self.app.testing = True
        self.client = self.app.test_client()

    def test_require_login_and_host(self):
        self.assertEqual(self.client.get("/", base_url=URL).status_code, 302)
        self.assertEqual(self.client.post("/connect", base_url=URL).status_code, 401)
        self.assertEqual(self.client.get("/", base_url="https://evil.example.org:8443").status_code, 400)
        self.assertEqual(self.client.get("/connect", base_url=URL).status_code, 405)

    def test_connect_csrf_and_signed_redirect(self):
        with self.client.session_transaction(base_url=URL) as session:
            session.update(identity="test", expires=time.time() + 60, csrf="nonce")
        self.assertEqual(self.client.post("/connect", base_url=URL).status_code, 403)
        with patch("broker.health", return_value={"a.example.org:3389": True}):
            response = self.client.post("/connect", base_url=URL, data={"csrf": "nonce"})
        self.assertEqual(response.status_code, 303)
        self.assertTrue(response.location.startswith("https://gw.example.org/connect?host="))
        self.assertEqual(response.headers["Cache-Control"], "no-store")
