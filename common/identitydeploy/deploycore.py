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
import fcntl
import contextlib

BASE = Path("/var/lib/ice2k/identity")
IPA_IMAGE = "quay.io/freeipa/freeipa-server:almalinux-9"
KC_IMAGE = "quay.io/keycloak/keycloak:26.8.4"
PG_IMAGE = "docker.io/library/postgres:17"
PI_VERSION = "3.14"
PI_COMMIT = "31db0ecd87bbbb00b7ca43bd70d4a7f4fb846842"
PI_SOURCE = "https://github.com/privacyidea/privacyidea.git"
PI_DB_IMAGE = "docker.io/library/mariadb:10.11"
PI_PROXY_IMAGE = "docker.io/library/caddy:2"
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
        raise DeployError(f"{Path(args[0]).name} ist nicht verfügbar oder hat nicht rechtzeitig geantwortet.") from exc
    if check and p.returncode:
        # Native setup output may contain passwords. Do not copy it into GUI/errors.
        raise DeployError(f"{Path(args[0]).name} ist fehlgeschlagen (Code {p.returncode}).")
    return p


def fqdn(value):
    value = value.strip().lower()
    if not 1 <= len(value) <= 253 or not re.fullmatch(
        r"[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?(?:\.[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?)+", value
    ) or value.rsplit(".", 1)[-1].isdigit() or value.endswith(".localhost"):
        raise DeployError("Geben Sie den vollständigen DNS-Namen an, keine IP-Adresse.")
    return value


def ipv4(value):
    try:
        ip = ipaddress.IPv4Address(value)
    except ValueError as exc:
        raise DeployError("Geben Sie eine IPv4-Adresse dieses Servers an.") from exc
    if ip.is_unspecified or ip.is_loopback or ip.is_multicast or ip.is_link_local or ip.is_reserved:
        raise DeployError("Geben Sie eine eigene IPv4-Adresse dieses Servers an, nicht 127.0.0.1.")
    return str(ip)


def password(value):
    if not isinstance(value, str) or not 12 <= len(value) <= 128 or any(
        c.isspace() or not c.isprintable() for c in value
    ):
        raise DeployError("Das Kennwort braucht mindestens 12 Zeichen und darf keine Leerzeichen enthalten.")
    return value


def image(value, repo, tags=None):
    if not isinstance(value, str) or not value.startswith(repo + ":"):
        raise DeployError("Das Abbild stammt nicht aus der vorgesehenen Quelle.")
    tag = value[len(repo)+1:]
    if not re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_.-]{0,127}", tag) or tag == "latest":
        raise DeployError("Geben Sie eine Version an, nicht latest.")
    if tags is not None and tag not in tags:
        raise DeployError("Dieses Abbild wird nicht unterstützt.")
    return value


