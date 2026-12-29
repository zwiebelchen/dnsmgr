#!/usr/bin/env python3
"""Remote Desktop Gateway manager; deploy only after explicit confirmation."""
import argparse
import os
from pathlib import Path
import subprocess
import threading
import tkinter as tk
from tkinter import filedialog, messagebox, simpledialog, ttk

from core import build_compose, build_config, compose_command, write_bundle
from broker import configure, get_deployment


class Manager:
    def __init__(self, root, lang):
        self.root, self.de = root, lang == "de"
        self.fields = {}
        root.title("RD-Gateway · ice2k")
        root.geometry("850x790")
        frame = ttk.Frame(root, padding=16)
        frame.pack(fill="both", expand=True)
        self.frame = frame
        frame.columnconfigure(1, weight=1)
        ttk.Label(frame, text=self.tr("Remotedesktop-Gateway", "Remote Desktop Gateway"),
                  font=("TkDefaultFont", 16, "bold")).grid(row=0, columnspan=3, sticky="w")
        self.add(1, "name", self.tr("Öffentlicher DNS-Name", "Public DNS name"), "gateway.example.org")
        self.add(2, "port", "HTTPS-Port", "443")
        self.add(3, "bind", self.tr("Lokale IPv4-Adresse", "Local IPv4 address"), "127.0.0.1")
        ttk.Label(frame, text=self.tr("Sitzungshosts (DNS:Port, je Zeile)", "Session hosts (DNS:port, one per line)")).grid(row=4, column=0, sticky="nw")
        self.hosts = tk.Text(frame, height=4, width=40)
        self.hosts.grid(row=4, column=1, columnspan=2, sticky="ew", pady=4)
        self.hosts.insert("1.0", "rdp.example.org:3389")
        self.add(5, "issuer", "OIDC Issuer URL", "https://idp.example.org/realms/example")
        self.add(6, "client", "OIDC Client ID", "rdpgw")
        self.add(7, "secret", "OIDC Client Secret", "", secret=True)
        self.add(8, "alias", self.tr("RemoteApp-Alias (optional)", "RemoteApp alias (optional)"), "")
        self.add(9, "cert", self.tr("TLS-Zertifikat (PEM)", "TLS certificate (PEM)"), "", browse=True)
        self.add(10, "key", self.tr("TLS-Schlüssel (PEM)", "TLS private key (PEM)"), "", browse=True)
        self.add(11, "directory", self.tr("Neuer / vorhandener Ordner", "New / existing directory"),
                 str(Path.home() / "rdgateway"))
        ttk.Button(frame, text=self.tr("Öffnen", "Open"), command=self.choose_directory).grid(row=11, column=2)
        self.farm = tk.BooleanVar(value=False)
        ttk.Checkbutton(frame, text=self.tr("Farm / Connection Broker (signierte Zielauswahl)", "Farm / Connection Broker (signed host selection)"), variable=self.farm).grid(row=12, columnspan=3, sticky="w")
        ttk.Label(frame, text=self.tr(
            "Keycloak: nur berechtigte Benutzer; MFA im Browser-Flow erzwingen.\n"
            "Separater HTTPS-Listener; keine Änderung an Apache, PAM oder Firewall.\n"
            "Sitzungshost-Zertifikate müssen auf den Clients vertrauenswürdig sein.",
            "Keycloak: admit authorised users only; enforce MFA in the browser flow.\n"
            "Separate HTTPS listener; Apache, PAM and firewall are not modified.\n"
            "Session host certificates must be trusted by clients."
        ), wraplength=680, justify="left").grid(row=13, columnspan=3, sticky="w", pady=8)
        controls = ttk.Frame(frame)
        controls.grid(row=14, columnspan=3, sticky="ew", pady=6)
        self.buttons = []
        for label, fn in [
            (self.tr("Konfiguration erstellen", "Create configuration"), self.create),
            (self.tr("Starten", "Start"), lambda: self.run("start")),
            (self.tr("Stoppen", "Stop"), lambda: self.run("stop")),
            ("Status", lambda: self.run("status")),
            (self.tr("Protokoll", "Log"), lambda: self.run("logs")),
            ("Connection Broker…", self.broker_dialog),
        ]:
            b = ttk.Button(controls, text=label, command=fn)
            b.pack(side="left", padx=3)
            self.buttons.append(b)
        self.output = tk.Text(frame, height=10, wrap="word", state="disabled")
        self.output.grid(row=15, columnspan=3, sticky="nsew")
        frame.rowconfigure(15, weight=1)

    def tr(self, de, en):
        return de if self.de else en

    def add(self, row, field, label, default, secret=False, browse=False):
        ttk.Label(self.frame, text=label).grid(row=row, column=0, sticky="w", padx=(0, 10))
        self.fields[field] = tk.StringVar(value=default)
        ttk.Entry(self.frame, textvariable=self.fields[field], show="*" if secret else "").grid(
            row=row, column=1, sticky="ew", pady=3)
        if browse:
            ttk.Button(self.frame, text="…", command=lambda: self.choose_file(field)).grid(row=row, column=2)

    def choose_file(self, field):
        path = filedialog.askopenfilename()
        if path:
            self.fields[field].set(path)

    def choose_directory(self):
        path = filedialog.askdirectory()
        if path:
            self.fields["directory"].set(path)

    def show(self, text):
        self.output.configure(state="normal")
        self.output.delete("1.0", "end")
        self.output.insert("1.0", text)
        self.output.configure(state="disabled")

    def get(self, name):
        return self.fields[name].get()

    def create(self):
        try:
            config, defaults = build_config(self.get("name"), self.get("port"),
                self.hosts.get("1.0", "end").splitlines(), self.get("issuer"),
                self.get("client"), self.get("secret"), self.get("alias"), signed=self.farm.get())
            compose = build_compose(self.get("bind"), self.get("port"), os.getuid(), os.getgid())
            path = write_bundle(self.get("directory"), config, defaults, compose,
                                self.get("cert"), self.get("key"))
            self.fields["secret"].set("")
            address = config["Server"]["GatewayAddress"]
            self.show(f"{path}\nOIDC Redirect URI: https://{address}/callback\n" +
                      (self.tr("Farm-Modus: Connection Broker konfigurieren.\n", "Farm mode: configure the Connection Broker.\n") if self.farm.get() else f"Portal: https://{address}/\n") +
                      self.tr("Noch nicht gestartet. Erst Keycloak, DNS und Firewall prüfen.",
                              "Not started. Check Keycloak, DNS and firewall first."))
        except (ValueError, OSError, subprocess.SubprocessError) as exc:
            messagebox.showerror("RD-Gateway", str(exc))

    def run(self, action):
        if action in ("start", "stop") and not messagebox.askyesno("RD-Gateway",
            self.tr("Dienst im gewählten Ordner wirklich starten/stoppen? Aktive Sitzungen können getrennt werden.",
                    "Start/stop the service in the selected directory? Active sessions may disconnect.")):
            return
        try:
            cmd = compose_command(self.get("directory"), action)
        except (OSError, ValueError) as exc:
            messagebox.showerror("RD-Gateway", str(exc))
            return
        self.run_command(cmd)

    def run_command(self, cmd):
        for button in self.buttons:
            button.configure(state="disabled")
        self.show("…")
        def worker():
            try:
                result = subprocess.run(cmd, capture_output=True, text=True, timeout=300)
                output = f"Exit {result.returncode}\n{result.stdout}\n{result.stderr}"
            except (OSError, subprocess.SubprocessError) as exc:
                output = str(exc)
            self.root.after(0, self.done, output)
        threading.Thread(target=worker, daemon=True).start()

    def broker_dialog(self):
        try:
            path, _ = get_deployment(self.get("directory"))
        except (ValueError, KeyError, OSError) as exc:
            messagebox.showerror("Connection Broker", str(exc))
            return
        window = tk.Toplevel(self.root)
        window.title("Connection Broker")
        frame = ttk.Frame(window, padding=12)
        frame.pack(fill="both", expand=True)
        frame.columnconfigure(1, weight=1)
        fields = {}
        for row, (name, label, value, secret) in enumerate([
            ("bind", self.tr("Lokale IPv4-Adresse", "Local IPv4 address"), "127.0.0.1", False),
            ("port", "HTTPS-Port", "8443", False),
            ("client", "OIDC Client ID", "rd-broker", False),
            ("secret", "OIDC Client Secret", "", True),
        ]):
            ttk.Label(frame, text=label).grid(row=row, column=0, sticky="w")
            fields[name] = tk.StringVar(value=value)
            ttk.Entry(frame, textvariable=fields[name], show="*" if secret else "", width=40).grid(row=row, column=1, sticky="ew", pady=3)

        def setup():
            try:
                url = configure(path, *(fields[k].get() for k in ("bind", "port", "client", "secret")))
                fields["secret"].set("")
                messagebox.showinfo("Connection Broker", "OIDC Redirect URI: " + url, parent=window)
            except (ValueError, KeyError, OSError) as exc:
                messagebox.showerror("Connection Broker", str(exc), parent=window)

        def action(args):
            window.destroy()
            self.run_command(["rdgateway-broker", args[0], str(path), *args[1:]])

        def unit_action(command):
            try:
                unit = subprocess.check_output(["systemd-escape", "--path", "--template=ice2k-rdbroker@.service", str(path)], text=True, timeout=5).strip()
            except (OSError, subprocess.SubprocessError) as exc:
                messagebox.showerror("Connection Broker", str(exc), parent=window)
                return
            if command in ("start", "stop") and not messagebox.askyesno("Connection Broker", self.tr("Dienstzustand ändern?", "Change service state?"), parent=window):
                return
            window.destroy()
            self.run_command(["systemctl", "--user", command, "--no-pager", unit])

        def drain(enabled):
            target = simpledialog.askstring("Connection Broker", "Host:port", parent=window)
            if target:
                action(["drain" if enabled else "resume", "--target", target])

        def release():
            identity = simpledialog.askstring("Connection Broker", self.tr("Reservierungs-ID aus der Liste", "Reservation ID from the list"), parent=window)
            if identity and messagebox.askyesno("Connection Broker",
                self.tr("Ist die Sitzung auf dem Host nachweislich abgemeldet? Freigabe beendet keine Sitzung.",
                        "Has the user demonstrably logged off the host? Releasing does not end a session."), parent=window):
                action(["release", "--identity", identity, "--confirmed-logged-off"])

        def sessions():
            user = simpledialog.askstring("Connection Broker", self.tr("Read-only SSH-Konto", "Read-only SSH account"), parent=window)
            if user:
                key = filedialog.askopenfilename(parent=window, title=self.tr("SSH-Schlüssel (optional)", "SSH key (optional)"))
                action(["sessions", "--ssh-user", user] + (["--ssh-key", key] if key else []))

        for row, (label, fn) in enumerate([
            (self.tr("Broker-Konfiguration erstellen", "Create broker configuration"), setup),
            (self.tr("Broker starten (Benutzerdienst)", "Start broker (user service)"), lambda: unit_action("start")),
            (self.tr("Broker stoppen", "Stop broker"), lambda: unit_action("stop")),
            ("Status", lambda: unit_action("status")),
            (self.tr("Reservierungen / Hoststatus", "Reservations / host status"), lambda: action(["list"])),
            (self.tr("Host in Wartung", "Drain host"), lambda: drain(True)),
            (self.tr("Host freigeben", "Resume host"), lambda: drain(False)),
            (self.tr("Reservierung freigeben", "Release reservation"), release),
            (self.tr("RAIL-Sitzungen (SSH)", "RAIL sessions (SSH)"), sessions),
        ], start=4):
            ttk.Button(frame, text=label, command=fn).grid(row=row, columnspan=2, sticky="ew", pady=2)

    def done(self, output):
        self.show(output)
        for button in self.buttons:
            button.configure(state="normal")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--lang", choices=["de", "en"], default="de" if
                        os.environ.get("LANG", "").startswith("de") else "en")
    args = parser.parse_args()
    root = tk.Tk()
    if os.getuid() == 0:
        messagebox.showerror("RD-Gateway", "Run as an unprivileged deployment owner, not root.")
        root.destroy()
        return
    Manager(root, args.lang)
    root.mainloop()


if __name__ == "__main__":
    main()
