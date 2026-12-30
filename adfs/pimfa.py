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
        raise ApiError("Geben Sie den DNS-Namen des privacyIDEA-Servers an.")
    if not re.fullmatch(r"(?:/[A-Za-z0-9_.-]+)*", parsed.path) or any(
            x in (".", "..") for x in parsed.path.split("/")):
        raise ApiError("Der Pfad in der Adresse ist ungültig.")
    return url, parsed


def domain_name(value):
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9-]{0,14}", value):
        raise ApiError("Geben Sie einen NetBIOS-Namen mit 1 bis 15 Zeichen an.")
    return value.upper()


def user_name(value):
    if not re.fullmatch(r"[A-Za-z0-9_.-]{1,128}", value):
        raise ApiError("Geben Sie den Anmeldenamen ohne Domäne an.")
    return value


class PrivacyIDEA:
    def __init__(self, base, realm, ca_file=None, *, opener=None):
        self.base, _ = endpoint(base)
        self.realm = realm_name(realm)
        try:
            ctx = ssl.create_default_context(cafile=ca_file or None)
        except (OSError, ssl.SSLError):
            raise ApiError("Das CA-Zertifikat lässt sich nicht lesen.") from None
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
                raise ApiError("Die Antwort von privacyIDEA ist zu groß.")
            reply = json.loads(raw)
        except HTTPError as exc:
            code = exc.code
            exc.close()
            raise ApiError(f"privacyIDEA meldet HTTP {code}. Prüfen Sie Adresse und Richtlinien.") from None
        except (URLError, OSError, TimeoutError):
            raise ApiError("privacyIDEA ist nicht erreichbar, oder das Zertifikat ist nicht vertrauenswürdig.") from None
        except (ValueError, UnicodeError):
            raise ApiError("Die Antwort von privacyIDEA ist unverständlich.") from None
        result = reply.get("result") if isinstance(reply, dict) else None
        if not isinstance(result, dict) or result.get("status") is not True or type(result.get("value")) is not bool:
            raise ApiError("privacyIDEA lieferte kein eindeutiges Ergebnis.")
        detail = reply.get("detail")
        return result["value"], isinstance(detail, dict) and detail.get("type") == "totp" and bool(detail.get("serial"))

    def pilot(self, enrolled, unenrolled, unknown, otp):
        names = [user_name(n) for n in (enrolled, unenrolled, unknown)]
        if len(set(n.lower() for n in names)) != 3:
            raise ApiError("Geben Sie drei verschiedene Testkonten an.")
        if not re.fullmatch(r"[0-9]{6,8}", otp):
            raise ApiError("Geben Sie den aktuellen Code mit 6 bis 8 Ziffern ein.")
        wrong = "0" * len(otp) if otp != "0" * len(otp) else "1" * len(otp)
        checks = [("Konto mit Token, ohne Code", names[0], ""),
                  ("Konto mit Token, falscher Code", names[0], wrong),
                  ("Konto ohne Token", names[1], wrong),
                  ("Unbekanntes Konto", names[2], wrong)]
        outcomes = []
        for label, identity, value in checks:
            success, _ = self.validate(identity, value)
            if success:
                raise ApiError(label + ": wurde angenommen, obwohl es abgelehnt werden muss. Erzwingen Sie den zweiten Faktor nicht.")
            outcomes.append(label + ": abgelehnt")
        success, token = self.validate(names[0], otp)
        if not success or not token:
            raise ApiError("Der richtige Code wurde nicht angenommen. Prüfen Sie Token, Richtlinie und Uhrzeit.")
        return outcomes + ["Konto mit Token, richtiger Code: angenommen"]


def _reg_value(key, value):
    if any(c in value for c in ('"', "\\", "\r", "\n")):
        raise ApiError("Ein Wert enthält unzulässige Zeichen.")
    return f'"{key}"="{value}"'


def registry_profile(base, realm, domain, mode, *, attested=False):
    """Export a Windows Credential Provider 3.8 pilot or one-client enforcement profile.
    Does not install the provider, touch a Windows device, or prove enforcement."""
    if mode not in ("pilot", "enforce", "recovery"):
        raise ApiError("Unbekanntes Profil.")
    if mode == "enforce" and attested is not True:
        raise ApiError("Bestätigen Sie zuerst die Tests und die Wiederherstellung.")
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


