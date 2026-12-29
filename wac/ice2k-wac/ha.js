// HA/storage/container tools for the currently connected server.
// Calls fixed, packaged workers over the same Cockpit host and authorization.
// Never fetch scripts from a remote host or render state as HTML.
(function () {
    "use strict";
    const h = ui.h, title = t => h("h2",null,t), text = v => v === null || v === undefined ? "Unbekannt" : typeof v === "boolean" ? (v ? "Ja" : "Nein") : String(v);
    const arr = x => Array.isArray(x) ? x : [];
    const facts = rows => h("div",{class:"facts"},rows.map(([k,v])=>h("div",null,h("span",null,k),text(v))));
    const section = (name,body) => [h("h3",null,name),body];
    const table = (heads,rows) => h("div",{class:"grid"},h("table",null,h("thead",null,h("tr",null,heads.map(x=>h("th",null,x)))),
        h("tbody",null,rows.length ? rows.map(r=>h("tr",null,r.map(x=>h("td",null,x instanceof Node?x:text(x))))) :
            h("tr",null,h("td",{colspan:String(heads.length),class:"empty"},"Keine Einträge (sofern Status verfügbar).")))));
    const block = s => h("pre",null,text(s));
    const button = (label,fn,disabled=false) => h("button",{onclick:fn,disabled},label);
    const query = (S,kind,action="status",data={}) => {
        const c=core.haRequest(kind,action,data);
        return S.run(c.args,c.options).then(core.haReply);
    };
    function guarded(S,kind,action,ident,message,extra) {
        return ui.panel({title:message,ok:"Ausführen",danger:true,text:"Zielserver: "+S.label+". Änderungen können Verbindungen oder Dienste unterbrechen.",
            fields:[{name:"confirm",label:"Zur Bestätigung eingeben: "+ident},
                {name:"checks",type:"check",label:extra}],
            run:v=>{
                if (!S.alive()) throw new Error("Serveransicht gewechselt.");
                if(v.confirm!==ident || v.checks!==true) throw new Error("Bestätigung fehlt.");
                const data= kind==="cluster" ? (action==="standby" || action==="unstandby" ? {node:ident,fencing_tested:true} :
                    {id:ident,fencing_tested:true,dependencies_verified:true}) : {confirm:true,cluster_verified:true};
                return S.busy(query(S,kind,action,data));
            }}).then(ok=>{if(ok && S.alive()) S.reload();});
    }
    function workerPage(S,kind,label,pkg,render) {
        const out=h("div",null,h("p",{class:"note"},"Status wird abgefragt …"));
        const refresh=async()=>{
            try {
                const d=await S.busy(query(S,kind));
                if(kind==="cluster"&&!Object.hasOwn(d,"cluster") || kind==="smb"&&(!Array.isArray(d.shares)||!d.services) || kind==="drbd"&&!Object.hasOwn(d,"resources"))throw new Error("Unbekanntes Worker-Format.");
                if(S.alive())ui.fill(out,render(d));
            }
            catch(ex){if(S.alive())ui.fill(out,h("p",{class:"error",role:"alert"},
                "Status nicht verfügbar. Auf "+S.label+" "+pkg+" installieren bzw. Administratorzugriff prüfen. "+ui.message(ex)));}
        };
        refresh();
        return [title(label),h("div",{class:"commands"},button("Aktualisieren",S.reload)),out];
    }

    tools.push({id:"cluster",title:"Failover-Cluster",icon:"network",open(S){
        return workerPage(S,"cluster","Failover-Cluster","ice2k-clustermgr",d=>{
            const c=d.cluster;
            if(!c) return [h("p",{class:"note"},d.message||"Clusterstatus unbekannt."),facts(Object.entries(d.services||{})),h("p",null,"Fehlende Pakete: "+arr(d.missing).join(", "))];
            const ready=core.haReady(c);
            const act=(a,id,label,check)=>button(label,()=>guarded(S,"cluster",a,id,label,check),!ready);
            const nodes=arr(c.nodes).map(n=>[n.name,text(n.online),text(n.standby),text(n.unclean),text(n.maintenance),
                n.online===true && n.maintenance===false ? act(n.standby?"unstandby":"standby",n.name,n.standby?"Standby beenden":"Standby","Fencing real getestet, Quorum und verbleibende Ressourcen/Knoten geprüft.") : "–"]);
            const resources=arr(c.resources).map(r=>[r.id,r.agent,r.role,r.nodes,text(r.failed),
                Object.hasOwn(c.simple||{},r.id) ? act(r.active?"disable":"enable",r.id,r.active?"Deaktivieren":"Aktivieren","Fencing real getestet; Abhängigkeiten geprüft, kein konkurrierender Ressourcenbesitzer.") : "Nur Status"]);
            const w=c.witness||{};
            return [facts([["Quorum vorhanden",c.quorate],["STONITH aktiv konfiguriert",c.stonith_enabled],["Sichere Quorum-Policy",c.quorum_policy_safe],
                ["Wartungsmodus",c.maintenance],["Fence-Geräte",arr(c.fence_devices).join(", ")]]),
                h("p",{class:"note"},ready?"Aktionen erfordern erneute Prüfung im Backend und bestätigtes reales Fencing.":"Status unvollständig oder Sicherheitsbedingungen nicht erfüllt: Aktionen gesperrt."),
                ...section("Knoten",table(["Name","Online","Standby","Unclean","Wartung","Aktion"],nodes)),
                ...section("Ressourcen",table(["ID","Agent","Rolle","Knoten","Fehler","Aktion"],resources)),
                ...section("Quorum-Zeuge",block(JSON.stringify(w,null,2))),
                ...section("Abhängigkeiten",table(["ID","Typ","Ressource","Ziel","Score"],arr(c.constraints).map(x=>[x.id,x.type,x.resource,x.target,x.score]))),
                ...section("Dienste",facts(Object.entries(d.services||{})))];
        });
    }});
    tools.push({id:"smbha",title:"SMB3 und Dateiserver-HA",icon:"files",open(S){
        return workerPage(S,"smb","SMB3 und Dateiserver-HA","ice2k-smbmgr",d=>{
            const actions=d.managed_ctdb===true ? h("div",{class:"commands"},
                button("CTDB starten",()=>guarded(S,"smb","start",S.label,"CTDB lokal starten","Identischer Cluster, korrekter OCFS2-Mount und VIP-Eigentum geprüft.")),
                button("Lokales SMB/CTDB stoppen",()=>guarded(S,"smb","stop",S.label,"Lokales SMB/CTDB stoppen","Andere Knoten, aktive Clients und verfügbare Freigaben geprüft."))) :
                h("p",{class:"note"},"Keine vom Assistenten verwaltete CTDB-Konfiguration: nur Status.");
            return [facts([["Samba-Version",arr(d.version).join(".")||null],["Serverrolle",d.role],["Continuous Availability","Experimentell"]]),
                ...section("SMB-Einstellungen",facts(Object.entries(d.settings||{}))),
                ...section("Freigaben",table(["Name","Pfad","Verschlüsselung","CA"],arr(d.shares).map(x=>[x.share,x.path,x.encryption,x.ca]))),
                ...section("Dienste",facts(Object.entries(d.services||{}))),actions,
                ...section("CTDB-Status",block(d.ctdb_status)),...section("CTDB Public IPs",block(d.ctdb_ips)),
                ...section("OCFS2",table(["Mountpoint","Quelle","Dateisystem","UUID"],arr(d.ocfs2).map(x=>[x.target,x.source,x.fstype,x.uuid]))),
                ...section("O2CB",block(d.o2cb))];
        });
    }});
    tools.push({id:"drbd",title:"DRBD Speicherreplikation",icon:"storage",open(S){
        return workerPage(S,"drbd","DRBD Speicherreplikation","ice2k-drbdmgr",d=>[
            facts([["Kernelmodul",d.kernel],["Utilities",d.utilities||null],["DRBD-Dienst",d.drbd_service],["Konfigurierte Ressourcen",arr(d.configurations).join(", ")]]),
            h("p",{class:"note"},"Nur Status. Einrichtung und Cluster-Anbindung in drbdmgr; keine Web-Promotion oder Initial-Synchronisation."),
            d.resources===null?h("p",{class:"error"},d.message||"Runtime-Status unbekannt."):table(["Ressource","Rolle","Minor","Disk-State","Quorum","Diskless"],arr(d.resources).flatMap(r=>arr(r.devices).map(x=>[r.name,r.role,x.minor,x["disk-state"],x.quorum,x.client]))),
            ...section("Replikation",table(["Ressource","Peer","Verbindung","Peer-Rolle","Replikation","Peer-Disk","Out of sync"],arr(d.resources).flatMap(r=>arr(r.connections).flatMap(c=>arr(c.peer_devices).map(x=>[r.name,c.name||c["peer-node-id"],c["connection-state"],c["peer-role"],x["replication-state"],x["peer-disk-state"],x["out-of-sync"]]))))),
            d.legacy ? block(d.legacy) : null]);
    }});
    function containers(S,engine) {
        return S.run(engine==="docker"?["docker","ps","-a","--no-trunc","--format","{{json .}}"]:["podman","ps","-a","--no-trunc","--format","json"],{admin:true}).then(t=>core.containerRows(engine,t));
    }
    tools.push({id:"containers",title:"Container",icon:"apps",open(S){
        const body=h("div");
        const edit=(r,action)=>ui.panel({title:(action==="start"?"Starten: ":"Stoppen: ")+r.name,ok:"Ausführen",danger:true,
            text:"Ziel: "+S.label+" · "+r.engine+". Bestehender Container; kein Image-Download oder Löschen.",
            fields:[{name:"confirm",label:"Zur Bestätigung den Containernamen eingeben: "+r.name}],run:v=>{
                if(!S.alive()||v.confirm!==r.name)throw new Error("Bestätigung fehlt.");
                return S.busy(S.run(core.containerCommand(r.engine,action,r.id),{admin:true}));
            }}).then(ok=>{if(ok&&S.alive())S.reload();});
        for(const engine of ["docker","podman"]){
            const dest=h("div",null,"Wird abgefragt …");
            ui.put(body,section(engine==="docker"?"Docker":"Podman (rootful)",dest));
            S.busy(containers(S,engine)).then(rows=>{if(S.alive())ui.fill(dest,table(["Name","Image","Status","Ports","Aktion"],rows.map(r=>[r.name,r.image,r.status||r.state,r.ports,
                ["running","exited","created","stopped","configured"].includes(r.state)?button(r.state==="running"?"Stoppen":"Starten",()=>edit(r,r.state==="running"?"stop":"start")):"–"])));},
                ex=>{if(S.alive())ui.fill(dest,h("p",{class:"note"},engine+" nicht verfügbar: "+ui.message(ex)));});
        }
        const compose=h("div",null,"Wird abgefragt …");
        S.busy(S.run(["docker","compose","ls","--all","--format","json"],{admin:true})).then(t=>{
            const rows=JSON.parse(t);
            if(!Array.isArray(rows))throw new Error("Compose-Status unbekannt.");
            if(S.alive())ui.fill(compose,table(["Projekt","Status","Dateien"],rows.map(r=>[r.Name,r.Status,r.ConfigFiles])));
        }).catch(ex=>{if(S.alive())ui.fill(compose,h("p",{class:"note"},"Compose nicht verfügbar: "+ui.message(ex)));});
        return [title("Container"),h("div",{class:"commands"},button("Aktualisieren",S.reload)),h("p",{class:"note"},"Nur bestehende systemweite Docker- und rootful Podman-Container. Rootless-Container anderer Benutzer und Erstellung/Deployment sind nicht enthalten."),body,...section("Docker Compose",compose)];
    }});
    tools.push({id:"remoteapp",title:"RemoteApp / RD-Gateway",icon:"server",open(S){
        const dest=h("div"),svc=h("div",null,"Wird abgefragt …"),broker=h("div",null,"Wird abgefragt …"),gateway=h("div",null,"Wird abgefragt …");
        const queryUnits=(args,el)=>S.busy(S.run(args,{admin:false})).then(t=>{if(S.alive())ui.fill(el,block(t.trim()||"Keine passenden Dienste."));},ex=>{if(S.alive())ui.fill(el,h("p",{class:"note"},"Status nicht verfügbar: "+ui.message(ex)));});
        queryUnits(["systemctl","list-units","--all","--type=service","--no-legend","--plain","--no-pager","xrdp*.service","weston*.service"],svc);
        queryUnits(["systemctl","--user","list-units","--all","--type=service","--no-legend","--plain","--no-pager","ice2k-rdbroker@*.service"],broker);
        S.busy(containers(S,"docker")).then(rows=>{if(S.alive())ui.fill(gateway,table(["Container","Image","Status","Ports"],rows.filter(r=>/rdpgw|rdgateway/.test(r.image.toLowerCase()+" "+r.name.toLowerCase())).map(r=>[r.name,r.image,r.status||r.state,r.ports])));},
            ex=>{if(S.alive())ui.fill(gateway,h("p",{class:"note"},"Docker-Status nicht verfügbar: "+ui.message(ex)));});
        ui.put(dest,section("xrdp / Weston – Systemdienste",svc));ui.put(dest,section("Connection Broker – angemeldeter Benutzer",broker));ui.put(dest,section("RD-Gateway – passende Docker-Container",gateway));
        return [title("RemoteApp / RD-Gateway"),h("div",{class:"commands"},button("Aktualisieren",S.reload)),
            h("p",{class:"note"},"Inventar; kein Ende-zu-Ende-TLS-/OIDC-Test. Broker anderer Benutzer werden nicht abgefragt. Einrichtung in remoteapp / rdgateway."),dest];
    }});
})();