def ipa_config(data):
    host, domain = fqdn(data["host"]), fqdn(data["domain"])
    if not host.endswith("." + domain):
        raise DeployError("Der Servername muss zur eigenen IPA-Domäne gehören.")
    ad = data.get("ad_domain", "").strip()
    if ad:
        ad = fqdn(ad)
        if domain == ad or domain.endswith("." + ad) or ad.endswith("." + domain):
            raise DeployError("IPA-Domäne und AD-Domäne dürfen sich nicht überschneiden.")
    ip = ipv4(data["ip"])
    forwarder = data.get("forwarder", "").strip()
    if forwarder:
        forwarder = ipv4(forwarder)
        if forwarder == ip or not data["dns"]:
            raise DeployError("Für eine DNS-Weiterleitung muss der DNS-Dienst eingeschaltet sein und die Adresse eine andere als die des Servers.")
    return {"host": host, "domain": domain, "ip": ip, "forwarder": forwarder,
            "image": image(data.get("image", IPA_IMAGE), "quay.io/freeipa/freeipa-server",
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
        raise DeployError("Diese IP-Adresse hat der Server nicht. Richten Sie sie zuerst in den Netzwerkverbindungen ein.")
    try:
        resolved = {x[4][0] for x in socket.getaddrinfo(host, None, socket.AF_INET)}
        reverse = socket.gethostbyaddr(ip)[0].rstrip(".").lower()
    except OSError as exc:
        raise DeployError("Der Name lässt sich im DNS nicht vorwärts und rückwärts auflösen. Legen Sie A- und PTR-Eintrag an.") from exc
    if resolved != {ip} or reverse != host:
        raise DeployError("A- und PTR-Eintrag im DNS passen nicht zu Name und IP-Adresse.")
    for p, proto in ports:
        try:
            with socket.socket(socket.AF_INET, socket.SOCK_STREAM if proto == "tcp" else socket.SOCK_DGRAM) as sock:
                sock.bind((ip, p))
        except OSError as exc:
            raise DeployError(f"Der Anschluss {p}/{proto} ist auf {ip} schon belegt. Verwenden Sie eine eigene IP-Adresse.") from exc


def installed(package):
    p = run(["/usr/bin/dpkg-query", "-W", "-f=${db:Status-Status}", package], check=False)
    return p.returncode == 0 and p.stdout.strip() == "installed"


def engine_status(role):
    if role == "freeipa":
        present = Path(PODMAN[0]).is_file()
        ready = present and run([*PODMAN, "info", "--format", "json"], check=False).returncode == 0
        return {"engine": "Podman (daemonless)", "installed": present, "compose": None,
                "running": ready, "packages": [] if present else ["podman"]}
    if role not in ("keycloak", "privacyidea"):
        raise DeployError("Unbekannte Rolle.")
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
    if role == "privacyidea":
        for package, binary in (("git", "/usr/bin/git"), ("openssl", "/usr/bin/openssl")):
            if not Path(binary).is_file():
                packages.append(package)
    return {"engine": "Docker (local system daemon)", "installed": present, "compose": compose,
            "running": ready, "packages": packages}


def install_engine(role, expected):
    status = engine_status(role)
    packages = status["packages"]
    if packages != expected:
        raise DeployError("Es werden inzwischen andere Pakete gebraucht. Aktualisieren Sie die Ansicht.")
    if not packages:
        return status
    # Recheck plan; apt cannot remove existing Docker or other packages.
    args = ["/usr/bin/apt-get", "--no-remove", "install", *packages]
    # Refresh the host's configured APT sources only after consent.
    run(["/usr/bin/apt-get", "update"], timeout=None)
    plan = run([args[0], "-s", *args[1:]], timeout=120)
    if re.search(r"^Remv |^Purg ", plan.stdout, re.M):
        raise DeployError("Dabei würden vorhandene Pakete entfernt. Es wurde nichts installiert.")
    run([args[0], "-y", *args[1:]], timeout=None)
    return engine_status(role)


def start_engine(role):
    if role not in ("keycloak", "privacyidea"):
        raise DeployError("Podman hat keinen Dienst.")
    if not engine_status(role)["installed"]:
        raise DeployError("Docker ist nicht installiert.")
    run(["/usr/bin/systemctl", "enable", "--now", "docker.service"], timeout=None)
    return engine_status(role)


def private_file(path, content, mode=0o600):
    with open(path, "x", opener=lambda p, f: os.open(p, f, mode)) as f:
        f.write(content)


def prepare_directory(role):
    BASE.mkdir(mode=0o700, parents=True, exist_ok=True)
    if BASE.is_symlink() or BASE.stat().st_uid != 0 or BASE.stat().st_mode & 0o077:
        raise DeployError("Der Ordner /var/lib/ice2k/identity muss root gehören und darf für andere nicht zugänglich sein.")
    directory = BASE / role
    directory.mkdir(mode=0o700, exist_ok=False)
    return directory


def pin_podman(tag):
    run([*PODMAN, "pull", tag], timeout=None)
    raw = json.loads(run([*PODMAN, "image", "inspect", tag]).stdout)
    digest = raw[0]["Digest"]
    if not re.fullmatch(r"sha256:[0-9a-f]{64}", digest):
        raise DeployError("Die Prüfsumme des Abbilds ließ sich nicht feststellen.")
    return tag.rsplit(":", 1)[0] + "@" + digest


def create_ipa(data):
    cfg = ipa_config(data)
    if not engine_status("freeipa")["running"]:
        raise DeployError("Podman ist nicht bereit.")
    if IPA_QUADLET.exists() or (BASE / "freeipa").exists():
        raise DeployError("Es gibt schon eine Einrichtung oder Reste davon. Überschrieben wird nichts.")
    if run([*PODMAN, "container", "exists", "ice2k-freeipa"], check=False).returncode != 1:
        raise DeployError("Der Container ist schon vorhanden oder ließ sich nicht prüfen.")
    local_network(cfg["host"], cfg["ip"], ipa_ports(cfg["dns"]))
    if run(["/usr/bin/timedatectl", "show", "-p", "NTPSynchronized", "--value"], check=False).stdout.strip() != "yes":
        raise DeployError("Die Uhr des Servers wird nicht abgeglichen. Richten Sie zuerst NTP ein.")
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
            "services": active.stdout.strip() if ready else "Noch nicht bereit. Die erste Einrichtung dauert einige Minuten."}


def ipa_action(action):
    if not (BASE / "freeipa" / "deployment.json").is_file() or not IPA_QUADLET.is_file():
        raise DeployError("FreeIPA ist auf diesem Server nicht eingerichtet.")
    if action == "ca":
        if not ipa_status()["ready"]:
            raise DeployError("FreeIPA ist noch nicht bereit.")
        ca = run([*PODMAN, "exec", "ice2k-freeipa", "cat", "/etc/ipa/ca.crt"]).stdout
        if not ca.startswith("-----BEGIN CERTIFICATE-----"):
            raise DeployError("Das CA-Zertifikat ist nicht verfügbar.")
        return {"ca": ca}
    if action not in ("start", "stop"):
        raise DeployError("Unbekannter Vorgang.")
    run(["/usr/bin/systemctl", action, IPA_UNIT], timeout=None)
    return ipa_status()


def keycloak_config(data):
    host, ip = fqdn(data["host"]), ipv4(data["ip"])
    try:
        port = int(data["port"])
    except (ValueError, TypeError) as exc:
        raise DeployError("Der HTTPS-Anschluss ist ungültig.") from exc
    if not 1 <= port <= 65535:
        raise DeployError("Der HTTPS-Anschluss ist ungültig.")
    pg = image(data.get("pg_image", PG_IMAGE), "docker.io/library/postgres")
    if not re.fullmatch(r"17(?:\.[0-9]+)?", pg.rsplit(":", 1)[1]):
        raise DeployError("Vorgesehen ist PostgreSQL 17.")
    kc = image(data.get("image", KC_IMAGE), "quay.io/keycloak/keycloak")
    if not re.fullmatch(r"26\.[0-9]+\.[0-9]+", kc.rsplit(":", 1)[1]):
        raise DeployError("Geben Sie eine Version von Keycloak 26 an.")
    user = data["admin_user"].strip()
    if not re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_.-]{0,63}", user):
        raise DeployError("Der Name des vorläufigen Administrators ist ungültig.")
    return {"host": host, "ip": ip, "port": port, "image": kc, "pg_image": pg,
            "admin_user": user, "admin": password(data["admin"]),
            "cert": data["cert"], "key": data["key"], "ca": data.get("ca",""),
            "url": "https://" + host + (f":{port}" if port != 443 else "")}