def pilot_msi_sha256(path):
    """Fingerprint a selected, already obtained vendor MSI. Never download it."""
    import hashlib
    from pathlib import Path
    p = Path(path)
    if p.suffix.lower() != ".msi" or not p.is_file() or not 0 < p.stat().st_size <= 1024**3:
        raise ApiError("Wählen Sie das MSI-Paket von privacyIDEA 3.8 (64 Bit).")
    digest = hashlib.sha256()
    try:
        with p.open("rb") as source:
            if source.read(8) != bytes.fromhex("d0cf11e0a1b11ae1"):
                raise ApiError("Die Datei ist kein MSI-Paket.")
            source.seek(0)
            for block in iter(lambda: source.read(1024*1024), b""):
                digest.update(block)
    except OSError as exc:
        raise ApiError("Das MSI-Paket lässt sich nicht lesen.") from exc
    return digest.hexdigest()


def pilot_startup_script(base, realm, domain, *, computer, dns_domain, unc, sha256, signer):
    """Single CMD for GPMC Computer Startup Scripts, not an enforcement policy.

    Only a fresh x86-64 Windows 10/11 AD member matching BOTH machine name
    and AD DNS domain is eligible. No upgrade or modification of an existing
    provider. MSI copied to a randomly named protected directory, verified
    against both an approved file hash and a trusted signer before execution.
    """
    import base64
    computer = domain_name(computer)
    dns_domain = dns_domain.strip().lower()
    if not re.fullmatch(r"[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?(?:\.[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?)+", dns_domain) or len(dns_domain) > 253:
        raise ApiError("Geben Sie den DNS-Namen der Domäne an, z.B. ad.firma.example.")
    # A narrowly defined UNC path: no quotes, metacharacters, device paths,
    # dot segments, ADS or trailing spaces/dots in path components.
    parts = unc.split("\\")
    if (len(parts) < 5 or parts[:2] != ["",""] or len(unc) > 240
            or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9.-]{0,252}",parts[2])
            or any(not re.fullmatch(r"[A-Za-z0-9_][A-Za-z0-9_. -]{0,95}",p)
                   or p.endswith(("."," ")) for p in parts[3:])
            or not parts[-1].lower().endswith(".msi")):
        raise ApiError("Geben Sie den Pfad zum MSI-Paket auf einer Freigabe an, z.B. \\\\srv1\\software\\provider.msi.")
    if not re.fullmatch(r"[a-fA-F0-9]{64}",sha256):
        raise ApiError("Die Prüfsumme des MSI-Pakets ist ungültig.")
    signer = signer.replace(" ","").upper()
    if not re.fullmatch(r"[A-F0-9]{40}",signer):
        raise ApiError("Geben Sie den Fingerabdruck des Signaturzertifikats an (40 Hexadezimalziffern).")
    profile = registry_profile(base, realm, domain, "pilot")
    encoded = base64.b64encode(profile.encode("utf-16")).decode("ascii")
    reg = REG.replace("HKEY_LOCAL_MACHINE", "HKLM:")
    provider = r"HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Authentication\Credential Providers\{7BAF541E-F8E0-4EDF-B69A-BD2771139E8E}"
    provider_filter = r"HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Authentication\Credential Provider Filters\{34065473-D75F-4BC2-9782-E98E63ED0D41}"
    # All interpolated values have restricted syntax. PowerShell source stays
    # readable in the CMD; no execution-policy changes or encoded commands.
    ps = (
        "$ErrorActionPreference='Stop';"
        f"if($env:COMPUTERNAME -ine '{computer}'){{exit 0}};"
        "if(-not [Environment]::Is64BitProcess -or $env:PROCESSOR_ARCHITECTURE -ne 'AMD64'){exit 1};"
        "$cs=Get-CimInstance Win32_ComputerSystem;$os=Get-CimInstance Win32_OperatingSystem;"
        f"if(-not $cs.PartOfDomain -or $cs.DomainRole -ne 1 -or $cs.Domain -ine '{dns_domain}' -or "
        "$os.ProductType -ne 1 -or ([version]$os.Version).Major -ne 10){exit 1};"
        "if([Security.Principal.WindowsIdentity]::GetCurrent().User.Value -ne 'S-1-5-18'){exit 1};"
        f"$reg='{reg}';"
        f"if((Test-Path -LiteralPath $reg) -or (Test-Path -LiteralPath '{provider}') -or "
        f"(Test-Path -LiteralPath '{provider_filter}')){{exit 0}};"
        "$dir=Join-Path $env:SystemRoot ('System32\\ice2k-pi-'+[guid]::NewGuid().ToString('N'));"
        "$log=Join-Path $env:SystemRoot 'Logs\\ice2k-privacyidea-pilot.log';"
        "$started=$false;"
        "try{"
        "New-Item -ItemType Directory -Path $dir | Out-Null;"
        "$msi=Join-Path $dir 'provider.msi';$profile=Join-Path $dir 'pilot.reg';"
        f"Copy-Item -LiteralPath '{unc}' -Destination $msi;"
        f"if((Get-FileHash -Algorithm SHA256 -LiteralPath $msi).Hash -ine '{sha256.upper()}'){{throw 'MSI hash mismatch'}};"
        "$sig=Get-AuthenticodeSignature -LiteralPath $msi;"
        f"if($sig.Status -ne 'Valid' -or $sig.SignerCertificate.Thumbprint -ne '{signer}'){{throw 'Invalid or unexpected MSI signer'}};"
        # Import safe defaults before MSI registers the filter, and again
        # after MSI to retain the selected profile; existing configs never touched.
        f"[IO.File]::WriteAllBytes($profile,[Convert]::FromBase64String('{encoded}'));"
        "$started=$true;& reg.exe import $profile /reg:64 | Out-Null;"
        "if($LASTEXITCODE -ne 0){throw 'Pilot profile import failed'};"
        "$quoted=[char]34+$msi+[char]34;"
        "$proc=Start-Process -FilePath (Join-Path $env:SystemRoot 'System32\\msiexec.exe') -ArgumentList "
        "@('/i',$quoted,'/qn','/norestart','REBOOT=ReallySuppress','ENABLE_FILTER=0','CPUS_LOGON=0d','CPUS_UNLOCK=0d','CPUS_CREDUI=0d',"
        "'SSL_IGNORE_UNKNOWN_CA=0','SSL_IGNORE_INVALID_CN=0','TWO_STEP_SEND_PASSWORD=0','TWO_STEP_SEND_EMPTY_PASSWORD=0','USERNAME_PASSWORD=1') -Wait -PassThru;"
        "if($proc.ExitCode -notin @(0,3010)){throw ('MSI failed: '+$proc.ExitCode)};"
        "& reg.exe import $profile /reg:64 | Out-Null;if($LASTEXITCODE -ne 0){throw 'Post-install profile import failed'};"
        "if((Get-ItemPropertyValue -LiteralPath $reg -Name enable_filter) -ne '0'){throw 'Filter state unexpected'};"
        f"if(-not (Test-Path -LiteralPath '{provider}')){{throw 'Provider registration missing'}};"
        "Add-Content -LiteralPath $log -Value ((Get-Date).ToString('s')+' Optional pilot installed; MSI exit '+$proc.ExitCode);exit 0"
        "}catch{"
        "if($started -and (Test-Path -LiteralPath $reg)){Set-ItemProperty -LiteralPath $reg -Name enable_filter -Value '0' -ErrorAction SilentlyContinue};"
        "Add-Content -LiteralPath $log -Value ((Get-Date).ToString('s')+' Failed: '+$_.Exception.Message);exit 1"
        "}finally{if(Test-Path -LiteralPath $dir){Remove-Item -LiteralPath $dir -Recurse -Force -ErrorAction SilentlyContinue}}"
    )
    command = '%SystemRoot%\\System32\\WindowsPowerShell\\v1.0\\powershell.exe -NoProfile -NonInteractive -Command "& {' + ps + '}"'
    if len(command) > 7900 or any(c in ps for c in ('"', '%', '\r', '\n')):
        raise ApiError("Aus diesen Angaben lässt sich kein sicheres Startskript erzeugen.")
    return ("@echo off\r\n"
            "rem ice2k privacyIDEA 3.8 optional pilot; never enforces MFA.\r\n"
            f"rem Target {computer}.{dns_domain}; MSI SHA256 {sha256.upper()}\r\n"
            "rem Use only in an explicitly scoped test OU. No upgrade or existing-install repair.\r\n"
            + command + "\r\nexit /b %ERRORLEVEL%\r\n")
