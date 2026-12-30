"""Graphical setup, engine detection and explicitly approved lifecycle operations."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import threading
import tkinter as tk
from tkinter import filedialog, messagebox, ttk
import webbrowser

from deploycore import (IPA_IMAGE, KC_IMAGE, PG_IMAGE, PI_VERSION, PI_DB_IMAGE, PI_PROXY_IMAGE,
                        ipa_config, keycloak_config, privacyidea_config, DeployError)


def privileged(role, action, data=None):
    helper = Path(__file__).resolve().with_name("deployworker.py")
    # Refuse scripts from a source checkout/writable tree when elevating.
    for p in (helper, helper.with_name("deploycore.py"), *helper.parents):
        if p.stat().st_uid != 0 or p.stat().st_mode & 0o022:
            raise DeployError("Install the management package before using privileged setup.")
    auth = shutil.which("i2ksudo")
    if not auth:
        raise DeployError("i2ksudo is required for graphical administrator authorization.")
    result = subprocess.run([auth, "/usr/bin/python3", "-I", str(helper)],
                            input=json.dumps({"role": role, "action": action, "data": data}),
                            text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    try:
        reply = json.loads(result.stdout)
    except ValueError:
        raise DeployError("Administrator authorization or deployment worker failed.") from None
    if not reply.get("ok") or result.returncode:
        raise DeployError(reply.get("error", "Deployment worker failed."))
    return reply["result"]


def open_deploy(parent, role, de=True):
    def tr(g, e):
        return g if de else e
    win = tk.Toplevel(parent)
    service = {"freeipa":"FreeIPA","keycloak":"Keycloak","privacyidea":"privacyIDEA"}[role]
    win.title(service + " – " + tr("Container-Einrichtung", "Container setup"))
    win.geometry("860x780")
    frame = ttk.Frame(win, padding=12)
    frame.pack(fill="both", expand=True)
    frame.columnconfigure(1, weight=1)
    fields = {}
    busy = [False]
    engine = [{}]
    state = [{}]
    buttons = []

    def add(row, key, label, value="", secret=False, browse=False):
        ttk.Label(frame, text=label).grid(row=row, column=0, sticky="w", pady=3)
        fields[key] = tk.StringVar(value=value)
        ttk.Entry(frame, textvariable=fields[key], show="*" if secret else "").grid(row=row, column=1, sticky="ew", padx=5)
        if browse:
            def choose():
                p = filedialog.askopenfilename(parent=win)
                if p:
                    fields[key].set(p)
            ttk.Button(frame, text="…", command=choose).grid(row=row, column=2)

    if role == "freeipa":
        ttk.Label(frame, text=tr("Lokaler FreeIPA-Server (Podman / systemd)", "Local FreeIPA server (Podman / systemd)"),
                  font=("TkDefaultFont", 15, "bold")).grid(row=0, columnspan=3, sticky="w", pady=4)
        add(1, "host", "IPA FQDN", "ipa1.ipa.example.org")
        add(2, "domain", "IPA DNS / Realm", "ipa.example.org")
        add(3, "ad_domain", tr("AD-Domäne (falls vorhanden)", "AD domain (if applicable)"))
        add(4, "ip", tr("Vorhandene lokale IPv4-Adresse", "Existing local IPv4 address"))
        add(5, "image", "Image", IPA_IMAGE)
        add(6, "admin", tr("IPA-Admin-Kennwort", "IPA admin password"), secret=True)
        add(7, "dm", tr("Directory Manager-Kennwort", "Directory Manager password"), secret=True)
        add(8, "forwarder", tr("DNS-Forwarder (optional)", "DNS forwarder (optional)"))
        dns = tk.BooleanVar(value=True)
        ttk.Checkbutton(frame, text=tr("IPA DNS (keine Reverse-Zone automatisch)",
                                        "IPA DNS (no automatic reverse zone)"),
                        variable=dns).grid(row=9, columnspan=3, sticky="w")
        hint = tr("Eigene IP und passende vorwärts/rückwärts DNS-Einträge erforderlich. "
            "Hostzeit muss synchron sein. Kein Eingriff in Samba, PAM, SSSD, DNS oder Firewall. "
            "Podman aus Debian; keine Docker-Daemon-Änderung. Nur internes Netz.",
            "Dedicated IP and matching forward/reverse DNS required; host time must be synchronized. "
            "No changes to Samba, PAM, SSSD, DNS or firewall. Podman from Debian; no Docker daemon changes. "
            "Internal network only.")
        hintrow = 10
    elif role == "privacyidea":
        ttk.Label(frame, text="privacyIDEA " + PI_VERSION + " (Docker Compose)",
                  font=("TkDefaultFont", 15, "bold")).grid(row=0, columnspan=3, sticky="w", pady=4)
        add(1, "host", "privacyIDEA FQDN", "mfa.example.org")
        add(2, "ip", tr("Vorhandene lokale IPv4-Adresse", "Existing local IPv4 address"))
        add(3, "port", "HTTPS port", "443")
        add(4, "db_image", "MariaDB image", PI_DB_IMAGE)
        add(5, "proxy_image", "Caddy image", PI_PROXY_IMAGE)
        add(6, "admin_user", tr("Bootstrap-Administrator", "Bootstrap administrator"), "bootstrap-admin")
        add(7, "admin", tr("Bootstrap-Kennwort", "Bootstrap password"), secret=True)
        add(8, "cert", tr("TLS-Zertifikat (PEM inkl. Kette)", "TLS certificate (PEM/full chain)"), browse=True)
        add(9, "key", tr("TLS-Schlüssel (PEM)", "TLS private key (PEM)"), browse=True)
        add(10, "ca", tr("CA-Bündel (optional, z.B. LDAPS)", "CA bundle (optional, e.g. LDAPS)"), browse=True)
        hint = tr("Baut die festgelegte offizielle privacyIDEA-Version aus dem Quellcode (Internet, Zeit und Speicher erforderlich). "
                  "MariaDB ohne öffentlichen Datenbank-Port, TLS über Caddy. Eigenes DNS, IP, NTP und Zertifikat erforderlich. "
                  "LDAPS-Resolver und TOTP im Webportal einrichten; optionales CA-Bündel dort als /certs/ca.crt verwenden. "
                  "Datenbank und Schlüssel gemeinsam sichern.",
                  "Builds the pinned official privacyIDEA release from source (internet, time and space required). "
                  "MariaDB without public DB port, TLS via Caddy. Dedicated DNS, IP, NTP and certificate required. "
                  "Configure LDAPS resolver and TOTP in web console; optional CA bundle available as /certs/ca.crt. "
                  "Back up database and keys together.")
        hintrow = 11
    else:
        ttk.Label(frame, text=tr("Lokale Verbunddienste (Docker Compose)", "Local federation services (Docker Compose)"),
                  font=("TkDefaultFont", 15, "bold")).grid(row=0, columnspan=3, sticky="w", pady=4)
        add(1, "host", "Keycloak FQDN", "sso.example.org")
        add(2, "ip", tr("Vorhandene lokale IPv4-Adresse", "Existing local IPv4 address"))
        add(3, "port", "HTTPS port", "443")
        add(4, "image", "Keycloak image", KC_IMAGE)
        add(5, "pg_image", "PostgreSQL image", PG_IMAGE)
        add(6, "admin_user", tr("Bootstrap-Administrator", "Bootstrap administrator"), "bootstrap-admin")
        add(7, "admin", tr("Bootstrap-Kennwort", "Bootstrap password"), secret=True)
        add(8, "cert", tr("TLS-Zertifikat (PEM inkl. Kette)", "TLS certificate (PEM/full chain)"), browse=True)
        add(9, "key", tr("TLS-Schlüssel (PEM)", "TLS private key (PEM)"), browse=True)
        add(10, "ca", tr("CA-Bündel (optional, z.B. LDAPS)", "CA bundle (optional, e.g. LDAPS)"), browse=True)
        hint = tr("Produktionsmodus, PostgreSQL 17 ohne öffentlichen Datenbank-Port. Eigene IP/DNS und "
                  "gültiges Zertifikat erforderlich; der Assistent ändert keine Firewall. "
                  "Nach dem Start dauerhaften Administrator in Keycloak anlegen und Bootstrap-Daten entfernen.",
                  "Production mode, PostgreSQL 17 without a published DB port. Dedicated IP/DNS and trusted TLS "
                  "required; no firewall changes. Create permanent administrator in Keycloak and remove bootstrap data.")
        hintrow = 11
    ttk.Label(frame, text=hint, wraplength=780).grid(row=hintrow, columnspan=3, sticky="w", pady=8)
    bar = ttk.Frame(frame)
    bar.grid(row=hintrow+1, columnspan=3, sticky="ew")
    bar2 = ttk.Frame(frame)
    bar2.grid(row=hintrow+2, columnspan=3, sticky="ew")
    output = tk.Text(frame, height=13, wrap="word", state="disabled")
    output.grid(row=hintrow+3, columnspan=3, sticky="nsew", pady=8)
    frame.rowconfigure(hintrow+3, weight=1)

    def show(value):
        output.configure(state="normal")
        output.delete("1.0", "end")
        output.insert("1.0", value if isinstance(value, str) else json.dumps(value, indent=2, ensure_ascii=False))
        output.configure(state="disabled")

    def job(action, data=None, callback=None):
        if busy[0]:
            return
        busy[0] = True
        for b in buttons:
            b.configure(state="disabled")
        show(tr("Vorgang läuft. Bitte warten …", "Working. Please wait …"))
        def worker():
            try:
                result = privileged(role, action, data)
                win.after(0, finish, result, None, callback)
            except (OSError, DeployError) as e:
                win.after(0, finish, None, str(e), callback)
        threading.Thread(target=worker, daemon=True).start()

    def finish(result, error, callback):
        busy[0] = False
        for b in buttons:
            b.configure(state="normal")
        if error:
            show(error)
            messagebox.showerror("Identity setup", error, parent=win)
        elif callback:
            callback(result)
        else:
            show(result)

    def check_engine():
        def detected(res):
            engine[0] = res
            show(res)
            if res["packages"] and messagebox.askyesno("Container", tr(
                "Fehlende Pakete aus den konfigurierten APT-Quellen installieren? Paketinstallation kann Dienste starten.\n",
                "Install missing packages from configured APT sources? Package installation may start services.\n") + ", ".join(res["packages"]), parent=win):
                job("install-engine", {"packages":res["packages"]}, callback=detected_after)
            elif role in ("keycloak", "privacyidea") and res["installed"] and not res["running"]:
                ask_start()
        job("engine", callback=detected)

    def detected_after(res):
        engine[0] = res
        show(res)
        if role in ("keycloak", "privacyidea") and res["installed"] and not res["running"]:
            ask_start()

    def ask_start():
        if messagebox.askyesno("Docker", tr("Docker-Dienst starten und beim Booten aktivieren?",
                                             "Start Docker and enable at boot?"), parent=win):
            job("start-engine", callback=detected_after_start)

    def detected_after_start(res):
        engine[0] = res
        show(res)

    def read_status():
        def received(res):
            state[0] = res
            show(res)
        job("status", callback=received)

    def create():
        if not engine[0].get("running") or (role in ("keycloak", "privacyidea") and not engine[0].get("compose")):
            messagebox.showinfo("Container", tr("Zuerst Container-Laufzeit prüfen und bereitstellen.",
                                                "Check and prepare the container runtime first."), parent=win)
            check_engine()
            return
        data = {k: v.get() for k, v in fields.items()}
        if role == "freeipa":
            data["dns"] = dns.get()
        try:
            {"freeipa":ipa_config,"keycloak":keycloak_config,"privacyidea":privacyidea_config}[role](data)
        except (ValueError, KeyError) as exc:
            messagebox.showerror("Identity setup", str(exc), parent=win)
            return
        if not messagebox.askyesno("Identity setup", tr(
            "Neuen Identitätsserver anlegen, Images herunterladen und Dienste auf ausgewählter IP starten? "
            "DNS, NTP, Backup und Firewall geprüft? Keine bestehende Einrichtung wird überschrieben.",
            "Create a new identity server, pull the images and start services on the selected IP? "
            "DNS, NTP, backup and firewall verified? Existing deployment is not overwritten."), parent=win):
            return
        fields["admin"].set("")
        if "dm" in fields:
            fields["dm"].set("")
        def done(res):
            state[0] = res
            show(res)
        job("create", data, callback=done)

    def lifecycle(action):
        if messagebox.askyesno("Container", tr("Dienstzustand wirklich ändern? Laufende Anmeldungen können ausfallen.",
                                                 "Change service state? Active authentications may be interrupted."), parent=win):
            job(action, callback=lambda res: (state.__setitem__(0, res), show(res)))

    def save_ca():
        path = filedialog.asksaveasfilename(parent=win, initialfile="freeipa-ca.crt", defaultextension=".crt")
        if path:
            def saved(res):
                try:
                    Path(path).write_text(res["ca"])
                    show(tr("Öffentliches CA-Zertifikat gespeichert.", "Public CA certificate saved."))
                except OSError as exc:
                    messagebox.showerror("Identity setup", str(exc), parent=win)
            job("ca", callback=saved)

    def browser():
        if state[0].get("url"):
            webbrowser.open(state[0]["url"])
        else:
            read_status()

    def clear_bootstrap():
        if messagebox.askyesno(service, tr(
            "Dauerhaften Admin angelegt und Anmeldung geprüft? Bootstrap-Admin in der Webverwaltung löschen. "
            "Bootstrap-Daten aus der lokalen Einrichtung entfernen? Dieser Vorgang löscht KEIN Benutzerkonto.",
            "Permanent administrator created and login verified? Delete bootstrap admin in the web console. "
            "Remove bootstrap credentials from the local deployment? This does NOT delete any user account."),
            parent=win, default="no"):
            job("clear-bootstrap", callback=lambda res: (state.__setitem__(0,res),show(res)))

    for panel, label, callback in [
        (bar, tr("Laufzeit prüfen / installieren", "Check / install runtime"), check_engine),
        (bar, tr("Server einrichten", "Deploy server"), create),
        (bar, "Status", read_status),
        (bar2, tr("Starten", "Start"), lambda: lifecycle("start")),
        (bar2, tr("Stoppen", "Stop"), lambda: lifecycle("stop")),
        (bar2, tr("CA exportieren", "Export CA") if role=="freeipa" else tr("Bootstrap-Daten entfernen", "Remove bootstrap credentials"), save_ca if role=="freeipa" else clear_bootstrap),
        (bar2, tr("Webverwaltung öffnen", "Open web console"), browser),
    ]:
        b = ttk.Button(panel, text=label, command=callback)
        b.pack(side="left", padx=3, pady=3)
        buttons.append(b)
    def close():
        if not busy[0]:
            win.destroy()
    win.protocol("WM_DELETE_WINDOW", close)

    win.after(150, check_engine)
