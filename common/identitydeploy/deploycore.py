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
    ce = installed("docker-ce") or installed("docker-ce-cli")
    packages = [] if present else ["docker-ce" if ce else "docker.io"]
    if present and not ready and run(["/usr/bin/systemctl", "show", "docker.service",
                                      "--property=LoadState", "--value"], check=False).stdout.strip() == "not-found":
        if ce:
            packages.append("docker-ce")
        elif installed("docker-cli") or installed("docker.io"):
            packages.append("docker.io")
    if not compose:
        packages.append("docker-compose-plugin" if ce else "docker-compose")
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


def keycloak_config(data):
    host, ip = fqdn(data["host"]), ipv4(data["ip"])
    try:
        port = int(data["port"])
    except (ValueError, TypeError) as exc:
        raise DeployError("Invalid HTTPS port.") from exc
    if not 1 <= port <= 65535:
        raise DeployError("Invalid HTTPS port.")
    pg = image(data["pg_image"], "docker.io/library/postgres")
    if not re.fullmatch(r"17(?:\.[0-9]+)?", pg.rsplit(":", 1)[1]):
        raise DeployError("This deployment uses PostgreSQL 17 data layout.")
    kc = image(data["image"], "quay.io/keycloak/keycloak")
    if not re.fullmatch(r"26\.[0-9]+\.[0-9]+", kc.rsplit(":", 1)[1]):
        raise DeployError("Select an explicit Keycloak 26 release.")
    user = data["admin_user"].strip()
    if not re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_.-]{0,63}", user):
        raise DeployError("Invalid bootstrap administrator name.")
    return {"host": host, "ip": ip, "port": port, "image": kc, "pg_image": pg,
            "admin_user": user, "admin": password(data["admin"]),
            "cert": data["cert"], "key": data["key"], "ca": data.get("ca",""),
            "url": "https://" + host + (f":{port}" if port != 443 else "")}


def validate_tls(cfg):
    files = [Path(cfg["cert"]), Path(cfg["key"])]
    if cfg["ca"]:
        files.append(Path(cfg["ca"]))
    if not all(p.is_file() and 0 < p.stat().st_size <= 1024*1024 for p in files):
        raise DeployError("Select existing PEM certificate, key and optional CA bundle.")
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    try:
        ctx.load_cert_chain(cfg["cert"], cfg["key"], password=lambda: "")
        if cfg["ca"]:
            ssl.create_default_context(cafile=cfg["ca"])
    except (OSError, ssl.SSLError) as exc:
        raise DeployError("Invalid or encrypted TLS key/certificate, mismatched key, or invalid CA bundle.") from exc
    p = run(["/usr/bin/openssl", "x509", "-in", cfg["cert"], "-noout", "-checkhost", cfg["host"]])
    if "does match certificate" not in p.stdout:
        raise DeployError("Certificate does not match the selected DNS hostname.")
    run(["/usr/bin/openssl", "x509", "-in", cfg["cert"], "-noout", "-checkend", "0"])


def compose_value(s):
    # Compose interpolates dollars in YAML and JSON values. Preserve literal secrets.
    return s.replace("$", "$$")


def keycloak_compose(cfg, kc_digest, pg_digest, db_secret, project):
    env = {"KC_HOSTNAME": cfg["url"], "KC_HTTP_ENABLED": "false",
           "KC_HTTPS_CERTIFICATE_FILE": "/certs/tls.crt", "KC_HTTPS_CERTIFICATE_KEY_FILE": "/certs/tls.key",
           "KC_DB": "postgres", "KC_DB_URL": "jdbc:postgresql://db:5432/keycloak",
           "KC_DB_USERNAME": "keycloak", "KC_DB_PASSWORD": compose_value(db_secret),
           "KC_BOOTSTRAP_ADMIN_USERNAME": compose_value(cfg["admin_user"]),
           "KC_BOOTSTRAP_ADMIN_PASSWORD": compose_value(cfg["admin"])}
    mounts = [{"type":"bind", "source":"./"+src,"target":"/certs/"+dst,"read_only":True,
               "bind":{"create_host_path":False}} for src, dst in (("tls.crt","tls.crt"),("tls.key","tls.key"))]
    if cfg["ca"]:
        mounts.append({"type":"bind","source":"./ca.crt","target":"/certs/ca.crt","read_only":True,
                       "bind":{"create_host_path":False}})
        env["KC_TRUSTSTORE_PATHS"] = "/certs/ca.crt"
    return {"name": project, "services": {
        "db": {"image": pg_digest, "restart":"unless-stopped",
               "environment":{"POSTGRES_DB":"keycloak","POSTGRES_USER":"keycloak",
                              "POSTGRES_PASSWORD":compose_value(db_secret)},
               "volumes":["db:/var/lib/postgresql/data"],
               "healthcheck":{"test":["CMD","pg_isready","-U","keycloak","-d","keycloak"],
                              "interval":"10s","timeout":"5s","retries":15}},
        "keycloak": {"image": kc_digest, "command":["start"], "restart":"unless-stopped",
                     "depends_on":{"db":{"condition":"service_healthy"}},
                     "environment":env, "volumes":mounts,
                     "ports":[f"{cfg['ip']}:{cfg['port']}:8443/tcp"]}},
        "volumes":{"db":{}}}


