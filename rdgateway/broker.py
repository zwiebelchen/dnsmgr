#!/usr/bin/env python3
"""OIDC connection portal and administrative CLI; no RDP credentials retained."""
import argparse
from datetime import timedelta
import getpass
import ipaddress
import json
import os
from pathlib import Path
import secrets
import time

from brokercore import Directory, Unavailable, health, identity_key, inventory, signed_link
from core import destinations, issuer_url, port, setting, write_private


def get_deployment(path):
    path = Path(path).expanduser().resolve()
    if not path.is_dir() or path.stat().st_uid != os.getuid() or path.stat().st_mode & 0o077:
        raise ValueError("Der Ordner muss Ihnen gehören und darf für andere nicht zugänglich sein.")
    config = json.loads((path / "rdpgw.yaml").read_text())
    server, security = config["Server"], config["Security"]
    if server["HostSelection"] != "signed" or not config["Caps"]["TokenAuth"]:
        raise ValueError("Dieses Gateway wurde ohne Verbindungsbroker angelegt. Legen Sie ein neues mit Farm an.")
    if server["Authentication"] != ["openid"] or security.get("QueryTokenIssuer") != "ice2k-connection-broker":
        raise ValueError("Die Konfiguration des Gateways ist unerwartet.")
    destinations(server["Hosts"])
    if len(security["QueryTokenSigningKey"]) < 32:
        raise ValueError("Der Signaturschlüssel ist ungültig.")
    return path, config


def configure(path, bind, listen, client, secret, failover=False):
    path, gw = get_deployment(path)
    bind = str(ipaddress.IPv4Address(bind))
    listen = port(listen)
    hostname, _, gwport = gw["Server"]["GatewayAddress"].partition(":")
    if listen == int(gwport or 443):
        raise ValueError("Der Broker braucht einen anderen Anschluss als das Gateway.")
    if listen < 1024:
        raise ValueError("Wählen Sie einen Anschluss ab 1024.")
    config = {
        "bind": bind, "port": listen,
        "public_url": f"https://{hostname}:{listen}",
        "issuer": issuer_url(gw["OpenId"]["ProviderUrl"]),
        "client": setting(client, "broker client ID"),
        "secret": setting(secret, "broker client secret"),
        "cookie_key": secrets.token_hex(32),
        "failover": bool(failover),
    }
    if config["client"] == gw["OpenId"]["ClientId"]:
        raise ValueError("Der Broker braucht einen eigenen Client im Anmeldedienst, nicht den des Gateways.")
    write_private(path / "broker.json", json.dumps(config, indent=2) + "\n")
    return config["public_url"] + "/callback"


def load_broker(path):
    path, gw = get_deployment(path)
    cfg = json.loads((path / "broker.json").read_text())
    return path, gw, cfg