def validate_tls(cfg):
    files = [Path(cfg["cert"]), Path(cfg["key"])]
    if cfg["ca"]:
        files.append(Path(cfg["ca"]))
    if not all(p.is_file() and 0 < p.stat().st_size <= 1024*1024 for p in files):
        raise DeployError("Wählen Sie vorhandene Dateien für Zertifikat und Schlüssel (PEM).")
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    try:
        ctx.load_cert_chain(cfg["cert"], cfg["key"], password=lambda: "")
        if cfg["ca"]:
            ssl.create_default_context(cafile=cfg["ca"])
    except (OSError, ssl.SSLError) as exc:
        raise DeployError("Zertifikat und Schlüssel passen nicht zusammen, der Schlüssel hat ein Kennwort, oder die CA-Datei ist ungültig.") from exc
    p = run(["/usr/bin/openssl", "x509", "-in", cfg["cert"], "-noout", "-checkhost", cfg["host"]])
    if "does match certificate" not in p.stdout:
        raise DeployError("Das Zertifikat gilt nicht für diesen DNS-Namen.")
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
    raise DeployError("Die Prüfsumme des Abbilds ließ sich nicht feststellen.")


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
        raise DeployError("Docker mit Compose muss laufen.")
    validate_tls(cfg)
    if (BASE / "keycloak").exists():
        raise DeployError("Es gibt schon eine Einrichtung oder Reste davon. Überschrieben wird nichts.")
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
            "services": ps.stdout.strip() if ps.returncode == 0 else "Docker antwortet nicht."}


