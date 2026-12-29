#!/usr/bin/python3
"""Local desktop console; all privileged operations go through sysvolctl."""
import json
import locale
import os
import queue
import shutil
import subprocess
import threading
import tkinter as tk
from tkinter import ttk, messagebox, simpledialog

DE = (os.environ.get('LANG', '') or locale.getlocale()[0] or '').lower().startswith('de')


def tr(de, en):
    return de if DE else en


class Window:
    def __init__(self, root):
        self.root = root
        root.title(tr('SYSVOL-Verwaltung', 'SYSVOL management'))
        root.geometry('840x630')
        root.minsize(680, 520)
        self.work = queue.Queue()
        self.busy = False
        self.data = {}
        self.plan = None
        self.buttons = []
        page = ttk.Frame(root, padding=16)
        page.pack(fill='both', expand=True)
        ttk.Label(page, text=tr('SYSVOL-Replikation', 'SYSVOL synchronization'), font=('TkDefaultFont', 15, 'bold')).pack(anchor='w')
        self.identity = tk.StringVar(value=tr('Lokalen DC prüfen…', 'Checking local DC…'))
        ttk.Label(page, textvariable=self.identity, wraplength=760).pack(anchor='w', pady=(3, 10))
        self.tabs = ttk.Notebook(page)
        self.tabs.pack(fill='both', expand=True)
        source = ttk.Frame(self.tabs, padding=12)
        receiver = ttk.Frame(self.tabs, padding=12)
        report = ttk.Frame(self.tabs, padding=12)
        self.tabs.add(source, text=tr('Quelle / PDC', 'Source / PDC'))
        self.tabs.add(receiver, text=tr('Empfänger', 'Receiver'))
        self.tabs.add(report, text=tr('Status und Vorschau', 'Status and preview'))
        self.source_state = tk.StringVar()
        ttk.Label(source, textvariable=self.source_state).pack(anchor='w')
        ttk.Label(source, wraplength=720, text=tr('Nur der PDC-Emulator ist Quelle. Jeder Empfänger erhält einen eigenen eingeschränkten SSH-Schlüssel. SSH-Root-Anmeldung nur mit Schlüssel und erzwungenem Exportbefehl erlauben; keine SSH-Konfiguration wird automatisch geändert.', 'Only the PDC emulator is a source. Each receiver uses a dedicated restricted SSH key. Permit root SSH with keys and forced commands only; SSH configuration is not changed automatically.')).pack(anchor='w', pady=8)
        row = ttk.Frame(source); row.pack(fill='x')
        self.button(row, tr('Quelle freigeben', 'Enable source'), lambda: self.confirm('source-enable', tr('Diesen PDC als SYSVOL-Quelle freigeben?', 'Enable this PDC as SYSVOL source?')))
        self.button(row, tr('Quelle sperren', 'Disable source'), lambda: self.confirm('source-disable', tr('SYSVOL-Exporte sperren?', 'Disable SYSVOL exports?')))
        ttk.Label(source, text=tr('Autorisierten Empfänger hinzufügen / widerrufen', 'Authorize / revoke receiver')).pack(anchor='w', pady=(14, 4))
        self.partners = tk.Listbox(source, height=6, exportselection=False)
        self.partners.pack(fill='x')
        row = ttk.Frame(source); row.pack(fill='x', pady=6)
        self.button(row, tr('Hinzufügen…', 'Add…'), self.add_partner)
        self.button(row, tr('Widerrufen', 'Revoke'), self.revoke)
        self.button(row, tr('SSH-Hostschlüssel kopieren', 'Copy SSH host key'), lambda: self.copy('host_key'))
        ttk.Label(receiver, text=tr('Die Freigaben SYSVOL und NETLOGON müssen auf dem Empfänger schreibgeschützt sein. Änderungen an GPO-Dateien nur auf dem PDC. Den Hostschlüssel über einen vertrauenswürdigen Weg vom PDC übernehmen.', 'SYSVOL and NETLOGON shares on the receiver must be read-only. Edit GPO files on the PDC only. Obtain the host key from the PDC through a trusted channel.'), wraplength=720).pack(anchor='w', pady=(0,12))
        self.host = tk.StringVar()
        self.hostkey = tk.StringVar()
        for label, variable in [(tr('PDC-FQDN', 'PDC FQDN'), self.host), (tr('Geprüfter SSH-Hostschlüssel (ssh-ed25519 …)', 'Verified SSH host key (ssh-ed25519 …)'), self.hostkey)]:
            ttk.Label(receiver, text=label).pack(anchor='w')
            ttk.Entry(receiver, textvariable=variable).pack(fill='x', pady=(2,10))
        row = ttk.Frame(receiver); row.pack(fill='x')
        self.button(row, tr('Quelle speichern', 'Save source'), self.configure)
        self.button(row, tr('Empfänger-Schlüssel kopieren', 'Copy receiver public key'), lambda: self.copy('public_key'))
        ttk.Separator(receiver).pack(fill='x', pady=16)
        row = ttk.Frame(receiver); row.pack(fill='x')
        self.button(row, tr('Vorschau abrufen', 'Fetch preview'), lambda: self.call('preview'))
        self.apply_btn = self.button(row, tr('Vorschau anwenden', 'Apply preview'), self.apply)
        ttk.Label(receiver, text=tr('Erste Übernahme und Löschungen brauchen eine bestätigte Vorschau. Lokale Konflikte werden niemals überschrieben.', 'Initial import and deletions require an approved preview. Local conflicts are never overwritten.'), wraplength=720).pack(anchor='w', pady=8)
        row = ttk.Frame(receiver); row.pack(fill='x', pady=6)
        self.button(row, tr('Automatik starten (5 min)', 'Start automatic sync (5 min)'), lambda: self.confirm('enable', tr('Automatische Synchronisation einschalten?', 'Enable automatic synchronization?')))
        self.button(row, tr('Automatik stoppen', 'Stop automatic sync'), lambda: self.call('disable'))
        self.button(row, tr('Abbruch wiederherstellen', 'Recover interrupted sync'), lambda: self.confirm('recover', tr('Automatik stoppen und bei unveränderten Daten den ursprünglichen Baum wiederherstellen?', 'Stop automatic sync and restore original tree if both trees are unchanged?')))
        self.timer_state = tk.StringVar()
        ttk.Label(receiver, textvariable=self.timer_state).pack(anchor='w')
        box = ttk.Frame(report); box.pack(fill='both', expand=True)
        self.output = tk.Text(box, wrap='word', height=16, state='disabled')
        scroll = ttk.Scrollbar(box, command=self.output.yview); self.output.configure(yscrollcommand=scroll.set)
        scroll.pack(side='right', fill='y'); self.output.pack(side='left', fill='both', expand=True)
        bottom = ttk.Frame(page); bottom.pack(fill='x', pady=(8,0))
        self.message = tk.StringVar()
        ttk.Label(bottom, textvariable=self.message).pack(side='left')
        self.button(bottom, tr('Aktualisieren', 'Refresh'), lambda: self.call('status'), side='right')
        root.protocol('WM_DELETE_WINDOW', self.close)
        root.after(100, self.poll)
        self.call('status')

    def button(self, row, label, cmd, side='left'):
        b = ttk.Button(row, text=label, command=cmd)
        b.pack(side=side, padx=(0,6))
        self.buttons.append(b)
        return b

    def close(self):
        if self.busy:
            messagebox.showwarning(tr('Vorgang läuft', 'Operation in progress'), tr('Bitte den Vorgang nicht unterbrechen.', 'Please do not interrupt the operation.'))
        else:
            self.root.destroy()

    def show(self, text):
        self.output.configure(state='normal'); self.output.delete('1.0','end')
        self.output.insert('1.0', text); self.output.configure(state='disabled')

    def call(self, action, *values):
        if self.busy: return
        self.busy = True
        if action != 'status': self.plan = None
        for b in self.buttons: b.state(['disabled'])
        self.message.set(tr('Vorgang läuft…', 'Working…'))
        def task():
            try:
                ctl = shutil.which('sysvolctl')
                if not ctl: raise RuntimeError('sysvolctl not installed')
                cmd = ([] if os.geteuid() == 0 else ['i2ksudo']) + [ctl, action, *values]
                done = subprocess.run(cmd, capture_output=True, text=True, stdin=subprocess.DEVNULL)
                if done.returncode: raise RuntimeError(done.stderr.strip() or done.stdout.strip() or tr('Vorgang fehlgeschlagen', 'Operation failed'))
                self.work.put((action, json.loads(done.stdout), None))
            except Exception as ex:
                self.work.put((action, None, str(ex)))
        threading.Thread(target=task, daemon=True).start()

    def poll(self):
        try: action, data, error = self.work.get_nowait()
        except queue.Empty:
            self.root.after(100, self.poll); return
        self.busy = False
        for b in self.buttons: b.state(['!disabled'])
        if error:
            self.message.set(tr('Fehler / blockiert', 'Error / blocked'))
            self.show(error); self.tabs.select(2)
            messagebox.showerror(tr('SYSVOL', 'SYSVOL'), error)
        elif action == 'status':
            self.data = data
            cfg = data.get('config') or {}
            dc = data.get('dc') or {}
            self.identity.set(f"{dc.get('local','—')}  |  PDC: {dc.get('pdc','—')}" if dc else data.get('dc_error','—'))
            self.host.set(cfg.get('host') or dc.get('pdc', ''))
            self.hostkey.set(cfg.get('key', ''))
            self.source_state.set(tr('Quelle aktiv', 'Source enabled') if data['source_enabled'] else tr('Quelle nicht freigegeben', 'Source disabled'))
            self.timer_state.set(tr('Automatik aktiv', 'Automatic sync enabled') if data['timer'] and data['timer_running'] else tr('Automatik aktiviert, Timer nicht aktiv', 'Enabled, timer not running') if data['timer'] else tr('Automatik aus', 'Automatic sync disabled'))
            self.partners.delete(0, 'end')
            for name in data['partners']: self.partners.insert('end', name)
            self.show(json.dumps({k:v for k,v in data.items() if k not in ('public_key','host_key')}, ensure_ascii=False, indent=2))
            self.message.set(tr('Status aktualisiert', 'Status refreshed'))
        elif action == 'preview':
            self.plan = data
            self.show(self.preview_text(data)); self.tabs.select(2)
            self.message.set(tr('Vorschau bereit – auf Empfänger anwenden', 'Preview ready – apply on Receiver tab'))
        else:
            self.show(json.dumps(data, ensure_ascii=False, indent=2)); self.tabs.select(2)
            self.message.set(tr('Erfolgreich', 'Successful'))
            self.call('status')
        if not self.plan: self.apply_btn.state(['disabled'])
        self.root.after(100, self.poll)

    def preview_text(self, data):
        rows = [tr('Quelle: ', 'Source: ') + data['source'], '',
                tr('Erste Übernahme' if data['initial'] else 'Änderungen seit letzter Übernahme',
                   'Initial import' if data['initial'] else 'Changes since last import')]
        for key, label in [('added',tr('Neu','Added')), ('modified',tr('Geändert','Modified')), ('deleted',tr('Gelöscht','Deleted'))]:
            rows += ['', f'{label}: {data["counts"][key]}', *data['changes'][key]]
            if data['counts'][key] > len(data['changes'][key]): rows.append(tr('Weitere Einträge nicht angezeigt', 'More entries not shown'))
        return '\n'.join(rows)

    def configure(self):
        if messagebox.askyesno(tr('Quelle speichern', 'Save source'), tr('Ist dieser SSH-Hostschlüssel unabhängig geprüft? Eine Änderung stoppt die Automatik.', 'Has this SSH host key been independently verified? Changing it stops automatic sync.')):
            self.call('configure', self.host.get().strip(), self.hostkey.get().strip())

    def confirm(self, action, question):
        if messagebox.askyesno(tr('Bestätigen', 'Confirm'), question): self.call(action)

    def add_partner(self):
        label = simpledialog.askstring(tr('Partner', 'Partner'), tr('Eindeutiger Name des Empfängers:', 'Unique receiver label:'), parent=self.root)
        if not label: return
        key = simpledialog.askstring(tr('Öffentlicher Schlüssel', 'Public key'), tr('Geprüften öffentlichen Empfänger-Schlüssel einfügen:', 'Paste verified receiver public key:'), parent=self.root)
        if key and messagebox.askyesno(tr('Schlüssel zulassen', 'Authorize key'), tr('Darf dieser Schlüssel SYSVOL lesen?', 'Allow this key to read SYSVOL?')): self.call('authorize', label, key)

    def revoke(self):
        selected = self.partners.curselection()
        if selected:
            label = self.partners.get(selected[0])
            if messagebox.askyesno(tr('Widerrufen', 'Revoke'), label): self.call('revoke', label)

    def copy(self, key):
        value = self.data.get(key)
        if not value:
            messagebox.showwarning('SYSVOL', tr('Kein Schlüssel verfügbar.', 'No key available.')); return
        self.root.clipboard_clear(); self.root.clipboard_append(value)
        self.message.set(tr('Öffentlicher Schlüssel kopiert', 'Public key copied'))

    def apply(self):
        if self.plan and messagebox.askyesno(tr('SYSVOL übernehmen', 'Apply SYSVOL'),
                tr('Die Vorschau anwenden? Lokales SYSVOL wird atomar ersetzt; der bisherige Baum bleibt als Sicherung erhalten.', 'Apply this preview? Local SYSVOL will be atomically replaced; the previous tree is retained as backup.')):
            self.call('apply', self.plan['approval'])


if __name__ == '__main__':
    app = tk.Tk()
    Window(app)
    app.mainloop()
