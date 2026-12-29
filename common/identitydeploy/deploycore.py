"""Local, opt-in identity service deployment. No modification of host identity."""
import ipaddress
import json
import os
from pathlib import Path
import re
import secrets
import shlex
import shutil
import socket
import ssl
import subprocess
import time

BASE = Path("/var/lib/ice2k/identity")
IPA_IMAGE = "quay.io/freeipa/freeipa-server:almalinux-9"
KC_IMAGE = "quay.io/keycloak/keycloak:26.8.4"
PG_IMAGE = "docker.io/library/postgres:17"
IPA_UNIT = "ice2k-freeipa.service"
IPA_QUADLET = Path("/etc/containers/systemd/ice2k-freeipa.container")
DOCKER = ["/usr/bin/docker", "--host", "unix:///var/run/docker.sock"]
PODMAN = ["/usr/bin/podman"]


class DeployError(ValueError):
    pass


def run(args, timeout=30, check=True, data=None):
    """Fixed argv only. Never return command lines containing secrets."""
    try:
        p = subprocess.run(args, input=data, stdin=subprocess.DEVNULL if data is None else None,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
                           errors="replace", timeout=timeout,
                           env={"PATH": "/usr/sbin:/usr/bin:/sbin:/bin", "HOME": "/root",
                                "LC_ALL": "C", "DEBIAN_FRONTEND": "noninteractive"})
    except (OSError, subprocess.TimeoutExpired) as exc:
        raise DeployError(f"{Path(args[0]).name}: unavailable or timed out") from exc
    if check and p.returncode:
        # Native setup output may contain passwords. Do not copy it into GUI/errors.
        raise DeployError(f"{Path(args[0]).name}: operation failed (exit {p.returncode}). Inspect service status.")
    return p


def fqdn(value):
    value = value.strip().lower()
    if not 1 <= len(value) <= 253 or not re.fullmatch(
        r"[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?(?:\.[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?)+", value
    ) or value.rsplit(".", 1)[-1].isdigit() or value.endswith(".localhost"):
        raise DeployError("Use a fully qualified DNS name, not localhost or an IP address.")
    return value


def ipv4(value):
    try:
        ip = ipaddress.IPv4Address(value)
    except ValueError as exc:
        raise DeployError("Select an existing, dedicated IPv4 address.") from exc
    if ip.is_unspecified or ip.is_loopback or ip.is_multicast or ip.is_link_local or ip.is_reserved:
        raise DeployError("Use a dedicated non-loopback unicast IPv4 address.")
    return str(ip)


def password(value):
    if not isinstance(value, str) or not 12 <= len(value) <= 128 or any(
        c.isspace() or not c.isprintable() for c in value
    ):
        raise DeployError("Use a strong password of at least 12 characters, without whitespace/control characters.")
    return value


def image(value, repo, tags=None):
    if not isinstance(value, str) or not value.startswith(repo + ":"):
        raise DeployError("Select an image from the documented upstream repository.")
    tag = value[len(repo)+1:]
    if not re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_.-]{0,127}", tag) or tag == "latest":
        raise DeployError("Specify a version tag, not latest.")
    if tags is not None and tag not in tags:
        raise DeployError("Select a supported base image.")
    return value


def ipa_config(data):
    host, domain = fqdn(data["host"]), fqdn(data["domain"])
    if not host.endswith("." + domain):
        raise DeployError("IPA hostname must belong to its own DNS domain.")
    ad = data.get("ad_domain", "").strip()
    if ad:
        ad = fqdn(ad)
        if domain == ad or domain.endswith("." + ad) or ad.endswith("." + domain):
            raise DeployError("IPA and AD DNS realms must not overlap.")
    ip = ipv4(data["ip"])
    forwarder = data.get("forwarder", "").strip()
    if forwarder:
        forwarder = ipv4(forwarder)
        if forwarder == ip or not data["dns"]:
            raise DeployError("DNS forwarder must be a different address and integrated DNS enabled.")
    return {"host": host, "domain": domain, "ip": ip, "forwarder": forwarder,
            "image": image(data["image"], "quay.io/freeipa/freeipa-server",
                           {"almalinux-9", "almalinux-10", "rocky-9"}),
            "dns": bool(data["dns"]), "admin": password(data["admin"]),
            "dm": password(data["dm"])}


def ipa_ports(dns):
    ports = [(p, "tcp") for p in (80, 443, 389, 636, 88, 464)]
    ports += [(p, "udp") for p in (88, 464)]
    if dns:
        ports += [(53, "tcp"), (53, "udp")]
    return ports


