#!/usr/bin/env python3
"""IPA Manager desktop console. The separate worker owns the RPC connection."""
import argparse
import json
import locale
from pathlib import Path
import subprocess
import sys
import tkinter as tk
from tkinter import ttk, messagebox, simpledialog
import webbrowser
from concurrent.futures import ThreadPoolExecutor
from core import TABLES, TOKEN_FIELDS
from setupui import open_setup
try:
    from deployui import open_deploy
except ModuleNotFoundError:
    sys.path.append(str(Path(__file__).resolve().parent.parent / "common" / "identitydeploy"))
    from deployui import open_deploy

class App:
    def __init__(self, root, lang):
        self.root=root
        self.de=lang=="de"
        self.identity=None
        self.pool=ThreadPoolExecutor(max_workers=1)
        self.future=None
        self.callback=None
        root.title(self.t("Linux-Identitätsverwaltung – FreeIPA","Linux Identity Management – FreeIPA"))
        root.geometry("1000x640");root.minsize(760,500)
        controls=ttk.Frame(root,padding=10);controls.pack(fill="x")
        self.connect=ttk.Button(controls,text=self.t("Verbinden / erneuern","Connect / refresh identity"),command=self.login);self.connect.pack(side="left")
        ttk.Button(controls,text=self.t("Einrichtung / Trust","Setup / Trust"),command=lambda:open_setup(root,self.de)).pack(side="left",padx=6)
        ttk.Button(controls,text=self.t("Lokalen IPA-Server einrichten","Deploy local IPA server"),command=lambda:open_deploy(root,"freeipa",self.de)).pack(side="left",padx=6)
        self.web=ttk.Button(controls,text=self.t("FreeIPA-Webverwaltung","FreeIPA web console"),command=self.open_web,state="disabled");self.web.pack(side="right")
        self.identity_text=tk.StringVar(value=self.t("Nicht verbunden – Kerberos-Ticket mit kinit beziehen.","Not connected – obtain a Kerberos ticket with kinit."))
        ttk.Label(root,textvariable=self.identity_text,padding=(10,0)).pack(fill="x")
        self.tabs=ttk.Notebook(root);self.tabs.pack(fill="both",expand=True,padx=10,pady=8)
        self.panels={};self.buttons=[]
        labels={"users":("Benutzer","Users"),"groups":("Gruppen","Groups"),"hosts":("Hosts","Hosts"),"hbac":("Anmelderechte (HBAC)","Host access (HBAC)"),"sudo":("sudo-Regeln","sudo rules"),"trusts":("Vertrauensstellungen","Trusts"),"otp":("OTP / MFA","OTP / MFA")}
        for key,(de,en) in labels.items():
            cols=TOKEN_FIELDS if key=="otp" else TABLES[key][1]
            frame=ttk.Frame(self.tabs,padding=8);self.tabs.add(frame,text=self.t(de,en))
            bar=ttk.Frame(frame);bar.pack(fill="x",pady=(0,8))
            ttk.Label(bar,text=self.t("IPA-Benutzer:" if key=="otp" else "Suche:","IPA user:" if key=="otp" else "Search:")).pack(side="left")
            value=tk.StringVar()
            ent=ttk.Entry(bar,textvariable=value,width=24);ent.pack(side="left",padx=4)
            ent.bind("<Return>",lambda _e,k=key:self.refresh(k))
            self.button(bar,self.t("Anzeigen","List"),lambda k=key:self.refresh(k))
            if key=="users": self.button(bar,self.t("Benutzer anlegen","Create user"),self.add_user)
            if key=="groups":
                self.button(bar,self.t("Gruppe anlegen","Create group"),self.add_group)
                self.button(bar,self.t("Mitglied hinzufügen","Add member"),lambda:self.member(True))
                self.button(bar,self.t("Mitglied entfernen","Remove member"),lambda:self.member(False))
            if key=="otp":
                self.button(bar,self.t("OTP vorbereiten","Prepare OTP"),lambda:self.pilot(False))
                self.button(bar,self.t("OTP verpflichtend","Require OTP"),lambda:self.pilot(True))
            if key=="otp":
                ttk.Label(frame,text=self.t("Nur native IPA-Konten. Token im IPA-Webportal registrieren. Keine Änderung von AD-Anmeldungen.","Native IPA accounts only. Enroll tokens in the IPA web console. AD logons are unchanged."),wraplength=790).pack(anchor="w",pady=(0,8))
            tree_frame=ttk.Frame(frame);tree_frame.pack(fill="both",expand=True)
            tree=ttk.Treeview(tree_frame,columns=cols,show="headings",selectmode="browse")
            for c in cols:
                tree.heading(c,text=c);tree.column(c,width=150,stretch=True)
            y=ttk.Scrollbar(tree_frame,orient="vertical",command=tree.yview);x=ttk.Scrollbar(tree_frame,orient="horizontal",command=tree.xview)
            tree.configure(yscrollcommand=y.set,xscrollcommand=x.set)
            tree.grid(row=0,column=0,sticky="nsew");y.grid(row=0,column=1,sticky="ns");x.grid(row=1,column=0,sticky="ew")
            tree_frame.rowconfigure(0,weight=1);tree_frame.columnconfigure(0,weight=1)
            status=tk.StringVar(value="")
            ttk.Label(frame,textvariable=status,wraplength=900).pack(fill="x",pady=(6,0))
            self.panels[key]=(value,tree,cols,status)
        self.status=tk.StringVar(value=self.t("Nur native IPA-RPC über Kerberos; keine Passwörter oder OTP-Schlüssel.","Native IPA RPC via Kerberos; no passwords or OTP keys."))
        ttk.Label(root,textvariable=self.status,padding=8,wraplength=960).pack(fill="x")
        root.protocol("WM_DELETE_WINDOW",self.close)
        self.set_state()

    def t(self,de,en): return de if self.de else en

    def button(self,parent,text,command):
        b=ttk.Button(parent,text=text,command=command,state="disabled")
        b.pack(side="left",padx=3);self.buttons.append(b)

    def set_state(self):
        busy=self.future is not None
        self.connect.configure(state="disabled" if busy else "normal")
        self.web.configure(state="normal" if self.identity and not busy else "disabled")
        for b in self.buttons: b.configure(state="normal" if self.identity and not busy else "disabled")

    def request(self,req,callback):
        if self.future is not None: return
        if req.get("op")!="connect":
            if not self.identity:return
            req["identity"]=dict(self.identity)
        self.callback=callback
        self.status.set(self.t("Verarbeite Anfrage…","Processing request…"))
        self.future=self.pool.submit(self.rpc,req)
        self.set_state()
        self.root.after(100,self.poll)

    @staticmethod
    def rpc(req):
        try:
            result=subprocess.run([sys.executable,"-E",str(Path(__file__).with_name("worker.py"))],input=json.dumps(req),text=True,capture_output=True,timeout=45,check=False)
            if result.returncode!=0: raise ValueError()
            response=json.loads(result.stdout)
            if not isinstance(response,dict): raise ValueError()
            return response
        except subprocess.TimeoutExpired:
            return {"ok":False,"error":"RPC timeout. A write might have succeeded; refresh before retrying."}
        except Exception:
            return {"ok":False,"error":"IPA worker unavailable or invalid response. Refresh before retrying a write."}

    def poll(self):
        if not self.future.done():
            self.root.after(100,self.poll);return
        result=self.future.result()
        self.future=None;self.set_state()
        if result.get("ok"):
            self.status.set(self.t("Anfrage erfolgreich.","Request successful."))
            self.callback(result["data"])
        else:
            self.status.set(result["error"]);messagebox.showerror("FreeIPA",result["error"],parent=self.root)

    def login(self):
        if self.future is not None:return
        self.identity=None
        self.identity_text.set(self.t("Nicht verbunden","Not connected"))
        for _,tree,_,status in self.panels.values():
            tree.delete(*tree.get_children());status.set("")
        def done(data):
            self.identity=data["identity"]
            i=self.identity
            self.identity_text.set(i["user"]+"@"+i["realm"]+"   |   "+i["server"])
            self.set_state();self.refresh("users")
        self.request({"op":"connect"},done)

    def open_web(self):
        if self.identity:webbrowser.open("https://"+self.identity["server"]+"/ipa/ui/")

    def refresh(self,key):
        if not self.identity or self.future is not None:return
        val,tree,cols,status=self.panels[key]
        if key=="otp" and not val.get().strip():
            messagebox.showwarning("FreeIPA",self.t("IPA-Benutzer eingeben.","Enter a native IPA username."),parent=self.root);return
        tree.delete(*tree.get_children());status.set("")
        req={"op":key,"uid":val.get().strip()} if key=="otp" else {"op":key,"search":val.get().strip()}
        def done(data):
            for row in data["rows"]: tree.insert("","end",values=tuple(row.get(c,"") for c in cols))
            msg=str(len(data["rows"]))+" "+self.t("Einträge","entries")
            if data.get("truncated"):msg+=" – "+self.t("Liste unvollständig; Suche eingrenzen.","Partial result; narrow search.")
            if key=="otp":msg+=" | "+self.t("Authentifizierung: ","Authentication: ")+", ".join(data["auth_types"])
            status.set(msg)
        self.request(req,done)

    def ask(self,text):
        return simpledialog.askstring("FreeIPA",text,parent=self.root)

    def write(self,req,key,prompt):
        if not messagebox.askyesno("FreeIPA",prompt,parent=self.root):return
        req["confirm"]=True
        def done(data):
            messagebox.showinfo("FreeIPA",data.get("message","OK"),parent=self.root)
            self.refresh(key)
        self.request(req,done)

    def add_user(self):
        uid=self.ask(self.t("Neuer nativer IPA-Benutzername","New native IPA username"))
        if not uid:return
        given=self.ask(self.t("Vorname","Given name"))
        if not given:return
        surname=self.ask(self.t("Nachname","Surname"))
        if not surname:return
        self.write({"op":"user_add","uid":uid,"given":given,"surname":surname},"users",self.t("Konto ohne Kennwort anlegen: ","Create account without password: ")+uid)

    def add_group(self):
        group=self.ask(self.t("Neue IPA-Gruppe","New IPA group"))
        if not group:return
        description=self.ask(self.t("Beschreibung (optional)","Description (optional)"))
        if description is None:return
        self.write({"op":"group_add","group":group,"description":description},"groups",self.t("Gruppe anlegen: ","Create group: ")+group)

    def member(self,add):
        tree=self.panels["groups"][1]
        selected=tree.selection()
        if not selected:return
        group=str(tree.item(selected[0],"values")[0])
        uid=self.ask(self.t("Nativer IPA-Benutzername","Native IPA username"))
        if not uid:return
        verb=self.t("Hinzufügen" if add else "Entfernen","Add" if add else "Remove")
        self.write({"op":"member_add" if add else "member_remove","group":group,"uid":uid},"groups",verb+": "+uid+" / "+group)

    def pilot(self,require):
        uid=self.panels["otp"][0].get().strip()
        if not uid:return
        if require:
            typed=self.ask(self.t("Nur nach geprüftem OTP-Login und separatem Administrations-/Recoveryzugang! Benutzernamen genau bestätigen:","Only after verified OTP login and separate administrative/recovery access! Type the username exactly:"))
            if typed!=uid:return
            prompt=self.t("Ich bestätige erfolgreich getestete OTP-Anmeldung, gültigen Token und separaten Wiederherstellungszugang. Kennwort allein soll nicht mehr genügen. Fortfahren?","I confirm tested OTP authentication, a valid token and separate recovery administration. Password-only authentication must no longer work. Continue?")
        else:
            prompt=self.t("OTP zusätzlich erlauben? Kennwort allein bleibt zunächst gültig. Token danach im Webportal registrieren und Anmeldung testen.","Allow OTP in addition? Password-only login will remain valid. Enroll a token in the web console and test authentication.")
        self.write({"op":"otp_require" if require else "otp_prepare","uid":uid,"attested":require},"otp",prompt)

    def close(self):
        if self.future is not None:
            messagebox.showwarning("FreeIPA",self.t("Bitte laufende Anfrage abwarten.","Wait for the current request."),parent=self.root);return
        self.pool.shutdown(wait=False);self.root.destroy()

def main():
    parser=argparse.ArgumentParser()
    parser.add_argument("--lang",choices=("de","en"),default="de" if (locale.getlocale()[0] or "").startswith("de") else "en")
    parser.add_argument("--setup",action="store_true")
    args=parser.parse_args()
    root=tk.Tk();App(root,args.lang)
    if args.setup: root.after(100,lambda:open_deploy(root,"freeipa",args.lang=="de"))
    root.mainloop()

if __name__=="__main__":main()
