"""Scoped privacyIDEA Windows logon pilot; no changes to AD, GPO or endpoints."""
import json
import re
import ssl
from urllib.error import HTTPError, URLError
from urllib.parse import urlencode, urlsplit
from urllib.request import HTTPSHandler, ProxyHandler, Request, build_opener

from kcapi import ApiError, NoRedirect, secure_url, realm_name

REG = r"HKEY_LOCAL_MACHINE\SOFTWARE\NetKnights GmbH\PrivacyIDEA-CP"
PROVIDER_DOWNLOAD = "https://github.com/privacyidea/privacyidea-credential-provider/releases"
PROVIDER_DOCS = "https://privacyidea-credential-provider.readthedocs.io/en/v3.8.0.0/configuration.html"


def endpoint(base):
    url = secure_url(base, base=True)
    parsed = urlsplit(url)
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9.-]{0,252}", parsed.hostname or ""):
        raise ApiError("Use the TLS DNS hostname of the privacyIDEA server")
    if not re.fullmatch(r"(?:/[A-Za-z0-9_.-]+)*", parsed.path) or any(
            x in (".", "..") for x in parsed.path.split("/")):
        raise ApiError("Use a simple canonical privacyIDEA URL path")
    return url, parsed


def domain_name(value):
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9-]{0,14}", value):
        raise ApiError("Enter the Windows NetBIOS domain name (1–15 characters)")
    return value.upper()


def user_name(value):
    if not re.fullmatch(r"[A-Za-z0-9_.-]{1,128}", value):
        raise ApiError("Use a bare pilot login name, without domain or realm")
    return value


class PrivacyIDEA:
    def __init__(self, base, realm, ca_file=None, *, opener=None):
        self.base, _ = endpoint(base)
        self.realm = realm_name(realm)
        try:
            ctx = ssl.create_default_context(cafile=ca_file or None)
        except (OSError, ssl.SSLError):
            raise ApiError("Cannot load trusted CA file") from None
        self.opener = opener or build_opener(ProxyHandler({}), NoRedirect(), HTTPSHandler(context=ctx))

    def validate(self, user, otp):
        body = urlencode({"user": user_name(user), "realm": self.realm, "pass": otp}).encode()
        request = Request(self.base + "/validate/check", data=body, method="POST",
                          headers={"Accept": "application/json",
                                   "Content-Type": "application/x-www-form-urlencoded"})
        try:
            with self.opener.open(request, timeout=15) as response:
                raw = response.read(1024 * 1024 + 1)
            if len(raw) > 1024 * 1024:
                raise ApiError("privacyIDEA response exceeds limit")
            reply = json.loads(raw)
        except HTTPError as exc:
            code = exc.code
            exc.close()
            raise ApiError(f"privacyIDEA HTTP {code}; check endpoint and policy") from None
        except (URLError, OSError, TimeoutError):
            raise ApiError("privacyIDEA HTTPS connection failed; check network and CA") from None
        except (ValueError, UnicodeError):
            raise ApiError("Invalid privacyIDEA JSON response") from None
        result = reply.get("result") if isinstance(reply, dict) else None
        if not isinstance(result, dict) or result.get("status") is not True or type(result.get("value")) is not bool:
            raise ApiError("privacyIDEA did not provide an unambiguous authentication result")
        detail = reply.get("detail")
        return result["value"], isinstance(detail, dict) and detail.get("type") == "totp" and bool(detail.get("serial"))

    def pilot(self, enrolled, unenrolled, unknown, otp):
        names = [user_name(n) for n in (enrolled, unenrolled, unknown)]
        if len(set(n.lower() for n in names)) != 3:
            raise ApiError("Three distinct pilot identities are required")
        if not re.fullmatch(r"[0-9]{6,8}", otp):
            raise ApiError("Enter a fresh TOTP code (6–8 digits)")
        wrong = "0" * len(otp) if otp != "0" * len(otp) else "1" * len(otp)
        checks = [("Enrolled, missing OTP", names[0], ""),
                  ("Enrolled, incorrect OTP", names[0], wrong),
                  ("Unenrolled account", names[1], wrong),
                  ("Nonexistent account", names[2], wrong)]
        outcomes = []
        for label, identity, value in checks:
            success, _ = self.validate(identity, value)
            if success:
                raise ApiError(label + ": unexpectedly accepted. Do not enforce Windows MFA.")
            outcomes.append(label + ": denied")
        success, token = self.validate(names[0], otp)
        if not success or not token:
            raise ApiError("Valid TOTP not verified. Check enrollment, policy and current code.")
        return outcomes + ["Enrolled, valid TOTP: accepted by TOTP token"]


def _reg_value(key, value):
    if any(c in value for c in ('"', "\\", "\r", "\n")):
        raise ApiError("Unsafe registry value")
    return f'"{key}"="{value}"'


def registry_profile(base, realm, domain, mode, *, attested=False):
    """Export a Windows Credential Provider 3.8 pilot or one-client enforcement profile.
    Does not install the provider, touch a Windows device, or prove enforcement."""
    if mode not in ("pilot", "enforce", "recovery"):
        raise ApiError("Unknown Windows profile")
    if mode == "enforce" and attested is not True:
        raise ApiError("Confirm completed client tests and recovery before enforcement export")
    if mode == "recovery":
        return ("Windows Registry Editor Version 5.00\r\n\r\n"
                f"[{REG}]\r\n" + _reg_value("enable_filter", "0") + "\r\n")
    _, parsed = endpoint(base)
    realm, domain = realm_name(realm), domain_name(domain)
    values = {"hostname": parsed.hostname, "path": parsed.path,
              "custom_port": str(parsed.port or 443),
              "ssl_ignore_invalid_cn": "0", "ssl_ignore_unknown_ca": "0",
              "default_realm": realm,
              "username_password": "1", "two_step_send_password": "0",
              "two_step_send_empty_password": "0",
              "debug_log": "0", "log_sensitive": "0",
              "enable_filter": "1" if mode == "enforce" else "0",
              "cpus_logon": "0e" if mode == "enforce" else "0d",
              "cpus_unlock": "0e" if mode == "enforce" else "0d",
              "cpus_credui": "0d"}
    lines = ["Windows Registry Editor Version 5.00", "", f"[{REG}]"]
    lines += [_reg_value(k, v) for k, v in values.items()]
    # Only for a fresh pilot install; clear stale explicit exclusions and fallback.
    lines += [f'"{key}"=-' for key in ("filter_whitelist", "excluded_account", "excluded_group",
                                      "excluded_group_netbios_address", "fallback_hostname",
                                      "fallback_path", "fallback_port", "autologon_username",
                                      "autologon_domain", "autologon_password")]
    lines += ["", f"[{REG}\\realm-mapping]", _reg_value(domain, realm), ""]
    return "\r\n".join(lines)
