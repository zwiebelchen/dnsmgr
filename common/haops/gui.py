"""Shared desktop shell. The worker receives only JSON over stdin."""
import json, locale, shutil, subprocess, threading
from pathlib import Path
import tkinter as tk
from tkinter import ttk,messagebox,simpledialog
from hostops import Error

def call(kind,action,data):
    if kind not in ("smb","drbd"):raise Error("Unknown dialog.")
    directory=Path(__file__).resolve().parent
    for p in (directory/(kind+"_worker.py"),directory/(kind+"_core.py"),directory/(kind+"_dialog.py"),directory/"hostops.py",directory/"gui.py",directory,*directory.parents):
        if p.stat().st_uid!=0 or p.stat().st_mode & 0o022:
            raise Error("Install packaged console before administrator authorization.")
    auth=shutil.which("i2ksudo")
    if not auth:raise Error("Graphical administrator authorization (i2ksudo) required.")
    r=subprocess.run([auth,"/usr/bin/python3","-I",str(directory/(kind+"_worker.py"))],
                     input=json.dumps({"action":action,"data":data}),capture_output=True,text=True)
    try:reply=json.loads(r.stdout)
    except ValueError:raise Error("Authorization or worker failed.") from None
    if r.returncode or not reply.get("ok"):raise Error(reply.get("error","Worker failed."))
    return reply["result"]

class Console(tk.Tk):
    def __init__(self,de,title,kind):
        super().__init__();self.de=de;self.kind=kind;self.title(title);self.geometry("960x700");self.minsize(720,520)
        self.busy=False;self.buttons=[];self.last={}
        self.frame=ttk.Frame(self,padding=12);self.frame.pack(fill="both",expand=True)
        ttk.Label(self.frame,text=title,font=("TkDefaultFont",17,"bold")).pack(anchor="w")
        self.tabs=ttk.Notebook(self.frame);self.tabs.pack(fill="x",pady=8)
        out=ttk.Frame(self.frame);out.pack(fill="both",expand=True)
        self.text=tk.Text(out,wrap="word",state="disabled")
        scroll=ttk.Scrollbar(out,command=self.text.yview);self.text.configure(yscrollcommand=scroll.set)
        self.text.pack(side="left",fill="both",expand=True);scroll.pack(side="right",fill="y")
        self.protocol("WM_DELETE_WINDOW",lambda:None if self.busy else self.destroy())
    def t(self,de,en):return de if self.de else en
    def tab(self,de,en):
        f=ttk.Frame(self.tabs,padding=6);self.tabs.add(f,text=self.t(de,en));return f
    def button(self,f,de,en,action):
        row=ttk.Frame(f);row.pack(fill="x")
        b=ttk.Button(row,text=self.t(de,en),command=action);b.pack(side="left",padx=3,pady=2);self.buttons.append(b)
    def ask(self,de,en):return messagebox.askyesno(self.title(),self.t(de,en),parent=self)
    def field(self,de,en,initial="",secret=False):
        return simpledialog.askstring(self.title(),self.t(de,en),initialvalue=initial,show="*" if secret else "",parent=self)
    def fields(self,items):
        d={}
        for k,g,e,initial in items:
            value=self.field(g,e,initial)
            if value is None:return None
            d[k]=value
        return d
    def show(self,value):
        self.text.configure(state="normal");self.text.delete("1.0","end")
        self.text.insert("1.0",value if isinstance(value,str) else json.dumps(value,indent=2,ensure_ascii=False));self.text.configure(state="disabled")
    def job(self,action,data=None,callback=None):
        if self.busy:return
        self.busy=True
        for b in self.buttons:b.configure(state="disabled")
        self.show(self.t("Vorgang läuft …","Working …"))
        def work():
            try:self.after(0,done,call(self.kind,action,data or {}),None)
            except (OSError,Error) as e:self.after(0,done,None,str(e))
        def done(result,error):
            self.busy=False
            for b in self.buttons:b.configure(state="normal")
            if error:self.show(error);messagebox.showerror(self.title(),error,parent=self)
            else:
                self.last=result;self.show(result)
                if callback:callback(result)
        threading.Thread(target=work,daemon=True).start()
