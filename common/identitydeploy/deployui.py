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

from deploycore import IPA_IMAGE, KC_IMAGE, PG_IMAGE, ipa_config, DeployError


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
    win.title("FreeIPA – " + tr("Container-Einrichtung", "Container setup") if role == "freeipa"
              else "Keycloak – " + tr("Container-Einrichtung", "Container setup"))
    win.geometry("840x700")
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
    ttk.Label(frame, text=tr("Eigene IP und passende vorwärts/rückwärts DNS-Einträge erforderlich. "
        "Hostzeit muss synchron sein. Kein Eingriff in Samba, PAM, SSSD, DNS oder Firewall. "
        "Podman aus Debian; keine Docker-Daemon-Änderung. Nur internes Netz.",
        "Dedicated IP and matching forward/reverse DNS required; host time must be synchronized. "
        "No changes to Samba, PAM, SSSD, DNS or firewall. Podman from Debian; no Docker daemon changes. "
        "Internal network only."), wraplength=780).grid(row=10, columnspan=3, sticky="w", pady=8)
    bar = ttk.Frame(frame)
    bar.grid(row=11, columnspan=3, sticky="ew")
    bar2 = ttk.Frame(frame)
    bar2.grid(row=12, columnspan=3, sticky="ew")
    output = tk.Text(frame, height=13, wrap="word", state="disabled")
    output.grid(row=13, columnspan=3, sticky="nsew", pady=8)
    frame.rowconfigure(13, weight=1)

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
                "Fehlende Pakete aus den konfigurierten Debian-Quellen installieren?\n",
                "Install missing packages from configured Debian sources?\n") + ", ".join(res["packages"]), parent=win):
                job("install-engine", {"packages":res["packages"]}, callback=detected_after)
            elif role == "keycloak" and res["installed"] and not res["running"]:
                ask_start()
        job("engine", callback=detected)

    def detected_after(res):
        engine[0] = res
        show(res)
        if role == "keycloak" and res["installed"] and not res["running"]:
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
        if not engine[0].get("running"):
            messagebox.showinfo("Container", tr("Zuerst Container-Laufzeit prüfen und bereitstellen.",
                                                "Check and prepare the container runtime first."), parent=win)
            check_engine()
            return
        data = {k: v.get() for k, v in fields.items()}
        data["dns"] = dns.get()
        try:
            ipa_config(data)
        except (ValueError, KeyError) as exc:
            messagebox.showerror("FreeIPA", str(exc), parent=win)
            return
        if not messagebox.askyesno("FreeIPA", tr(
            "Neuen FreeIPA-Server anlegen, Image herunterladen und Dienste auf ausgewählter IP starten? "
            "DNS, NTP, Backup und Firewall geprüft? Keine bestehende Einrichtung wird überschrieben.",
            "Create a new FreeIPA server, pull the image and start services on the selected IP? "
            "DNS, NTP, backup and firewall verified? Existing deployment is not overwritten."), parent=win):
            return
        fields["admin"].set("")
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
                    messagebox.showerror("FreeIPA", str(exc), parent=win)
            job("ca", callback=saved)

    def browser():
        if state[0].get("url"):
            webbrowser.open(state[0]["url"])
        else:
            read_status()

    for panel, label, callback in [
        (bar, tr("Laufzeit prüfen / installieren", "Check / install runtime"), check_engine),
        (bar, tr("Server einrichten", "Deploy server"), create),
        (bar, "Status", read_status),
        (bar2, tr("Starten", "Start"), lambda: lifecycle("start")),
        (bar2, tr("Stoppen", "Stop"), lambda: lifecycle("stop")),
        (bar2, tr("CA exportieren", "Export CA"), save_ca),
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
