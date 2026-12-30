#!/usr/bin/env python3
"""Local server manager; deliberately independent visual design."""
import argparse
from datetime import datetime
import os
import queue
import shlex
import shutil
import socket
import subprocess
import threading
import webbrowser
import tkinter as tk
from tkinter import ttk, messagebox

from catalog import BY_ID, VERSION_NAMES, VERSIONS, visible
import rolescore as core

STATE = {
    "external": ("Separat / nicht integriert", "External / not integrated"),
    "native": ("Systemfunktion", "System feature"),
    "unknown": ("Unbekannt", "Unknown"),
    "configured": ("Konfiguriert; prüfen", "Configured; verify"),
    "running": ("Dienst läuft", "Service running"),
    "setup": ("Einrichtung prüfen", "Check configuration"),
    "installed": ("Pakete installiert", "Packages installed"),
    "partial": ("Teilweise installiert", "Partly installed"),
    "missing": ("Nicht installiert", "Not installed"),
}

class Manager(tk.Tk):
    def __init__(self, args):
        super().__init__()
        self.args = args
        self.en = args.lang == "en" or (args.lang is None and not
                    (os.environ.get("LC_ALL") or os.environ.get("LC_MESSAGES") or
                     os.environ.get("LANG", "de")).lower().startswith("de"))
        self.tr = lambda de, en: en if self.en else de
        t = self.tr
        self.title(t("Server-Manager – ice2k", "Server Manager – ice2k"))
        self.geometry("1060x700")
        self.minsize(840, 560)
        self.edition = args.edition or core.edition()
        self.version = tk.StringVar(value=self.edition)
        self.scope = tk.StringVar(value="all")
        self.search = tk.StringVar()
        self.info = tk.StringVar(value=t("Ermittle Systemzustand …", "Reading system state …"))
        self.inv = None
        self.busy = False
        self.active_wizard = None
        self.ipam_window = None
        self.pending = queue.Queue()
        self.protocol("WM_DELETE_WINDOW", self.close)

        self.configure(background="#e9edf0")
        style = ttk.Style(self)
        if "clam" in style.theme_names():
            style.theme_use("clam")
        style.configure("Treeview", rowheight=25)
        style.configure("Title.TLabel", font=("TkDefaultFont", 17, "bold"), foreground="#173d52")
        style.configure("Section.TLabel", font=("TkDefaultFont", 11, "bold"))
        outer = ttk.Frame(self, padding=12)
        outer.pack(fill="both", expand=True)
        header = ttk.Frame(outer)
        header.pack(fill="x")
        ttk.Label(header, text=t("Serververwaltung", "Server administration"),
                  style="Title.TLabel").pack(side="left")
        ttk.Label(header, text=socket.gethostname(), font=("TkDefaultFont", 10)).pack(side="left", padx=12)
        self.versions = ttk.Combobox(header, textvariable=self.version, values=VERSIONS,
                                    state="readonly", width=11)
        self.versions.pack(side="right")
        ttk.Label(header, text=t("Funktionsprofil:", "Feature profile:")).pack(side="right", padx=(8, 4))
        self.versions.bind("<<ComboboxSelected>>", self.version_changed)
        self.profile_hint = ttk.Label(outer, text="")
        self.profile_hint.pack(anchor="w", pady=(1, 8))
        tabs = self.tabs = ttk.Notebook(outer)
        tabs.pack(fill="both", expand=True)
        overview = self.overview = ttk.Frame(tabs, padding=12)
        inventory = self.catalog = ttk.Frame(tabs, padding=8)
        initial = self.initial = ttk.Frame(tabs, padding=12)
        tabs.add(overview, text=t("Übersicht", "Overview"))
        tabs.add(inventory, text=t("Rollen und Features", "Roles and features"))
        tabs.add(initial, text=t("Erstkonfiguration", "Initial setup"))

        self.overview_text = tk.StringVar()
        ttk.Label(overview, text=t("Lokaler Server", "Local server"), style="Section.TLabel").pack(anchor="w")
        ttk.Label(overview, textvariable=self.overview_text, justify="left", wraplength=800).pack(anchor="w", pady=12)
        self.overview_actions = ttk.Frame(overview)
        self.overview_actions.pack(fill="x", pady=6)
        self.refresh_button = ttk.Button(overview, text=t("Status aktualisieren", "Refresh status"), command=self.refresh)
        self.refresh_button.pack(anchor="w", pady=6)
        ttk.Separator(overview).pack(fill="x", pady=10)
        ttk.Label(overview, text=t("Weitere Verwaltung", "Other administration"), style="Section.TLabel").pack(anchor="w")
        for label, tool in [(t("Computerverwaltung", "Computer management"), "compmgmt"),
                            (t("Dienste", "Services"), "services"),
                            (t("Ereignisprotokolle", "Event logs"), "eventvwr"),
                            (t("Datenträger", "Disks"), "diskmgmt")]:
            ttk.Button(overview, text=label, command=lambda p=tool: self.launch(p)).pack(anchor="w", pady=2)

        toolbar = ttk.Frame(inventory)
        toolbar.pack(fill="x", pady=(0, 7))
        for value, label in [("all", t("Alle", "All")), ("role", t("Rollen", "Roles")),
                             ("feature", t("Features", "Features"))]:
            ttk.Radiobutton(toolbar, text=label, value=value, variable=self.scope,
                            command=self.populate).pack(side="left", padx=5)
        ttk.Entry(toolbar, textvariable=self.search, width=25).pack(side="right")
        ttk.Label(toolbar, text=t("Suchen", "Search")).pack(side="right", padx=4)
        self.search.trace_add("write", lambda *_: self.populate())

        split = ttk.Panedwindow(inventory, orient="horizontal")
        split.pack(fill="both", expand=True)
        left = ttk.Frame(split)
        right = ttk.Frame(split, padding=(12, 4))
        split.add(left, weight=3)
        split.add(right, weight=2)
        self.tree = ttk.Treeview(left, columns=("state",), selectmode="browse", show="tree headings")
        self.tree.heading("#0", text=t("Rolle / Rollendienst / Feature", "Role / role service / feature"))
        self.tree.heading("state", text=t("Zustand", "Status"))
        self.tree.column("#0", width=310, minwidth=210)
        self.tree.column("state", width=190, minwidth=135)
        sb = ttk.Scrollbar(left, orient="vertical", command=self.tree.yview)
        self.tree.configure(yscrollcommand=sb.set)
        self.tree.pack(side="left", fill="both", expand=True)
        sb.pack(side="right", fill="y")
        self.tree.bind("<<TreeviewSelect>>", self.details)
        self.tree.bind("<Double-1>", lambda _: self.manage_selected())
        self.detail_title = ttk.Label(right, text="", style="Section.TLabel", wraplength=300)
        self.detail_title.pack(anchor="w")
        self.detail = tk.Text(right, wrap="word", height=12, borderwidth=0,
                              background="#f7f9fa", font=("TkDefaultFont", 10), state="disabled")
        self.detail.pack(fill="both", expand=True, pady=8)
        self.manage_button = ttk.Button(right, text=t("Verwaltung öffnen", "Open management"), command=self.manage_selected)
        self.manage_button.pack(fill="x", pady=3)
        bottom = self.catalog_actions = ttk.Frame(inventory)
        bottom.pack(fill="x", pady=(9, 0))

        ttk.Label(initial, text=t("Erstkonfiguration · Bestandsaufnahme", "Initial setup · inventory"),
                  style="Section.TLabel").pack(anchor="w")
        self.initial_text = tk.Text(initial, wrap="word", height=11, state="disabled")
        self.initial_text.pack(fill="both", expand=True, pady=9)
        ttk.Label(initial, text=t("Die vorhandenen Werkzeuge öffnen; diese Übersicht ändert keine Netzwerk- oder Systemparameter.",
                                  "Open existing tools; this overview does not change networking or system settings."),
                  wraplength=850).pack(anchor="w")
        bar = ttk.Frame(initial)
        bar.pack(fill="x", pady=10)
        for label, tool in [(t("System / Netzwerk", "System / network"), "compmgmt"),
                            (t("Zeit & Datum", "Date & time"), "timedate"),
                            (t("Updates", "Updates"), "synaptic")]:
            ttk.Button(bar, text=label, command=lambda p=tool: self.launch(p)).pack(side="left", padx=3)
        ttk.Button(bar, text=t("Rollen einrichten", "Set up roles"),
                   command=lambda: self.wizard("add", "role")).pack(side="left", padx=3)
        ttk.Label(outer, textvariable=self.info, anchor="w", wraplength=1000).pack(fill="x", pady=(7, 0))
        self.rebuild_actions()
        self.after(80, self.drain)
        self.refresh()
        if args.page == "initial":
            self.tabs.select(initial)
        elif args.page in ("role", "feature"):
            self.scope.set(args.page)
            self.tabs.select(inventory)
        elif args.page == "all":
            self.tabs.select(inventory)
        if args.wizard:
            self.after(150, self.open_when_ready)
        if args.page == "ipam":
            self.after(150, self.open_ipam)

    def label(self, item):
        idx = VERSIONS.index(self.edition)
        names = {
            "ad": ("Domänencontroller (Active Directory)", "Domain controller (Active Directory)"),
            "terminal": ("Terminalserver", "Terminal server"),
            "files": ("Dateiserver", "File server"),
            "print": ("Druckserver", "Print server"),
            "adam": ("AD-Anwendungsmodus (ADAM)", "AD Application Mode (ADAM)"),
        }
        if idx < VERSIONS.index("srv08") and item.id in names:
            return names[item.id][self.en]
        return item.en if self.en else item.de

    def close(self):
        if self.busy or (self.active_wizard and self.active_wizard.busy) or (self.ipam_window and self.ipam_window.winfo_exists() and self.ipam_window.busy):
            messagebox.showinfo(self.title(), self.tr("Bitte den laufenden Vorgang abwarten.", "Please wait for the current operation."), parent=self)
        else:
            self.destroy()

    def work(self, fn, done):
        def task():
            try:
                self.pending.put((done, fn(), None))
            except Exception as e:
                self.pending.put((done, None, str(e)))
        threading.Thread(target=task, daemon=True).start()

    def drain(self):
        try:
            while True:
                func, value, error = self.pending.get_nowait()
                func(value, error)
        except queue.Empty:
            pass
        self.after(80, self.drain)

    def version_changed(self, _=None):
        self.edition = self.version.get()
        self.rebuild_actions()
        self.populate()

    def rebuild_actions(self):
        t = self.tr
        idx = VERSIONS.index(self.edition)
        self.profile_hint.configure(text=t("Profil Windows Server ", "Windows Server profile ") + VERSION_NAMES[idx] +
                                    t(" · lokal · keine Änderung der Systemedition", " · local · does not change system edition"))
        for parent in (self.overview_actions, self.catalog_actions):
            for child in parent.winfo_children():
                child.destroy()
            if idx >= VERSIONS.index("srv12"):
                ttk.Button(parent, text=t("Rollen und Features hinzufügen …", "Add roles and features …"),
                           command=lambda: self.wizard("add", "all")).pack(side="left", padx=3)
            else:
                role_title = t("Serverfunktionen hinzufügen …", "Add server functions …") if idx < 3 else t("Rollen hinzufügen …", "Add roles …")
                ttk.Button(parent, text=role_title, command=lambda: self.wizard("add", "role")).pack(side="left", padx=3)
                # Older editions expose the utility list as supplemental components.
                ttk.Button(parent, text=t("Features hinzufügen …", "Add features …") if idx >= 3 else
                           t("Komponenten hinzufügen …", "Add components …"),
                           command=lambda: self.wizard("add", "feature")).pack(side="left", padx=3)
            ttk.Button(parent, text=t("Entfernen …", "Remove …"),
                       command=lambda: self.wizard("remove", "all")).pack(side="left", padx=3)
        if idx >= VERSIONS.index("srv12"):
            ttk.Button(self.overview_actions, text=t("IP-Adressverwaltung …","IP address management …"),
                       command=self.open_ipam).pack(side="left",padx=3)
        if self.inv:
            self.summary()

    def refresh(self):
        if self.busy:
            return
        self.busy = True
        self.info.set(self.tr("Lese Paket- und Dienststatus …", "Reading package and service status …"))
        def read():
            inv = core.inventory()
            rc, ips = core.run(["ip", "-brief", "address"], 10)
            tz = datetime.now().astimezone().tzname()
            return inv, ips if rc == 0 else "—", tz
        self.work(read, self.refreshed)

    def refreshed(self, result, error):
        self.busy = False
        if error:
            self.info.set(error)
            return
        self.inv, net, timezone = result
        self.summary()
        self.set_text(self.initial_text, self.tr("Computer: ", "Computer: ") + socket.gethostname() +
                      "\n" + self.tr("Zeitzone: ", "Time zone: ") + str(timezone) +
                      "\n" + self.tr("Netzwerkschnittstellen:\n", "Network interfaces:\n") + net +
                      "\n" + self.tr("AD-Serverrolle: ", "AD server role: ") + (self.inv.role or "—"))
        if self.inv.packages_ok:
            self.info.set(self.tr("Paketstatus gelesen. ", "Package status read. ") +
                          (self.tr("Dienststatus verfügbar.", "Service status available.") if self.inv.services_ok
                           else self.tr("Dienststatus nicht verfügbar.", "Service status unavailable.")))
        else:
            self.info.set(self.tr("Paketdaten fehlen; Änderungen gesperrt.", "Package inventory unavailable; changes blocked."))
        self.populate()

    @staticmethod
    def set_text(widget, text):
        widget.configure(state="normal")
        widget.delete("1.0", "end")
        widget.insert("end", text)
        widget.configure(state="disabled")

    def summary(self):
        t = self.tr
        counts = {}
        for i in visible(self.edition):
            k = core.state(i, self.inv)
            counts[k] = counts.get(k, 0) + 1
        self.overview_text.set("\n".join(f"{STATE[k][self.en]}: {v}" for k, v in counts.items()) +
            "\n\n" + t("Paketstatus ist kein Nachweis einer vollständig eingerichteten Serverrolle.",
                        "Package status does not establish that a server role is fully configured."))

    def filtered(self, scope, query=""):
        q = query.casefold()
        items = [i for i in visible(self.edition) if scope == "all" or
                 (scope == "role" and i.kind != "feature") or i.kind == scope]
        if q:
            matched = {i.id for i in items if q in (i.de + " " + i.en + " " + i.backend).casefold()}
            matched |= {i.parent for i in items if i.id in matched and i.parent}
            items = [i for i in items if i.id in matched]
        return items

    def populate(self):
        if not hasattr(self, "tree"):
            return
        self.tree.delete(*self.tree.get_children())
        for item in self.filtered(self.scope.get(), self.search.get()):
            parent = item.parent if item.parent and self.tree.exists(item.parent) else ""
            status = core.state(item, self.inv) if self.inv else "unknown"
            self.tree.insert(parent, "end", iid=item.id, text=self.label(item), values=(STATE[status][self.en],), open=True)
        self.details()

    def details(self, _=None):
        sel = self.tree.selection()
        item = BY_ID.get(sel[0]) if sel else None
        self.detail_title.configure(text=self.label(item) if item else self.tr("Eintrag auswählen", "Select an item"))
        if not item:
            self.set_text(self.detail, "")
            self.manage_button.state(["disabled"])
            return
        status = core.state(item, self.inv) if self.inv else "unknown"
        t = self.tr
        text = f"{item.backend}\n\n{STATE[status][self.en]}\n\n"
        text += t("Backend-Pakete: ", "Backend packages: ") + (", ".join(item.packages) or "—") + "\n"
        text += t("Verwaltungspaket: ", "Management package: ") + (item.manager or "—") + "\n"
        text += t("Verfügbar ab Profil: ", "Available from profile: ") + VERSION_NAMES[VERSIONS.index(item.since)] + "\n\n"
        if item.mode == "wizard":
            text += t("Der Paketassistent bereitet nur das Verwaltungsprogramm vor; Einrichtung erfolgt separat.\n\n",
                      "The package wizard prepares only the administration console; configuration is separate.\n\n")
        text += item.en_note if self.en else item.de_note
        self.set_text(self.detail, text)
        self.manage_button.state(["!disabled"] if item.tool and item.mode != "external" else ["disabled"])

    def open_wac(self, containers=False, jit=False, migration=False):
        t = self.tr
        path = "/usr/sbin/ice2k-wac-setup"
        if not os.path.isfile(path):
            messagebox.showinfo(self.title(), t("Admin Center nicht installiert.", "Admin Center is not installed."), parent=self)
            return
        url = "https://localhost:9090/#/server/localhost/" + ("containers" if containers else "users" if jit else "files" if migration else "overview")
        try:
            status = subprocess.run([path,"status"], capture_output=True, text=True, timeout=5)
            socket_state = subprocess.run(["systemctl","is-active","cockpit.socket"], capture_output=True, text=True, timeout=5)
            if status.stdout.strip() == "an" and socket_state.returncode == 0:
                webbrowser.open(url)
                return
            if not messagebox.askyesno(self.title(), t(
                "Admin Center aktivieren? Cockpit HTTPS-Port 9090 wird aktiviert und die Cockpit-Oberfläche umgeschaltet. Vorher Firewall und Zertifikat prüfen.",
                "Enable Admin Center? Cockpit HTTPS port 9090 is enabled and its shell changes. Check firewall and certificate first."), parent=self):
                return
            auth = shutil.which("i2ksudo")
            if not auth:raise RuntimeError("i2ksudo required")
            if self.busy:raise RuntimeError(t("Bitte laufenden Vorgang abwarten.", "Wait for the current operation."))
            self.busy = True
            def setup():
                return subprocess.run([auth,"/usr/bin/env","-i","PATH=/usr/sbin:/usr/bin:/sbin:/bin",path,"on"], timeout=180).returncode
            def done(value,error):
                self.busy = False
                if error or value != 0:
                    messagebox.showerror(self.title(), error or t("Aktivierung fehlgeschlagen.", "Activation failed."), parent=self)
                else:
                    webbrowser.open(url)
                self.refresh()
            self.work(setup,done)
        except (OSError,RuntimeError,subprocess.TimeoutExpired) as e:
            messagebox.showerror(self.title(),str(e),parent=self)

    def open_ipam(self):
        if not BY_ID["ipam"].visible(self.edition):
            messagebox.showinfo(self.title(),self.tr("IPAM steht ab Profil 2012 zur Verfügung.","IPAM is available from the 2012 profile."),parent=self)
            return
        if self.ipam_window and self.ipam_window.winfo_exists():
            self.ipam_window.lift()
            return
        from ipamui import IPAM
        self.ipam_window=IPAM(self)

    def launch(self, program, *args):
        if program=="servermgr" and "--ipam" in args:
            return self.open_ipam()
        if program == "ice2k-wac-setup":
            return self.open_wac("--containers" in args,"--jit" in args,"--migration" in args)
        path = shutil.which(program)
        if not path:
            messagebox.showinfo(self.title(), self.tr("Programm nicht installiert: ", "Program not installed: ") + program, parent=self)
            return
        try:
            subprocess.Popen([path, *args], start_new_session=True, stdin=subprocess.DEVNULL,
                             env={**os.environ, "ICE2K_TOOLS": self.edition})
        except OSError as e:
            messagebox.showerror(self.title(), str(e), parent=self)

    def manage_selected(self):
        sel = self.tree.selection()
        item = BY_ID.get(sel[0]) if sel else None
        if item and item.tool and item.mode != "external":
            args = {"smb3": ("--smb-settings",), "replica": ("--storage-replica",), "containers": ("--containers",), "jit": ("--jit",), "migration": ("--migration",), "ipam": ("--ipam",)}.get(item.id, ())
            self.launch(item.tool, *args)

    def wizard(self, action, scope):
        if self.busy or not self.inv:
            messagebox.showinfo(self.title(), self.tr("Bitte zunächst Status aktualisieren.", "Refresh status first."), parent=self)
            return
        if self.active_wizard:
            self.active_wizard.lift()
            return
        self.active_wizard = Wizard(self, action, scope)

    def open_when_ready(self):
        if self.busy:
            self.after(150, self.open_when_ready)
        elif self.inv:
            self.wizard("add", self.args.page if self.args.page in ("role", "feature") else "all")