def remove_bootstrap(compose):
    env = compose["services"]["keycloak"]["environment"]
    for key in ("KC_BOOTSTRAP_ADMIN_USERNAME", "KC_BOOTSTRAP_ADMIN_PASSWORD"):
        env.pop(key, None)
    return compose


def keycloak_action(action):
    directory = BASE / "keycloak"
    if not (directory / "deployment.json").is_file() or not (directory / "compose.yaml").is_file():
        raise DeployError("Der Verbundserver ist auf diesem Server nicht eingerichtet.")
    if action == "clear-bootstrap":
        if not keycloak_status()["ready"]:
            raise DeployError("Der Verbundserver antwortet noch nicht über HTTPS.")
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
        raise DeployError("Unbekannter Vorgang.")
    return keycloak_status()


def privacyidea_config(data):
    host, ip = fqdn(data["host"]), ipv4(data["ip"])
    try:
        port = int(data["port"])
    except (ValueError, TypeError) as exc:
        raise DeployError("Der HTTPS-Anschluss ist ungültig.") from exc
    if not 1 <= port <= 65535:
        raise DeployError("Der HTTPS-Anschluss ist ungültig.")
    db = image(data.get("db_image", PI_DB_IMAGE), "docker.io/library/mariadb")
    if not re.fullmatch(r"10\.11(?:\.[0-9]+)?", db.rsplit(":", 1)[1]):
        raise DeployError("Vorgesehen ist MariaDB 10.11.")
    proxy = image(data.get("proxy_image", PI_PROXY_IMAGE), "docker.io/library/caddy")
    if not re.fullmatch(r"2(?:\.[0-9]+){0,2}", proxy.rsplit(":", 1)[1]):
        raise DeployError("Vorgesehen ist Caddy 2.")
    user = data["admin_user"].strip()
    if not re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_.-]{0,63}", user):
        raise DeployError("Der Name des vorläufigen Administrators ist ungültig.")
    return {"host": host, "ip": ip, "port": port, "db_image": db, "proxy_image": proxy,
            "admin_user": user, "admin": password(data["admin"]),
            "cert": data["cert"], "key": data["key"], "ca": data.get("ca",""),
            "url": "https://" + host + (f":{port}" if port != 443 else "")}


PI_COMMON_SECRETS = ("enckey", "secret_key", "pi_pepper", "mariadb_password",
                     "audit_key_private", "audit_key_public")


