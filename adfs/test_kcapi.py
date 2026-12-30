import io
import json
import ssl
import unittest
from urllib.error import HTTPError, URLError
from urllib.parse import parse_qs, urlsplit

from kcapi import ApiError, Keycloak, secure_url, NoRedirect, certificate


class Transport:
    def __init__(self):
        self.queue = []
        self.calls = []

    def open(self, request, timeout):
        self.calls.append(request)
        if request.full_url.endswith("/token"):
            return io.BytesIO(b'{"access_token":"TOKEN","expires_in":300}')
        result = self.queue.pop(0)
        if isinstance(result, Exception):
            raise result
        return io.BytesIO(json.dumps(result).encode() if result is not None else b"")


class TestKeycloak(unittest.TestCase):
    def setUp(self):
        self.transport = Transport()
        self.api = Keycloak("https://sso.example.org/auth/", "master", "console",
                            "SERVICE_SECRET", opener=self.transport)

    def push(self, *values):
        self.transport.queue.extend(values)

    def body(self):
        return json.loads(self.transport.calls[-1].data)

    def test_https_only(self):
        for url in ["http://sso", "https://user:pass@sso", "https://sso/#",
                    "https://sso/?secret=1", "https://sso:0", "https://sso/*",
                    "https://sso/\\other", "https://sso:abc", "https://sso\n/"]:
            with self.subTest(url=url), self.assertRaises(ApiError):
                secure_url(url, base=True)
        self.assertEqual(self.api.base, "https://sso.example.org/auth")
        with self.assertRaises(ApiError):
            NoRedirect().redirect_request(None, None, 302, "", {}, "https://other")

    def test_token_and_realm(self):
        self.push(None, {"id": "UU", "enabled": True})
        self.api.create_realm("test")
        self.assertEqual(self.api.realm("test"), {"id": "UU", "enabled": True})
        calls = self.transport.calls
        self.assertEqual(len(calls), 3)
        self.assertEqual(parse_qs(calls[0].data.decode())["grant_type"], ["client_credentials"])
        self.assertEqual(calls[1].get_header("Authorization"), "Bearer TOKEN")
        self.assertEqual(json.loads(calls[1].data)["sslRequired"], "all")
        self.api.close()
        with self.assertRaisesRegex(ApiError, "keine Verbindung"):
            self.api.realm("test")

    def test_error_redaction(self):
        self.push(HTTPError("https://sso", 403, "SERVICE_SECRET", {}, io.BytesIO(b"PASSWORD")))
        with self.assertRaisesRegex(ApiError, "HTTP 403") as e:
            self.api.realm("test")
        self.assertNotIn("SECRET", str(e.exception))
        self.assertNotIn("PASSWORD", str(e.exception))
        self.push(URLError("SERVICE_SECRET"))
        with self.assertRaisesRegex(ApiError, "nicht erreichbar") as e:
            self.api.realm("test")
        self.assertNotIn("SECRET", str(e.exception))

    def test_ad_provider(self):
        with self.assertRaises(ApiError):
            self.api.add_ad("test", "AD", "ldap://dc", "bind", "PW", "DC=example")
        self.assertEqual(self.transport.calls, [])
        self.push({"id": "realm-uuid"}, None)
        self.api.add_ad("test", "AD", "ldaps://dc:636", "CN=svc", "PW", "DC=example")
        b = self.body()
        self.assertEqual(b["parentId"], "realm-uuid")
        self.assertEqual(b["config"]["editMode"], ["READ_ONLY"])
        self.assertEqual(b["config"]["uuidLDAPAttribute"], ["objectGUID"])
        self.assertEqual(b["config"]["fullSyncPeriod"], ["-1"])
        self.assertEqual(b["config"]["useTruststoreSpi"], ["always"])

    def test_group_and_sync(self):
        provider = [{"providerId": "ldap", "id": "ldap-id", "name": "AD"}]
        self.push(provider, None, provider, {"added": 4, "failed": 1, "secret": "PW"})
        self.api.add_group_mapper("test", "ldap-id", "groups", "OU=Groups,DC=example")
        self.assertEqual(self.body()["config"]["mode"], ["READ_ONLY"])
        self.assertEqual(self.body()["config"]["drop.non.existing.groups.during.sync"], ["false"])
        self.assertEqual(self.api.sync_users("test", "ldap-id", changed=True), {"added": 4, "failed": 1})
        self.assertIn("action=triggerChangedUsersSync", self.transport.calls[-1].full_url)
        self.push(provider)
        with self.assertRaises(ApiError):
            self.api.sync_users("test", "other")

    def test_oidc(self):
        self.push(None)
        self.api.add_oidc("test", "app", "https://app.example/callback")
        body = self.body()
        self.assertFalse(body["enabled"])
        self.assertFalse(body["directAccessGrantsEnabled"])
        self.assertFalse(body["implicitFlowEnabled"])
        self.assertEqual(body["attributes"]["pkce.code.challenge.method"], "S256")
        with self.assertRaises(ApiError):
            self.api.add_oidc("test", "app", "https://app.example/*")
        with self.assertRaises(ApiError):
            self.api.add_oidc("master", "app", "https://app.example/callback")

    def test_saml(self):
        # Use a public X.509 certificate from the system CA store; no private key.
        cert = ssl.create_default_context().get_ca_certs(binary_form=True)[0]
        pem = ssl.DER_cert_to_PEM_cert(cert)
        self.push(None)
        self.api.add_saml("test", "urn:sp", "https://app.example/acs", pem)
        attrs = self.body()["attributes"]
        self.assertEqual(attrs["saml.client.signature"], "true")
        self.assertEqual(attrs["saml.assertion.signature"], "true")
        self.assertEqual(attrs["saml.signing.certificate"], certificate(pem))
        with self.assertRaises(ApiError):
            certificate("-----BEGIN PRIVATE KEY-----\nAA==\n-----END PRIVATE KEY-----")

    def test_pagination_and_managed_clients(self):
        batch = [{"id": str(i), "clientId": "app"+str(i)} for i in range(100)]
        self.push(batch, [{"id": "100", "clientId": "app100", "secret": "PW"}])
        result = self.api.clients("test")
        self.assertEqual(len(result), 101)
        self.assertNotIn("secret", result[-1])
        self.assertIn("first=100", self.transport.calls[-1].full_url)
        self.push({"id": "1", "attributes": {}},
                  {"id": "2", "attributes": {"ice2k.managed": "true"}}, None)
        with self.assertRaises(ApiError):
            self.api.set_enabled("test", "1", True)
        self.api.set_enabled("test", "2", True)
        self.assertEqual(self.body(), {"enabled": True})
        self.push({"protocol": "openid-connect", "publicClient": False,
                   "attributes": {"ice2k.managed": "true"}}, {"value": "APP_SECRET"})
        self.assertEqual(self.api.client_secret("test", "2"), "APP_SECRET")

    def test_invalid_realm(self):
        for name in ("", "a/b", "../master", "a?b"):
            with self.assertRaises(ApiError):
                self.api.realm(name)
        self.assertEqual(self.transport.calls, [])


if __name__ == "__main__":
    unittest.main()
