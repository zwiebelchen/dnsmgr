"""Generate an isolated, opt-in rdpgw v3.2.1 deployment."""
import ipaddress
import json
import os
from pathlib import Path
import re
import secrets
import shutil
import ssl
import subprocess
from urllib.parse import urlsplit

IMAGE = "ghcr.io/bolkedebruin/rdpgw:v3.2.1"
MAX_HOSTS = 64
NAME = re.compile(r"[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?", re.ASCII)
ALIAS = re.compile(r"[A-Za-z0-9][A-Za-z0-9_.-]{0,63}", re.ASCII)


def hostname(value):
    value = value.strip().lower()
    if not 1 <= len(value) <= 253 or "." not in value or not all(
        NAME.fullmatch(part) for part in value.split(".")
    ):
        raise ValueError("Geben Sie den vollständigen DNS-Namen an, z.B. srv1.firma.example.")
    # Numeric destinations and localhost are deliberately not accepted.
    if value.rsplit(".", 1)[-1].isdigit() or value.endswith(".localhost"):
        raise ValueError("Geben Sie den DNS-Namen aus dem Zertifikat des Servers an, keine IP-Adresse.")
    return value


def port(value):
    if not re.fullmatch(r"[0-9]{1,5}", str(value), re.ASCII) or not 1 <= int(value) <= 65535:
        raise ValueError("Der Anschluss ist ungültig.")
    return int(value)


def destination(value):
    host, sep, p = value.strip().partition(":")
    return f"{hostname(host)}:{port(p if sep else 3389)}"


def destinations(values):
    hosts = [destination(value) for value in values if value.strip()]
    if not 1 <= len(hosts) <= MAX_HOSTS or len(set(hosts)) != len(hosts):
        raise ValueError(f"Geben Sie 1 bis {MAX_HOSTS} verschiedene Sitzungshosts an.")
    return hosts


def issuer_url(value):
    value = value.strip()
    if any(ord(c) < 33 or ord(c) >= 127 for c in value) or "\\" in value:
        raise ValueError("Die Adresse des Anmeldedienstes ist ungültig.")
    u = urlsplit(value)
    if u.scheme != "https" or not u.hostname or u.username or u.password or u.query or u.fragment:
        raise ValueError("Die Adresse des Anmeldedienstes muss mit https:// beginnen und darf keine Zugangsdaten oder Zusätze enthalten.")
    hostname(u.hostname)
    if u.port is not None:
        port(u.port)
    return value.rstrip("/")


def setting(value, label):
    if not value or len(value) > 1024 or any(ord(c) < 32 or ord(c) == 127 for c in value):
        raise ValueError("Ungültig: " + label)
    return value


def public_address(name, public_port):
    return hostname(name) + (f":{port(public_port)}" if port(public_port) != 443 else "")


def verify_tls(cert, key, name):
    """Check readability, certificate/key pair, name and current expiry."""
    cert, key = Path(cert), Path(key)
    if not cert.is_file() or not key.is_file():
        raise ValueError("Wählen Sie vorhandene Dateien für Zertifikat und Schlüssel (PEM).")
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    # No interactive password prompt, no storing passphrases.
    ctx.load_cert_chain(cert, key, password=lambda: "")
    for flag, arg in [("-checkhost", hostname(name)), ("-checkend", "0")]:
        result = subprocess.run(
            ["openssl", "x509", "-in", str(cert), "-noout", flag, arg],
            capture_output=True, text=True, timeout=10,
        )
        # openssl -checkhost may return zero for a hostname mismatch.
        if result.returncode or (flag == "-checkhost" and "does match certificate" not in result.stdout):
            raise ValueError("Das Zertifikat ist abgelaufen oder gilt nicht für diesen Namen.")


