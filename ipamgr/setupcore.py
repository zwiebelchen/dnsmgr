"""Reviewed remote installer steps. Native tools prompt for all credentials."""
from dataclasses import dataclass
import re
import shlex

class SetupError(ValueError):
    pass

def domain(value):
    value = value.strip().lower()
    if len(value) > 253 or not re.fullmatch(r"[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?(?:\.[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?)+", value):
        raise SetupError("Use a fully qualified DNS name (ASCII).")
    if value.rsplit(".", 1)[-1].isdigit():
        raise SetupError("Use a DNS name, not an IP address.")
    return value

def account(value):
    if not re.fullmatch(r"[a-zA-Z0-9_][a-zA-Z0-9_.-]{0,63}", value):
        raise SetupError("Use an explicit local SSH/IPA account name without spaces.")
    return value

def belongs(host, realm):
    if not host.endswith("." + realm):
        raise SetupError("Host must be inside the selected DNS domain.")

def cmd(*args):
    return shlex.join(args)

def check(expr, message):
    return expr + " || { printf '%s\\n' " + shlex.quote(message) + " >&2; exit 1; }"

@dataclass(frozen=True)
class Plan:
    host: str
    login: str
    step: str
    script: str
    changes: bool

    def ssh_args(self):
        return ["ssh", "-t", "-o", "StrictHostKeyChecking=yes", "-o",
                "ForwardAgent=no", "-o", "ForwardX11=no", "-o",
                "ClearAllForwardings=yes", "-l", self.login, self.host,
                "sh -c " + shlex.quote(self.script)]

STEPS = ("inspect", "install", "prepare", "check-ipa", "check-ad", "trust", "fetch", "verify")

def plan(step, ipa_host, ipa_domain, ad_host, ad_domain, login, admin="admin", dns=True, ipa_operator="admin"):
    if step not in STEPS:
        raise SetupError("Unknown step.")
    ipa_host, ipa_domain, ad_host, ad_domain = map(domain, (ipa_host, ipa_domain, ad_host, ad_domain))
    login, admin, ipa_operator = map(account, (login, admin, ipa_operator))
    belongs(ipa_host, ipa_domain)
    belongs(ad_host, ad_domain)
    if ipa_domain == ad_domain or ipa_domain.endswith("." + ad_domain) or ad_domain.endswith("." + ipa_domain):
        raise SetupError("Use independent, non-overlapping IPA and AD DNS realms.")
    host = ad_host if step in ("check-ad", "trust") else ipa_host
    lines = ["set -eu", check('[ "$(hostname -f)" = ' + shlex.quote(host) + ' ]', "Wrong target hostname; aborting.")]
    changes = step in ("install", "prepare", "trust", "fetch")

    def fresh_guard():
        lines.append(check("command -v dnf >/dev/null", "Requires a supported RPM-distribution IPA server."))
        for path in ("/etc/ipa/default.conf", "/etc/krb5.keytab", "/etc/sssd/sssd.conf",
                     "/var/lib/samba/private/sam.ldb", "/etc/samba/smb.conf", "/etc/dirsrv"):
            # root test prevents unreadable directories from masking an existing installation
            lines.append(check("sudo test ! -e " + path, "Existing identity/service configuration: " + path))

    def ipa_guard():
        lines.append(check("command -v ipactl >/dev/null && test -f /etc/ipa/default.conf", "Not an installed IPA server."))
        lines.append(check("sudo test ! -e /var/lib/samba/private/sam.ldb", "Samba AD DC detected."))
        lines.append(check("awk -F= '/^[[:space:]]*realm[[:space:]]*=/{gsub(/[[:space:]]/, \"\", $2); print $2}' /etc/ipa/default.conf | grep -Fx " + shlex.quote(ipa_domain.upper()) + " >/dev/null", "IPA realm mismatch."))
        lines.append("sudo ipactl status")

    def samba_guard():
        lines.append(check("command -v samba-tool >/dev/null && command -v testparm >/dev/null", "Samba tools missing."))
        lines.append(check('[ "$(sudo testparm -s --parameter-name=\'server role\' 2>/dev/null)" = "active directory domain controller" ]', "Not a Samba AD DC."))
        lines.append(check('[ "$(sudo testparm -s --parameter-name=realm 2>/dev/null | tr \'[:lower:]\' \'[:upper:]\')" = ' + shlex.quote(ad_domain.upper()) + ' ]', "AD realm mismatch."))
        lines.append("sudo samba-tool --version")
        lines.append("sudo samba-tool domain trust list")

    def dns_checks():
        lines.append(check("command -v dig >/dev/null", "Install DNS query tools (bind-utils/dnsutils) first."))
        for name, kind in ((ipa_host, "A"), (ad_host, "A"),
                           ("_ldap._tcp." + ipa_domain, "SRV"), ("_kerberos._tcp." + ipa_domain, "SRV"),
                           ("_ldap._tcp.dc._msdcs." + ad_domain, "SRV"), ("_kerberos._tcp." + ad_domain, "SRV")):
            # Require visible non-empty answers; the operator still checks correct addresses.
            lines.append(check(cmd("dig", "+short", name, kind) + " | grep .", "Missing DNS answer: " + name))

    if step in ("inspect", "install"):
        fresh_guard()
        lines += ["cat /etc/os-release", "timedatectl status", "getent ahosts " + ipa_host]
        if step == "install":
            packages = ["ipa-server"] + (["ipa-server-dns"] if dns else [])
            lines.append(cmd("sudo", "dnf", "install", *packages))
            lines.append(cmd("sudo", "ipa-server-install", "--hostname", ipa_host, "--domain", ipa_domain,
                             "--realm", ipa_domain.upper(), *(["--setup-dns"] if dns else [])))
            lines.append("sudo ipactl status")
    elif step == "prepare":
        ipa_guard()
        lines.append(cmd("sudo", "dnf", "install", "ipa-server-trust-ad", "samba-client"))
        lines.append("sudo ipa-adtrust-install")
    elif step == "check-ipa":
        ipa_guard()
        dns_checks()
    elif step == "check-ad":
        samba_guard()
        dns_checks()
    elif step == "trust":
        samba_guard()
        dns_checks()
        # Incoming from the AD perspective means AD identities may access IPA.
        # The IPA counterpart is created by the native Samba tool.
        lines.append(cmd("sudo", "samba-tool", "domain", "trust", "create", ipa_domain,
                         "--type=forest", "--direction=incoming", "--create-location=both",
                         "-U", admin + "@" + ipa_domain.upper()))
        lines.append("sudo samba-tool domain trust list")
        lines.append(cmd("sudo", "samba-tool", "domain", "trust", "show", ipa_domain))
    elif step in ("fetch", "verify"):
        ipa_guard()
        dns_checks()
        lines += ['cache=$(mktemp -d); trap \'rm -rf "$cache"\' EXIT; export KRB5CCNAME="FILE:$cache/ticket"',
                  cmd("kinit", ipa_operator + "@" + ipa_domain.upper()),
                  cmd("ipa", "trust-show", ad_domain)]
        if step == "fetch": lines.append(cmd("ipa", "trust-fetch-domains", ad_domain))
        lines += ["ipa idrange-find",
                  "printf '%s\\n' 'Check trust direction, SID/ID ranges, then test id user@AD.DOMAIN and a real restricted Linux login. No automatic HBAC grant.'"]
    # Do not let a successful terminal close before the operator reads it;
    # errors are reported by the terminal/SSH exit status, never retried.
    script = "\n".join(lines)
    return Plan(host, login, step, script, changes)
