"""IP address management view within the existing Server Manager."""
from datetime import datetime
import csv
import json
import os
from pathlib import Path
import shutil
import sqlite3
import threading
import tkinter as tk
from tkinter import ttk, messagebox, filedialog
import ipaddress as ip
import time

import ipamcore as core


def local_worker():
    helper=Path(__file__).resolve().with_name("ipamworker.py")
    # Never elevate a source checkout or user-writable Python module tree.
    for p in (helper,helper.with_name("ipamcore.py"),*helper.parents):
        if p.stat().st_uid!=0 or p.stat().st_mode & 0o022:
            raise core.Error("Install Server Manager before using authorized Kea snapshots.")
    auth=shutil.which("i2ksudo")
    if not auth:
        raise core.Error("i2ksudo is required for local Kea snapshots.")
    return json.loads(core.run_command([auth,"/usr/bin/python3","-I",str(helper)],timeout=180))


def stamp(value):
    return datetime.fromtimestamp(value).astimezone().strftime("%Y-%m-%d %H:%M") if value else "—"


KINDS={"static":("Statisch","Static"),"planned":("Geplant","Planned"),"excluded":("Dokumentierter Ausschluss","Documented exclusion"),
       "reservation":("DHCP-Reservierung","DHCP reservation"),"lease":("DHCP-Lease","DHCP lease"),
       "lease-history":("DHCP-Historie","DHCP history"),"dns-a":("DNS A","DNS A"),"dns-aaaa":("DNS AAAA","DNS AAAA"),
       "dns-ptr":("DNS PTR","DNS PTR")}
STATES={"active":("aktiv","active"),"expired":("abgelaufen","expired"),"declined":("abgelehnt","declined"),
        "reclaimed":("zurückgeholt","reclaimed"),"unknown":("unbekannt","unknown"),
        "configured":("konfiguriert","configured"),"documented":("dokumentiert","documented"),
        "observed":("beobachtet","observed")}
FLAGS={"unverified/stale":"ungeprüft/veraltet","different DHCP identifiers":"unterschiedliche DHCP-Kennungen",
       "documented address in DHCP pool":"dokumentierte Adresse im DHCP-Pool",
       "manual/DHCP overlap":"manuell/DHCP überschneiden sich",
       "PTR/forward discrepancy":"PTR/Vorwärtseintrag abweichend",
       "lease has since expired":"Lease inzwischen abgelaufen"}


