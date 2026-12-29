"""Native desktop cluster manager, local node and cluster-wide PCS actions."""
import argparse, json, locale, os, shutil, subprocess, threading
from pathlib import Path
import tkinter as tk
from tkinter import ttk, messagebox, simpledialog
from core import Error, name, nodes, password, vip_args, vrrp_config, fence_args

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
        q=ttk.Frame(tabs,padding=10); v=ttk.Frame(tabs,padding=10); u=ttk.Frame(tabs,padding=10)
        tabs.add(n,text=self.t("Knoten","Nodes")); tabs.add(r,text=self.t("Ressourcen","Resources"))
        tabs.add(q,text=self.t("Quorum / Fencing","Quorum / fencing"))
        tabs.add(v,text="Keepalived / VRRP")
        tabs.add(h,text=self.t("Dienstplanung","Service planning"))
        # CAU style maintenance appeared in Server 2012. Preserve the older
        # Server Manager profiles when it launches this existing console.
        if os.environ.get("ICE2K_TOOLS") not in ("2k","srv03","srv03r2","srv08","srv08r2"):
            tabs.add(u,text=self.t("Rollierende Updates","Rolling updates"))
        ttk.Label(u,text=self.t("Nur lokaler Knoten. Erst Sicherung, getestetes Fencing, Kapazität und alle unabhängigen HA-Dienste (CTDB, DRBD, Keepalived usw.) prüfen. Jeweils nur einen Knoten warten; keine automatische Fortsetzung, keine Distributionsupdates.",
                                 "Local node only. Verify backups, tested fencing, capacity and independent HA services (CTDB, DRBD, Keepalived etc.). Maintain one node at a time; no automatic continuation or distribution upgrade."),wraplength=790,justify="left").pack(anchor="w",pady=8)
        self.rolling_label=ttk.Label(u,text="–",wraplength=790);self.rolling_label.pack(anchor="w",pady=4)
        for label,cb in [(self.t("1. Lokalen Knoten prüfen","1. Check local node"),lambda:self.job("rolling-status")),
                         (self.t("2. Rollen verschieben / Standby","2. Drain / standby"),lambda:self.rolling("drain")),
                         (self.t("3a. Paketlisten aktualisieren","3a. Refresh package lists"),lambda:self.rolling("refresh")),
                         (self.t("3b. APT-Vorschau / Update","3b. APT preview / upgrade"),lambda:self.rolling("plan")),
                         (self.t("4. Lokalen Knoten neu starten","4. Reboot local node"),lambda:self.rolling("reboot")),
                         (self.t("5. Prüfen und Standby beenden","5. Verify and rejoin"),lambda:self.rolling("rejoin"))]:
            line=ttk.Frame(u);line.pack(fill="x");self.button(line,label,cb)
        ttk.Label(u,text=self.t("Nach jedem Schritt aktualisieren und Dienste testen. Auf Fehler nie automatisch reagieren; Knoten im Standby lassen. Erst nach vollständigem Rejoin den nächsten Knoten öffnen.",
                                 "Refresh and test services after each step. Never recover automatically on error; leave the node in standby. Open the next node only after a complete rejoin."),wraplength=790).pack(anchor="w",pady=8)
        for title,callback in [
            (self.t("QNetd-Pakete installieren","Install QNetd packages"),lambda:self.optional("witness")),
            (self.t("Unabhängigen Zeugen einrichten (auf Zeugenhost)","Prepare independent witness (on witness host)"),self.setup_witness),
            (self.t("Zeugen mit 2-Knoten-Cluster verbinden","Attach witness to two-node cluster"),self.attach_witness),
            (self.t("IPMI-Fence-Agent installieren","Install IPMI agent"),lambda:self.optional("ipmi")),
            (self.t("IPMI-Kennwort lokal hinterlegen (alle Knoten)","Stage IPMI password locally (each node)"),self.fence_secret),
            (self.t("IPMI-Fencing-Gerät hinzufügen","Add IPMI fence device"),self.fence_add),
            (self.t("Realen Fencing-Test durchführen (Neustart!)","Real fencing test (reboot!)"),self.fence_test)]:
            line=ttk.Frame(q);line.pack(fill="x"); self.button(line,title,callback)
        self.witness_label=ttk.Label(q,text="–",wraplength=760);self.witness_label.pack(anchor="w",pady=8)
        for title,callback in [
            (self.t("Keepalived installieren","Install Keepalived"),lambda:self.optional("vrrp")),
            (self.t("Unicast-VIP konfigurieren (lokaler Knoten)","Configure unicast VIP (local node)"),self.vrrp),
            (self.t("VIP-Dienst starten","Start VIP service"),lambda:self.vrrp_action("start")),
            (self.t("VIP-Dienst stoppen","Stop VIP service"),lambda:self.vrrp_action("stop"))]:
            line=ttk.Frame(v);line.pack(fill="x");self.button(line,title,callback)
        ttk.Label(v,text=self.t("Nur zustandslose, unabhängig laufende Web-/Proxy-Dienste. Keine gemeinsame Disk, AD, CTDB oder Pacemaker-VIP; Systemd-Dienstprüfung ist kein Ende-zu-Ende-Healthcheck. Auf beiden Hosts spiegelbildlich einrichten und Netzpartition testen.",
                       "Only stateless independent web/proxy services. No shared disk, AD, CTDB or Pacemaker VIP; systemd state is not an end-to-end health check. Configure mirrored settings on both hosts and test partition behavior."),wraplength=740).pack(anchor="w",pady=10)

        self.nt=self.table(n,("name","online","standby","maintenance","unclean"),(220,100,100,120,100))
        b=ttk.Frame(n); b.pack(fill="x")
        self.button(b,self.t("In Standby setzen","Standby"),lambda:self.node("standby"))
        self.button(b,self.t("Standby beenden","Unstandby"),lambda:self.node("unstandby"))
        self.rt=self.table(r,("id","agent","role","active","failed","nodes"),(145,220,100,75,75,150))
        b=ttk.Frame(r); b.pack(fill="x")
        self.button(b,self.t("VIP (deaktiviert) hinzufügen","Add VIP (disabled)"),self.vip)
        b=ttk.Frame(r);b.pack(fill="x")
        self.button(b,self.t("Dienst (deaktiviert)","Service (disabled)"),self.service)
        self.button(b,self.t("Aktivieren","Enable"),lambda:self.resource("enable"))
        self.button(b,self.t("Deaktivieren","Disable"),lambda:self.resource("disable"))
        self.button(b,self.t("Reihenfolge","Order"),lambda:self.constraint("order"))
        self.button(b,self.t("Zusammen platzieren","Colocate"),lambda:self.constraint("colocation"))
        self.constraints=ttk.Label(r,wraplength=790);self.constraints.pack(anchor="w")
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
    def job(self,action,data=None,on_success=None):
        if self.busy:return
        self.busy=True
        for b in self.buttons:b.configure(state="disabled")
        self.summary.configure(text=self.t("Vorgang läuft …","Working …"))
        def run():
            try: self.after(0,self.done,call(action,data or {}),None,on_success)
            except (OSError,Error) as e:self.after(0,self.done,None,str(e))
        threading.Thread(target=run,daemon=True).start()
    def done(self,res,err,on_success=None):
        self.busy=False
        for b in self.buttons:b.configure(state="normal")
        if err:
            self.summary.configure(text=err);messagebox.showerror(self.title(),err,parent=self);return
        self.current=res
        c=res.get("cluster")
        u=res.get("rolling",{})
        self.rolling_label.configure(text=self.t("Lokaler Knoten: ","Local node: ")+(u.get("node") or "–")+
            " | "+self.t("Neustartmarkierung: ","Reboot marker: ")+str(u.get("reboot_required","–")))
        self.summary.configure(text=self.t("Pakete fehlen: ","Missing packages: ")+(", ".join(res["missing"]) or "–")+"\n"+
            " · ".join(f"{k}: {v}" for k,v in res["services"].items())+"\n"+
            (f"Quorum: {c['quorate']} | STONITH: {c['stonith_enabled']} | Fence devices: {', '.join(c['fence_devices']) or '–'} | Safe quorum policy: {c['quorum_policy_safe']}" if c else res.get("message","")))
        self.witness_label.configure(text=(c or {}).get("witness",{}).get("summary","–"))
        self.constraints.configure(text=" | ".join(f"{x['type']}: {x['resource']} → {x['target']}" for x in (c or {}).get("constraints",[])) or "–")
        for t,rows in ((self.nt,(c or {}).get("nodes",[])),(self.rt,(c or {}).get("resources",[]))):
            for i in t.get_children():t.delete(i)
            for row in rows:t.insert("","end",values=tuple(row.get(k,"") for k in t["columns"]))
        if on_success:on_success(res)
    def rolling(self,action):
        n=self.current.get("rolling",{}).get("node")
        if not n:
            messagebox.showinfo(self.title(),self.t("Zuerst lokalen Knoten prüfen.","Check local node first."),parent=self);return
        if not self.confirm_fencing() or not self.ask(
            "Sicherung, Kapazität, unabhängige HA-Dienste (CTDB/DRBD/Kea/VRRP usw.), Datenintegrität und Wartungsfenster geprüft? Keine weiteren Knoten warten.",
            "Verified backups, capacity, independent HA services (CTDB/DRBD/Kea/VRRP etc.), data integrity and maintenance window? No concurrent node maintenance."):return
        d={"node":n,"fencing_tested":True,"workloads_verified":True}
        if action=="plan":
            def preview(res):
                p=res["rolling"]
                win=tk.Toplevel(self);win.title(self.t("APT-Vorschau","APT preview"));win.geometry("800x500");win.transient(self);win.grab_set()
                text=tk.Text(win,wrap="none");text.pack(fill="both",expand=True);text.insert("1.0",p["plan"]);text.configure(state="disabled")
                def apply():
                    if not self.ask("Repos, Paketversionen und Mischbetrieb geprüft, Testcluster erfolgreich? Cluster bleibt im Standby. Konfigurationsdateien werden beibehalten.",
                                    "Repositories, package versions and mixed-version compatibility checked, staging cluster passed? Node stays in standby. Existing configuration files retained."):return
                    if self.field("Exakten lokalen Knotennamen eingeben: "+n,"Type exact local node name: "+n)!=n:return
                    win.destroy();self.job("rolling-upgrade",d|{"hash":p["hash"],"confirm":n,"compatibility_verified":True})
                ttk.Button(win,text=self.t("Update bestätigen …","Approve upgrade …"),command=apply).pack(side="left",padx=8,pady=8)
                ttk.Button(win,text=self.t("Abbrechen","Cancel"),command=win.destroy).pack(side="right",padx=8,pady=8)
            self.job("rolling-plan",d,preview);return
        if action in ("reboot","rejoin"):
            if action=="rejoin" and not self.ask("Alle Dienste, Storage, Replikation und Cluster nach Update/Neustart erfolgreich geprüft?","Verified services, storage, replication and cluster after update/reboot?"):return
            if self.field("Exakten lokalen Knotennamen eingeben: "+n,"Type exact local node name: "+n)!=n:return
            d.update(confirm=n,health_verified=action=="rejoin")
        self.job("rolling-"+action,d)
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
        hosts=self.field("2–16 vorbereitete Knotennamen (Leerzeichen; einschließlich lokalem Knoten)","2–16 prepared node names (spaces; include local node)")
        if not hosts:return
        try:name(cluster);members=nodes(hosts)
        except Error as e:messagebox.showerror(self.title(),str(e),parent=self);return
        if not self.ask("Neuen Cluster auf diesen Knoten starten und beim Booten aktivieren? Nur leere Knoten; isoliertes vertrauenswürdiges Verwaltungsnetz, gleiche hacluster-Kennwörter, DNS/NTP geprüft. Noch keine Ressourcen; Fencing anschließend einrichten.",
                        "Create/start/enable a new cluster on these nodes? Empty nodes only; isolated trusted management network, same hacluster passwords, DNS/NTP verified. No resources yet; configure fencing next."):return
        witness=len(members)==2
        if witness and not self.ask("Zwei Knoten: unabhängigen Zeugen vorbereiten? Ressourcen bleiben bis zur Quorum-Prüfung gesperrt.","Two nodes: independent witness planned? Resources remain blocked until quorum witness verification."):return
        p=self.field("hacluster-Kennwort","hacluster password",True)
        if p:self.job("setup",{"name":cluster,"nodes":hosts,"password":p,"witness_planned":witness})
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
    def optional(self,group):
        missing=self.current.get("optional",{}).get(group)
        if missing is None:
            messagebox.showinfo(self.title(),self.t("Zuerst Status aktualisieren.","Refresh status first."));return
        if missing and self.ask("APT-Pakete installieren? "+", ".join(missing),"Install APT packages? "+", ".join(missing)):
            self.job("optional-install",{"group":group,"packages":missing})
    def setup_witness(self):
        if not self.ask("Separater Zeugenhost, keine Cluster-Mitgliedschaft; PCS/QNetd initialisieren und Dienste starten? Port 2224/5403 nur im Verwaltungsnetz.",
                        "Independent witness host, not a cluster member: initialize PCS/QNetd and start services? Restrict ports 2224/5403 to management network."):return
        p=self.field("hacluster-Kennwort","hacluster password",True)
        if p:self.job("witness-setup",{"independent":True,"password":p})
    def attach_witness(self):
        h=self.field("DNS-Name des unabhängigen Zeugen","Independent witness DNS name")
        if not h:return
        if not self.ask("Leerer Zwei-Knoten-Cluster, unabhängiger Zeuge, DNS/NTP und Vertrauensnetz geprüft?","Empty two-node cluster, independent witness, verified DNS/NTP and trusted network?"):return
        p=self.field("hacluster-Kennwort des Zeugen","Witness hacluster password",True)
        if p:self.job("witness-attach",{"host":h,"password":p,"independent":True})
    def fence_secret(self):
        i=self.field("Fence-Ressourcen-ID","Fence resource ID")
        if not i:return
        p=self.field("BMC-Passwort (auf allen Knoten gleich hinterlegen)","BMC password (stage same value on all nodes)",True)
        if p and self.ask("Lokales root-geschütztes Kennwortskript anlegen? Keine Überschreibung.","Create local root-only password script? No overwrite."):
            self.job("fence-secret",{"id":i,"password":p})
    def fence_add(self):
        fields=[("id","Fence-Ressourcen-ID","Fence resource ID"),("node","Zielknoten (exakt)","Target node (exact)"),("ip","BMC IPv4","BMC IPv4"),("user","BMC-Benutzer","BMC user")]
        d={}
        for k,g,e in fields:
            d[k]=self.field(g,e)
            if not d[k]:return
        try:fence_args(d)
        except Error as e:messagebox.showerror(self.title(),str(e),parent=self);return
        if self.ask("BMC-Zuordnung physisch geprüft, IPMI LAN+ Cipher 17 unterstützt, Kennwortskript auf ALLEN Knoten vorhanden? Nur leerer Cluster.",
                    "Physically verified BMC mapping, IPMI LAN+ cipher 17 supported, password script on ALL nodes? Empty cluster only."):
            self.job("fence-add",d|{"all_secrets_staged":True})
    def fence_test(self):
        n=self.field("Exakten Peer-Knotennamen eingeben (wird neu gestartet!)","Type exact peer node name (will reboot!)")
        if n and self.ask("ACHTUNG: Echter Fencing-Neustart des Knotens "+n+". Keine aktiven Workloads, Wartungsfenster und BMC-Zuordnung überprüft?",
                          "WARNING: real fencing reboot of "+n+". No active workloads, approved maintenance window and verified BMC mapping?"):
            self.job("fence-test",{"node":n,"confirm":n})
    def service(self):
        i=self.field("Ressourcen-ID","Resource ID")
        if not i:return
        s=self.field("Zustandsloser Dienst (apache2, nginx, haproxy, caddy)","Stateless service (apache2, nginx, haproxy, caddy)")
        if s and self.ask("Auf allen Knoten unabhängig eingerichtet, automatischer Dienststart deaktiviert? Ressource bleibt deaktiviert.","Configured independently on all nodes, autostart disabled? Resource remains disabled.") and self.confirm_fencing():
            self.job("service-resource",{"id":i,"service":s,"standalone_disabled":True,"fencing_tested":True})
    def resource(self,action):
        sel=self.rt.selection()
        if not sel:return
        i=self.rt.item(sel[0],"values")[0]
        if self.ask("Abhängigkeiten und exklusiven Besitzer geprüft? Dienstunterbrechung möglich.","Dependencies and exclusive owner verified? Service disruption possible.") and self.confirm_fencing():
            self.job(action,{"id":i,"dependencies_verified":True,"fencing_tested":True})
    def constraint(self,kind):
        a=self.field("Erste Ressource (Start zuerst / Platzierung)","First resource (starts first / placement)")
        if not a:return
        b=self.field("Zweite Ressource (abhängig)","Second resource (dependent)")
        if b and self.confirm_fencing():self.job("constraint",{"kind":kind,"first":a,"second":b,"fencing_tested":True})
    def vrrp(self):
        d={}
        for k,g,e,initial in [
            ("interface","Netzwerkschnittstelle","Network interface","eth0"),
            ("source","Lokale IPv4","Local IPv4",""),("peer","Peer IPv4","Peer IPv4",""),
            ("vip","Freie VIP/Präfix","Unused VIP/prefix",""),("vrid","Gemeinsame VRID (1–255)","Shared VRID (1–255)","51"),
            ("priority","Priorität (unterschiedlich auf beiden Hosts)","Priority (different on both hosts)","100"),
            ("service","Zustandsloser Dienst (apache2/nginx/haproxy/caddy)","Stateless service (apache2/nginx/haproxy/caddy)","haproxy")]:
            d[k]=self.field(g,e,initial=initial)
            if not d[k]:return
        if self.ask("VIP eindeutig frei, keine weiteren Besitzer, nur zustandslose Dienste, VRRP-Protokoll 112 abgesichert? Konfiguration wird nicht gestartet.",
                    "VIP verified unused, exclusive ownership, stateless services only, secure VRRP protocol 112? Configuration not started."):
            d|={"stateless":True,"ip_verified":True}
            try:vrrp_config(d)
            except Error as e:messagebox.showerror(self.title(),str(e),parent=self);return
            self.job("vrrp-create",d)
    def vrrp_action(self,a):
        if self.ask("Keepalived-Zustand ändern? VIP-Verfügbarkeit kann sich ändern.","Change Keepalived state? VIP availability may change."):
            self.job("vrrp-"+a,{"confirm":True})
if __name__=="__main__":
    p=argparse.ArgumentParser(); p.add_argument("--lang",choices=("de","en"),default="de" if (locale.getlocale()[0] or "").startswith("de") else "en")
    Console(p.parse_args().lang=="de").mainloop()