def build_config(name, public_port, hosts, issuer, client, secret, alias="", signed=False):
    address = public_address(name, public_port)
    alias = alias.strip()
    if alias and not ALIAS.fullmatch(alias):
        raise ValueError("Der Name des RemoteApp-Programms ist ungültig.")
    config = {
        "Server": {
            "Authentication": ["openid"],
            "GatewayAddress": address,
            "Port": 9443, "Tls": "auto",
            "CertFile": "/config/gateway.crt", "KeyFile": "/config/gateway.key",
            "Hosts": destinations(hosts), "HostSelection": "signed" if signed else "unsigned",
            "SessionKey": secrets.token_hex(16),
            "SessionEncryptionKey": secrets.token_hex(16),
        },
        "OpenId": {
            "ProviderUrl": issuer_url(issuer),
            "ClientId": setting(client, "OIDC client ID"),
            "ClientSecret": setting(secret, "OIDC client secret"),
        },
        "Caps": {"TokenAuth": True, "SmartCardAuth": False, "DisableRedirect": True},
        "Security": {"PAATokenSigningKey": secrets.token_hex(16),
                     "VerifyClientIp": True, "EnableUserToken": False},
        "Client": {"Defaults": "/config/default.rdp", "NoUsername": True,
                   "RdpOverridableKeys": []},
    }
    if signed:
        config["Security"]["QueryTokenSigningKey"] = secrets.token_hex(32)
        config["Security"]["QueryTokenIssuer"] = "ice2k-connection-broker"
    defaults = (
        "authentication level:i:1\nenablecredsspsupport:i:1\n"
        "redirectclipboard:i:0\nredirectprinters:i:0\nredirectsmartcards:i:0\n"
        "redirectwebauthn:i:0\nredirectcomports:i:0\ndrivestoredirect:s:\n"
    )
    if alias:
        defaults += f"remoteapplicationmode:i:1\nremoteapplicationprogram:s:||{alias}\nremoteapplicationname:s:{alias}\n"
    return config, defaults


def build_compose(bind_address, public_port, uid, gid):
    ip = ipaddress.IPv4Address(bind_address)
    if ip.is_multicast or ip.is_link_local:
        raise ValueError("Wählen Sie eine IPv4-Adresse dieses Servers.")
    if uid <= 0 or gid < 0:
        raise ValueError("Starten Sie das Programm als normaler Benutzer, nicht als root.")
    return {"name": "ice2k-rdgateway-" + secrets.token_hex(6), "services": {"gateway": {
        "image": IMAGE,
        "user": f"{uid}:{gid}",
        # Skip the image's development startup helpers; OIDC needs no PAM helper.
        "entrypoint": ["/opt/rdpgw/rdpgw", "--conf", "/config/rdpgw.yaml"],
        "working_dir": "/opt/rdpgw",
        "ports": [f"{ip}:{port(public_port)}:9443/tcp"],
        "volumes": [{"type": "bind", "source": f"./{p}", "target": f"/config/{p}",
                     "read_only": True, "bind": {"create_host_path": False}}
                    for p in ("rdpgw.yaml", "gateway.crt", "gateway.key", "default.rdp")],
        "read_only": True, "tmpfs": ["/tmp"],
        "cap_drop": ["ALL"], "security_opt": ["no-new-privileges:true"],
        "restart": "unless-stopped",
    }}}


def write_private(path, data):
    with open(path, "x", opener=lambda p, flags: os.open(p, flags, 0o600)) as f:
        f.write(data)


def write_bundle(path, config, defaults, compose, cert, key):
    """Create a new private directory; never overwrite a running deployment."""
    path = Path(path).expanduser().absolute()
    name = config["Server"]["GatewayAddress"].split(":")[0]
    verify_tls(cert, key, name)
    path.mkdir(mode=0o700, parents=False, exist_ok=False)
    try:
        # JSON is a YAML subset, accepted by rdpgw and Docker Compose.
        write_private(path / "rdpgw.yaml", json.dumps(config, indent=2) + "\n")
        write_private(path / "compose.yaml", json.dumps(compose, indent=2) + "\n")
        write_private(path / "default.rdp", defaults)
        for src, dst in [(cert, "gateway.crt"), (key, "gateway.key")]:
            with open(src, "rb") as source, open(
                path / dst, "xb", opener=lambda p, flags: os.open(p, flags, 0o600)
            ) as target:
                shutil.copyfileobj(source, target)
    except BaseException:
        shutil.rmtree(path)
        raise
    return path


def replace_hosts(path, hosts):
    """Andere Sitzungshosts für ein vorhandenes Gateway; Schlüssel bleiben gleich."""
    path = Path(path).expanduser().absolute()
    file = path / "rdpgw.yaml"
    config = json.loads(file.read_text())
    config["Server"]["Hosts"] = destinations(hosts)
    new = path / ".rdpgw.yaml.new"
    new.unlink(missing_ok=True)
    write_private(new, json.dumps(config, indent=2) + "\n")
    os.replace(new, file)
    return config["Server"]["Hosts"]


def compose_command(path, action):
    actions = {"start": ["up", "-d"], "stop": ["stop"], "restart": ["restart"], "state": ["ps", "--all", "--format", "json"],
               "status": ["ps"], "logs": ["logs", "--tail", "80"]}
    if action not in actions:
        raise ValueError("Unbekannter Vorgang.")
    path = Path(path).expanduser().absolute()
    if not (path / "compose.yaml").is_file() or not (path / "rdpgw.yaml").is_file():
        raise ValueError("In diesem Ordner liegt kein RD-Gateway.")
    return ["docker", "compose", "--project-directory", str(path),
            "-f", str(path / "compose.yaml"), *actions[action]]