def privacyidea_compose(cfg, pi_image, db_image, proxy_image, project):
    # Upstream v3.14's three container roles and file-based secrets. Our
    # dedicated TLS proxy is the ONLY published port; no localhost HTTP port.
    common_env = {"PI_DB_USER": "pi", "PI_DB_HOST": "db", "PI_DB_NAME": "pi",
                  "PI_DB_PASSWORD_FILE": "/run/secrets/mariadb_password",
                  "PI_ENCFILE": "/run/secrets/enckey", "PI_PEPPER_FILE": "/run/secrets/pi_pepper",
                  "PI_SECRET_KEY_FILE": "/run/secrets/secret_key",
                  "PRIVACYIDEA_PI_BASE_URL": cfg["url"], "PRIVACYIDEA_SQLALCHEMY_POOL_RECYCLE": "250"}
    def role(env, extra=()):
        result = {"image": pi_image, "environment": {**common_env, **env},
                  "secrets": list(PI_COMMON_SECRETS + tuple(extra))}
        if cfg["ca"]:
            result["volumes"] = [{"type":"bind", "source":"./ca.crt",
                                  "target":"/certs/ca.crt", "read_only":True,
                                  "bind":{"create_host_path":False}}]
        return result
    db = {"image": db_image, "restart": "unless-stopped",
          "environment": {"MARIADB_USER": "pi", "MARIADB_DATABASE": "pi",
                          "MARIADB_PASSWORD_FILE": "/run/secrets/mariadb_password",
                          "MARIADB_ROOT_PASSWORD_FILE": "/run/secrets/mariadb_root_password"},
          "secrets": ["mariadb_password", "mariadb_root_password"],
          "volumes": ["db:/var/lib/mysql"],
          "healthcheck": {"test": ["CMD", "healthcheck.sh", "--connect", "--innodb_initialized"],
                          "interval":"5s","timeout":"5s","retries":15,"start_period":"30s"}}
    init = role({"PI_INIT_ONLY":"true", "PI_CREATE_TABLES":"true", "PI_RUN_MIGRATIONS":"true",
                 "PI_BOOTSTRAP_ADMIN": cfg["admin_user"]}, ("bootstrap_admin_password",))
    init["depends_on"] = {"db":{"condition":"service_healthy"}}
    init["healthcheck"] = {"disable": True}
    web = role({"PI_CREATE_TABLES":"false","PI_RUN_MIGRATIONS":"false","PI_WORKERS":"4"})
    web["healthcheck"] = {"test": ["CMD", "python3", "-c",
        "import urllib.request; urllib.request.urlopen('http://localhost:8080/healthz/readyz', timeout=3)"],
        "interval":"10s", "timeout":"5s", "retries":6, "start_period":"15s"}
    cron = role({"PI_CRON_MODE":"true","PRIVACYIDEA_PI_NODE":"pi-cron"})
    for svc in (web, cron):
        svc["restart"] = "unless-stopped"
        svc["depends_on"] = {"pi-init":{"condition":"service_completed_successfully"}}
    cron["healthcheck"] = {"disable":True}
    proxy = {"image":proxy_image, "restart":"unless-stopped",
             "ports":[f"{cfg['ip']}:{cfg['port']}:8443/tcp"],
             "volumes":[{"type":"bind", "source":"./"+s, "target":t,
                         "read_only":True, "bind":{"create_host_path":False}}
                        for s,t in (("Caddyfile","/etc/caddy/Caddyfile"),
                                    ("tls.crt","/certs/tls.crt"),("tls.key","/certs/tls.key"))],
             "depends_on":{"pi":{"condition":"service_healthy"}}}
    proxy["volumes"] += ["proxy-data:/data", "proxy-config:/config"]
    return {"name":project,"services":{"db":db,"pi-init":init,"pi":web,"pi-cron":cron,"proxy":proxy},
            "secrets":{n:{"file":"./secrets/"+n} for n in
                       PI_COMMON_SECRETS + ("mariadb_root_password","bootstrap_admin_password")},
            "volumes":{"db":{},"proxy-data":{},"proxy-config":{}}}


def privacyidea_caddy(cfg):
    # Explicit cert, no ACME calls or wildcard listeners on the host.
    return ("{\n  auto_https off\n  admin off\n}\n"
            f"https://{cfg['host']}:8443 {{\n"
            "  tls /certs/tls.crt /certs/tls.key\n"
            "  reverse_proxy pi:8080\n}\n")


def privacyidea_secrets(directory, admin):
    target = directory / "secrets"
    target.mkdir(mode=0o700)
    # File-level readable inside nonroot containers (uid 65532); host parent
    # directory is root-only, just like upstream's documented secret layout.
    with open(target / "enckey", "xb") as f:
        f.write(secrets.token_bytes(96))
    for name,value in (("pi_pepper",secrets.token_urlsafe(32)),
                       ("secret_key",secrets.token_hex(32)),
                       ("mariadb_password",secrets.token_urlsafe(32)),
                       ("mariadb_root_password",secrets.token_urlsafe(32)),
                       ("bootstrap_admin_password",admin)):
        private_file(target / name, value + "\n")
    run(["/usr/bin/openssl","genrsa","-out",str(target/"audit_key_private"),"3072"])
    run(["/usr/bin/openssl","rsa","-in",str(target/"audit_key_private"),"-pubout",
         "-out",str(target/"audit_key_public")])
    for file in target.iterdir():
        os.chmod(file, 0o444)


def docker_version_at_least(args, min_version):
    result = run(args, check=False)
    m = re.search(r"(?<![0-9])v?(\d+)\.(\d+)(?:\.(\d+))?", result.stdout)
    return result.returncode == 0 and bool(m) and tuple(int(x or 0) for x in m.groups()) >= min_version


def privacyidea_engine_ready():
    status = engine_status("privacyidea")
    if status["packages"] or not (status["running"] and status["compose"]):
        raise DeployError("Docker mit Compose, git und OpenSSL müssen bereit sein.")
    if not docker_version_at_least([*DOCKER,"version","--format","{{.Server.Version}}"], (24,0,0)):
        raise DeployError("Nötig ist Docker 24 oder neuer.")
    if not docker_version_at_least([*DOCKER,"compose","version","--short"], (2,24,0)):
        raise DeployError("Nötig ist Docker Compose 2.24 oder neuer.")


