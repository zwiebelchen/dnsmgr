"""Small Keycloak Admin REST client. No on-disk credentials, HTTP or redirects."""
import base64
import binascii
import json
import re
import ssl
import time
from urllib.error import HTTPError, URLError
from urllib.parse import quote, urlencode, urlsplit
from urllib.request import (HTTPRedirectHandler, HTTPSHandler, ProxyHandler,
                            Request, build_opener)


class ApiError(Exception):
    """Safe to display: never contains a server response body or credentials."""


def secure_url(value, *, scheme="https", base=False):
    value = value.strip()
    try:
        p = urlsplit(value)
        port = p.port
    except ValueError:
        raise ApiError("Invalid URL") from None
    if (p.scheme != scheme or not p.hostname or p.username is not None
            or p.password is not None or p.fragment or "#" in value
            or any(c.isspace() or ord(c) < 32 or ord(c) == 127 for c in value)
            or "*" in value or "\\" in value or (base and ("?" in value or p.query))
            or (port is not None and not 1 <= port <= 65535)
            or (scheme == "ldaps" and (p.path not in ("", "/") or "?" in value))):
        raise ApiError("Use an explicit " + scheme.upper() + " URL without credentials or wildcards")
    return value.rstrip("/") if base else value


def realm_name(value):
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]{0,127}", value):
        raise ApiError("Invalid realm name")
    return value


def required(value, label):
    if not value.strip():
        raise ApiError(label + " is required")
    return value.strip()


def segment(value):
    return quote(str(value), safe="")


