"""Einstellungen aus /etc/ice2k/owa.conf (Schlüssel=Wert).

Fehlende Werte kommen aus /etc/samba/smb.conf (Domäne) und
/etc/ice2k/exchange.conf (E-Mail-Domäne, Organisation).
"""
import os

EDITION = "/etc/ice2k/edition"
CONF = os.environ.get("ICE2K_OWA_CONF", "/etc/ice2k/owa.conf")

DEFAULTS = {
    "listen": "127.0.0.1",
    "port": "8100",
    "prefix": "/exchange",
    "imap_host": "127.0.0.1",
    "imap_port": "143",
    "smtp_host": "127.0.0.1",
    "smtp_port": "25",
    "sieve_host": "127.0.0.1",
    "sieve_port": "4190",
    # "2003" oder "2000"; ohne Angabe gilt exchange= aus /etc/ice2k/edition
    "exchange": "",
    # Anmeldung: forms (Anmeldeseite, nur 2003) oder basic (Fenster des Browsers)
    "logon": "",
    # Minuten ohne Aktivität bis zur Abmeldung: öffentlicher/privater Computer
    "timeout_public": "15",
    "timeout_trusted": "1440",
    # SOGo: http://127.0.0.1:20000/SOGo/dav/<benutzer>/Calendar/personal/
    "dav_base": "http://127.0.0.1:20000/SOGo/dav",
    "dav_calendar": "{base}/{user}/Calendar/personal/",
    "dav_contacts": "{base}/{user}/Contacts/personal/",
    "ldap_url": "ldaps://127.0.0.1:636",
    "realm": "",
    "base_dn": "",
    "netbios": "",
    "maildomain": "",
    "organisation": "",
    "timezone": "Europe/Berlin",
    "prefs_dir": "/var/lib/ice2k-owa",
    "page_size": "25",
}


def _read_kv(path):
    kv = {}
    try:
        with open(path, encoding="utf-8") as f:
            for line in f:
                line = line.strip()
                if not line or line.startswith("#") or "=" not in line:
                    continue
                k, v = line.split("=", 1)
                kv[k.strip().lower()] = v.strip()
    except OSError:
        pass
    return kv


def _smb_conf(path="/etc/samba/smb.conf"):
    kv = {}
    try:
        with open(path, encoding="utf-8") as f:
            for line in f:
                line = line.strip()
                if "=" in line and not line.startswith(("#", ";", "[")):
                    k, v = line.split("=", 1)
                    kv[k.strip().lower()] = v.strip()
    except OSError:
        pass
    return kv


def _system_tz():
    try:
        with open("/etc/timezone", encoding="utf-8") as f:
            tz = f.read().strip()
            if tz:
                return tz
    except OSError:
        pass
    try:
        link = os.readlink("/etc/localtime")
        if "zoneinfo/" in link:
            return link.split("zoneinfo/", 1)[1]
    except OSError:
        pass
    return "Europe/Berlin"


def _version(cfg):
    """Exchange-Version der Oberfläche: owa.conf, sonst /etc/ice2k/edition, sonst 2000."""
    v = os.environ.get("ICE2K_EXCHANGE") or cfg["exchange"] or _read_kv(EDITION).get("exchange", "").split("#", 1)[0]
    return "2003" if v.strip().strip('"') in ("2003", "2k3", "srv03") else "2000"


def load(path=None):
    cfg = dict(DEFAULTS)
    cfg["timezone"] = _system_tz()
    smb = _smb_conf()
    if smb.get("realm"):
        cfg["realm"] = smb["realm"].upper()
        cfg["base_dn"] = ",".join("DC=" + p for p in smb["realm"].lower().split(".") if p)
    if smb.get("workgroup"):
        cfg["netbios"] = smb["workgroup"].upper()
    ex = _read_kv("/etc/ice2k/exchange.conf")
    if ex.get("maildomain"):
        cfg["maildomain"] = ex["maildomain"]
    if ex.get("organisation"):
        cfg["organisation"] = ex["organisation"]
    for k, v in _read_kv(path or CONF).items():
        if v != "":
            cfg[k] = v
    cfg["exchange"] = _version(cfg)
    if cfg["logon"] not in ("forms", "basic") or cfg["exchange"] == "2000":
        cfg["logon"] = "forms" if cfg["exchange"] == "2003" else "basic"
    return cfg