def docker_digest(tag):
    run([*DOCKER, "pull", tag], timeout=None)
    raw = json.loads(run([*DOCKER, "image", "inspect", tag]).stdout)
    digests = raw[0].get("RepoDigests", [])
    for item in digests:
        digest = item.rsplit("@", 1)[-1]
        if re.fullmatch(r"sha256:[0-9a-f]{64}", digest):
            return tag.rsplit(":",1)[0] + "@" + digest
    raise DeployError("Could not verify image digest.")


def compose_cmd(directory, *args):
    return [*DOCKER, "compose", "--project-directory", str(directory), "-f", str(directory / "compose.yaml"), *args]


def copy_cert(src, dst):
    # Private 0700 host directory; file-level read-only bind mount must be
    # readable by the non-root Keycloak container UID (including userns remap).
    with open(src, "rb") as f, open(dst, "xb") as target:
        shutil.copyfileobj(f, target)
    os.chmod(dst, 0o444)


def create_keycloak(data):
    cfg = keycloak_config(data)
    engine = engine_status("keycloak")
    if not (engine["running"] and engine["compose"]):
        raise DeployError("Docker daemon and Compose V2 must be ready.")
    validate_tls(cfg)
    if (BASE / "keycloak").exists():
        raise DeployError("Existing or partial deployment; no overwrite.")
    local_network(cfg["host"], cfg["ip"], [(cfg["port"],"tcp")])
    kc, pg = docker_digest(cfg["image"]), docker_digest(cfg["pg_image"])
    project = "ice2k-keycloak-" + secrets.token_hex(8)
    directory = prepare_directory("keycloak")
    cfgfile = keycloak_compose(cfg, kc, pg, secrets.token_urlsafe(36), project)
    copy_cert(cfg["cert"], directory / "tls.crt")
    copy_cert(cfg["key"], directory / "tls.key")
    if cfg["ca"]:
        copy_cert(cfg["ca"], directory / "ca.crt")
    private_file(directory / "compose.yaml", json.dumps(cfgfile, indent=2) + "\n")
    private_file(directory / "deployment.json", json.dumps({
        "url": cfg["url"], "image": kc, "database_image": pg, "project":project
    }, indent=2))
    run(compose_cmd(directory, "config", "--quiet"))
    run(compose_cmd(directory, "up", "-d", "--no-build", "--pull", "never"), timeout=None)
    return keycloak_status()


def keycloak_status():
    import urllib.request
    directory = BASE / "keycloak"
    if not (directory / "deployment.json").is_file() or not (directory / "compose.yaml").is_file():
        return {"deployed": False, "partial": directory.exists()}
    cfg = json.loads((directory / "deployment.json").read_text())
    ps = run(compose_cmd(directory, "ps", "--all", "--format", "json"), check=False)
    ready = False
    if ps.returncode == 0:
        try:
            ca = directory / "ca.crt"
            ctx = ssl.create_default_context()
            if ca.exists():
                ctx.load_verify_locations(cafile=str(ca))
            # Verify real HTTPS, including issuer identity; no insecure fallback.
            opener = urllib.request.build_opener(urllib.request.ProxyHandler({}), urllib.request.HTTPSHandler(context=ctx))
            with opener.open(cfg["url"] + "/realms/master/.well-known/openid-configuration", timeout=5) as response:
                ready = json.load(response)["issuer"] == cfg["url"] + "/realms/master"
        except (OSError, ValueError, KeyError):
            pass
    compose = json.loads((directory / "compose.yaml").read_text())
    bootstrap = "KC_BOOTSTRAP_ADMIN_PASSWORD" in compose["services"]["keycloak"]["environment"]
    return {"deployed": True, "ready": ready, "url": cfg["url"], "bootstrap_pending": bootstrap,
            "services": ps.stdout.strip() if ps.returncode == 0 else "Docker/Compose status unavailable"}


def remove_bootstrap(compose):
    env = compose["services"]["keycloak"]["environment"]
    for key in ("KC_BOOTSTRAP_ADMIN_USERNAME", "KC_BOOTSTRAP_ADMIN_PASSWORD"):
        env.pop(key, None)
    return compose


def keycloak_action(action):
    directory = BASE / "keycloak"
    if not (directory / "deployment.json").is_file() or not (directory / "compose.yaml").is_file():
        raise DeployError("No assistant-managed Keycloak deployment.")
    if action == "clear-bootstrap":
        if not keycloak_status()["ready"]:
            raise DeployError("Keycloak HTTPS is not ready. Check certificate and service first.")
        cfg = remove_bootstrap(json.loads((directory / "compose.yaml").read_text()))
        tmp = directory / (".compose-" + secrets.token_hex(8))
        private_file(tmp, json.dumps(cfg, indent=2) + "\n")
        os.replace(tmp, directory / "compose.yaml")
        run(compose_cmd(directory, "config", "--quiet"))
        run(compose_cmd(directory, "up", "-d", "--no-deps", "--no-build", "--pull", "never", "keycloak"), timeout=None)
    elif action == "start":
        run(compose_cmd(directory, "up", "-d", "--no-build", "--pull", "never"), timeout=None)
    elif action == "stop":
        run(compose_cmd(directory, "stop"), timeout=None)
    else:
        raise DeployError("Unknown action.")
    return keycloak_status()