class IPAM(tk.Toplevel):
    def __init__(self,parent):
        super().__init__(parent)
        self.owner=parent
        self.t=parent.tr
        t=self.t
        self.title(t("IP-Adressverwaltung (IPAM) – Server-Manager","IP address management (IPAM) – Server Manager"))
        self.geometry("1180x730")
        self.minsize(890,560)
        try:
            self.store=core.Store()
        except (OSError,ValueError,sqlite3.Error) as e:
            messagebox.showerror(self.title(),str(e),parent=parent)
            self.destroy()
            return
        self.busy=False
        self.scopes=[]
        self.rows=[]
        self.visible_rows=[]
        self.netmap={}
        self.source_details={}
        self.protocol("WM_DELETE_WINDOW",self.close)
        root=ttk.Frame(self,padding=10)
        root.pack(fill="both",expand=True)
        ttk.Label(root,text=t("IP-Adressverwaltung","IP address management"),
                  style="Title.TLabel").pack(anchor="w")
        ttk.Label(root,text=t("DHCP, DNS und dokumentierte Adressen · Beobachtungen, keine automatische Adressfreigabe",
                             "DHCP, DNS and documented addresses · observations, never automatic address availability"),
                  wraplength=1100).pack(anchor="w",pady=(0,8))
        tabs=ttk.Notebook(root)
        tabs.pack(fill="both",expand=True)
        src=ttk.Frame(tabs,padding=8); nets=ttk.Frame(tabs,padding=8); addr=ttk.Frame(tabs,padding=8)
        tabs.add(src,text=t("Datenquellen","Data sources"))
        tabs.add(nets,text=t("Adressräume","Address spaces"))
        tabs.add(addr,text=t("IP-Adressen","IP addresses"))
        self.status=tk.StringVar()
        ttk.Label(root,textvariable=self.status,wraplength=1080).pack(anchor="w",pady=(8,0))

        bar=ttk.Frame(src); bar.pack(fill="x")
        self.actions=[]
        self.btn(bar,t("Lokales Kea hinzufügen","Add local Kea"),lambda:self.add_source("kea-local"))
        self.btn(bar,t("Kea per SSH …","Kea via SSH …"),lambda:self.add_source("kea-ssh"))
        self.btn(bar,t("DNS-Zone …","DNS zone …"),lambda:self.add_source("dns-zone"))
        self.btn(bar,t("DNS-Adresse …","DNS address …"),lambda:self.add_source("dns-ip"))
        self.btn(bar,t("Entfernen","Remove"),self.delete_source)
        bar2=ttk.Frame(src); bar2.pack(fill="x",pady=4)
        self.btn(bar2,t("Auswahl aktualisieren","Refresh selected"),lambda:self.refresh(False))
        self.btn(bar2,t("Alle aktualisieren","Refresh all"),lambda:self.refresh(True))
        self.sources=self.table(src,("source","status","time"),(t("Quelle","Source"),t("Status","Status"),t("Letzte Beobachtung","Last observation")),(380,420,150),height=10)
        self.sources.bind("<<TreeviewSelect>>",self.show_source_detail)
        self.detail=tk.Text(src,height=6,wrap="word",state="disabled")
        self.detail.pack(fill="x",pady=(6,0))
        ttk.Label(src,text=t("Kea: nur lesender Kontrollsocket oder Memfile-Historie. SSH: vorhandener Schlüssel, geprüfter Hostschlüssel, "
                              "ice2k-servermgr auf dem Ziel sowie sudo -n. DNS: ausdrücklich ausgewählte Server/Zonen, keine Netzwerksuche.",
                              "Kea: read-only control socket or memfile history. SSH: existing key, verified host key, "
                              "ice2k-servermgr on target and sudo -n. DNS: explicitly selected servers/zones, no network sweep."),
                  wraplength=1050).pack(anchor="w",pady=6)

        bar=ttk.Frame(nets); bar.pack(fill="x")
        self.btn(bar,t("Netz hinzufügen …","Add network …"),lambda:self.edit_net(False))
        self.btn(bar,t("Bearbeiten …","Edit …"),lambda:self.edit_net(True))
        self.btn(bar,t("Löschen","Delete"),self.delete_net)
        self.btn(bar,t("Kea-Bereiche übernehmen","Import Kea scopes"),self.import_scopes)
        self.nets=self.table(nets,("cidr","label","site","vlan","observed"),
              (t("Netz (CIDR)","Network (CIDR)"),t("Name","Name"),t("Standort","Site"),"VLAN",t("Kea-Quellen","Kea sources")),
              (240,240,170,65,170),height=10)
        self.nets.bind("<<TreeviewSelect>>",self.show_scope_detail)
        self.scope_detail=tk.Text(nets,height=8,wrap="word",state="disabled")
        self.scope_detail.pack(fill="x",pady=(6,0))
        ttk.Label(nets,text=t("Übernehmen dokumentiert die Netze nur in IPAM. DHCP-Pools und Präfixdelegation stammen aus Beobachtungen. "
                               "Die eigentliche Konfiguration ändern Sie in der DHCP-Verwaltung.",
                               "Import documents networks in IPAM only. DHCP pools and prefix delegation come from observations. "
                               "Change actual configuration in DHCP Management."),wraplength=1050).pack(anchor="w",pady=5)

        bar=ttk.Frame(addr); bar.pack(fill="x")
        ttk.Label(bar,text=t("Netz:","Network:")).pack(side="left")
        self.netvar=tk.StringVar(value=t("Alle Adressen","All addresses"))
        self.netbox=ttk.Combobox(bar,textvariable=self.netvar,state="readonly",width=32)
        self.netbox.pack(side="left",padx=4)
        self.netbox.bind("<<ComboboxSelected>>",lambda _:self.render_addresses())
        ttk.Label(bar,text=t("Suchen:","Search:")).pack(side="left",padx=(10,3))
        self.filter=tk.StringVar()
        ttk.Entry(bar,textvariable=self.filter,width=25).pack(side="left")
        self.filter.trace_add("write",lambda *_:self.render_addresses())
        self.only_flags=tk.BooleanVar()
        ttk.Checkbutton(bar,text=t("Nur Prüfhinweise","Only review flags"),variable=self.only_flags,
                        command=self.render_addresses).pack(side="left",padx=5)

        bar=ttk.Frame(addr);bar.pack(fill="x",pady=4)
        self.btn(bar,t("Adresse dokumentieren …","Document address …"),lambda:self.edit_manual(False))
        self.btn(bar,t("Bearbeiten …","Edit …"),lambda:self.edit_manual(True))
        self.btn(bar,t("Dokumentation löschen","Delete documentation"),self.delete_manual)
        self.btn(bar,t("Unbeobachtete Kandidaten …","Unobserved candidates …"),self.candidates)
        self.btn(bar,t("CSV exportieren …","Export CSV …"),self.export)
        self.addr=self.table(addr,("ip","kind","hostname","identity","source","state","expiry","flags"),
            (t("IP / Präfix","IP / prefix"),t("Typ","Type"),"Hostname",t("Kennung","Identifier"),
             t("Quelle","Source"),t("Zustand","State"),t("Ablauf","Expiry"),t("Prüfhinweis","Review flag")),
            (180,150,180,185,170,100,145,280),height=16)
        self.addr.bind("<<TreeviewSelect>>",self.show_address_detail)
        self.addr_detail=tk.StringVar()
        ttk.Label(addr,textvariable=self.addr_detail,wraplength=1050).pack(anchor="w",pady=4)
        b=ttk.Frame(addr); b.pack(fill="x")
        self.btn(b,t("DHCP-Verwaltung öffnen","Open DHCP Management"),lambda:self.owner.launch("dhcpmgr"))
        self.btn(b,t("DNS-Verwaltung öffnen","Open DNS Management"),lambda:self.owner.launch("dnsmgr"))
        self.update_view()

    def btn(self,bar,label,callback):
        b=ttk.Button(bar,text=label,command=callback)
        b.pack(side="left",padx=3,pady=2)
        self.actions.append(b)
        return b

    def table(self,parent,cols,labels,widths,height):
        area=ttk.Frame(parent);area.pack(fill="both",expand=True)
        tree=ttk.Treeview(area,columns=cols,show="headings",selectmode="browse",height=height)
        for key,label,width in zip(cols,labels,widths):
            tree.heading(key,text=label)
            tree.column(key,width=width,minwidth=60,stretch=False)
        sy=ttk.Scrollbar(area,orient="vertical",command=tree.yview)
        sx=ttk.Scrollbar(area,orient="horizontal",command=tree.xview)
        tree.configure(yscrollcommand=sy.set,xscrollcommand=sx.set)
        tree.grid(row=0,column=0,sticky="nsew");sy.grid(row=0,column=1,sticky="ns");sx.grid(row=1,column=0,sticky="ew")
        area.rowconfigure(0,weight=1);area.columnconfigure(0,weight=1)
        return tree

    def form(self,title,fields):
        win=tk.Toplevel(self);win.title(title);win.transient(self);win.grab_set()
        frame=ttk.Frame(win,padding=12);frame.pack(fill="both",expand=True)
        frame.columnconfigure(1,weight=1)
        vals={}
        for i,(key,label,value,options,readonly) in enumerate(fields):
            ttk.Label(frame,text=label).grid(row=i,column=0,sticky="w",pady=4)
            var=tk.StringVar(value=value);vals[key]=var
            if options:
                entry=ttk.Combobox(frame,textvariable=var,values=options,state="readonly",width=45)
            else:
                entry=ttk.Entry(frame,textvariable=var,width=45,state="readonly" if readonly else "normal")
            entry.grid(row=i,column=1,sticky="ew",padx=5)
        result=[]
        def accept():
            result.append({k:v.get().strip() for k,v in vals.items()});win.destroy()
        ttk.Button(frame,text="OK",command=accept).grid(row=len(fields),column=0,pady=8)
        ttk.Button(frame,text=self.t("Abbrechen","Cancel"),command=win.destroy).grid(row=len(fields),column=1,pady=8,sticky="e")
        self.wait_window(win)
        return result[0] if result else None

    def guard(self,fn):
        try:
            fn()
        except (OSError,ValueError,TypeError,KeyError,sqlite3.Error) as exc:
            messagebox.showerror(self.title(),str(exc),parent=self)

    @staticmethod
    def selection(tree):
        selected=tree.selection()
        return selected[0] if selected else None

    @staticmethod
    def show_text(widget,value):
        widget.configure(state="normal");widget.delete("1.0","end")
        widget.insert("1.0",value);widget.configure(state="disabled")

    def add_source(self,kind):
        t=self.t
        if kind=="kea-local":
            self.guard(lambda:(self.store.add_source(core.source_config(kind)),self.update_view()));return
        if kind=="kea-ssh":
            values=self.form(t("Kea-Server hinzufügen","Add Kea server"),
                [("target","SSH user@host[:port]","","",False)])
            if not values:return
            if not messagebox.askyesno(self.title(),t("Authentifizierter SSH-Zugriff: nur bestehende Schlüssel und bekannter Hostschlüssel. "
                         "Auf dem Ziel muss der installierte IPAM-Lesehelfer per sudo -n erreichbar sein. Quelle speichern?",
                         "Authenticated SSH: use existing keys and verified host key only. The installed read-only helper on target "
                         "must be accessible with sudo -n. Save source?"),parent=self):return
        elif kind=="dns-zone":
            values=self.form(t("DNS-Zone (autorisierter AXFR)","DNS zone (authorized AXFR)"),
                [("target",t("DNS-Server (IP)","DNS server (IP)"),"127.0.0.1","",False),
                 ("param",t("Zone (Forward / Reverse)","Zone (forward / reverse)"),"","",False)])
        else:
            values=self.form(t("Gezielte DNS-Abfrage","Targeted DNS lookup"),
                [("target",t("DNS-Server (IP)","DNS server (IP)"),"127.0.0.1","",False),
                 ("param",t("IP-Adresse","IP address"),"","",False),
                 ("extra",t("Zusätzlicher Hostname (optional)","Additional hostname (optional)"),"","",False)])
        if values:
            self.guard(lambda:(self.store.add_source(core.source_config(kind,**values)),self.update_view()))

    def delete_source(self):
        ident=self.selection(self.sources)
        if ident and messagebox.askyesno(self.title(),self.t("Quelle und letzte Beobachtungen aus IPAM entfernen? Keine Dienständerung.","Remove source and last observations from IPAM? No service change."),parent=self):
            self.guard(lambda:(self.store.delete_source(ident),self.update_view()))

    def refresh(self,all_sources):
        if self.busy:return
        selected=self.selection(self.sources)
        sources=[s for s in self.store.sources() if all_sources or s["id"]==selected]
        if not sources:return
        if not messagebox.askyesno(self.title(),self.t(
                "Gewählte Quellen lesend abfragen? Lokales Kea benötigt ggf. die Administratorfreigabe; DNS-Zonentransfers nur für autorisierte Zonen.",
                "Query selected sources read-only? Local Kea may require administrator authorization; zone transfers only for authorized zones."),parent=self):return
        self.busy=True
        for b in self.actions:b.state(["disabled"])
        self.status.set(self.t("Datenquellen werden abgefragt …","Reading data sources …"))
        # No Tk or SQLite connection use in the background thread.
        import queue
        results=queue.Queue()
        def work():
            for s in sources:
                try:
                    data=core.refresh_source(s,local_worker)
                    results.put((s["id"],core.validate_snapshot(data),""))
                except (OSError,ValueError,TypeError,KeyError,AttributeError) as exc:
                    results.put((s["id"],None,core.clean(exc,500)))
                except Exception:
                    results.put((s["id"],None,"Unexpected inventory error; previous data retained."))
            results.put(None)
        def poll():
            while True:
                try:res=results.get_nowait()
                except queue.Empty:break
                if res is None:
                    self.busy=False
                    for b in self.actions:b.state(["!disabled"])
                    self.update_view()
                    return
                ident,data,error=res
                self.guard(lambda:self.store.result(ident,data,error))
                self.status.set(self.t("Abgefragt: ","Queried: ")+ident)
            self.after(100,poll)
        threading.Thread(target=work,daemon=True).start()
        self.after(100,poll)

    def update_view(self):
        self.scopes,rows,details=self.store.observed()
        self.rows=core.reconcile(rows,self.scopes)
        self.source_details={d["id"]:d for d in details}
        chosen=self.selection(self.sources)
        self.sources.delete(*self.sources.get_children())
        for s in self.store.sources():
            d=self.source_details[s["id"]]
            self.sources.insert("","end",iid=s["id"],values=(s["id"],d["status"],stamp(d["time"])))
        if chosen and self.sources.exists(chosen):self.sources.selection_set(chosen)
        self.show_source_detail()
        chosen=self.selection(self.nets)
        self.nets.delete(*self.nets.get_children())
        nets={n["cidr"]:n for n in self.store.networks()}
        byscope={}
        for s in self.scopes:byscope.setdefault(s["cidr"],set()).add(s["source"])
        self.netmap={cidr:nets.get(cidr,dict(cidr=cidr,label="",site="",vlan="",note="")) for cidr in set(nets)|set(byscope)}
        for cidr,n in sorted(self.netmap.items(),key=lambda x:(core.network(x[0]).version,int(core.network(x[0]).network_address),core.network(x[0]).prefixlen)):
            self.nets.insert("","end",iid=cidr,values=(cidr,n["label"],n["site"],n["vlan"],len(byscope.get(cidr,()))))
        if chosen and self.nets.exists(chosen):self.nets.selection_set(chosen)
        self.show_scope_detail()
        choices=[self.t("Alle Adressen","All addresses")]+list(self.nets.get_children())
        self.netbox.configure(values=choices)
        if self.netvar.get() not in choices:self.netvar.set(choices[0])
        self.render_addresses()
        self.status.set(self.t("Adressbeobachtungen: ","Address observations: ")+str(len(self.rows))+
                        self.t(" · lokal gespeicherte IPAM-Daten; keine Änderungen an DNS/DHCP."," · locally stored IPAM data; no DNS/DHCP changes."))

    def show_source_detail(self,_=None):
        d=self.source_details.get(self.selection(self.sources),{})
        self.show_text(self.detail, d.get("note") or self.t("Quelle auswählen; Daten werden nur nach Anforderung gelesen.","Select a source; data is queried on request."))

    def show_scope_detail(self,_=None):
        cidr=self.selection(self.nets)
        n=self.netmap.get(cidr,{})
        lines=[n.get("note","")]
        for s in self.scopes:
            if s["cidr"]!=cidr:continue
            suffix=self.t(" (ungeprüft/veraltet)"," (unverified/stale)") if s["stale"] else ""
            lines.append(s["source"]+" · ID "+s["id"]+suffix)
            lines.extend("  "+a+" – "+b for a,b in s["pools"])
            lines.extend("  PD "+p["prefix"]+" → /"+str(p["delegated"]) for p in s["pd"])
            usage=core.scope_usage(s,self.rows)
            quality=self.t("Live-Beobachtung","Live observation") if usage["verified"] else self.t("Unvollständig / veraltet","Incomplete / stale")
            lines.append("  "+quality+": "+self.t("beobachtete aktive Adressleasen / Poolkapazität: ","observed active address leases / pool capacity: ")+
                         str(usage["used"])+" / "+str(usage["capacity"]))
            for prefix,used,capacity in usage["pd"]:
                lines.append("  PD "+prefix+": "+str(used)+" / "+str(capacity))
        self.show_text(self.scope_detail,"\n".join(lines))

    def edit_net(self,existing):
        cidr=self.selection(self.nets) if existing else None
        if existing and not cidr:return
        n=self.netmap.get(cidr,{})
        v=self.form(self.t("Adressraum dokumentieren","Document network"),
                    [(k,label,n.get(k,""),"",k=="cidr" and existing) for k,label in
                     (("cidr","CIDR"),("label",self.t("Name","Name")),("site",self.t("Standort","Site")),("vlan","VLAN"),("note",self.t("Notiz","Note")))])
        if v:
            self.guard(lambda:(self.store.save_network(**v,replace=existing),self.update_view()))

    def delete_net(self):
        n=self.selection(self.nets)
        if n and messagebox.askyesno(self.title(),self.t("Nur IPAM-Netzdokumentation löschen? Kea-Bereiche bleiben unverändert.","Delete IPAM network documentation only? Kea scopes stay unchanged."),parent=self):
            self.guard(lambda:(self.store.delete_network(n),self.update_view()))

    def import_scopes(self):
        if self.scopes and messagebox.askyesno(self.title(),self.t("Alle beobachteten Kea-Netze in IPAM dokumentieren? Bestehende Einträge bleiben unverändert.","Document all observed Kea networks in IPAM? Existing metadata is preserved."),parent=self):
            self.guard(lambda:(self.store.import_scopes(self.scopes),self.update_view()))

    def translated_flags(self,flags):
        return "; ".join(FLAGS.get(f,f) for f in flags.split("; ")) if not self.owner.en else flags

    def render_addresses(self):
        if not hasattr(self,"addr"):return
        n=self.netvar.get()
        net=core.network(n) if n in self.netmap else None
        q=self.filter.get().casefold()
        rows=[]
        for r in self.rows:
            if net and not core.contains(net,r["address"]):continue
            if self.only_flags.get() and not r["flags"]:continue
            if q and q not in " ".join(str(x) for x in r.values()).casefold():continue
            rows.append(r)
        self.visible_rows=sorted(rows,key=lambda r:(core.bounds(r["address"])[:2],r["kind"],r["source"]))
        self.addr.delete(*self.addr.get_children())
        # Keep UI responsive with large configurations. Export includes all matches.
        for i,r in enumerate(self.visible_rows[:10000]):
            state=STATES.get(r["state"],(r["state"],r["state"]))[self.owner.en]
            self.addr.insert("","end",iid=str(i),values=(r["address"],KINDS[r["kind"]][self.owner.en],r["hostname"],r["identity"],r["source"],
                 state,stamp(r["expires"]),self.translated_flags(r["flags"])))
        self.addr_detail.set(self.t("Treffer: ","Matches: ")+str(len(self.visible_rows))+
            (self.t(" (erste 10.000 angezeigt; CSV enthält alle Treffer)"," (first 10,000 shown; CSV contains all matches)") if len(self.visible_rows)>10000 else ""))

    def selected_address(self):
        row=self.selection(self.addr)
        return self.visible_rows[int(row)] if row is not None else None

    def show_address_detail(self,_=None):
        r=self.selected_address()
        if r:
            self.addr_detail.set(r["address"]+" · "+r["source"]+" · "+stamp(r["time"])+" · "+r["note"]+" · "+self.translated_flags(r["flags"]))

    def edit_manual(self,existing):
        selected=self.selected_address()
        saved={m["address"]:m for m in self.store.manuals()}
        if existing and (not selected or selected["source"]!="manual"):
            messagebox.showinfo(self.title(),self.t("Nur manuelle Einträge sind bearbeitbar. DNS/DHCP separat verwalten.","Only manual entries are editable. Manage DNS/DHCP separately."),parent=self);return
        m=saved.get(selected["address"],{}) if existing else {}
        nets=[n["cidr"] for n in self.store.networks()]
        if not nets:
            messagebox.showinfo(self.title(),self.t("Zuerst Netz anlegen oder Kea-Bereiche übernehmen.","Create/import a network first."),parent=self);return
        net=m.get("cidr",self.netvar.get())
        if net not in nets:net=nets[0]
        v=self.form(self.t("IP-Adresse dokumentieren","Document IP address"),[
            ("cidr",self.t("Netz","Network"),net,nets,False),
            ("value",self.t("IP-Adresse","IP address"),m.get("address",selected["address"] if selected and "/" not in selected["address"] else ""),"",existing),
            ("kind",self.t("Typ (nur Dokumentation)","Type (documentation only)"),m.get("kind","static"),("static","planned","excluded"),False),
            ("hostname","Hostname",m.get("hostname",""),"",False),
            ("identity",self.t("Gerät / Kennung","Device / identifier"),m.get("identity",""),"",False),
            ("note",self.t("Notiz","Note"),m.get("note",""),"",False)])
        if v:
            self.guard(lambda:(self.store.save_manual(**v,replace=existing),self.update_view()))

    def delete_manual(self):
        r=self.selected_address()
        if r and r["source"]=="manual" and messagebox.askyesno(self.title(),self.t("Nur IPAM-Adressdokumentation löschen?","Delete IPAM address documentation only?"),parent=self):
            self.guard(lambda:(self.store.delete_manual(r["address"]),self.update_view()))

    def candidates(self):
        n=self.netvar.get()
        if n not in self.netmap:
            messagebox.showinfo(self.title(),self.t("Wählen Sie ein Netz.","Select a network."),parent=self);return
        candidates=core.unobserved(n,self.rows,self.scopes)
        messagebox.showinfo(self.t("Keine Verfügbarkeitsgarantie","No availability guarantee"),
            self.t("Erste unbeobachtete Adressen außerhalb bekannter DHCP-/PD-Pools. Daten können fehlen/veraltet sein, "
                   "nicht antwortende Geräte sind nicht erfasst. Vor Nutzung separat prüfen.\n\n",
                   "First unobserved addresses outside known DHCP/PD pools. Data may be missing/stale; nonresponding hosts are not detected. Verify separately before use.\n\n")
            +"\n".join(candidates or ["—"]),parent=self)

    def export(self):
        path=filedialog.asksaveasfilename(parent=self,initialfile="ipam-inventory.csv",defaultextension=".csv",filetypes=[("CSV","*.csv")])
        if path:
            def save():
                with open(path,"w",encoding="utf-8-sig",newline="") as f:
                    csv.writer(f).writerows(core.csv_rows(self.visible_rows))
            self.guard(save)

    def close(self):
        if self.busy:
            messagebox.showinfo(self.title(),self.t("Bitte laufende Abfrage abwarten.","Wait for the current query."),parent=self)
            return
        self.store.close()
        self.destroy()