def create_app(path):
    # Authlib validates the OIDC ID token (signature, issuer, audience, nonce).
    # No custom verification and no credentials or OIDC tokens in the database.
    from flask import Flask, abort, redirect, render_template_string, request, session
    from authlib.integrations.flask_client import OAuth

    path, gw, cfg = load_broker(path)
    directory = Directory(path / "assignments.sqlite3", gw["Server"]["Hosts"])
    app = Flask(__name__)
    app.config.update(
        SECRET_KEY=cfg["cookie_key"], SESSION_COOKIE_NAME="ice2k_rdbroker",
        SESSION_COOKIE_SECURE=True, SESSION_COOKIE_HTTPONLY=True,
        SESSION_COOKIE_SAMESITE="Lax", PERMANENT_SESSION_LIFETIME=timedelta(minutes=10),
        SESSION_REFRESH_EACH_REQUEST=False,
    )
    oauth = OAuth(app)
    idp = oauth.register(
        name="idp", client_id=cfg["client"], client_secret=cfg["secret"],
        server_metadata_url=cfg["issuer"] + "/.well-known/openid-configuration",
        client_kwargs={"scope": "openid profile", "code_challenge_method": "S256"},
    )

    @app.after_request
    def headers(response):
        response.headers.update({
            "Cache-Control": "no-store", "Referrer-Policy": "no-referrer",
            "X-Content-Type-Options": "nosniff", "X-Frame-Options": "DENY",
            "Content-Security-Policy": "default-src 'none'; form-action 'self'; frame-ancestors 'none'; base-uri 'none'",
            "Strict-Transport-Security": "max-age=31536000",
        })
        return response

    @app.before_request
    def host_check():
        # Do not trust a forwarded Host or generate callback URLs from it.
        if request.host != cfg["public_url"].removeprefix("https://"):
            abort(400)

    @app.get("/")
    def index():
        if not session.get("identity") or time.time() >= session.get("expires", 0):
            session.clear()
            return redirect("/login")
        csrf = session.setdefault("csrf", secrets.token_urlsafe(32))
        return render_template_string(
            """<!doctype html><html lang="de"><meta charset="utf-8">
            <title>Remote Desktop Farm</title><h1>Remote Desktop Farm</h1>
            <p>Connect / Verbinden: Resume your assigned session host.</p>
            <form method="post" action="/connect"><input type="hidden" name="csrf" value="{{ csrf }}">
            <button type="submit">Connect / Verbinden</button></form>
            <form method="post" action="/logout"><input type="hidden" name="csrf" value="{{ csrf }}">
            <button type="submit">Sign out of portal / Portal abmelden</button></form></html>""",
            csrf=csrf)

    @app.get("/login")
    def login():
        session.clear()
        # Explicit nonce and state. Authlib stores and checks them.
        return idp.authorize_redirect(cfg["public_url"] + "/callback", nonce=secrets.token_urlsafe(32))

    @app.get("/callback")
    def callback():
        try:
            token = idp.authorize_access_token()
            claims = token["userinfo"]
            if claims.get("iss") != cfg["issuer"]:
                raise ValueError("Unexpected issuer")
            identity = identity_key(cfg["issuer"], claims["sub"])
            expiry = min(int(time.time()) + 600, int(claims["exp"]))
            if expiry <= time.time():
                raise ValueError("Expired identity")
        except Exception:
            session.clear()
            return "Authentication failed. / Anmeldung fehlgeschlagen.", 403
        session.clear()
        session["identity"] = identity
        session["expires"] = expiry
        session["label"] = str(claims.get("preferred_username", ""))[:256]
        session.permanent = True
        return redirect("/")

    def authenticated_post():
        if not session.get("identity") or time.time() >= session.get("expires", 0):
            abort(401)
        if not session.get("csrf") or not secrets.compare_digest(session["csrf"].encode(), request.form.get("csrf", "").encode()):
            abort(403)

    @app.post("/connect")
    def connect():
        authenticated_post()
        try:
            failover = cfg.get("failover") is True
            ready = health(directory.hosts)
            if failover and not all(ready.values()):
                # Eine kurze Störung soll niemanden von seiner Sitzung trennen
                time.sleep(3)
                again = health(directory.hosts)
                ready = {h: ready[h] or again[h] for h in ready}
            target = directory.assign(session["identity"], ready, label=session.get("label", ""), failover=failover)
        except Unavailable:
            return "Assigned host unavailable. Contact administrator. / Sitzungshost nicht verfügbar.", 503
        return redirect(signed_link(gw["Server"]["GatewayAddress"], target,
                                    gw["Security"]["QueryTokenSigningKey"]), code=303)

    @app.post("/logout")
    def logout():
        authenticated_post()
        session.clear()
        return "Portal signed out. / Portal abgemeldet. Close your browser to end IdP sessions."

    return app


def main():
    os.umask(0o077)
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=["configure", "serve", "list", "drain", "resume", "release", "sessions"])
    parser.add_argument("deployment")
    parser.add_argument("--bind", default="127.0.0.1")
    parser.add_argument("--port", default="8443")
    parser.add_argument("--client", default="rd-broker")
    parser.add_argument("--target")
    parser.add_argument("--identity")
    parser.add_argument("--ssh-user")
    parser.add_argument("--ssh-key")
    parser.add_argument("--confirmed-logged-off", action="store_true")
    args = parser.parse_args()
    try:
        path, gw = get_deployment(args.deployment)
        if args.action == "configure":
            print(configure(path, args.bind, args.port, args.client,
                            getpass.getpass("Broker OIDC client secret: ")))
            return
        if args.action == "serve":
            path, gw, cfg = load_broker(path)
            # Gunicorn, not Flask's development HTTP server. No access log of token-bearing URLs.
            os.environ["ICE2K_RDBROKER_DEPLOYMENT"] = str(path)
            os.execvp("gunicorn", ["gunicorn", "--chdir", str(Path(__file__).resolve().parent),
                "--bind", f"{cfg['bind']}:{cfg['port']}", "--certfile", str(path / "gateway.crt"),
                "--keyfile", str(path / "gateway.key"), "--workers", "2", "--threads", "4",
                "--timeout", "60", "broker:wsgi()"])
        directory = Directory(path / "assignments.sqlite3", gw["Server"]["Hosts"])
        if args.action == "list":
            print(json.dumps({"reservations": directory.list(), "drained": directory.drains(),
                              "tcp_ready": health(directory.hosts)}, indent=2))
        elif args.action in ("drain", "resume"):
            directory.drain(args.target, args.action == "drain")
        elif args.action == "release":
            if not args.confirmed_logged_off or not args.identity:
                raise ValueError("Bestätigen Sie, dass die Sitzung auf dem Host abgemeldet ist.")
            if not directory.release(args.identity):
                raise ValueError("Diese Zuordnung gibt es nicht.")
        elif args.action == "sessions":
            if not args.ssh_user:
                raise ValueError("Geben Sie das SSH-Konto an.")
            print(json.dumps(inventory(directory.hosts, args.ssh_user, args.ssh_key), indent=2))
    except (OSError, ValueError, KeyError) as exc:
        parser.exit(1, str(exc) + "\n")


def wsgi():
    return create_app(os.environ["ICE2K_RDBROKER_DEPLOYMENT"])


if __name__ == "__main__":
    main()