def privacyidea_build(directory, tag):
    source = directory / "source"
    # Exact official release commit, not a mutable branch or third-party image.
    run(["/usr/bin/git", "-c", "core.hooksPath=/dev/null", "clone", "--depth", "1",
         "--branch", "v"+PI_VERSION, "--", PI_SOURCE, str(source)], timeout=None)
    sha = run(["/usr/bin/git","-C",str(source),"rev-parse","HEAD"]).stdout.strip()
    if sha != PI_COMMIT:
        raise DeployError("Der Quellcode von privacyIDEA entspricht nicht der geprüften Fassung. Es wurde nichts gebaut.")
    run([*DOCKER, "build", "--tag", tag, "--build-arg", "GIT_VERSION="+PI_VERSION,
         "--file",str(source/"deploy/docker/Dockerfile"),str(source)], timeout=None)
    return privacyidea_image_id(tag)


def privacyidea_image_id(tag):
    ident = run([*DOCKER, "image", "inspect", "--format", "{{.Id}}", tag]).stdout.strip()
    if not re.fullmatch(r"sha256:[0-9a-f]{64}", ident):
        raise DeployError("Das gebaute Abbild ließ sich nicht prüfen.")
    return ident


def privacyidea_dir():
    directory = BASE / "privacyidea"
    if not directory.exists():
        return directory
    if directory.is_symlink() or directory.stat().st_uid != 0 or directory.stat().st_mode & 0o077:
        raise DeployError("Der Ordner von privacyIDEA muss root gehören und darf für andere nicht zugänglich sein.")
    return directory


@contextlib.contextmanager
def privacyidea_lock():
    # A separate lock serializes lifecycle operations even when GUI instances
    # run concurrently. Never put secrets into its contents.
    BASE.mkdir(mode=0o700,parents=True,exist_ok=True)
    if BASE.is_symlink() or BASE.stat().st_uid != 0 or BASE.stat().st_mode & 0o077:
        raise DeployError("Der Ordner /var/lib/ice2k/identity muss root gehören und darf für andere nicht zugänglich sein.")
    fd = os.open(BASE / ".privacyidea.lock", os.O_CREAT | os.O_RDWR | os.O_NOFOLLOW, 0o600)
    with os.fdopen(fd,"r+") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        yield


def create_privacyidea(data):
    cfg = privacyidea_config(data)
    privacyidea_engine_ready()
    validate_tls(cfg)
    with privacyidea_lock():
        if privacyidea_dir().exists():
            raise DeployError("Es gibt schon eine Einrichtung oder Reste davon. Überschrieben wird nichts.")
        local_network(cfg["host"], cfg["ip"], [(cfg["port"],"tcp")])
        if run(["/usr/bin/timedatectl","show","-p","NTPSynchronized","--value"],check=False).stdout.strip() != "yes":
            raise DeployError("Die Uhr des Servers wird nicht abgeglichen. Einmalkennwörter brauchen die genaue Zeit.")
        directory = prepare_directory("privacyidea")
        project = "ice2k-privacyidea-" + secrets.token_hex(8)
        tag = project + ":" + PI_VERSION
        image_id = privacyidea_build(directory, tag)
        db, proxy = docker_digest(cfg["db_image"]), docker_digest(cfg["proxy_image"])
        copy_cert(cfg["cert"],directory/"tls.crt")
        copy_cert(cfg["key"],directory/"tls.key")
        if cfg["ca"]:
            copy_cert(cfg["ca"],directory/"ca.crt")
        validate_tls({**cfg,"cert":str(directory/"tls.crt"),"key":str(directory/"tls.key"),
                      "ca":str(directory/"ca.crt") if cfg["ca"] else ""})
        privacyidea_secrets(directory,cfg["admin"])
        private_file(directory/"Caddyfile",privacyidea_caddy(cfg),0o444)
        compose = privacyidea_compose(cfg,tag,db,proxy,project)
        private_file(directory/"compose.yaml",json.dumps(compose,indent=2)+"\n")
        private_file(directory/"deployment.json",json.dumps({
            "url":cfg["url"],"version":PI_VERSION,"source_commit":PI_COMMIT,
            "image":tag,"image_id":image_id,"project":project,"db":db,"proxy":proxy},indent=2))
        run(compose_cmd(directory,"config","--quiet"))
        run(compose_cmd(directory,"up","-d","--no-build","--pull","never"),timeout=None)
        return privacyidea_status()