def ipa_options(cfg):
    opts = ["--unattended", "--realm=" + cfg["domain"].upper(),
            "--domain=" + cfg["domain"], "--ip-address=" + cfg["ip"],
            "--no-ntp", "--admin-password=" + cfg["admin"],
            "--ds-password=" + cfg["dm"]]
    if cfg["dns"]:
        # Explicit and deliberate: use recursive resolution configured by the operator.
        opts += ["--setup-dns", "--no-reverse"]
        opts += ["--forwarder=" + cfg["forwarder"]] if cfg["forwarder"] else ["--no-forwarders"]
    return "\n".join(shlex.quote(s) for s in opts) + "\n"


def ipa_quadlet(cfg, pinned, directory):
    lines = ["[Unit]", "Description=ice2k FreeIPA container", "Wants=network-online.target",
             "After=network-online.target", "", "[Container]", "Image=" + pinned,
             "Pull=never", "ContainerName=ice2k-freeipa", "HostName=" + cfg["host"],
             "ReadOnly=true", "PodmanArgs=--systemd=always",
             "Volume=" + str(directory / "data") + ":/data:Z",
             "AddHost=" + cfg["host"] + ":" + cfg["ip"],
             "Environment=IPA_SERVER_IP=" + cfg["ip"]]
    if cfg["dns"]:
        lines += ["DNS=127.0.0.1"]
    lines += [f"PublishPort={cfg['ip']}:{p}:{p}/{proto}" for p, proto in ipa_ports(cfg["dns"])]
    lines += ["", "[Service]", "TimeoutStartSec=900", "Restart=no", "",
              "[Install]", "WantedBy=multi-user.target", ""]
    return "\n".join(lines)


def local_network(host, ip, ports):
    data = json.loads(run(["/usr/bin/ip", "-j", "address"]).stdout)
    local = {a["local"] for dev in data for a in dev.get("addr_info", []) if a.get("family") == "inet"}
    if ip not in local:
        raise DeployError("The chosen IP is not already configured on this host. Add it in network administration.")
    try:
        resolved = {x[4][0] for x in socket.getaddrinfo(host, None, socket.AF_INET)}
        reverse = socket.gethostbyaddr(ip)[0].rstrip(".").lower()
    except OSError as exc:
        raise DeployError("Forward/reverse DNS resolution failed. Configure DNS first.") from exc
    if resolved != {ip} or reverse != host:
        raise DeployError("Forward/reverse resolver results must match the selected FQDN and IP exactly.")
    for p, proto in ports:
        try:
            with socket.socket(socket.AF_INET, socket.SOCK_STREAM if proto == "tcp" else socket.SOCK_DGRAM) as sock:
                sock.bind((ip, p))
        except OSError as exc:
            raise DeployError(f"Port {p}/{proto} is occupied on {ip}; use a dedicated IP/host. No service is stopped.") from exc


def installed(package):
    p = run(["/usr/bin/dpkg-query", "-W", "-f=${db:Status-Status}", package], check=False)
    return p.returncode == 0 and p.stdout.strip() == "installed"


def engine_status(role):
    if role == "freeipa":
        present = Path(PODMAN[0]).is_file()
        ready = present and run([*PODMAN, "info", "--format", "json"], check=False).returncode == 0
        return {"engine": "Podman (daemonless)", "installed": present, "compose": None,
                "running": ready, "packages": [] if present else ["podman"]}
    if role != "keycloak":
        raise DeployError("Invalid role.")
    present = Path(DOCKER[0]).is_file()
    compose = present and run([*DOCKER, "compose", "version"], check=False).returncode == 0
    ready = present and run([*DOCKER, "info", "--format", "{{.ServerVersion}}"], check=False).returncode == 0
    # Never install docker.io over an existing upstream Docker CE installation.
    packages = [] if present else ["docker.io"]
    if not compose:
        packages.append("docker-compose-plugin" if installed("docker-ce") or installed("docker-ce-cli") else "docker-compose")
    return {"engine": "Docker (local system daemon)", "installed": present, "compose": compose,
            "running": ready, "packages": packages}


def install_engine(role, expected):
    status = engine_status(role)
    packages = status["packages"]
    if packages != expected:
        raise DeployError("Package requirements changed. Check and confirm again.")
    if not packages:
        return status
    # Recheck plan; apt cannot remove existing Docker or other packages.
    args = ["/usr/bin/apt-get", "--no-remove", "install", *packages]
    # Refresh the host's configured APT sources only after consent.
    run(["/usr/bin/apt-get", "update"], timeout=None)
    plan = run([args[0], "-s", *args[1:]], timeout=120)
    if re.search(r"^Remv |^Purg ", plan.stdout, re.M):
        raise DeployError("APT would remove an existing package; refused.")
    run([args[0], "-y", *args[1:]], timeout=None)
    return engine_status(role)


