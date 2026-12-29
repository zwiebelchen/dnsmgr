#!/usr/bin/env python3
"""Independent desktop console for Keycloak federation services."""
import tkinter as tk
from tkinter import ttk, filedialog, messagebox
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import webbrowser

from kcapi import Keycloak, ApiError


class Console(tk.Tk):
    def __init__(self):
        super().__init__()
        self.title("Verbunddienste / Federation · Keycloak")
        self.geometry("900x660")
        self.minsize(680, 560)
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
                messagebox.showerror("Keycloak", str(e), parent=self)
            except Exception:
                self.status.set("Fehler / Error")
                messagebox.showerror("Keycloak", "Unerwartete Antwort / Unexpected error", parent=self)
        self.after(100, poll)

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
        for tree in (self.clients, self.providers):
            tree.delete(*tree.get_children())
        self.status.set("Nicht verbunden / Not connected")
        self.set_actions()
        return True

    def populate(self, data):
        state, providers, clients = data
        for tree in (self.clients, self.providers):
            tree.delete(*tree.get_children())
        for p in providers:
            self.providers.insert("", "end", iid=p["id"], values=(p["name"],))
        for c in clients:
            self.clients.insert("", "end", iid=c["id"], values=(
                c["name"], c["protocol"], "yes" if c["enabled"] else "no", "yes" if c["managed"] else "no"))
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
    Console().mainloop()