class NoRedirect(HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        raise ApiError("Redirect refused; enter the final HTTPS endpoint")


def certificate(value):
    """Convert a public PEM certificate into Keycloak's base64 DER format."""
    match = re.fullmatch(r"\s*-----BEGIN CERTIFICATE-----\s*([A-Za-z0-9+/=\s]+)"
                         r"-----END CERTIFICATE-----\s*", value)
    if not match:
        raise ApiError("Select exactly one public PEM certificate, not a private key")
    try:
        der = base64.b64decode(re.sub(r"\s", "", match[1]), validate=True)
        if len(der) < 64 or der[0] != 0x30:
            raise ValueError()
    except (ValueError, binascii.Error):
        raise ApiError("Invalid public certificate encoding") from None
    return base64.b64encode(der).decode("ascii")


class Keycloak:
    def __init__(self, base, auth_realm, client, secret, ca_file=None, *, opener=None):
        self.base = secure_url(base, base=True)
        self.auth_realm = realm_name(auth_realm)
        self.client = required(client, "Client ID")
        if not secret:
            raise ApiError("Service account secret is required")
        self._secret = secret
        self._token = None
        self._expiry = 0
        try:
            context = ssl.create_default_context(cafile=ca_file or None)
        except (OSError, ssl.SSLError):
            raise ApiError("Cannot load trusted CA file") from None
        self._opener = opener or build_opener(ProxyHandler({}), NoRedirect(),
                                              HTTPSHandler(context=context))

    def close(self):
        self._secret = self._token = None
        self._expiry = 0

    def _request(self, method, path, body=None, *, authenticated=True, form=False):
        headers = {"Accept": "application/json"}
        data = None
        if authenticated:
            headers["Authorization"] = "Bearer " + self._access_token()
        if body is not None:
            data = (urlencode(body) if form else json.dumps(body)).encode("utf-8")
            headers["Content-Type"] = ("application/x-www-form-urlencoded" if form
                                       else "application/json")
        try:
            with self._opener.open(Request(self.base + path, data=data,
                                            headers=headers, method=method), timeout=30) as resp:
                content = resp.read(8 * 1024 * 1024 + 1)
            if len(content) > 8 * 1024 * 1024:
                raise ApiError("Response exceeds size limit")
            return json.loads(content) if content else None
        except HTTPError as exc:
            code = exc.code
            exc.close()
            raise ApiError(f"Keycloak returned HTTP {code}; check endpoint and permissions") from None
        except (URLError, OSError, TimeoutError):
            raise ApiError("Keycloak connection failed; check network and CA trust") from None
        except (ValueError, UnicodeError):
            raise ApiError("Invalid JSON response from Keycloak") from None

    def _access_token(self):
        if not self._secret:
            raise ApiError("Disconnected")
        if self._token and time.monotonic() < self._expiry:
            return self._token
        data = self._request("POST", "/realms/" + segment(self.auth_realm)
                             + "/protocol/openid-connect/token",
                             {"grant_type": "client_credentials", "client_id": self.client,
                              "client_secret": self._secret}, authenticated=False, form=True)
        if (not isinstance(data, dict) or not isinstance(data.get("access_token"), str)
                or not data["access_token"] or not isinstance(data.get("expires_in"), (int, float))):
            raise ApiError("Invalid token response")
        self._token = data["access_token"]
        self._expiry = time.monotonic() + max(0, data["expires_in"] - 15)
        return self._token

    def _realm(self, realm):
        return "/admin/realms/" + segment(realm_name(realm))

    def _target(self, realm):
        if realm.lower() == "master":
            raise ApiError("Use a separate application realm, not master")
        return self._realm(realm)

    def realm(self, realm):
        obj = self._request("GET", self._realm(realm))
        if not isinstance(obj, dict) or not obj.get("id"):
            raise ApiError("Invalid realm response")
        return {"id": obj["id"], "enabled": bool(obj.get("enabled"))}

    def create_realm(self, realm):
        self._target(realm)
        self._request("POST", "/admin/realms", {"realm": realm, "enabled": True,
                                              "sslRequired": "all", "registrationAllowed": False})

    def ldap_providers(self, realm):
        path = self._target(realm) + "/components?" + urlencode(
            {"type": "org.keycloak.storage.UserStorageProvider"})
        return [{"id": x["id"], "name": x.get("name", "")} for x in self._request("GET", path)
                if x.get("providerId") == "ldap" and x.get("id")]

    def _provider(self, realm, provider):
        if not any(x["id"] == provider for x in self.ldap_providers(realm)):
            raise ApiError("Select an LDAP provider in this realm")

    def add_ad(self, realm, name, url, bind_dn, password, users_dn):
        path = self._target(realm)
        if not password:
            raise ApiError("LDAP bind password is required")
        config = {
            "vendor": "ad", "connectionUrl": secure_url(url, scheme="ldaps"),
            "authType": "simple", "bindDn": required(bind_dn, "Bind DN"),
            "bindCredential": password, "usersDn": required(users_dn, "Users DN"),
            "usernameLDAPAttribute": "sAMAccountName", "rdnLDAPAttribute": "cn",
            "uuidLDAPAttribute": "objectGUID", "userObjectClasses": "person, organizationalPerson, user",
            "customUserSearchFilter": "(&(objectCategory=person)(objectClass=user))",
            "searchScope": "2", "editMode": "READ_ONLY", "importEnabled": "true",
            "syncRegistrations": "false", "enabled": "true", "useTruststoreSpi": "always",
            "connectionPooling": "true", "fullSyncPeriod": "-1", "changedSyncPeriod": "-1",
            "startTls": "false",
        }
        self._request("POST", path + "/components", {
            "name": required(name, "Provider name"), "parentId": self.realm(realm)["id"],
            "providerType": "org.keycloak.storage.UserStorageProvider", "providerId": "ldap",
            "config": {k: [v] for k, v in config.items()},
        })

    def add_group_mapper(self, realm, provider, name, groups_dn):
        path = self._target(realm)
        self._provider(realm, provider)
        config = {
            "groups.dn": required(groups_dn, "Groups DN"), "group.name.ldap.attribute": "cn",
            "group.object.classes": "group", "membership.ldap.attribute": "member",
            "membership.attribute.type": "DN", "mode": "READ_ONLY",
            "user.roles.retrieve.strategy": "LOAD_GROUPS_BY_MEMBER_ATTRIBUTE",
            "preserve.group.inheritance": "false", "drop.non.existing.groups.during.sync": "false",
            "groups.path": "/",
        }
        self._request("POST", path + "/components", {
            "name": required(name, "Mapper name"), "parentId": provider,
            "providerType": "org.keycloak.storage.ldap.mappers.LDAPStorageMapper",
            "providerId": "group-ldap-mapper", "config": {k: [v] for k, v in config.items()},
        })

    def sync_users(self, realm, provider, *, changed=False):
        path = self._target(realm)
        self._provider(realm, provider)
        result = self._request("POST", path + "/user-storage/" + segment(provider)
                               + "/sync?" + urlencode({"action": "triggerChangedUsersSync"
                                                      if changed else "triggerFullSync"}))
        return {k: result[k] for k in ("added", "updated", "removed", "failed")
                if isinstance(result, dict) and isinstance(result.get(k), int)}

    @staticmethod
    def _managed(obj):
        return (obj.get("attributes") or {}).get("ice2k.managed") == "true"

    def clients(self, realm):
        path = self._target(realm) + "/clients?"
        first = 0
        items = []
        while True:
            batch = self._request("GET", path + urlencode({"first": first, "max": 100}))
            if not isinstance(batch, list):
                raise ApiError("Invalid client list")
            items.extend({"id": c["id"], "name": c.get("clientId", ""),
                          "protocol": c.get("protocol", ""), "enabled": bool(c.get("enabled")),
                          "managed": self._managed(c), "public": bool(c.get("publicClient"))}
                         for c in batch if c.get("id"))
            if len(batch) < 100:
                return items
            first += len(batch)
            if first >= 10000:
                raise ApiError("Client list exceeds limit")

    def add_oidc(self, realm, client_id, redirect, *, public=False):
        self._request("POST", self._target(realm) + "/clients", {
            "clientId": required(client_id, "Client ID"), "protocol": "openid-connect",
            "enabled": False, "publicClient": bool(public), "clientAuthenticatorType": "client-secret",
            "standardFlowEnabled": True, "implicitFlowEnabled": False,
            "directAccessGrantsEnabled": False, "serviceAccountsEnabled": False,
            "fullScopeAllowed": False, "redirectUris": [secure_url(redirect)], "webOrigins": [],
            "attributes": {"pkce.code.challenge.method": "S256", "ice2k.managed": "true"},
        })

    def add_saml(self, realm, entity_id, acs, signing_certificate):
        acs = secure_url(acs)
        self._request("POST", self._target(realm) + "/clients", {
            "clientId": required(entity_id, "SP entity ID"), "protocol": "saml", "enabled": False,
            "fullScopeAllowed": False, "redirectUris": [acs],
            "attributes": {"ice2k.managed": "true", "saml.client.signature": "true",
                           "saml.signing.certificate": certificate(signing_certificate),
                           "saml.server.signature": "true", "saml.assertion.signature": "true",
                           "saml.signature.algorithm": "RSA_SHA256",
                           "saml_assertion_consumer_url_post": acs,
                           "saml.force.post.binding": "true"},
        })

    def _managed_client(self, realm, client_id):
        path = self._target(realm) + "/clients/" + segment(client_id)
        obj = self._request("GET", path)
        if not isinstance(obj, dict) or not self._managed(obj):
            raise ApiError("Only clients created by this console can be changed here")
        return path, obj

    def set_enabled(self, realm, client_id, enabled):
        path, obj = self._managed_client(realm, client_id)
        # Partial update avoids sending unrelated settings, including secrets.
        self._request("PUT", path, {"enabled": bool(enabled)})

    def client_secret(self, realm, client_id):
        path, obj = self._managed_client(realm, client_id)
        if obj.get("protocol") != "openid-connect" or obj.get("publicClient"):
            raise ApiError("Only confidential OpenID Connect clients have a client secret")
        result = self._request("GET", path + "/client-secret")
        if not isinstance(result, dict) or not isinstance(result.get("value"), str):
            raise ApiError("No client secret returned")
        return result["value"]

    def discovery(self, realm):
        self._target(realm)
        root = self.base + "/realms/" + segment(realm)
        return (root + "/.well-known/openid-configuration", root + "/protocol/saml/descriptor")
