"""Opt-in graphical setup/trust assistant with reviewed SSH terminal steps."""
import shutil
import subprocess
import tkinter as tk
from tkinter import ttk, messagebox, simpledialog
from setupcore import plan, SetupError

def open_setup(parent, de):
    def t(g, e): return g if de else e
    win = tk.Toplevel(parent)
    win.title(t("FreeIPA – Einrichtungs- und Trust-Assistent", "FreeIPA – Setup and trust assistant"))
    win.geometry("920x680")
    win.transient(parent)
    body = ttk.Frame(win, padding=12); body.pack(fill="both", expand=True)
    body.columnconfigure(1, weight=1); body.columnconfigure(3, weight=1)
    values = {}
    fields = [
        ("ipa_host", "IPA-Server / IPA server", "ipa1.ipa.example.org"),
        ("ipa_domain", "IPA-DNS-Domäne / realm", "ipa.example.org"),
        ("ad_host", "Samba-Root-DC / forest root DC", "dc1.ad.example.org"),
        ("ad_domain", "AD-DNS-Domäne / forest", "ad.example.org"),
        ("login", "SSH login (sudo)", ""),
        ("admin", "IPA trust admin", "admin"),
        ("ipa_operator", "IPA verification principal", "admin"),
    ]
    for i, (key, label, initial) in enumerate(fields):
        row, col = divmod(i, 2)
        ttk.Label(body, text=label).grid(row=row, column=col*2, sticky="w", padx=3, pady=3)
        v = values[key] = tk.StringVar(value=initial)
        ttk.Entry(body, textvariable=v).grid(row=row, column=col*2+1, sticky="ew", padx=3, pady=3)
    dns = tk.BooleanVar(value=True)
    ttk.Checkbutton(body, text=t("IPA-eigenes DNS installieren", "Install integrated IPA DNS"), variable=dns).grid(row=4, column=0, columnspan=4, sticky="w")
    steps = [
        ("inspect", t("1. Neuen IPA-Host prüfen", "1. Inspect dedicated IPA host")),
        ("install", t("2. IPA-Server installieren", "2. Install IPA server")),
        ("prepare", t("3. IPA-Trust-Dienst vorbereiten", "3. Prepare IPA trust controller")),
        ("check-ipa", t("4. DNS auf IPA prüfen", "4. Check DNS on IPA")),
        ("check-ad", t("5. Samba-Root-DC und DNS prüfen", "5. Check Samba forest root DC and DNS")),
        ("trust", t("6. Einseitigen Forest-Trust erstellen (Samba → IPA)", "6. Create one-way forest trust (Samba → IPA)")),
        ("fetch", t("7. Trust-Domänen abrufen (falls nötig)", "7. Fetch trusted domains (if needed)")),
        ("verify", t("8. IPA-Trust und ID-Ranges prüfen", "8. Verify IPA trust and ID ranges")),
    ]
    step = tk.StringVar(value=steps[0][1])
    ttk.Combobox(body, textvariable=step, state="readonly", values=[x[1] for x in steps]).grid(row=5, column=0, columnspan=4, sticky="ew", pady=8)
    ttk.Label(body, text=t("Dedizierter RPM-Server, Samba 4.25-Labortest, gegenseitige DNS-Auflösung und NTP, geprüfte SSH-Hostschlüssel, Sicherungen. Firewall/DNS-Weiterleitungen und HBAC bewusst manuell. Keine Kennwörter in der GUI.",
                           "Dedicated RPM server, Samba 4.25 lab, mutual DNS and NTP, verified SSH host keys, backups. Configure firewall/DNS forwarding and HBAC separately. No passwords in the GUI."), wraplength=850).grid(row=6, column=0, columnspan=4, sticky="w")
    view = tk.Text(body, height=17, wrap="word", state="disabled"); view.grid(row=7, column=0, columnspan=4, sticky="nsew", pady=8)
    body.rowconfigure(7, weight=1)
    current = [None]
    def make():
        return plan(dict((label, key) for key, label in steps)[step.get()], **{k:v.get().strip() for k,v in values.items()}, dns=dns.get())
    def preview():
        try:
            p = make()
        except SetupError as exc:
            messagebox.showerror("FreeIPA", str(exc), parent=win);return
        current[0] = p
        view.configure(state="normal");view.delete("1.0","end");view.insert("1.0", "SSH: "+p.login+"@"+p.host+"\n\n"+p.script);view.configure(state="disabled")
    def launch():
        try: p = make()
        except SetupError as exc:
            messagebox.showerror("FreeIPA", str(exc), parent=win);return
        if p != current[0]:
            messagebox.showwarning("FreeIPA", t("Erst die aktuelle Vorschau prüfen.", "Review the current preview first."), parent=win);return
        if p.changes:
            typed = simpledialog.askstring("FreeIPA", t("Nur im Wartungsfenster mit Backup und geprüfter Vorschau. Ziel-FQDN bestätigen:", "Maintenance window, backup and reviewed preview required. Type target FQDN:"), parent=win)
            if typed != p.host:return
        term = shutil.which("x-terminal-emulator")
        if not term or not shutil.which("ssh"):
            messagebox.showerror("FreeIPA", t("SSH und Terminalemulator erforderlich.", "SSH and terminal emulator required."), parent=win);return
        try:
            # A local terminal wrapper keeps the SSH exit status visible; no secrets
            # or operator input are interpolated into its shell source.
            subprocess.Popen([term, "-e", "sh", "-c",
                              '"$@"; rc=$?; printf "\\nSSH exit status: %s\\n" "$rc"; printf "Enter to close: "; read -r _',
                              "ipa-setup", *p.ssh_args()])
        except OSError:
            messagebox.showerror("FreeIPA", t("Terminal konnte nicht gestartet werden.", "Unable to start terminal."), parent=win)
    bar = ttk.Frame(body);bar.grid(row=8,column=0,columnspan=4,sticky="ew")
    ttk.Button(bar,text=t("Vorschau","Preview"),command=preview).pack(side="left")
    ttk.Button(bar,text=t("Im SSH-Terminal ausführen","Execute in SSH terminal"),command=launch).pack(side="left",padx=8)
    ttk.Button(bar,text=t("Schließen","Close"),command=win.destroy).pack(side="right")
