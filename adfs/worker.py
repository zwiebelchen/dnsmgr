"""Anfragen der AD FS-Konsole: JSON auf der Eingabe, JSON auf der Ausgabe.

Jede Anfrage bringt die Zugangsdaten mit; gespeichert wird nichts. Root-Rechte
braucht nur deployworker.py.
"""
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import pimfa
from kcapi import ApiError, Keycloak, segment


def read_certificate(path):
    try:
        with open(path, "rb") as f:
            raw = f.read(65537)
        if len(raw) > 65536:
            raise ValueError()
        return raw.decode("ascii")
    except (OSError, UnicodeError, ValueError):
        raise ApiError("Das Zertifikat lässt sich nicht lesen.") from None


def load(api, realm):
    oidc, saml = api.discovery(realm)
    base = api.base + "/realms/" + segment(realm)
    return {"realm": realm, "enabled": api.realm(realm)["enabled"], "url": api.base,
            "providers": api.ldap_providers(realm), "clients": api.clients(realm),
            "endpoints": [["OpenID Connect-Konfiguration", oidc], ["SAML 2.0-Verbundmetadaten", saml], ["Kontoverwaltung für Benutzer", base + "/account/"],
                          ["Webverwaltung", api.base + "/admin/" + segment(realm) + "/console/"]]}


def federation(action, d):
    c, realm = d["conn"], d["conn"]["realm"].strip()
    api = Keycloak(c["url"], c["auth"], c["client"], c["secret"], c.get("ca") or None)
    try:
        if action == "load":
            pass
        elif action == "create-realm":
            api.create_realm(realm)
        elif action == "add-ad":
            api.add_ad(realm, d["name"], d["url"], d["bind_dn"], d["password"], d["users_dn"])
        elif action == "add-groups":
            api.add_group_mapper(realm, d["provider"], d["name"], d["groups_dn"])
        elif action == "sync":
            return api.sync_users(realm, d["provider"], changed=d.get("changed") is True)
        elif action == "add-oidc":
            api.add_oidc(realm, d["client_id"], d["redirect"], public=d.get("public") is True)
        elif action == "add-saml":
            api.add_saml(realm, d["entity_id"], d["acs"], read_certificate(d["cert"]))
        elif action == "enable":
            api.set_enabled(realm, d["id"], d["on"] is True)
        elif action == "mfa":
            api.configure_mfa(realm, d["id"], d["mode"], attested=d.get("attested") is True)
        elif action == "mfa-status":
            return api.mfa_status(realm, d["id"])
        elif action == "credentials":
            return api.mfa_credentials(realm, d["username"])
        elif action == "secret":
            return {"secret": api.client_secret(realm, d["id"])}
        else:
            raise ApiError("Unbekannter Vorgang.")
        return load(api, realm)
    finally:
        api.close()


def windows(action, d):
    if action == "pi-check":
        return {"url": pimfa.endpoint(d["url"])[0], "domain": pimfa.domain_name(d["domain"].strip()), "realm": pimfa.realm_name(d["realm"].strip())}
    if action == "pi-test":
        api = pimfa.PrivacyIDEA(d["url"], d["realm"].strip(), d.get("ca") or None)
        return {"lines": api.pilot(d["enrolled"], d["unenrolled"], d["unknown"], d["otp"])}
    if action == "pi-profile":
        return {"text": pimfa.registry_profile(d.get("url", ""), d.get("realm", ""), d.get("domain", ""), d["mode"], attested=d.get("attested") is True)}
    if action == "pi-gpo":
        digest = pimfa.pilot_msi_sha256(d["msi"])
        return {"sha256": digest, "text": pimfa.pilot_startup_script(d["url"], d["realm"], d["domain"], computer=d["computer"].strip(), dns_domain=d["dns_domain"].strip(),
                                                                       unc=d["unc"].strip(), sha256=digest, signer=d["signer"].strip())}
    raise ApiError("Unbekannter Vorgang.")


def main():
    req = json.load(sys.stdin)
    action, data = req["action"], req.get("data") or {}
    return windows(action, data) if action.startswith("pi-") else federation(action, data)


if __name__ == "__main__":
    try:
        print(json.dumps({"ok": True, "result": main()}, ensure_ascii=False))
    except ApiError as e:
        print(json.dumps({"ok": False, "error": str(e)}, ensure_ascii=False))
        sys.exit(1)
    except (KeyError, TypeError, ValueError, OSError):
        # Ausnahmetexte könnten Zugangsdaten enthalten
        print(json.dumps({"ok": False, "error": "Die Antwort des Servers ist unerwartet, oder Angaben fehlen."}, ensure_ascii=False))
        sys.exit(1)
