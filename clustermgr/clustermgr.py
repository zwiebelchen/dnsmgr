"""Native desktop cluster manager, local node and cluster-wide PCS actions."""
import argparse, json, locale, shutil, subprocess, threading
from pathlib import Path
import tkinter as tk
from tkinter import ttk, messagebox, simpledialog
from core import Error, name, nodes, password, vip_args

def call(action,data):
    helper=Path(__file__).resolve().with_name("worker.py")
    for p in (helper,helper.with_name("core.py"),*helper.parents):
        if p.stat().st_uid!=0 or p.stat().st_mode & 0o022:
            raise Error("Install the package before authorizing operations.")
    auth=shutil.which("i2ksudo")
    if not auth: raise Error("Graphical administrator authorization (i2ksudo) required.")
    r=subprocess.run([auth,"/usr/bin/python3","-I",str(helper)],
        input=json.dumps({"action":action,"data":data}),capture_output=True,text=True)
    try: reply=json.loads(r.stdout)
    except ValueError: raise Error("Authorization or cluster worker failed.") from None
    if r.returncode or not reply.get("ok"): raise Error(reply.get("error","Cluster worker failed."))
    return reply["result"]

class Console(tk.Tk):
    def __init__(self,de):
        super().__init__()
        self.de=de; self.busy=False; self.current={}; self.buttons=[]
        self.title(self.t("Failover-Clusterverwaltung","Failover cluster management"))
        self.geometry("920x680"); self.minsize(720,550)
        f=ttk.Frame(self,padding=12); f.pack(fill="both",expand=True)
        ttk.Label(f,text=self.t("Failover-Cluster","Failover cluster"),font=("TkDefaultFont",18,"bold")).pack(anchor="w")
        self.summary=ttk.Label(f,text=self.t("Status prüfen","Check status"),wraplength=850)
        self.summary.pack(fill="x",pady=6)
        top=ttk.Frame(f); top.pack(fill="x")
        self.button(top,self.t("Aktualisieren","Refresh"),lambda:self.job("status"))
        self.button(top,self.t("Voraussetzungen installieren","Install prerequisites"),self.install)
        self.button(top,self.t("Knoten vorbereiten","Prepare node"),self.prepare)
        self.button(top,self.t("Cluster erstellen","Create cluster"),self.setup)
        tabs=ttk.Notebook(f); tabs.pack(fill="both",expand=True,pady=8)
        n=ttk.Frame(tabs,padding=8); r=ttk.Frame(tabs,padding=8); h=ttk.Frame(tabs,padding=10)
        tabs.add(n,text=self.t("Knoten","Nodes")); tabs.add(r,text=self.t("Ressourcen","Resources")); tabs.add(h,text=self.t("Dienstplanung","Service planning"))
        self.nt=self.table(n,("name","online","standby","maintenance","unclean"),(220,100,100,120,100))
        b=ttk.Frame(n); b.pack(fill="x")
        self.button(b,self.t("In Standby setzen","Standby"),lambda:self.node("standby"))
        self.button(b,self.t("Standby beenden","Unstandby"),lambda:self.node("unstandby"))
        self.rt=self.table(r,("id","agent","role","active","failed","nodes"),(145,220,100,75,75,150))
        b=ttk.Frame(r); b.pack(fill="x")
        self.button(b,self.t("VIP (deaktiviert) hinzufügen","Add VIP (disabled)"),self.vip)
        advice=self.t(
            "DNS: native Replikation / mehrere Nameserver.\nSamba AD: mehrere DCs mit DRS; keine gemeinsame AD-Datenbank.\nSMB-Dateiserver: CTDB und OCFS2, getrennt von Samba AD (Punkt 31).\nKea: native HA mit Lease-Synchronisation.\nZustandslose Dienste: Keepalived/VRRP oder Pacemaker-VIP, niemals beide für dieselbe IP.\nPostgreSQL: native Replikation + Patroni; Keycloak: mehrere Instanzen und echte Datenbank-HA.\nVMs: Proxmox HA; kein zweiter Cluster-Orchestrator für dieselbe VM.\nDRBD und Speicher-Fencing: später; kein automatisches Mounten gemeinsamer Dateisysteme.\nFencing und Constraints müssen eingerichtet und real getestet werden, bevor Ressourcen aktiviert werden.",
            "DNS: native replication / multiple name servers.\nSamba AD: multiple DRS DCs, no shared AD database.\nSMB file servers: CTDB and OCFS2, separate from Samba AD (item 31).\nKea: native HA with lease synchronization.\nStateless services: Keepalived/VRRP or Pacemaker VIP, never both for one IP.\nPostgreSQL: native replication + Patroni; Keycloak: multiple instances and real DB HA.\nVMs: Proxmox HA; no competing orchestrator for one VM.\nDRBD and storage fencing: later; no automatic mounts of shared filesystems.\nConfigure and test actual fencing and constraints before enabling resources.")
        ttk.Label(h,text=advice,wraplength=800,justify="left").pack(anchor="nw")
        self.protocol("WM_DELETE_WINDOW",lambda:None if self.busy else self.destroy())
        self.after(100,lambda:self.job("status"))
    def t(self,de,en): return de if self.de else en
    def button(self,f,title,cb):
        b=ttk.Button(f,text=title,command=cb); b.pack(side="left",padx=3,pady=3);self.buttons.append(b)
    def table(self,f,cols,widths):
        v=ttk.Treeview(f,columns=cols,show="headings",selectmode="browse")
        for c,w in zip(cols,widths): v.heading(c,text=c);v.column(c,width=w)
        v.pack(fill="both",expand=True);return v
    def job(self,action,data=None):
        if self.busy:return
        self.busy=True
        for b in self.buttons:b.configure(state="disabled")
        self.summary.configure(text=self.t("Vorgang läuft …","Working …"))
        def run():
            try: self.after(0,self.done,call(action,data or {}),None)
            except (OSError,Error) as e:self.after(0,self.done,None,str(e))
        threading.Thread(target=run,daemon=True).start()
    def done(self,res,err):
        self.busy=False
        for b in self.buttons:b.configure(state="normal")
        if err:
            self.summary.configure(text=err);messagebox.showerror(self.title(),err,parent=self);return
        self.current=res
        c=res.get("cluster")
        self.summary.configure(text=self.t("Pakete fehlen: ","Missing packages: ")+(", ".join(res["missing"]) or "–")+"\n"+
            " · ".join(f"{k}: {v}" for k,v in res["services"].items())+"\n"+
            (f"Quorum: {c['quorate']} | STONITH: {c['stonith_enabled']} | Fence devices: {', '.join(c['fence_devices']) or '–'} | Safe quorum policy: {c['quorum_policy_safe']}" if c else res.get("message","")))
        for t,rows in ((self.nt,(c or {}).get("nodes",[])),(self.rt,(c or {}).get("resources",[]))):
            for i in t.get_children():t.delete(i)
            for row in rows:t.insert("","end",values=tuple(row.get(k,"") for k in t["columns"]))
    def ask(self,de,en):return messagebox.askyesno(self.title(),self.t(de,en),parent=self)
    def field(self,de,en,secret=False,initial=""):
        return simpledialog.askstring(self.title(),self.t(de,en),show="*" if secret else "",initialvalue=initial,parent=self)
    def install(self):
        missing=self.current.get("missing",[])
        if missing and self.ask("Fehlende Pakete installieren? Paketinstallation kann Dienste starten.\n"+", ".join(missing),
                                "Install missing packages? Packages may start services.\n"+", ".join(missing)):
            self.job("install",{"packages":missing})
    def prepare(self):
        if not self.ask("Nur neuer, unkonfigurierter Knoten! hacluster-Kennwort setzen und pcsd starten/aktivieren (Port 2224, nur Verwaltungsnetz).",
                        "New unconfigured node only! Set hacluster password and start/enable pcsd (port 2224, management network only)."):return
        p=self.field("Neues hacluster-Kennwort","New hacluster password",True)
        if p:self.job("prepare",{"password":p})
    def setup(self):
        cluster=self.field("Clustername","Cluster name")
        if not cluster:return
        hosts=self.field("3–16 vorbereitete Knotennamen (Leerzeichen; einschließlich lokalem Knoten)","3–16 prepared node names (spaces; include local node)")
        if not hosts:return
        try:name(cluster);nodes(hosts)
        except Error as e:messagebox.showerror(self.title(),str(e),parent=self);return
        if not self.ask("Neuen Cluster auf diesen Knoten starten und beim Booten aktivieren? Nur leere Knoten; isoliertes vertrauenswürdiges Verwaltungsnetz, gleiche hacluster-Kennwörter, DNS/NTP geprüft. Noch keine Ressourcen; Fencing anschließend einrichten.",
                        "Create/start/enable a new cluster on these nodes? Empty nodes only; isolated trusted management network, same hacluster passwords, DNS/NTP verified. No resources yet; configure fencing next."):return
        p=self.field("hacluster-Kennwort","hacluster password",True)
        if p:self.job("setup",{"name":cluster,"nodes":hosts,"password":p})
    def confirm_fencing(self):
        return self.ask("Fencing auf ALLEN Knoten real getestet und Ausfallfolgen geprüft? Migration/Neustart von Diensten möglich.",
                        "Real fencing tested on ALL nodes and outage impact verified? Services may migrate/restart.")
    def node(self,action):
        sel=self.nt.selection()
        if sel and self.confirm_fencing():
            n=self.nt.item(sel[0],"values")[0]
            self.job(action,{"node":n,"fencing_tested":True})
    def vip(self):
        ident=self.field("Ressourcenname","Resource name")
        if not ident:return
        ip=self.field("Freie virtuelle IPv4-Adresse","Unused virtual IPv4 address")
        if not ip:return
        prefix=self.field("Präfixlänge","Prefix length",initial="24")
        if not prefix:return
        data={"id":ident,"ip":ip,"prefix":prefix}
        try:vip_args(data)
        except Error as e:messagebox.showerror(self.title(),str(e),parent=self);return
        if self.ask("IP auf allen Knoten und im Netz als frei geprüft? Kein Keepalived für dieselbe IP. Ressource bleibt DEAKTIVIERT.",
                    "Verified unused IP on all nodes and network? No Keepalived for this IP. Resource remains DISABLED.") and self.confirm_fencing():
            self.job("vip",data|{"fencing_tested":True,"address_verified":True})
if __name__=="__main__":
    p=argparse.ArgumentParser(); p.add_argument("--lang",choices=("de","en"),default="de" if (locale.getlocale()[0] or "").startswith("de") else "en")
    Console(p.parse_args().lang=="de").mainloop()
