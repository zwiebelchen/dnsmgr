#!/usr/bin/env python3
"""Independent desktop console for Keycloak federation services."""
import argparse
import locale
import sys
import time
import tkinter as tk
from tkinter import ttk, filedialog, messagebox
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import webbrowser

from kcapi import Keycloak, ApiError
from pimfa import (PrivacyIDEA, endpoint as pi_endpoint, domain_name, registry_profile,
                   pilot_startup_script, pilot_msi_sha256, PROVIDER_DOWNLOAD, PROVIDER_DOCS)
try:
    from deployui import open_deploy
except ModuleNotFoundError:
    sys.path.append(str(Path(__file__).resolve().parent.parent / "common" / "identitydeploy"))
    from deployui import open_deploy


class Console(tk.Tk):
    def __init__(self, de=True):
        super().__init__()
        self.title("Verbunddienste / Federation · Keycloak")
        self.geometry("900x660")
        self.minsize(680, 560)
        self.de = de
        self.api = None
        self.realm = None
        self.executor = ThreadPoolExecutor(max_workers=1)
        self.busy = False
        self.actions = []
        self.remote_actions = []
        self.protocol("WM_DELETE_WINDOW", self.quit_console)

        base = ttk.Frame(self, padding=16)
        base.pack(fill="both", expand=True)
        ttk.Label(base, text="Keycloak · Verbunddienste", font=("TkDefaultFont", 18, "bold")).pack(anchor="w")
        setup = ttk.Frame(base)
        setup.pack(fill="x")
        self.button(setup, "Keycloak lokal einrichten / Deploy", lambda:open_deploy(self,"keycloak",self.de), remote=False)
        conn = ttk.LabelFrame(base, text="HTTPS-Verbindung / Connection", padding=8)
        conn.pack(fill="x", pady=8)
        conn.columnconfigure(1, weight=1)
        conn.columnconfigure(3, weight=1)
        self.url = self.entry(conn, 0, "Server URL", "https://", 0)
        self.auth = self.entry(conn, 1, "Auth realm", "master", 0)
        self.client = self.entry(conn, 1, "Service client ID", "", 2)
        self.ca = self.entry(conn, 2, "CA-Datei (optional)", "", 0)
        self.secret = self.entry(conn, 2, "Client secret", "", 2, secret=True)
        self.target = self.entry(conn, 3, "Ziel-Realm / Target realm", "", 0)
        bar = ttk.Frame(conn)
        bar.grid(row=4, column=0, columnspan=4, sticky="ew", pady=(8, 0))
        self.button(bar, "CA-Datei …", lambda: self.choose(self.ca), remote=False)
        self.button(bar, "Verbinden / Connect", self.connect, remote=False)
        self.button(bar, "Trennen / Disconnect", self.disconnect)
        self.button(bar, "Realm anlegen / Create", self.create_realm, remote=False)
        self.button(bar, "Aktualisieren / Refresh", self.refresh)

        tabs = ttk.Notebook(base)
        tabs.pack(fill="both", expand=True)
        ldap = ttk.Frame(tabs, padding=8)
        apps = ttk.Frame(tabs, padding=8)
        tabs.add(ldap, text="Active Directory / LDAP")
        tabs.add(apps, text="Anwendungen / Applications")
        mfa = ttk.Frame(tabs, padding=8)
        tabs.add(mfa, text="MFA / Zweifaktor")
        self.providers = self.table(ldap, ("name",), ("LDAP provider",), (400,))
        b = ttk.Frame(ldap)
        b.pack(fill="x", pady=6)
        self.button(b, "AD anbinden / Connect AD", self.add_ad)
        self.button(b, "Gruppenmapper / Group mapper", self.group)
        self.button(b, "Benutzer synchronisieren / Sync", self.sync)
        ttk.Label(ldap, text="LDAPS · READ_ONLY · keine AD-Schreibzugriffe / no AD writes").pack(anchor="w")

        self.clients = self.table(apps, ("name", "protocol", "enabled", "managed"),
                                  ("Client ID / Entity ID", "Protocol", "Enabled", "Managed"),
                                  (330, 130, 75, 75))
        b = ttk.Frame(apps)
        b.pack(fill="x", pady=6)
        self.button(b, "+ OIDC", self.add_oidc)
        self.button(b, "+ SAML", self.add_saml)
        self.button(b, "Aktivieren / Enable", lambda: self.enable(True))
        self.button(b, "Deaktivieren / Disable", lambda: self.enable(False))
        self.button(b, "Client secret", self.show_secret)
        b = ttk.Frame(apps)
        b.pack(fill="x")
        self.button(b, "Discovery / SAML metadata", self.discovery)
        self.button(b, "Keycloak Admin", self.open_admin)
        ttk.Label(mfa, text="MFA pro Anwendung / Per-application MFA (nur verwaltete Testclients / managed pilot clients only)",
                  wraplength=780).pack(anchor="w", pady=(0, 5))
        self.mfa_clients = self.table(mfa, ("name", "protocol", "enabled", "policy"),
                                      ("Client ID / Entity ID", "Protocol", "Enabled", "MFA marker"), (270, 110, 75, 120))
        b = ttk.Frame(mfa); b.pack(fill="x", pady=6)
        self.button(b, "TOTP", lambda: self.configure_mfa("totp"))
        self.button(b, "WebAuthn", lambda: self.configure_mfa("webauthn"))
        self.button(b, "TOTP oder/or WebAuthn", lambda: self.configure_mfa("either"))
        self.button(b, "Policy prüfen / Verify", self.verify_mfa)
        b = ttk.Frame(mfa); b.pack(fill="x", pady=4)
        self.button(b, "Benutzer-Token / User credentials", self.user_mfa)
        self.button(b, "Anmeldefaktoren / Account console", self.open_account)
        ttk.Label(mfa, text="Client zuerst deaktivieren. MFA erzwingt registrierte Faktoren im Browser; "
                  "Enrollment und Wiederherstellung separat absichern. / Disable client first. "
                  "Secure enrollment and recovery separately.", wraplength=780).pack(anchor="w")
        windows = ttk.Frame(tabs, padding=8)
        tabs.add(windows, text="Windows-Anmeldung / Logon")
        windows.columnconfigure(1, weight=1)
        ttk.Label(windows, text="Native Windows-Anmeldung · privacyIDEA / Credential Provider 3.8",
                  font=("TkDefaultFont", 12, "bold")).grid(row=0, columnspan=3, sticky="w")
        ttk.Label(windows, text="FreeIPA-OTP gilt nicht automatisch für Samba-AD-Anmeldungen. "
                  "Dieser Pilot prüft den separaten TOTP-Dienst. Windows prüft weiter das AD-Kennwort. "
                  "Kein Smartcard-Zwang und keine Änderung der Domäne.",
                  wraplength=760).grid(row=1, columnspan=3, sticky="w", pady=6)
        self.pi_url = self.entry(windows, 2, "privacyIDEA HTTPS URL", "https://")
        self.pi_realm = self.entry(windows, 3, "Pilot-Realm", "")
        self.pi_domain = self.entry(windows, 4, "AD-NetBIOS-Domäne", "")
        self.pi_ca = self.entry(windows, 5, "Vertrauenswürdige CA (optional)", "")
        ttk.Button(windows, text="…", command=lambda: self.choose(self.pi_ca)).grid(row=5, column=2)
        b = ttk.Frame(windows)
        b.grid(row=6, columnspan=3, sticky="w", pady=6)
        self.button(b, "privacyIDEA lokal einrichten / Deploy", lambda:open_deploy(self,"privacyidea",self.de), remote=False)
        self.button(b, "privacyIDEA-Verwaltung", self.pi_admin, remote=False)
        self.button(b, "Provider / Download", lambda: webbrowser.open(PROVIDER_DOWNLOAD), remote=False)
        self.button(b, "Provider-Dokumentation", lambda: webbrowser.open(PROVIDER_DOCS), remote=False)
        self.pi_verified = None
        self.pi_status = tk.StringVar(value="Nicht geprüft / Not verified")
        ttk.Label(windows, text="1. Separaten AD-Realm mit LDAPS und TOTP einrichten; otppin=none nur im "
                  "isolierten Pilot-Realm; kein Pass-on-no-token/user. 2. Drei Testidentitäten prüfen. "
                  "3. Provider auf genau einem isolierten Client installieren und Pilot-Profil anwenden.",
                  wraplength=760).grid(row=7, columnspan=3, sticky="w", pady=6)
        b = ttk.Frame(windows)
        b.grid(row=8, columnspan=3, sticky="w")
        self.button(b, "TOTP-Pilot prüfen / Test", self.pi_test, remote=False)
        self.button(b, "Pilot-Profil (.reg)", lambda: self.pi_export("pilot"), remote=False)
        self.button(b, "Erzwingung (.reg)", lambda: self.pi_export("enforce"), remote=False)
        self.button(b, "Recovery (.reg)", lambda: self.pi_export("recovery"), remote=False)
        self.button(b, "GPO-MSI-Pilot (.cmd)", self.pi_gpo, remote=False)
        ttk.Label(windows, textvariable=self.pi_status, wraplength=760).grid(row=9, columnspan=3, sticky="w", pady=8)
        ttk.Label(windows, text="API-Test ist kein Nachweis der Windows-Anmeldung. Erst am Pilot-PC lokalen Logon, "
                  "Sperren, RDP/NLA, falsches AD-Kennwort, fehlendes OTP, Ausfall und Recovery prüfen. "
                  "GPO-MSI-Pilot: optionaler Provider, nur Test-PC, separate Test-OU. "
                  "Andere Kerberos-/NTLM-/SMB-Pfade bleiben ungeschützt.",
                  wraplength=760).grid(row=10, columnspan=3, sticky="w")
        self.status = tk.StringVar(value="Nicht verbunden / Not connected")
        ttk.Label(base, textvariable=self.status, wraplength=800).pack(fill="x", pady=(8, 0))
        self.set_actions()

    @staticmethod
    def entry(parent, row, label, value="", col=0, secret=False):
        ttk.Label(parent, text=label).grid(row=row, column=col, sticky="w", padx=4, pady=3)
        v = tk.StringVar(value=value)
        ttk.Entry(parent, textvariable=v, show="*" if secret else "").grid(
            row=row, column=col + 1, sticky="ew", padx=4, pady=3)
        return v

    def button(self, parent, title, action, remote=True):
        b = ttk.Button(parent, text=title, command=action)
        b.pack(side="left", padx=2, pady=2)
        self.actions.append(b)
        if remote:
            self.remote_actions.append(b)

    @staticmethod
    def table(parent, columns, headings, widths):
        f = ttk.Frame(parent)
        f.pack(fill="both", expand=True)
        tree = ttk.Treeview(f, columns=columns, show="headings", selectmode="browse")
        for key, label, width in zip(columns, headings, widths):
            tree.heading(key, text=label)
            tree.column(key, width=width, minwidth=55)
        sb = ttk.Scrollbar(f, orient="vertical", command=tree.yview)
        tree.configure(yscrollcommand=sb.set)
        tree.pack(side="left", fill="both", expand=True)
        sb.pack(side="right", fill="y")
        return tree

    def set_actions(self):
        for button in self.actions:
            button.configure(state="disabled" if self.busy or
                             (button in self.remote_actions and not self.api) else "normal")

    def choose(self, var):
        path = filedialog.askopenfilename(parent=self, filetypes=[("PEM / certificates", "*.pem *.crt *.cer"), ("All", "*")])
        if path:
            var.set(path)

    def form(self, title, fields):
        win = tk.Toplevel(self)
        win.title(title)
        win.transient(self)
        win.grab_set()
        f = ttk.Frame(win, padding=16)
        f.pack(fill="both", expand=True)
        f.columnconfigure(1, weight=1)
        values = {}
        for row, (key, label, initial, mode) in enumerate(fields):
            if mode == "check":
                var = tk.BooleanVar(value=initial)
                ttk.Checkbutton(f, text=label, variable=var).grid(row=row, columnspan=2, sticky="w")
            else:
                var = self.entry(f, row, label, initial, secret=mode == "secret")
                if mode == "file":
                    ttk.Button(f, text="…", command=lambda v=var: self.choose(v)).grid(row=row, column=2)
                elif mode == "msi":
                    def choose_msi(v=var):
                        path = filedialog.askopenfilename(parent=win,filetypes=[("Windows Installer","*.msi")])
                        if path:
                            v.set(path)
                    ttk.Button(f,text="…",command=choose_msi).grid(row=row,column=2)
            values[key] = var
        result = []
        def accept():
            result.append({k: v.get() for k, v in values.items()})
            win.destroy()
        ttk.Button(f, text="OK", command=accept).grid(row=len(fields), column=0, pady=10)
        ttk.Button(f, text="Abbrechen / Cancel", command=win.destroy).grid(row=len(fields), column=1, pady=10)
        win.minsize(570, 100)
        self.wait_window(win)
        return result[0] if result else None

    def run(self, fn, done=None, message="Vorgang läuft / Working …"):
        if self.busy:
            return
        self.busy = True
        self.status.set(message)
        self.set_actions()
        future = self.executor.submit(fn)
        def poll():
            if not future.done():
                self.after(100, poll)
                return
            self.busy = False
            self.set_actions()
            try:
                result = future.result()
                self.status.set("OK")
                if done:
                    done(result)
            except ApiError as e:
                self.status.set("Fehler / Error")
                messagebox.showerror("Verbunddienste / Federation", str(e), parent=self)
            except Exception:
                self.status.set("Fehler / Error")
                messagebox.showerror("Keycloak", "Unerwartete Antwort / Unexpected error", parent=self)
        self.after(100, poll)

    def pi_settings(self):
        return (pi_endpoint(self.pi_url.get())[0], self.pi_realm.get().strip(),
                domain_name(self.pi_domain.get().strip()), self.pi_ca.get().strip())

    def pi_admin(self):
        try:
            webbrowser.open(pi_endpoint(self.pi_url.get())[0])
        except ApiError as e:
            messagebox.showerror("privacyIDEA", str(e), parent=self)

    def pi_test(self):
        self.pi_verified = None
        self.pi_status.set("Nicht geprüft / Not verified")
        try:
            settings = self.pi_settings()
            api = PrivacyIDEA(settings[0], settings[1], settings[3])
        except ApiError as e:
            messagebox.showerror("privacyIDEA", str(e), parent=self)
            return
        values = self.form("privacyIDEA · Pilot (nur Testkonten / test accounts only)", [
            ("enrolled", "AD-Testkonto mit TOTP", "", ""),
            ("unenrolled", "AD-Testkonto ohne Token", "", ""),
            ("unknown", "Nicht existierendes Konto", "", ""),
            ("otp", "Frischer TOTP-Code / fresh code", "", "secret"),
            ("agree", "Test kann Fehlversuche zählen; keine Produktivkonten.", False, "check")])
        if not values or not values["agree"]:
            return
        def job():
            try:
                return api.pilot(values["enrolled"], values["unenrolled"], values["unknown"], values["otp"])
            finally:
                values["otp"] = ""
        def done(result):
            self.pi_verified = (settings, time.monotonic())
            self.pi_status.set("API-Pilot bestanden; Windows-Test noch offen. / API pilot passed; Windows test pending.")
            messagebox.showinfo("privacyIDEA", "\n".join(result), parent=self)
        self.run(job, done, "privacyIDEA TOTP-Pilot läuft / Running …")

    def pi_export(self, mode):
        try:
            settings = self.pi_settings() if mode != "recovery" else ("","","","")
            if mode != "recovery" and (not self.pi_verified or self.pi_verified[0] != settings
                                       or time.monotonic() - self.pi_verified[1] > 900):
                raise ApiError("First pass a fresh API pilot (15 min) for these exact connection settings")
            attested = False
            if mode == "enforce":
                attested = messagebox.askyesno("Windows MFA – nur ein Pilot-PC",
                    "Nur nach vollständig geprüftem Pilot-Logon, falschem/fehlendem Faktor, "
                    "RDP/NLA, Ausfalltest und getestetem Offline-Recovery. "
                    "Der Filter kann sonst alle Benutzer aussperren. "
                    "Kein DC und keine Gruppenrichtlinie. Fortfahren?", parent=self, default="no")
                if not attested:
                    return
            data = registry_profile(settings[0], settings[1], settings[2], mode, attested=attested)
        except ApiError as e:
            messagebox.showerror("privacyIDEA", str(e), parent=self)
            return
        path = filedialog.asksaveasfilename(parent=self, defaultextension=".reg",
                  initialfile=f"privacyidea-{mode}.reg", filetypes=[("Windows Registry", "*.reg")])
        if path:
            try:
                Path(path).write_bytes(data.encode("utf-16"))
                messagebox.showinfo("privacyIDEA",
                    "Datei gespeichert. Keine Windows-Konfiguration wurde geändert. "
                    "Nur am isolierten Pilot-PC mit installiertem Credential Provider anwenden.", parent=self)
            except OSError:
                messagebox.showerror("privacyIDEA", "Datei konnte nicht geschrieben werden.", parent=self)

    def pi_gpo(self):
        try:
            settings = self.pi_settings()
            if (not self.pi_verified or self.pi_verified[0] != settings
                    or time.monotonic() - self.pi_verified[1] > 900):
                raise ApiError("First pass a fresh API pilot (15 min) for these exact connection settings")
        except ApiError as exc:
            messagebox.showerror("privacyIDEA",str(exc),parent=self)
            return
        values = self.form("privacyIDEA – Optionaler GPO-MSI-Pilot / Optional pilot", [
            ("computer","Genau ein Test-PC / computer name","",""),
            ("domain","AD-DNS-Domäne / AD DNS domain","",""),
            ("msi","Freigegebene 3.8 x64 MSI (lokal / local)","","msi"),
            ("unc","MSI auf Lesefreigabe / read-only UNC",r"\\server\software\privacyidea.msi",""),
            ("signer","Authenticode-Zertifikat: Thumbprint (40 hex)","",""),
            ("agree","Original-MSI, Lizenz und Herausgeber geprüft / MSI, license and signer verified",False,"check"),
            ("recovery","Isolierter Windows-10/11-Test-PC, CA vertraut, Offline-Recovery geprüft",False,"check")])
        if not values or not values["agree"] or not values["recovery"]:
            return
        def job():
            digest = pilot_msi_sha256(values["msi"])
            script = pilot_startup_script(settings[0],settings[1],settings[2],
                    computer=values["computer"].strip(),dns_domain=values["domain"].strip(),
                    unc=values["unc"].strip(),sha256=digest,signer=values["signer"].strip())
            return digest,script
        def done(result):
            digest,script = result
            if not messagebox.askyesno("privacyIDEA – GPO",
                "Nur optionalen Provider für " + values["computer"] + "." + values["domain"] +
                " bereitstellen?\nSHA-256: " + digest + "\n\n"
                "Das exportierte Startskript ändert keine GPO. In gpmc ein neues, zunächst "
                "unverknüpftes GPO anlegen, Computer → Starten → Hinzufügen → Durchsuchen; "
                "nur mit isolierter Test-OU verknüpfen. Kein Erzwingungsprofil per GPO.",
                parent=self, default="no"):
                return
            path = filedialog.asksaveasfilename(parent=self,defaultextension=".cmd",
                    initialfile="privacyidea-pilot-"+values["computer"].lower()+".cmd",
                    filetypes=[("Windows startup script","*.cmd")])
            if path:
                try:
                    Path(path).write_bytes(script.encode("ascii"))
                    messagebox.showinfo("privacyIDEA",
                        "Startskript gespeichert. GPO-Import und gezielte Verknüpfung in gpmc. "
                        "Provider bleibt optional (Filter aus); echte Anmeldung testen.",parent=self)
                except OSError:
                    messagebox.showerror("privacyIDEA","Datei konnte nicht geschrieben werden.",parent=self)
        self.run(job,done,"MSI-Prüfsumme / MSI fingerprint …")

    def connection(self):
        return (self.url.get(), self.auth.get(), self.client.get(), self.secret.get(), self.ca.get())

    @staticmethod
    def load(api, realm):
        state = api.realm(realm)
        return state, api.ldap_providers(realm), api.clients(realm)

    def connect(self, create=False):
        params, realm = self.connection(), self.target.get().strip()
        if self.api and not self.disconnect():
            return
        self.secret.set("")
        def job():
            api = Keycloak(*params)
            try:
                if create:
                    api.create_realm(realm)
                return api, self.load(api, realm)
            except Exception:
                api.close()
                raise
        def success(result):
            self.api, data = result
            self.realm = realm
            self.populate(data)
            self.set_actions()
        self.run(job, success)

    def create_realm(self):
        realm = self.target.get().strip()
        if not messagebox.askyesno("Keycloak", "Neuen Realm anlegen? / Create a new realm?", parent=self):
            return
        if self.api:
            # Existing session's auth realm may have create-realm permission.
            api = self.api
            def job():
                api.create_realm(realm)
                return self.load(api, realm)
            def success(data):
                self.realm = realm
                self.populate(data)
            self.run(job, success)
        else:
            self.connect(create=True)

    def disconnect(self):
        if self.busy:
            return False
        if self.api:
            self.api.close()
        self.api, self.realm = None, None
        self.secret.set("")
        for tree in (self.clients, self.providers, self.mfa_clients):
            tree.delete(*tree.get_children())
        self.status.set("Nicht verbunden / Not connected")
        self.set_actions()
        return True

    def populate(self, data):
        state, providers, clients = data
        for tree in (self.clients, self.providers, self.mfa_clients):
            tree.delete(*tree.get_children())
        for p in providers:
            self.providers.insert("", "end", iid=p["id"], values=(p["name"],))
        for c in clients:
            self.clients.insert("", "end", iid=c["id"], values=(
                c["name"], c["protocol"], "yes" if c["enabled"] else "no", "yes" if c["managed"] else "no"))
            if c["managed"]:
                self.mfa_clients.insert("", "end", iid=c["id"], values=(c["name"], c["protocol"],
                    "yes" if c["enabled"] else "no", c.get("mfa") or "–"))
        self.status.set("Realm: " + self.realm + (" · enabled" if state["enabled"] else " · disabled"))

    def refresh(self):
        # The typed target field does not silently change the realm of mutations.
        self.run(lambda: self.load(self.api, self.realm), self.populate)

    def mutate(self, fn):
        def job():
            fn()
            return self.load(self.api, self.realm)
        self.run(job, self.populate)

    def selected(self, tree):
        selected = tree.selection()
        if not selected:
            messagebox.showinfo("Keycloak", "Eintrag auswählen / Select an entry", parent=self)
            return None
        return selected[0]

    def add_ad(self):
        p = self.form("Active Directory · LDAPS", [
            ("name", "Provider name", "Active Directory", ""), ("url", "LDAPS URL", "ldaps://", ""),
            ("bind_dn", "Bind DN", "", ""), ("password", "Bind password", "", "secret"),
            ("users_dn", "Users DN", "", "")])
        if p:
            self.mutate(lambda: self.api.add_ad(self.realm, **p))

    def group(self):
        provider = self.selected(self.providers)
        if provider:
            p = self.form("LDAP group mapper", [("name", "Mapper name", "AD groups", ""),
                                               ("groups_dn", "Groups DN", "", "")])
            if p:
                self.mutate(lambda: self.api.add_group_mapper(self.realm, provider, **p))

    def sync(self):
        provider = self.selected(self.providers)
        if not provider:
            return
        p = self.form("Benutzersynchronisation / User sync", [
            ("changed", "Nur Änderungen / Changed users only", False, "check")])
        if p and messagebox.askyesno("Keycloak", "AD-Benutzer in Keycloak importieren? / Import AD users?", parent=self):
            self.run(lambda: self.api.sync_users(self.realm, provider, **p),
                     lambda result: messagebox.showinfo("Sync", ", ".join(f"{k}: {v}" for k, v in result.items())
                                                        or "No counts returned", parent=self))

    def add_oidc(self):
        p = self.form("OpenID Connect · PKCE S256", [
            ("client_id", "Client ID", "", ""), ("redirect", "HTTPS redirect URI", "https://", ""),
            ("public", "Public client (SPA)", False, "check")])
        if p:
            self.mutate(lambda: self.api.add_oidc(self.realm, **p))

    def add_saml(self):
        p = self.form("SAML 2.0 · Signed", [
            ("entity_id", "SP entity ID", "", ""), ("acs", "HTTPS ACS URL", "https://", ""),
            ("cert", "SP public PEM certificate", "", "file")])
        if p:
            def job():
                try:
                    with Path(p["cert"]).open("rb") as f:
                        pem = f.read(65537).decode("ascii")
                    if len(pem) > 65536:
                        raise ValueError()
                except (OSError, UnicodeError, ValueError):
                    raise ApiError("Cannot read public PEM certificate") from None
                self.api.add_saml(self.realm, p["entity_id"], p["acs"], pem)
            self.mutate(job)

    def enable(self, enabled):
        client = self.selected(self.clients)
        if client and messagebox.askyesno("Keycloak", ("Enable" if enabled else "Disable") +
                                          " selected client in realm " + self.realm + "?", parent=self):
            self.mutate(lambda: self.api.set_enabled(self.realm, client, enabled))

    def configure_mfa(self, mode):
        client = self.selected(self.mfa_clients)
        if not client:
            return
        selected = self.mfa_clients.item(client, "values")
        if selected[2] != "no":
            messagebox.showwarning("MFA", "Client zuerst deaktivieren / Disable client first", parent=self)
            return
        p = self.form("MFA · " + mode, [
            ("name", "Client ID genau bestätigen / Type exact client ID", "", ""),
            ("enrolled", "Testfaktoren sicher registriert / Pilot factors securely enrolled", False, "check"),
            ("recovery", "Separater Admin und Recovery geprüft / Independent admin and recovery tested", False, "check"),
            ("bypass", "Alternative Zugriffe und Enrollment abgesichert / Enrollment and bypasses reviewed", False, "check"),
        ])
        if not p or p["name"] != selected[0] or not all(p[k] for k in ("enrolled", "recovery", "bypass")):
            return
        if messagebox.askyesno("MFA", "Nur diesen deaktivierten Client binden? / Bind only this disabled client?\n"
                                     + selected[0] + " · " + self.realm, parent=self):
            self.mutate(lambda: self.api.configure_mfa(self.realm, client, mode, attested=True))

    def verify_mfa(self):
        client = self.selected(self.mfa_clients)
        if client:
            self.run(lambda: self.api.mfa_status(self.realm, client),
                     lambda result: messagebox.showinfo("MFA",
                        "Policy: " + result["policy"] + "\nEnabled: " + str(result["enabled"]) +
                        "\nKonfigurationsprüfung, kein Login-Test / Configuration check, not a login test.", parent=self))

    def user_mfa(self):
        p = self.form("MFA credentials", [("username", "Benutzername / Username", "", "")])
        if p:
            self.run(lambda: self.api.mfa_credentials(self.realm, p["username"]),
                     lambda r: messagebox.showinfo("MFA",
                         r["username"] + "\nOTP: " + str(r["otp"]) + "\nWebAuthn: " + str(r["webauthn"]) +
                         "\nEnabled: " + str(r["enabled"]), parent=self))

    def open_account(self):
        from kcapi import segment
        webbrowser.open(self.api.base + "/realms/" + segment(self.realm) + "/account/")

    def show_secret(self):
        client = self.selected(self.clients)
        if client and messagebox.askyesno("Keycloak", "Client secret anzeigen? / Reveal client secret?", parent=self):
            def reveal(value):
                # No clipboard, output or disk storage; close to discard.
                win = tk.Toplevel(self)
                win.title("Client secret")
                win.transient(self)
                win.grab_set()
                ttk.Label(win, text="Nur für die Anwendung / For the application only", padding=10).pack()
                entry = ttk.Entry(win, width=65)
                entry.insert(0, value)
                entry.configure(state="readonly")
                entry.pack(padx=10)
                ttk.Button(win, text="Schließen / Close", command=win.destroy).pack(pady=10)
                self.wait_window(win)
            self.run(lambda: self.api.client_secret(self.realm, client), reveal)

    def discovery(self):
        oidc, saml = self.api.discovery(self.realm)
        self.form("Discovery / Metadata (copy URL)", [("oidc", "OIDC discovery", oidc, ""),
                                                       ("saml", "SAML descriptor", saml, "")])

    def open_admin(self):
        webbrowser.open(self.api.base + "/admin/")

    def quit_console(self):
        if not self.busy:
            self.disconnect()
            self.executor.shutdown(wait=False)
            self.destroy()


if __name__ == "__main__":
    parser=argparse.ArgumentParser()
    parser.add_argument("--setup",action="store_true")
    parser.add_argument("--lang",choices=("de","en"),default="de" if (locale.getlocale()[0] or "").startswith("de") else "en")
    args=parser.parse_args()
    console=Console(args.lang=="de")
    if args.setup: console.after(100,lambda:open_deploy(console,"keycloak",console.de))
    console.mainloop()
