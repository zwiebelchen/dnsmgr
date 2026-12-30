"""Small Keycloak Admin REST client. No on-disk credentials, HTTP or redirects."""
import base64
import binascii
import json
import hashlib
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
        raise ApiError("Die Adresse ist ungültig.") from None
    if (p.scheme != scheme or not p.hostname or p.username is not None
            or p.password is not None or p.fragment or "#" in value
            or any(c.isspace() or ord(c) < 32 or ord(c) == 127 for c in value)
            or "*" in value or "\\" in value or (base and ("?" in value or p.query))
            or (port is not None and not 1 <= port <= 65535)
            or (scheme == "ldaps" and (p.path not in ("", "/") or "?" in value))):
        raise ApiError("Geben Sie eine vollständige Adresse mit " + scheme + ":// ein, ohne Zugangsdaten und Platzhalter.")
    return value.rstrip("/") if base else value


def realm_name(value):
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]{0,127}", value):
        raise ApiError("Der Name des Bereichs (Realm) ist ungültig.")
    return value


def required(value, label):
    if not value.strip():
        raise ApiError(label + " fehlt.")
    return value.strip()


def segment(value):
    return quote(str(value), safe="")


class NoRedirect(HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        raise ApiError("Der Server leitet weiter. Geben Sie die endgültige Adresse an.")


def certificate(value):
    """Convert a public PEM certificate into Keycloak's base64 DER format."""
    match = re.fullmatch(r"\s*-----BEGIN CERTIFICATE-----\s*([A-Za-z0-9+/=\s]+)"
                         r"-----END CERTIFICATE-----\s*", value)
    if not match:
        raise ApiError("Wählen Sie genau ein öffentliches Zertifikat (PEM), keinen Schlüssel.")
    try:
        der = base64.b64decode(re.sub(r"\s", "", match[1]), validate=True)
        if len(der) < 64 or der[0] != 0x30:
            raise ValueError()
    except (ValueError, binascii.Error):
        raise ApiError("Das Zertifikat ist beschädigt.") from None
    return base64.b64encode(der).decode("ascii")


class Keycloak:
    def __init__(self, base, auth_realm, client, secret, ca_file=None, *, opener=None):
        self.base = secure_url(base, base=True)
        self.auth_realm = realm_name(auth_realm)
        self.client = required(client, "Client-ID")
        if not secret:
            raise ApiError("Geben Sie das Clientgeheimnis ein.")
        self._secret = secret
        self._token = None
        self._expiry = 0
        try:
            context = ssl.create_default_context(cafile=ca_file or None)
        except (OSError, ssl.SSLError):
            raise ApiError("Das CA-Zertifikat lässt sich nicht lesen.") from None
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
                raise ApiError("Die Antwort des Servers ist zu groß.")
            return json.loads(content) if content else None
        except HTTPError as exc:
            code = exc.code
            exc.close()
            raise ApiError(f"Der Verbundserver meldet HTTP {code}. Prüfen Sie Adresse, Zugangsdaten und Rechte des Verwaltungsclients.") from None
        except (URLError, OSError, TimeoutError):
            raise ApiError("Der Verbundserver ist nicht erreichbar, oder sein Zertifikat ist nicht vertrauenswürdig.") from None
        except (ValueError, UnicodeError):
            raise ApiError("Die Antwort des Verbundservers ist unverständlich.") from None

    def _access_token(self):
        if not self._secret:
            raise ApiError("Es besteht keine Verbindung.")
        if self._token and time.monotonic() < self._expiry:
            return self._token
        data = self._request("POST", "/realms/" + segment(self.auth_realm)
                             + "/protocol/openid-connect/token",
                             {"grant_type": "client_credentials", "client_id": self.client,
                              "client_secret": self._secret}, authenticated=False, form=True)
        if (not isinstance(data, dict) or not isinstance(data.get("access_token"), str)
                or not data["access_token"] or not isinstance(data.get("expires_in"), (int, float))):
            raise ApiError("Die Anmeldung am Verbundserver lieferte kein Token.")
        self._token = data["access_token"]
        self._expiry = time.monotonic() + max(0, data["expires_in"] - 15)
        return self._token

    def _realm(self, realm):
        return "/admin/realms/" + segment(realm_name(realm))

    def _target(self, realm):
        if realm.lower() == "master":
            raise ApiError("Verwenden Sie einen eigenen Bereich, nicht master.")
        return self._realm(realm)

    def realm(self, realm):
        obj = self._request("GET", self._realm(realm))
        if not isinstance(obj, dict) or not obj.get("id"):
            raise ApiError("Der Bereich lässt sich nicht lesen.")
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
            raise ApiError("Diese Anspruchsanbieter-Vertrauensstellung gibt es nicht.")

    def add_ad(self, realm, name, url, bind_dn, password, users_dn):
        path = self._target(realm)
        if not password:
            raise ApiError("Geben Sie das Kennwort des Dienstkontos ein.")
        config = {
            "vendor": "ad", "connectionUrl": secure_url(url, scheme="ldaps"),
            "authType": "simple", "bindDn": required(bind_dn, "Dienstkonto (DN)"),
            "bindCredential": password, "usersDn": required(users_dn, "Benutzercontainer (DN)"),
            "usernameLDAPAttribute": "sAMAccountName", "rdnLDAPAttribute": "cn",
            "uuidLDAPAttribute": "objectGUID", "userObjectClasses": "person, organizationalPerson, user",
            "customUserSearchFilter": "(&(objectCategory=person)(objectClass=user))",
            "searchScope": "2", "editMode": "READ_ONLY", "importEnabled": "true",
            "syncRegistrations": "false", "enabled": "true", "useTruststoreSpi": "always",
            "connectionPooling": "true", "fullSyncPeriod": "-1", "changedSyncPeriod": "-1",
            "startTls": "false",
        }
        self._request("POST", path + "/components", {
            "name": required(name, "Anzeigename"), "parentId": self.realm(realm)["id"],
            "providerType": "org.keycloak.storage.UserStorageProvider", "providerId": "ldap",
            "config": {k: [v] for k, v in config.items()},
        })

    def add_group_mapper(self, realm, provider, name, groups_dn):
        path = self._target(realm)
        self._provider(realm, provider)
        config = {
            "groups.dn": required(groups_dn, "Gruppencontainer (DN)"), "group.name.ldap.attribute": "cn",
            "group.object.classes": "group", "membership.ldap.attribute": "member",
            "membership.attribute.type": "DN", "mode": "READ_ONLY",
            "user.roles.retrieve.strategy": "LOAD_GROUPS_BY_MEMBER_ATTRIBUTE",
            "preserve.group.inheritance": "false", "drop.non.existing.groups.during.sync": "false",
            "groups.path": "/",
        }
        self._request("POST", path + "/components", {
            "name": required(name, "Name"), "parentId": provider,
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
                raise ApiError("Die Liste der Anwendungen ist unverständlich.")
            items.extend({"id": c["id"], "name": c.get("clientId", ""),
                          "protocol": c.get("protocol", ""), "enabled": bool(c.get("enabled")),
                          "managed": self._managed(c), "public": bool(c.get("publicClient")),
                          "mfa": (c.get("attributes") or {}).get("ice2k.mfa", "")}
                         for c in batch if c.get("id"))
            if len(batch) < 100:
                return items
            first += len(batch)
            if first >= 10000:
                raise ApiError("Der Bereich enthält zu viele Anwendungen.")

    def add_oidc(self, realm, client_id, redirect, *, public=False):
        self._request("POST", self._target(realm) + "/clients", {
            "clientId": required(client_id, "Client-ID"), "protocol": "openid-connect",
            "enabled": False, "publicClient": bool(public), "clientAuthenticatorType": "client-secret",
            "standardFlowEnabled": True, "implicitFlowEnabled": False,
            "directAccessGrantsEnabled": False, "serviceAccountsEnabled": False,
            "fullScopeAllowed": False, "redirectUris": [secure_url(redirect)], "webOrigins": [],
            "attributes": {"pkce.code.challenge.method": "S256", "ice2k.managed": "true"},
        })

    def add_saml(self, realm, entity_id, acs, signing_certificate):
        acs = secure_url(acs)
        self._request("POST", self._target(realm) + "/clients", {
            "clientId": required(entity_id, "Bezeichner (Entity-ID)"), "protocol": "saml", "enabled": False,
            "fullScopeAllowed": False, "redirectUris": [acs],
            "attributes": {"ice2k.managed": "true", "saml.client.signature": "true",
                           "saml.signing.certificate": certificate(signing_certificate),
                           "saml.server.signature": "true", "saml.assertion.signature": "true",
                           "saml.signature.algorithm": "RSA_SHA256",
                           "saml_assertion_consumer_url_post": acs,
                           "saml.force.post.binding": "true", "saml.allow.ecp.flow": "false"},
        })

    def _managed_client(self, realm, client_id):
        path = self._target(realm) + "/clients/" + segment(client_id)
        obj = self._request("GET", path)
        if not isinstance(obj, dict) or not self._managed(obj):
            raise ApiError("Hier lassen sich nur Vertrauensstellungen ändern, die diese Konsole angelegt hat.")
        return path, obj

    def set_enabled(self, realm, client_id, enabled):
        path, obj = self._managed_client(realm, client_id)
        if enabled and (obj.get("attributes") or {}).get("ice2k.mfa"):
            self._verify_mfa(realm, obj, (obj.get("attributes") or {})["ice2k.mfa"])
        # Partial update avoids sending unrelated settings, including secrets.
        self._request("PUT", path, {"enabled": bool(enabled)})

    # Per-application pilot flows. Never modify the realm browser binding,
    # default required actions, built-in flows or existing unmanaged clients.
    MFA_FACTORS = {"totp": ("auth-otp-form",),
                   "webauthn": ("webauthn-authenticator",),
                   "either": ("auth-otp-form", "webauthn-authenticator")}
    MFA_MARKER = "ice2k application MFA v1"

    @staticmethod
    def _mfa_alias(client_id, mode):
        return "ice2k-mfa-" + mode + "-" + hashlib.sha256(client_id.encode()).hexdigest()[:20]

    def _mfa_paths(self, realm, alias):
        root = self._target(realm) + "/authentication"
        return root, root + "/flows/" + segment(alias)

    def _flows(self, realm):
        rows = self._request("GET", self._target(realm) + "/authentication/flows")
        if not isinstance(rows, list) or not all(isinstance(x, dict) for x in rows):
            raise ApiError("Die Liste der Anmeldeabläufe ist unverständlich.")
        return rows

    def _flow(self, realm, alias):
        matches = [x for x in self._flows(realm) if x.get("alias") == alias]
        if len(matches) > 1:
            raise ApiError("Der Anmeldeablauf ist nicht eindeutig.")
        return matches[0] if matches else None

    def _executions(self, realm, alias):
        _, path = self._mfa_paths(realm, alias)
        rows = self._request("GET", path + "/executions")
        if not isinstance(rows, list) or not all(isinstance(x, dict) and isinstance(x.get("level"), int) for x in rows):
            raise ApiError("Die Schritte des Anmeldeablaufs sind unverständlich.")
        rows = [x for x in rows if x["level"] == 0]
        if not all(x.get("id") for x in rows):
            raise ApiError("Ein Schritt des Anmeldeablaufs hat keine Kennung.")
        return rows

    @staticmethod
    def _assert_flow(flow, *, top):
        if (not flow or not flow.get("id") or flow.get("builtIn") is not False
                or flow.get("topLevel") is not top or flow.get("providerId") != "basic-flow"
                or flow.get("description") != Keycloak.MFA_MARKER):
            raise ApiError("Der Anmeldeablauf wurde geändert. Prüfen Sie ihn in der Webverwaltung.")
        return flow["id"]

    @staticmethod
    def _assert_steps(rows, expected):
        actual = [(x.get("authenticationFlow") is True,
                   x.get("displayName") if x.get("authenticationFlow") else x.get("providerId"),
                   x.get("requirement")) for x in rows]
        if actual != expected:
            raise ApiError("Der Anmeldeablauf entspricht nicht der Richtlinie. Prüfen Sie ihn, bevor Sie die Anwendung aktivieren.")
        return rows

    def _verify_mfa_flow(self, realm, alias, mode):
        factors = self.MFA_FACTORS.get(mode)
        if not factors:
            raise ApiError("Unbekannte Methode.")
        factor_alias, deny_alias = alias + "-factor", alias + "-deny"
        flow_id = self._assert_flow(self._flow(realm, alias), top=True)
        top = self._assert_steps(self._executions(realm, alias), [
            (False, "auth-username-password-form", "REQUIRED"),
            (True, factor_alias, "CONDITIONAL"), (True, deny_alias, "CONDITIONAL")])
        root, _ = self._mfa_paths(realm, alias)
        for row, name in ((top[1], factor_alias), (top[2], deny_alias)):
            child_id = row.get("flowId")
            if not child_id:
                raise ApiError("Im Anmeldeablauf fehlt ein Teil.")
            child = self._request("GET", root + "/flows/" + segment(child_id))
            if self._assert_flow(child, top=False) != child_id or child.get("alias") != name:
                raise ApiError("Die Teile des Anmeldeablaufs passen nicht zusammen.")
        req = "ALTERNATIVE" if len(factors) > 1 else "REQUIRED"
        factor_rows = self._assert_steps(self._executions(realm, factor_alias),
                           [(False, "conditional-user-configured", "REQUIRED")] +
                           [(False, f, req) for f in factors])
        deny_rows = self._assert_steps(self._executions(realm, deny_alias), [
            (False, "conditional-sub-flow-executed", "REQUIRED"),
            (False, "deny-access-authenticator", "REQUIRED")])
        if any(x.get("authenticationConfig") for x in [top[0], *factor_rows, deny_rows[1]]):
            raise ApiError("Der Anmeldeablauf enthält unerwartete Einstellungen.")
        root, _ = self._mfa_paths(realm, alias)
        config_id = deny_rows[0].get("authenticationConfig")
        if not config_id:
            raise ApiError("Im Anmeldeablauf fehlt die Bedingung für das Ablehnen.")
        config = self._request("GET", root + "/config/" + segment(config_id))
        if not isinstance(config, dict) or config.get("config") != {
            "flow_to_check": factor_alias, "check_result": "not-executed"}:
            raise ApiError("Die Bedingung für das Ablehnen stimmt nicht.")
        return flow_id

    def _add_execution(self, realm, alias, provider, requirement):
        root, path = self._mfa_paths(realm, alias)
        self._request("POST", path + "/executions/execution", {"provider": provider})
        rows = [x for x in self._executions(realm, alias)
                if x.get("providerId") == provider and not x.get("authenticationFlow")]
        if len(rows) != 1 or requirement not in rows[0].get("requirementChoices", []):
            raise ApiError("Diese Version des Verbundservers bietet die Methode nicht an. An der Anwendung wurde nichts geändert.")
        self._request("PUT", path + "/executions", {"id": rows[0]["id"], "requirement": requirement})
        return rows[0]["id"]

    def _add_subflow(self, realm, alias, child):
        _, path = self._mfa_paths(realm, alias)
        self._request("POST", path + "/executions/flow", {
            "alias": child, "type": "basic-flow", "description": self.MFA_MARKER})
        rows = [x for x in self._executions(realm, alias)
                if x.get("authenticationFlow") is True and x.get("displayName") == child]
        if len(rows) != 1 or "CONDITIONAL" not in rows[0].get("requirementChoices", []):
            raise ApiError("Diese Version des Verbundservers kennt keine bedingten Abläufe. An der Anwendung wurde nichts geändert.")
        self._request("PUT", path + "/executions", {"id": rows[0]["id"], "requirement": "CONDITIONAL"})

    def _create_mfa_flow(self, realm, alias, mode):
        root, _ = self._mfa_paths(realm, alias)
        factor_alias, deny_alias = alias + "-factor", alias + "-deny"
        if any(self._flow(realm, a) for a in (alias, factor_alias, deny_alias)):
            # An interrupted or manually edited flow is never resumed blindly.
            return self._verify_mfa_flow(realm, alias, mode)
        self._request("POST", root + "/flows", {"alias": alias, "description": self.MFA_MARKER,
                                                "providerId": "basic-flow", "topLevel": True, "builtIn": False})
        self._add_execution(realm, alias, "auth-username-password-form", "REQUIRED")
        self._add_subflow(realm, alias, factor_alias)
        self._add_execution(realm, factor_alias, "conditional-user-configured", "REQUIRED")
        factors = self.MFA_FACTORS[mode]
        for factor in factors:
            self._add_execution(realm, factor_alias, factor, "ALTERNATIVE" if len(factors) > 1 else "REQUIRED")
        self._add_subflow(realm, alias, deny_alias)
        condition = self._add_execution(realm, deny_alias, "conditional-sub-flow-executed", "REQUIRED")
        self._request("POST", root + "/executions/" + segment(condition) + "/config",
                      {"alias": alias + "-deny-config", "config": {
                          "flow_to_check": factor_alias, "check_result": "not-executed"}})
        self._add_execution(realm, deny_alias, "deny-access-authenticator", "REQUIRED")
        return self._verify_mfa_flow(realm, alias, mode)

    def _mfa_grants(self, obj):
        if obj.get("protocol") not in ("openid-connect", "saml"):
            raise ApiError("Mehrstufige Authentifizierung geht nur mit OpenID Connect oder SAML.")
        if obj["protocol"] == "saml" and (obj.get("attributes") or {}).get("saml.allow.ecp.flow", "false") != "false":
            raise ApiError("Schalten Sie SAML ECP aus; es umgeht die Anmeldung im Browser.")
        if obj["protocol"] == "openid-connect":
            if obj.get("standardFlowEnabled") is not True or any(
                obj.get(k) is not False for k in ("directAccessGrantsEnabled", "implicitFlowEnabled",
                                                  "serviceAccountsEnabled")):
                raise ApiError("Erlauben Sie bei dieser Anwendung nur den Authorization Code Flow; andere Wege umgehen den zweiten Faktor.")
            attrs = obj.get("attributes") or {}
            for key in ("oauth2.device.authorization.grant.enabled", "oidc.ciba.grant.enabled",
                        "standard.token.exchange.enabled"):
                if attrs.get(key, "false") != "false":
                    raise ApiError("Schalten Sie Device Flow, CIBA und Token Exchange aus; sie umgehen den zweiten Faktor.")

    def _otp_policy(self, realm, mode):
        if mode in ("totp", "either"):
            info = self._request("GET", self._target(realm))
            if not isinstance(info, dict) or info.get("otpPolicyType") != "totp":
                raise ApiError("Stellen Sie die OTP-Richtlinie des Bereichs in der Webverwaltung auf TOTP.")

    def _verify_mfa(self, realm, obj, mode):
        self._mfa_grants(obj)
        self._otp_policy(realm, mode)
        flow_id = self._verify_mfa_flow(realm, self._mfa_alias(obj["id"], mode), mode)
        if (obj.get("authenticationFlowBindingOverrides") or {}) != {"browser": flow_id}:
            raise ApiError("Die Anwendung ist nicht mit dem geprüften Anmeldeablauf verbunden.")
        return flow_id

    def configure_mfa(self, realm, client_id, mode, *, attested=False):
        if mode not in self.MFA_FACTORS or attested is not True:
            raise ApiError("Wählen Sie eine Methode und bestätigen Sie die Vorbereitungen.")
        path, obj = self._managed_client(realm, client_id)
        if obj.get("id") != client_id or obj.get("enabled") is not False:
            raise ApiError("Deaktivieren Sie die Vertrauensstellung zuerst.")
        self._mfa_grants(obj)
        self._otp_policy(realm, mode)
        attrs = obj.get("attributes") or {}
        old = attrs.get("ice2k.mfa")
        if old:
            self._verify_mfa(realm, obj, old)
        elif obj.get("authenticationFlowBindingOverrides"):
            raise ApiError("Die Anwendung hat schon einen eigenen Anmeldeablauf. Ändern Sie ihn in der Webverwaltung.")
        alias = self._mfa_alias(client_id, mode)
        flow_id = self._create_mfa_flow(realm, alias, mode)
        # Re-read before binding. Never bind a partially built flow or enable a client.
        _, current = self._managed_client(realm, client_id)
        if current != obj:
            raise ApiError("Die Anwendung wurde inzwischen geändert. Aktualisieren Sie die Ansicht.")
        self._request("PUT", path, {"attributes": {**attrs, "ice2k.mfa": mode},
                                    "authenticationFlowBindingOverrides": {"browser": flow_id}})
        _, updated = self._managed_client(realm, client_id)
        if updated.get("enabled") is not False or (updated.get("attributes") or {}).get("ice2k.mfa") != mode:
            raise ApiError("Die Änderung ließ sich nicht bestätigen. Lassen Sie die Anwendung deaktiviert und prüfen Sie sie in der Webverwaltung.")
        self._verify_mfa(realm, updated, mode)

    def mfa_status(self, realm, client_id):
        _, obj = self._managed_client(realm, client_id)
        mode = (obj.get("attributes") or {}).get("ice2k.mfa")
        if mode:
            self._verify_mfa(realm, obj, mode)
        return {"policy": mode or "not managed", "enabled": obj.get("enabled") is True}

    def mfa_credentials(self, realm, username):
        username = required(username, "Benutzername")
        if len(username) > 256:
            raise ApiError("Der Benutzername ist zu lang.")
        root = self._target(realm)
        users = self._request("GET", root + "/users?" + urlencode({"username": username, "exact": "true", "max": 2}))
        if not isinstance(users, list) or len(users) != 1 or not users[0].get("id") or users[0].get("username", "").casefold() != username.casefold():
            raise ApiError("Diesen Benutzer gibt es nicht.")
        user = users[0]
        credentials = self._request("GET", root + "/users/" + segment(user["id"]) + "/credentials")
        if not isinstance(credentials, list):
            raise ApiError("Die Anmeldefaktoren lassen sich nicht lesen.")
        # No seeds, credential IDs, public key blobs or raw credential objects
        # are returned to the UI. Counts are metadata, not proof of authentication.
        return {"username": user["username"], "otp": sum(c.get("type") == "otp" for c in credentials),
                "webauthn": sum(c.get("type") == "webauthn" for c in credentials),
                "enabled": user.get("enabled") is True}

    def client_secret(self, realm, client_id):
        path, obj = self._managed_client(realm, client_id)
        if obj.get("protocol") != "openid-connect" or obj.get("publicClient"):
            raise ApiError("Nur vertrauliche OpenID-Connect-Anwendungen haben ein Geheimnis.")
        result = self._request("GET", path + "/client-secret")
        if not isinstance(result, dict) or not isinstance(result.get("value"), str):
            raise ApiError("Der Verbundserver lieferte kein Geheimnis.")
        return result["value"]

    def discovery(self, realm):
        self._target(realm)
        root = self.base + "/realms/" + segment(realm)
        return (root + "/.well-known/openid-configuration", root + "/protocol/saml/descriptor")