def privacyidea_status():
    import urllib.request
    directory = privacyidea_dir()
    if not (directory/"deployment.json").is_file() or not (directory/"compose.yaml").is_file():
        return {"deployed":False,"partial":directory.exists()}
    cfg = json.loads((directory/"deployment.json").read_text())
    ps = run(compose_cmd(directory,"ps","--all","--format","json"),check=False)
    ready = False
    if ps.returncode == 0:
        try:
            ctx = ssl.create_default_context()
            if (directory/"ca.crt").is_file():
                ctx.load_verify_locations(cafile=str(directory/"ca.crt"))
            class NoRedirect(urllib.request.HTTPRedirectHandler):
                def redirect_request(self,*args,**kwargs):
                    return None
            opener = urllib.request.build_opener(urllib.request.ProxyHandler({}),NoRedirect(),
                                                 urllib.request.HTTPSHandler(context=ctx))
            with opener.open(cfg["url"]+"/healthz/readyz",timeout=8) as response:
                ready = response.status == 200 and response.geturl() == cfg["url"]+"/healthz/readyz"
        except (OSError,ValueError):
            pass
    return {"deployed":True,"ready":ready,"url":cfg["url"],"version":cfg["version"],
            "source_commit":cfg["source_commit"],"bootstrap_pending":
            (directory/"secrets/bootstrap_admin_password").exists(),
            "services":ps.stdout.strip() if ps.returncode == 0 else "Docker antwortet nicht."}


def privacyidea_remove_bootstrap(compose):
    init = compose["services"]["pi-init"]
    init["environment"].pop("PI_BOOTSTRAP_ADMIN",None)
    init["secrets"] = [s for s in init["secrets"] if s != "bootstrap_admin_password"]
    compose["secrets"].pop("bootstrap_admin_password",None)
    return compose


def privacyidea_action(action):
    with privacyidea_lock():
        directory = privacyidea_dir()
        if not (directory/"deployment.json").is_file() or not (directory/"compose.yaml").is_file():
            raise DeployError("privacyIDEA ist auf diesem Server nicht eingerichtet.")
        cfg = json.loads((directory/"deployment.json").read_text())
        if action in ("start","clear-bootstrap"):
            if privacyidea_image_id(cfg["image"]) != cfg["image_id"]:
                raise DeployError("Das Abbild wurde inzwischen verändert.")
        if action == "start":
            run(compose_cmd(directory,"up","-d","--no-build","--pull","never"),timeout=None)
        elif action == "stop":
            run(compose_cmd(directory,"stop"),timeout=None)
        elif action == "clear-bootstrap":
            if not privacyidea_status()["ready"]:
                raise DeployError("privacyIDEA antwortet noch nicht über HTTPS.")
            compose = privacyidea_remove_bootstrap(json.loads((directory/"compose.yaml").read_text()))
            tmp = directory / (".compose-"+secrets.token_hex(8))
            private_file(tmp,json.dumps(compose,indent=2)+"\n")
            os.replace(tmp,directory/"compose.yaml")
            run(compose_cmd(directory,"config","--quiet"))
            run(compose_cmd(directory,"up","-d","--no-deps","--force-recreate","--no-build",
                            "--pull","never","pi-init"),timeout=None)
            run(compose_cmd(directory,"wait","pi-init"),timeout=None)
            container = run(compose_cmd(directory,"ps","--all","-q","pi-init")).stdout.strip()
            if not re.fullmatch(r"[a-f0-9]{12,64}",container):
                raise DeployError("Das Ergebnis der Einrichtung ließ sich nicht prüfen.")
            status = run([*DOCKER,"inspect","--format","{{.State.Status}} {{.State.ExitCode}}",container]).stdout.strip()
            if status != "exited 0":
                raise DeployError("Die Einrichtung ist nicht vollständig durchgelaufen. Das vorläufige Kennwort bleibt gespeichert.")
            (directory/"secrets/bootstrap_admin_password").unlink(missing_ok=True)
        else:
            raise DeployError("Unbekannter Vorgang.")
        return privacyidea_status()
