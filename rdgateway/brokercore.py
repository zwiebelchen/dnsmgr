"""Persistent connection affinity and read-only RAIL session inspection."""
import base64
from concurrent.futures import ThreadPoolExecutor
import hashlib
import hmac
import json
from pathlib import Path
import re
import socket
import sqlite3
import subprocess
import time
from urllib.parse import urlencode

from core import destinations

ISSUER = "ice2k-connection-broker"


class Unavailable(RuntimeError):
    pass


def b64(value):
    return base64.urlsafe_b64encode(value).rstrip(b"=").decode("ascii")


def signed_link(gateway, target, key, now=None):
    """rdpgw v3.2.1 QueryInfo: HS256, iss, sub=exact host:port, exp."""
    now = int(time.time() if now is None else now)
    data = {"iss": ISSUER, "sub": target, "iat": now, "exp": now + 300}
    if len(key) < 32:
        raise ValueError("Der Signaturschlüssel ist ungültig.")
    body = b64(b'{"alg":"HS256","typ":"JWT"}') + "." + b64(
        json.dumps(data, separators=(",", ":")).encode())
    signature = b64(hmac.new(key.encode(), body.encode(), hashlib.sha256).digest())
    return f"https://{gateway}/connect?" + urlencode({"host": body + "." + signature})


def identity_key(issuer, subject):
    if not isinstance(subject, str) or not subject or len(subject) > 1024:
        raise ValueError("Der Anmeldedienst lieferte keine gültige Kennung.")
    return hashlib.sha256(json.dumps([issuer, subject], separators=(",", ":")).encode()).hexdigest()


def tcp_ready(target):
    host, p = target.rsplit(":", 1)
    try:
        with socket.create_connection((host, int(p)), timeout=2):
            return True
    except OSError:
        return False


def health(hosts, probe=tcp_ready):
    with ThreadPoolExecutor(max_workers=min(len(hosts), 8)) as pool:
        return dict(zip(hosts, pool.map(probe, hosts)))


class Directory:
    """One reservation per OIDC issuer+subject, lifetime until explicit release.

    Reservations are routing affinity, not proof of a logged-in RDP session.
    BEGIN IMMEDIATE serializes concurrent assignments and drains/releases.
    """

    def __init__(self, path, hosts):
        self.path, self.hosts = str(path), destinations(hosts)
        with self.connect() as db:
            db.executescript("""
                CREATE TABLE IF NOT EXISTS reservations (
                    identity TEXT PRIMARY KEY, target TEXT NOT NULL, label TEXT NOT NULL,
                    created INTEGER NOT NULL, last_request INTEGER NOT NULL
                );
                CREATE TABLE IF NOT EXISTS drained (target TEXT PRIMARY KEY);
            """)

    def connect(self):
        db = sqlite3.connect(self.path, timeout=10)
        db.row_factory = sqlite3.Row
        return db

    def assign(self, identity, ready, now=None, label="", failover=False):
        # Display only; authorization and affinity always use issuer + subject.
        label = "".join(c for c in str(label)[:256] if c.isprintable())
        now = int(time.time() if now is None else now)
        with self.connect() as db:
            db.execute("BEGIN IMMEDIATE")
            found = db.execute("SELECT target FROM reservations WHERE identity=?",
                               (identity,)).fetchone()
            if found:
                target = found["target"]
                if target in self.hosts and ready.get(target):
                    db.execute("UPDATE reservations SET last_request=?, label=? WHERE identity=?", (now, label, identity))
                    return target
                # Umziehen nur, wenn der Administrator das erlaubt: Auf dem alten
                # Host kann noch eine Sitzung mit offenen Dateien liegen.
                if not failover:
                    raise Unavailable("Der zugeordnete Sitzungshost ist nicht erreichbar.")
            drains = {r[0] for r in db.execute("SELECT target FROM drained")}
            counts = dict(db.execute("SELECT target, COUNT(*) FROM reservations GROUP BY target"))
            eligible = [h for h in self.hosts if ready.get(h) and h not in drains]
            if not eligible:
                raise Unavailable("Es ist kein Sitzungshost erreichbar.")
            target = min(eligible, key=lambda h: (counts.get(h, 0), h))
            db.execute("INSERT OR REPLACE INTO reservations VALUES (?, ?, ?, ?, ?)", (identity, target, label, now, now))
            return target

    def list(self):
        with self.connect() as db:
            return [dict(row) for row in db.execute(
                "SELECT * FROM reservations ORDER BY target, created, identity")]

    def drains(self):
        with self.connect() as db:
            return [r[0] for r in db.execute("SELECT target FROM drained ORDER BY target")]

    def drain(self, target, enabled):
        if target not in self.hosts:
            raise ValueError("Dieser Host gehört nicht zur Farm.")
        with self.connect() as db:
            if enabled:
                db.execute("INSERT OR IGNORE INTO drained VALUES (?)", (target,))
            else:
                db.execute("DELETE FROM drained WHERE target=?", (target,))

    def release(self, identity):
        with self.connect() as db:
            return bool(db.execute("DELETE FROM reservations WHERE identity=?", (identity,)).rowcount)


def ssh_sessions(target, ssh_user, ssh_key=None):
    """Read-only optional RAIL inventory. Never runs logoff or accepts user commands."""
    if not re.fullmatch(r"[a-z_][a-z0-9_-]{0,31}", ssh_user):
        raise ValueError("Geben Sie einen gültigen Namen für das SSH-Konto an.")
    host = target.rsplit(":", 1)[0]
    cmd = ["ssh", "-F", "/dev/null", "-o", "BatchMode=yes", "-o", "StrictHostKeyChecking=yes",
           "-o", "ConnectTimeout=3", "-o", "ClearAllForwardings=yes", "-o", "RequestTTY=no"]
    if ssh_key:
        cmd += ["-o", "IdentitiesOnly=yes", "-i", str(Path(ssh_key).expanduser().absolute())]
    cmd += ["--", f"{ssh_user}@{host}", "sudo", "-n", "/usr/local/bin/weston-rail-sessions", "--json"]
    try:
        result = subprocess.run(cmd, capture_output=True, timeout=8, check=True)
        if len(result.stdout) > 1024 * 1024:
            raise ValueError("Oversized inventory.")
        data = json.loads(result.stdout)
        if not isinstance(data, list) or not all(
            isinstance(row, dict) and isinstance(row.get("user"), str)
            and "connected" in row and row["connected"] in (True, False, None)
            and type(row.get("uid")) is int for row in data
        ):
            raise ValueError("Invalid RAIL session inventory.")
        return {"target": target, "sessions": data}
    except (OSError, ValueError, subprocess.SubprocessError):
        return {"target": target, "error": "Nicht abrufbar (SSH, sudo oder weston-rail prüfen)"}


def inventory(hosts, ssh_user, ssh_key=None):
    with ThreadPoolExecutor(max_workers=min(len(hosts), 8)) as pool:
        return list(pool.map(lambda h: ssh_sessions(h, ssh_user, ssh_key), hosts))