def start_engine(role):
    if role != "keycloak":
        raise DeployError("Podman has no daemon to start.")
    if not engine_status(role)["installed"]:
        raise DeployError("Docker is not installed.")
    run(["/usr/bin/systemctl", "enable", "--now", "docker.service"], timeout=None)
    return engine_status(role)


def private_file(path, content, mode=0o600):
    with open(path, "x", opener=lambda p, f: os.open(p, f, mode)) as f:
        f.write(content)


def prepare_directory(role):
    BASE.mkdir(mode=0o700, parents=True, exist_ok=True)
    if BASE.is_symlink() or BASE.stat().st_uid != 0 or BASE.stat().st_mode & 0o077:
        raise DeployError("Deployment base must be a private root-owned directory.")
    directory = BASE / role
    directory.mkdir(mode=0o700, exist_ok=False)
    return directory


def pin_podman(tag):
    run([*PODMAN, "pull", tag], timeout=None)
    raw = json.loads(run([*PODMAN, "image", "inspect", tag]).stdout)
    digest = raw[0]["Digest"]
    if not re.fullmatch(r"sha256:[0-9a-f]{64}", digest):
        raise DeployError("Could not verify image digest.")
    return tag.rsplit(":", 1)[0] + "@" + digest


def create_ipa(data):
    cfg = ipa_config(data)
    if not engine_status("freeipa")["running"]:
        raise DeployError("Podman is not ready.")
    if IPA_QUADLET.exists() or (BASE / "freeipa").exists():
        raise DeployError("Existing deployment or partial setup; inspect it first. No overwrite.")
    if run([*PODMAN, "container", "exists", "ice2k-freeipa"], check=False).returncode != 1:
        raise DeployError("Container already exists or could not be checked.")
    local_network(cfg["host"], cfg["ip"], ipa_ports(cfg["dns"]))
    if run(["/usr/bin/timedatectl", "show", "-p", "NTPSynchronized", "--value"], check=False).stdout.strip() != "yes":
        raise DeployError("Host time synchronization could not be verified. Configure NTP first.")
    # Podman supports systemd without a global Docker daemon reconfiguration.
    pinned = pin_podman(cfg["image"])
    # The installer options are read from the protected data volume, not env or Docker inspect.
    directory = prepare_directory("freeipa")
    (directory / "data").mkdir(mode=0o700)
    private_file(directory / "data" / "ipa-server-install-options", ipa_options(cfg))
    private_file(directory / "deployment.json", json.dumps({
        k: v for k, v in cfg.items() if k not in ("admin", "dm")
    } | {"pinned": pinned}, indent=2))
    IPA_QUADLET.parent.mkdir(mode=0o755, parents=True, exist_ok=True)
    private_file(IPA_QUADLET, ipa_quadlet(cfg, pinned, directory), 0o644)
    run(["/usr/bin/systemctl", "daemon-reload"])
    run(["/usr/bin/systemctl", "start", IPA_UNIT], timeout=None)
    return ipa_status()


def ipa_status():
    directory = BASE / "freeipa"
    if not (directory / "deployment.json").is_file() or not IPA_QUADLET.is_file():
        return {"deployed": False, "partial": directory.exists() or IPA_QUADLET.exists()}
    cfg = json.loads((directory / "deployment.json").read_text())
    status = run(["/usr/bin/systemctl", "show", IPA_UNIT, "--property=ActiveState,SubState,Result"], check=False)
    active = run([*PODMAN, "exec", "ice2k-freeipa", "ipactl", "status"], timeout=45, check=False)
    ready = active.returncode == 0 and (directory / "data" / "volume-version").is_file()
    if ready:
        (directory / "data" / "ipa-server-install-options").unlink(missing_ok=True)
    # ipactl status contains service names only. Do not expose installer logs with credentials.
    return {"deployed": True, "ready": ready, "url": "https://" + cfg["host"],
            "realm": cfg["domain"].upper(), "unit": status.stdout.strip(),
            "services": active.stdout.strip() if ready else "Not ready; first setup may take several minutes."}


def ipa_action(action):
    if not (BASE / "freeipa" / "deployment.json").is_file() or not IPA_QUADLET.is_file():
        raise DeployError("No assistant-managed FreeIPA deployment.")
    if action == "ca":
        if not ipa_status()["ready"]:
            raise DeployError("FreeIPA is not ready.")
        ca = run([*PODMAN, "exec", "ice2k-freeipa", "cat", "/etc/ipa/ca.crt"]).stdout
        if not ca.startswith("-----BEGIN CERTIFICATE-----"):
            raise DeployError("CA certificate not available.")
        return {"ca": ca}
    if action not in ("start", "stop"):
        raise DeployError("Unknown action.")
    run(["/usr/bin/systemctl", action, IPA_UNIT], timeout=None)
    return ipa_status()