class Wizard(tk.Toplevel):
    def __init__(self, owner, action, scope):
        super().__init__(owner)
        self.owner, self.t, self.action, self.scope = owner, owner.tr, action, scope
        self.edition = owner.edition
        t = self.t
        self.title(t("Installation planen", "Plan installation") if action == "add" else t("Entfernung planen", "Plan removal"))
        self.geometry("880x590")
        self.minsize(690, 480)
        self.transient(owner)
        self.grab_set()
        self.protocol("WM_DELETE_WINDOW", self.close)
        self.checked = set()
        self.busy = False
        self.plan = None
        self.preview = None
        self.phase = "select"
        main = ttk.Frame(self, padding=12)
        main.pack(fill="both", expand=True)
        self.head = ttk.Label(main, style="Title.TLabel")
        self.head.pack(anchor="w")
        self.sub = ttk.Label(main, wraplength=800)
        self.sub.pack(anchor="w", pady=(4, 10))
        self.area = ttk.Frame(main)
        self.area.pack(fill="both", expand=True)
        self.footer = ttk.Frame(main)
        self.footer.pack(fill="x", pady=(10, 0))
        self.back = ttk.Button(self.footer, text=t("Zurück", "Back"), command=self.selection)
        self.back.pack(side="left")
        self.cancel = ttk.Button(self.footer, text=t("Schließen", "Close"), command=self.close)
        self.cancel.pack(side="right")
        self.next = ttk.Button(self.footer, command=self.advance)
        self.next.pack(side="right", padx=6)
        self.selection()

    def clear(self):
        for w in self.area.winfo_children():
            w.destroy()

    def lock(self, busy):
        self.busy = busy
        for b in (self.back, self.cancel, self.next):
            b.state(["disabled"] if busy else ["!disabled"])
        if not busy and self.phase == "select":
            self.back.state(["disabled"])

    def selection(self):
        if self.busy:
            return
        self.phase = "select"
        self.plan = self.preview = None
        self.clear()
        t = self.t
        self.head.configure(text=t("1 · Komponenten auswählen", "1 · Select components"))
        self.sub.configure(text=t("Lokaler Zielserver: ", "Local destination: ") + socket.gethostname() +
                           " · " + VERSION_NAMES[VERSIONS.index(self.edition)] + "\n" +
                           (t("Nur isolierte Verwaltungspakete direkt entfernen; AD und Routing werden im Fachprogramm zurückgebaut.", "Remove isolated management packages directly; decommission AD and routing in their dedicated tools.")
                            if self.action == "remove" else t("Mehrfachauswahl mit Klick in die Auswahlspalte oder Leertaste. Rollendienste beziehen ihre Rolle ein.",
                                                              "Toggle multiple items via selection column or space. Role services include their parent role.")))
        self.list = ttk.Treeview(self.area, columns=("sel", "state"), show="tree headings", selectmode="browse")
        self.list.heading("#0", text=t("Komponente", "Component"))
        self.list.heading("sel", text=t("Auswahl", "Select"))
        self.list.heading("state", text=t("Zustand", "Status"))
        self.list.column("#0", width=420)
        self.list.column("sel", width=70, anchor="center", stretch=False)
        self.list.column("state", width=210)
        sb = ttk.Scrollbar(self.area, orient="vertical", command=self.list.yview)
        self.list.configure(yscrollcommand=sb.set)
        self.list.pack(side="left", fill="both", expand=True)
        sb.pack(side="right", fill="y")
        for item in self.owner.filtered(self.scope):
            permitted = core.can_select(item, self.action)
            parent = item.parent if item.parent and self.list.exists(item.parent) else ""
            mark = ("☑" if item.id in self.checked else "☐") if permitted else "—"
            self.list.insert(parent, "end", iid=item.id, text=self.owner.label(item),
                             values=(mark, STATE[core.state(item, self.owner.inv)][self.owner.en]), open=True)
        self.list.bind("<ButtonRelease-1>", self.click)
        self.list.bind("<space>", self.space)
        self.next.configure(text=t("Prüfen …", "Review …"))
        self.lock(False)

    def toggle(self, ident):
        if not ident:
            return
        item = BY_ID[ident]
        if not core.can_select(item, self.action):
            return
        if ident in self.checked:
            self.checked.remove(ident)
        else:
            self.checked.add(ident)
        self.list.set(ident, "sel", "☑" if ident in self.checked else "☐")

    def click(self, event):
        if self.list.identify_column(event.x) == "#1":
            self.toggle(self.list.identify_row(event.y))

    def space(self, _):
        selected = self.list.selection()
        if selected:
            self.toggle(selected[0])
        return "break"

    def advance(self):
        if self.busy:
            return
        if self.phase == "select":
            try:
                self.plan = core.plan(self.edition, self.checked, self.owner.inv, self.action)
            except core.PlanError as e:
                messagebox.showerror(self.title(), str(e), parent=self)
                return
            self.phase = "review"
            self.clear()
            self.head.configure(text=self.t("2 · Paketplan prüfen", "2 · Review package plan"))
            self.sub.configure(text=self.t("APT-Simulation – es werden noch keine Änderungen vorgenommen.", "APT simulation – no changes yet."))
            self.output = tk.Text(self.area, wrap="word", state="disabled")
            self.output.pack(fill="both", expand=True)
            self.lock(True)
            self.owner.work(lambda: core.simulate(self.plan), self.reviewed)
        elif self.phase == "review":
            if self.preview is None:
                return
            title = self.t("Paketänderung bestätigen", "Confirm package changes")
            msg = self.t("Die angezeigte Auswahl jetzt übernehmen? Pakete können Dienste starten oder neu starten. "
                         "Die eigentliche Rollenkonfiguration erfolgt separat.", "Apply the displayed selection? Packages can start or restart services. "
                         "Role configuration is separate.")
            if not messagebox.askyesno(title, msg, default="no", parent=self):
                return
            self.phase = "running"
            self.head.configure(text=self.t("3 · Auswahl übernehmen", "3 · Apply selection"))
            self.sub.configure(text=self.t("Plan wird erneut geprüft. Paketvorgang nicht unterbrechen.", "Rechecking plan. Do not interrupt the package transaction."))
            self.lock(True)
            self.owner.work(self.apply, self.finished)
        elif self.phase == "result":
            self.close()

    def reviewed(self, result, error):
        self.lock(False)
        if error:
            self.owner.set_text(self.output, error)
            self.next.state(["disabled"])
            return
        self.preview, output = result
        t = self.t
        descr = t("Ausgewählte Komponenten (inkl. Rollenabhängigkeiten):\n", "Selected components (including role dependencies):\n")
        descr += "\n".join("• " + self.owner.label(BY_ID[i]) for i in self.plan.items)
        descr += "\n\n" + t("Paketbefehl nach Bestätigung:\n", "Package command after confirmation:\n")
        descr += shlex.join(core.apply_args(self.plan)) or t("Keine Paketänderung.", "No package changes.")
        if self.plan.setups:
            descr += "\n\n" + t("Anschließend separat konfigurieren / zurückbauen:\n", "Configure / decommission separately afterwards:\n")
            descr += "\n".join("• " + self.owner.label(BY_ID[i]) for i in self.plan.setups)
        descr += "\n\n" + t("APT-Vorschau:\n", "APT preview:\n") + output
        self.owner.set_text(self.output, descr)
        self.next.configure(text=t("Übernehmen", "Apply"))

    def apply(self):
        # Re-read packages and re-simulate. No privileged command before approval.
        refreshed = core.inventory()
        current = core.plan(self.edition, self.checked, refreshed, self.action)
        if current != self.plan or core.simulate(current)[0] != self.preview:
            raise core.PlanError("Package state or dependency plan changed. Review again.")
        args = core.elevated_args(current)
        if not args:
            return 0, self.t("Keine Paketänderung nötig. Die Rollen müssen ggf. noch eingerichtet werden.",
                              "No package changes required. Roles may still need configuration.")
        # No shell, no kill timeout on a real package transaction.
        p = subprocess.run(args, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, text=True, errors="replace")
        return p.returncode, p.stdout

    def finished(self, result, error):
        self.phase = "result"
        self.lock(False)
        t = self.t
        self.head.configure(text=t("4 · Ergebnis", "4 · Result"))
        rc, output = result if result else (1, error)
        self.sub.configure(text=t("Paketvorgang erfolgreich. Konfiguration separat prüfen.", "Package operation succeeded. Verify configuration separately.")
                          if rc == 0 else t("Vorgang fehlgeschlagen oder abgebrochen. Status erneut prüfen.", "Operation failed or was cancelled. Refresh status."))
        self.owner.set_text(self.output, output or "")
        self.back.state(["disabled"])
        self.next.configure(text=t("Fertig", "Done"))
        if rc == 0 and self.plan.setups:
            tools = ttk.Frame(self.area)
            tools.pack(fill="x", pady=6)
            # One button per distinct setup console; no automatic configuration.
            seen = set()
            for ident in self.plan.setups:
                item = BY_ID[ident]
                args = {"smb3": ("--smb-settings",), "replica": ("--storage-replica",), "containers": ("--containers",), "jit": ("--jit",), "migration": ("--migration",), "ipam": ("--ipam",)}.get(ident, ())
                key = (item.tool, args)
                if item.tool and key not in seen:
                    seen.add(key)
                    ttk.Button(tools, text=self.owner.label(item) + " …", command=lambda p=item.tool,a=args: self.owner.launch(p,*a)).pack(side="left", padx=3)
        if rc == 0 and self.action == "add" and "freeipa" in self.plan.setups:
            if messagebox.askyesno(self.owner.title(), t(
                "FreeIPA jetzt als lokalen Container einrichten? Der Assistent fragt bei fehlendem Podman nach der Installation.",
                "Set up FreeIPA as a local container now? The wizard asks before installing missing Podman."), parent=self):
                self.owner.launch("ipamgr", "--setup", "--lang", "en" if self.owner.en else "de")
        if rc == 0 and self.action == "add" and "adfs" in self.plan.setups:
            if messagebox.askyesno(self.owner.title(), t(
                "Keycloak jetzt lokal einrichten? Docker und Compose werden geprüft; fehlende Pakete und Dienststart werden abgefragt.",
                "Set up local Keycloak now? Docker and Compose are checked; missing packages and daemon start require confirmation."), parent=self):
                self.owner.launch("adfs", "--setup", "--lang", "en" if self.owner.en else "de")
        if rc == 0 and self.action == "add" and "clustering" in self.plan.setups:
            if messagebox.askyesno(self.owner.title(), t(
                "Failover-Clusterverwaltung jetzt öffnen? Fehlende Backend-Pakete können nach Bestätigung installiert werden.",
                "Open failover cluster management now? Missing backend packages can be installed after confirmation."), parent=self):
                self.owner.launch("clustermgr", "--lang", "en" if self.owner.en else "de")
        if rc == 0 and self.action == "add" and "smb3" in self.plan.setups:
            if messagebox.askyesno(self.owner.title(), t(
                "SMB3-/Datei-HA-Assistent jetzt öffnen? Samba- und CTDB-Pakete nur nach geprüfter APT-Vorschau.",
                "Open SMB3/file HA wizard now? Samba and CTDB packages only after reviewing APT plan."), parent=self):
                self.owner.launch("compmgmt", "--smb-settings", "--lang", "en" if self.owner.en else "de")
        if rc == 0 and self.action == "add" and "replica" in self.plan.setups:
            if messagebox.askyesno(self.owner.title(), t("DRBD-Assistent jetzt öffnen? Kernelmodul-Version und leere lokale LVs werden geprüft.", "Open DRBD wizard? Kernel module version and empty local LVs are checked."), parent=self):
                self.owner.launch("diskmgmt", "--storage-replica", "--lang", "en" if self.owner.en else "de")
        if rc == 0 and self.action == "add" and set(self.plan.setups) & {"containers","wac","jit","migration"}:
            if messagebox.askyesno(self.owner.title(),t(
                "Admin Center jetzt öffnen? Fehlende Backend-Pakete werden dort zur Installation angeboten.",
                "Open Admin Center now? Missing backend packages can be installed there."),parent=self):
                self.owner.open_wac("containers" in self.plan.setups,"jit" in self.plan.setups,"migration" in self.plan.setups)
        if not self.owner.busy:
            self.owner.refresh()

    def close(self):
        if self.busy:
            return
        self.grab_release()
        self.owner.active_wizard = None
        self.destroy()

def main():
    parser = argparse.ArgumentParser(description="ice2k local roles and features manager")
    parser.add_argument("--edition", choices=VERSIONS)
    parser.add_argument("--lang", choices=["de", "en"])
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--roles", dest="page", action="store_const", const="role")
    group.add_argument("--features", dest="page", action="store_const", const="feature")
    group.add_argument("--initial", dest="page", action="store_const", const="initial")
    group.add_argument("--all", dest="page", action="store_const", const="all")
    group.add_argument("--ipam", dest="page", action="store_const", const="ipam")
    parser.add_argument("--wizard", action="store_true", help="open selection immediately")
    args = parser.parse_args()
    if os.geteuid() == 0:
        parser.error("Run as a normal user; only explicitly approved package operations are elevated.")
    Manager(args).mainloop()

if __name__ == "__main__":
    main()
