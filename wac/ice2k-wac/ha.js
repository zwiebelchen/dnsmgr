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
    const haViews=window.haViews={};
    haViews.smb=function(S){
        return workerPage(S,"smb","SMB3 und Dateiserver-HA","ice2k-cli",d=>{
            const actions=d.managed_ctdb===true ? h("div",{class:"commands"},
                d.locks_safe===true ? button("CTDB starten",()=>guarded(S,"smb","start",S.label,"CTDB lokal starten","Identischer Cluster, korrekter OCFS2-Mount und VIP-Eigentum geprüft.")) : null,
                button("Lokales SMB/CTDB stoppen",()=>guarded(S,"smb","stop",S.label,"Lokales SMB/CTDB stoppen","Andere Knoten, aktive Clients und verfügbare Freigaben geprüft."))) :
                h("p",{class:"note"},"Keine vom Assistenten verwaltete CTDB-Konfiguration: nur Status.");
            const locks=d.locks_safe===false ? h("p",{class:"error"},String(d.lock_reason||"")) : null;
            return [facts([["Samba-Version",arr(d.version).join(".")||null],["Serverrolle",d.role],["Continuous Availability","Experimentell"]]),
                ...section("SMB-Einstellungen",facts(Object.entries(d.settings||{}))),
                ...section("Freigaben",table(["Name","Pfad","Verschlüsselung","CA"],arr(d.shares).map(x=>[x.share,x.path,x.encryption,x.ca]))),
                ...section("Dienste",facts(Object.entries(d.services||{}))),actions,locks,
                ...section("CTDB-Status",block(d.ctdb_status)),...section("CTDB Public IPs",block(d.ctdb_ips)),
                ...section("OCFS2",table(["Mountpoint","Quelle","Dateisystem","UUID"],arr(d.ocfs2).map(x=>[x.target,x.source,x.fstype,x.uuid]))),
                ...section("O2CB",block(d.o2cb))];
        });
    };
    haViews.drbd=function(S){
        return workerPage(S,"drbd","DRBD Speicherreplikation","ice2k-cli",d=>[
            facts([["Kernelmodul",d.kernel],["Utilities",d.utilities||null],["DRBD-Dienst",d.drbd_service],["Konfigurierte Ressourcen",arr(d.configurations).join(", ")]]),
            h("p",{class:"note"},"Nur Status. Einrichtung in Datenträgerverwaltung / Failover-Cluster; keine Web-Promotion oder Initial-Synchronisation."),
            d.resources===null?h("p",{class:"error"},d.message||"Runtime-Status unbekannt."):table(["Ressource","Rolle","Minor","Disk-State","Quorum","Diskless"],arr(d.resources).flatMap(r=>arr(r.devices).map(x=>[r.name,r.role,x.minor,x["disk-state"],x.quorum,x.client]))),
            ...section("Replikation",table(["Ressource","Peer","Verbindung","Peer-Rolle","Replikation","Peer-Disk","Out of sync"],arr(d.resources).flatMap(r=>arr(r.connections).flatMap(c=>arr(c.peer_devices).map(x=>[r.name,c.name||c["peer-node-id"],c["connection-state"],c["peer-role"],x["replication-state"],x["peer-disk-state"],x["out-of-sync"]]))))),
            d.legacy ? block(d.legacy) : null]);
    };
    haViews.san=function(S){
        const dest=h("div"),commands=[
            ["DM-Multipath-Maps",["timeout","15","multipathd","show","maps"]],
            ["FC/iSCSI-Pfade",["timeout","15","multipathd","show","paths"]],
            ["iSCSI-Sitzungen",["timeout","15","iscsiadm","-m","session"]],
            ["NVMe-Subsysteme / ANA",["timeout","15","nvme","list-subsys","-o","json"]],
            ["NVMe-Namespaces",["timeout","15","nvme","list","-o","json"]],
            ["NVMe native Multipath",["cat","/sys/module/nvme_core/parameters/multipath"]]];
        for(const [name,args] of commands){
            const out=h("div",null,"Wird abgefragt …");
            ui.put(dest,section(name,out));
            S.busy(S.run(args,{admin:true})).then(t=>{if(S.alive())ui.fill(out,block(t.trim()||"Keine Einträge."));},ex=>{if(S.alive())ui.fill(out,h("p",{class:"note"},"Nicht verfügbar: "+ui.message(ex)));});
        }
        return [h("div",{class:"commands"},button("Aktualisieren",S.reload)),h("p",{class:"note"},"Nur Inventar auf ausgewähltem Server. Discovery/Verbindungen und geschützte Datenträgerverwaltung in diskmgmt/compmgmt."),dest];
    };
    haViews.migration=function(S){
        const out=h("div",null,"Wird abgefragt …"),field=(name,label,value="")=>({name,label,value});
        const perform=(a,d)=>{if(!S.alive())throw new Error("Serveransicht gewechselt.");return S.busy(query(S,"migration",a,d));};
        const refresh=()=>perform("status",{}).then(d=>{
            if(!S.alive())return;
            const install=g=>perform("package-plan",{group:g}).then(p=>ui.panel({title:"Migrationspakete installieren",ok:"Installieren",danger:true,
                text:[h("p",null,"Zielserver: "+S.label+" · SSH-Dienst kann bei Paketinstallation starten. Firewall und Zugang prüfen."),block(p.plan)],
                fields:[field("confirm","Exakt eingeben: "+g),{name:"maintenance",type:"check",label:"Wartungsfenster / SSH-Start bestätigt"}],run:v=>perform("package-apply",{...v,group:g,hash:p.hash})}).then(ok=>{if(ok)refresh();}),ui.fail);
            const generate=()=>ui.panel({title:"Dedizierten SSH-Schlüssel erzeugen",ok:"Erzeugen",text:"Nur privater Migrationsschlüssel dieses Zielservers; kein bestehender Schlüssel überschrieben.",
                fields:[field("confirm","Exakt eingeben: generate")],run:v=>perform("generate",v)}).then(ok=>{if(ok)refresh();});
            const auth=(revoke=false)=>ui.panel({title:revoke?"Quellschlüssel entziehen":"Quellverzeichnis lesend freigeben",danger:true,ok:revoke?"Entziehen":"Autorisieren",
                text:"Quellserver: "+S.label+". "+(revoke?"Nur verwalteter Schlüssel wird entfernt.":"Root-SSH-Schlüssel ausschließlich mit rrsync -ro für das gewählte Daten-Unterverzeichnis; kein Shell-Zugriff. Quell-SSH muss dies erlauben. Schlüssel nach Migration entziehen."),
                fields:[...(revoke?[]:[field("source","Quellpfad, z.B. /srv/share")]),field("key","Öffentlicher Ziel-Ed25519-Schlüssel"),field("confirm","Fingerabdruck des Zielschlüssels"),
                    ...(revoke?[]:[{name:"read_verified",type:"check",label:"Quellverzeichnis und Root-Lesezugriff für diesen Zielschlüssel geprüft"}])],
                run:v=>perform(revoke?"revoke":"authorize",v)}).then(ok=>{if(ok)refresh();});
            const migrate=(cfg={},verify=false)=>{
                let req,plan;
                return ui.panel({title:verify?"Staging prüfen (Checksumme)":"Migration inventarisieren / Vorschau",ok:"Prüfen",text:"Zielserver: "+S.label+". Kein Live-Share überschreiben. Quellschlüssel muss für genau das gewünschte Verzeichnis autorisiert sein.",
                    fields:[field("job","Jobname",cfg.job||""),field("host","Quellhostname / IPv4",cfg.host||""),field("port","SSH-Port",String(cfg.port||22)),field("host_key","Ed25519-Hostkey des Quellservers",cfg.host_key||""),
                        field("fingerprint","Hostkey-Fingerabdruck (am Quellserver prüfen)",cfg.fingerprint||""),field("parent","Vorhandenes root-geschütztes Ziel-Elternverzeichnis",cfg.parent||"/srv/migration")],
                    run:async v=>{req=v;plan=await perform(verify?"verify":"preview",v);}}).then(ok=>{
                    if(!ok||!S.alive())return;
                    if(verify)return ui.panel({title:"Checksum-Vergleich (nur Vorschau, keine Löschung)",text:[h("p",null,"Änderungen und zusätzliche Zieldateien prüfen. Unsichere Links, Geräte und besondere Rechte werden übersprungen/geändert."),block(plan.preview)],ok:"Schließen",run:()=>{}});
                    return ui.panel({title:"In privates Staging übertragen",ok:"Übertragen",danger:true,
                        text:[h("p",null,"Ziel: "+plan.config.directory+"/data. Quelle bleibt unverändert. Kein Entfernen zusätzlicher Dateien; bei erneutem Lauf nur dieses Staging aktualisieren. Lange Übertragungen können dauern."),block(plan.preview)],
                        fields:[field("confirm","Exakt eingeben: "+plan.config.job),{name:"ids_verified",type:"check",label:"Quellschlüssel, Zielkapazität, UID/GID/ACL-Zuordnung und isoliertes Staging geprüft"}],
                        run:async v=>{const r=await perform("transfer",{...req,...v,hash:plan.hash});if(S.alive())ui.panel({title:"Übertragung beendet",text:block(r.summary),ok:"Schließen",run:()=>{}});}}).then(ok2=>{if(ok2)refresh();});
                });
            };
            const keyBlock=(name,v)=>v?[h("p",null,name+": "+v.fingerprint),block(v.key)]:h("p",{class:"note"},name+" nicht verfügbar.");
            ui.fill(out,[
                h("p",{class:"note"},"Samba/Linux-Dateimigration: Quelle und Ziel nacheinander in diesem Register auswählen. Freigabepfade im bestehenden Register Dateifreigaben inventarisieren. Kein Identitäts-/DNS-Cutover, keine automatische Freigabe."),
                h("div",{class:"commands"},button("Zielpakete installieren",()=>install("target")),button("Quellpakete installieren",()=>install("source"))),
                ...section("Zielserver",keyBlock("Öffentlicher Zielschlüssel",d.target_key)),
                !d.target_key?button("Zielschlüssel erzeugen",generate):button("Migration vorbereiten",()=>migrate()),
                ...section("Quellserver",keyBlock("Öffentlicher SSH-Hostkey",d.host_key)),
                h("p",null,"SSH-Dienst: "+d.sshd+" · rrsync: "+text(d.rrsync)),
                h("div",{class:"commands"},button("Lesenden Zielschlüssel autorisieren",()=>auth()),button("Zielschlüssel entziehen",()=>auth(true))),
                ...section("Staging-Aufträge",table(["Job","Quelle","Ziel","Aktion"],arr(d.jobs).filter(x=>x.config).map(x=>[x.config.job,x.config.host,x.config.directory,h("div",{class:"commands"},
                    button("Erneute Vorschau / Transfer",()=>migrate(x.config)),button("Checksum-Vergleich",()=>migrate(x.config,true)))])))]);
        },ex=>{if(S.alive())ui.fill(out,h("p",{class:"error"},"Speichermigration nicht verfügbar: "+ui.message(ex)));});
        refresh();return [h("div",{class:"commands"},button("Aktualisieren",refresh)),out];
    };
    const JIT_WORKER="/usr/lib/ice2k/haops/jit_worker.py";
    const jitTime=t=>Number.isFinite(t)?new Date(t*1000).toLocaleString():"–";
    const jitId=x=>typeof x==="string"&&/^[a-f0-9]{24}$/.test(x);
    haViews.jit=function(S){
        const out=h("div",null,"Wird abgefragt …");
        const perform=(a,d)=>{if(!S.alive())throw new Error("Serveransicht gewechselt.");return S.busy(query(S,"jit",a,d));};
        const refresh=()=>perform("status",{}).then(d=>{
            if(!S.alive())return;
            const grant=()=>{
                let plan,req;
                return ui.panel({title:"Zeitlich begrenzte Aufgabe",ok:"Vorschau",text:"Zielserver: "+S.label,
                    fields:[{name:"user",label:"Lokales Benutzerkonto"},{name:"service",label:"Dienst",type:"select",options:d.services.map(x=>[x,x])},
                        {name:"action",label:"Aufgabe",type:"select",options:[["status","Dienststatus"],["logs","Letzte 100 Journal-Einträge"],["restart","Dienst neu starten"]]},
                        {name:"minutes",label:"Dauer in Minuten (5–120)",value:"30"}],
                    run:async v=>{req=v;plan=await perform("plan",v);}}).then(ok=>{
                    if(!ok||!S.alive())return;
                    return ui.panel({title:"Befristete Rechte bestätigen",ok:"Erteilen",danger:true,
                        text:[h("p",null,"Zielserver: "+S.label+" · "+plan.minutes+" Minuten ab Bestätigung. Nur dieser Befehl, ohne erneute sudo-Kennwortabfrage. Journal kann vertrauliche Daten enthalten; Neustart kann Dienste unterbrechen."),block(plan.command.join(" "))],
                        fields:[{name:"confirm",label:"Exakt eingeben: "+plan.user},{name:"scope_verified",type:"check",label:"Berechtigung, sensibles Log/vertrauenswürdige Dienstkonfiguration und Auswirkungen geprüft"}],
                        run:v=>perform("grant",{...req,...v,hash:plan.hash})}).then(ok2=>{if(ok2)refresh();});
                });
            };
            const revoke=r=>ui.panel({title:"Recht entziehen",ok:"Entziehen",danger:true,text:"Zielserver: "+S.label+"; bereits laufende Prozesse werden nicht beendet.",
                fields:[{name:"confirm",label:"Exakt eingeben: "+r.id}],run:v=>perform("revoke",{id:r.id,confirm:v.confirm})}).then(ok=>{if(ok)refresh();});
            const install=()=>perform("install-plan",{}).then(p=>ui.panel({title:"sudo installieren",ok:"Installieren",danger:true,
                text:[h("p",null,"Zielserver: "+S.label+" · Debian-APT-Vorschau. Installation kann lokale Authentifizierungsregeln ändern."),block(p.plan)],
                fields:[{name:"confirm",label:"Exakt eingeben: sudo"},{name:"maintenance",type:"check",label:"Wartungsfenster und Authentifizierungsregeln geprüft"}],
                run:v=>perform("install-apply",{...v,hash:p.hash})}).then(ok=>{if(ok)refresh();}),ui.fail);
            ui.fill(out,[
                h("p",{class:"note"},"Nur lokale interaktive Konten und vordefinierte Aufgaben, kein AD-PAM oder Domain-Admin. Ablauf wird unabhängig von der GUI durch sudo und den Worker geprüft. Abgelaufene Einträge können entfernt werden."),
                d.sudo?button("Aufgabe befristet erteilen",grant):button("sudo / visudo installieren",install),
                table(["Konto","Aufgabe","Ende","Aktiv","Lease-ID","Aktion"],arr(d.leases).map(r=>[r.user||"Ungültig",(r.action||"")+" "+(r.service||""),jitTime(r.expires),r.active,r.id,jitId(r.id)?button("Entziehen",()=>revoke(r)):"–"]))]);
        },ex=>{if(S.alive())ui.fill(out,h("p",{class:"error"},"Verwaltung benötigt ice2k-cli und Administratorzugriff: "+ui.message(ex)));});
        refresh();return [h("div",{class:"commands"},button("Aktualisieren",refresh)),out];
    };
    haViews.jitMine=function(S){
        const out=h("div",null,"Wird abgefragt …");
        const refresh=()=>S.busy(S.run(["/usr/bin/python3","-I",JIT_WORKER,"--mine"],{admin:false})).then(core.haReply).then(d=>{
            if(!S.alive())return;
            const exec=r=>ui.confirm("Aufgabe ausführen",r.action+" "+r.service+" auf "+S.label,"Ausführen",async()=>{
                if(!S.alive()||!jitId(r.id))throw new Error("Serveransicht gewechselt / Lease ungültig.");
                const v=core.haReply(await S.busy(S.run(["/usr/bin/sudo","-n","/usr/bin/python3","-I",JIT_WORKER,"--execute",r.id],{admin:false})));
                if(S.alive())ui.panel({title:"Aufgabe: "+r.service+" (Exit "+v.exit+")",text:block(v.output),ok:"Schließen",run:()=>{}});
            }).then(ok=>{if(ok)refresh();});
            ui.fill(out,[h("p",{class:"note"},"Eigene, lokal genehmigte Aufgaben; Server prüft Ablauf und Konto erneut."),
                table(["Aufgabe","Ende","Aktiv","Aktion"],arr(d.leases).map(r=>[r.action+" "+r.service,jitTime(r.expires),r.active,r.active&&jitId(r.id)?button("Ausführen",()=>exec(r)):"–"]))]);
        },ex=>{if(S.alive())ui.fill(out,h("p",{class:"error"},"Eigene Aufgaben nicht verfügbar: "+ui.message(ex)));});
        refresh();return [h("div",{class:"commands"},button("Aktualisieren",refresh)),out];
    };
    const cquery=(S,action,data={})=>query(S,"container",action,data).then(r=>{
        if(!Object.hasOwn(r,"value"))throw new Error("Unbekannte Container-Antwort.");
        return r.value;
    });
    function containers(S,engine){return cquery(S,"containers",{engine});}
    const portText=p=>Array.isArray(p)?p.map(x=>typeof x==="object"?[x.host_ip,x.host_port,x.container_port,x.protocol].filter(v=>v!=null).join(":"):String(x)).join(", "):p;
    const input=(name,label,value="")=>({name,label,value});
    const check=(name,label)=>({name,label,type:"check",value:false});
    function containerPage(S){
        const reload=()=>{if(S.alive())S.reload();};
        const refresh=(dest,p,render)=>S.busy(p).then(v=>{if(S.alive())ui.fill(dest,render(v));},
            ex=>{if(S.alive())ui.fill(dest,h("p",{class:"error",role:"alert"},"Nicht verfügbar: "+ui.message(ex)+" (ice2k-cli auf Zielserver prüfen)."));});
        const perform=(a,d)=>{if(!S.alive())throw new Error("Serveransicht gewechselt.");return S.busy(cquery(S,a,d));};
        const confirm=(label,ident,action,data,description="")=>ui.panel({title:label,ok:"Ausführen",danger:true,
            text:"Zielserver: "+S.label+". "+description,fields:[input("confirm","Exakt eingeben: "+ident)],
            run:v=>{if(v.confirm!==ident)throw new Error("Bestätigung fehlt.");return perform(action,{...data,confirm:v.confirm});}}).then(ok=>{if(ok)reload();});
        const preview=(label,fields,planAction,applyAction,data,target,render,extra={})=>{
            let p,d;
            return ui.panel({title:label,ok:"Vorschau",text:"Zielserver: "+S.label,fields,run:async v=>{d={...data,...v};p=await perform(planAction,d);}})
                .then(ok=>{if(!ok||!S.alive())return;const ident=target(p,d);
                    return ui.panel({title:label+" – bestätigen",danger:true,ok:"Anwenden",text:[h("p",{class:"note"},"Zielserver: "+S.label),block(render(p))],
                    fields:[input("confirm","Exakt eingeben: "+ident),...(extra.maintenance?[check("maintenance","Wartungsfenster und möglichen Dienststart bestätigen")]:[])],run:v=>{if(v.confirm!==ident||(extra.maintenance&&!v.maintenance))throw new Error("Bestätigung fehlt.");return perform(applyAction,{...d,...extra,...v,hash:p.hash,confirm:v.confirm});}}).then(ok2=>{if(ok2)reload();});
                });
        };
        function install(group){
            return preview("Pakete installieren",[],"packages-plan","packages-apply",{group},()=>group,p=>p.plan,{maintenance:true});
        }
        const formFields=(compose=false)=>[
            ...(compose?[input("project","Projektname (klein geschrieben)")]:[]),
            input("name",compose?"Dienstname (klein geschrieben)":"Containername"),
            input("image","Vollständiges lokales Image","docker.io/library/nginx:stable"),
            input("host_ip","Bind-Adresse (kein Wildcard)","127.0.0.1"),input("host_port","Host-Port (optional)"),input("container_port","Container-Port (optional)"),
            {name:"protocol",label:"Protokoll",type:"select",value:"tcp",options:[["tcp","TCP"],["udp","UDP"]]},
            check("expose","LAN-Freigabe an gewählter lokaler IP ausdrücklich erlauben"),
            input("volume","Vorhandenes benanntes lokales Volume (optional)"),input("target","Pfad im Container (optional)"),
            {name:"restart",label:"Neustartregel",type:"select",value:"no",options:[["no","Nein"],["unless-stopped","Unless stopped"],["on-failure","On failure"]]}];
        function host(){
            const dest=h("div",null,"Wird abgefragt …");
            refresh(dest,cquery(S,"status"),r=>[
                table(["Engine","Installiert","Bereit","Dienst","Compose"],Object.entries(r).map(([k,v])=>[k,v.installed?"Ja":"Nein",v.ready?"Ja":"Nein",v.service,v.compose?"Ja":"Nein"])),
                h("div",{class:"commands"},button("Docker / Compose installieren",()=>install("docker")),button("Podman installieren",()=>install("podman")),
                    button("Podman Compose installieren",()=>install("podman-compose")),
                    r.docker&&r.docker.installed&&!r.docker.ready?button("Docker-Dienst starten",()=>confirm("Docker starten","docker","docker-start",{},"Nur lokaler Docker-Service, kein Socket im Netzwerk.")):null),
                h("p",{class:"note"},"APT-Vorschau ohne Paketentfernung. Paketinstallationen können Dienste starten. Podman ist hier daemonless/rootful; keine fremden Rootless-Container.")]);
            return dest;
        }
        function enginePage(e){
            const dest=h("div"),list=h("div",null,"Wird abgefragt …"),imgs=h("div",null,"Wird abgefragt …"),vols=h("div",null,"Wird abgefragt …"),nets=h("div",null,"Wird abgefragt …");
            const action=(r,a,label)=>confirm(label,r.name,"container-action",{engine:e,id:r.id,operation:a},a==="rm"?"Nur beendeter Container, keine Volumes löschen.":"Verbindungen können unterbrochen werden.");
            const logs=r=>perform("container-action",{engine:e,id:r.id,operation:"logs"}).then(x=>{if(S.alive())ui.panel({title:"Letzte Meldungen: "+r.name,text:block(x.logs),ok:"Schließen",run:()=>{}});},ui.fail);
            refresh(list,containers(S,e),rows=>table(["Name","Image","Status","Ports","Aktionen"],rows.map(r=>[r.name,r.image,r.status||r.state,portText(r.ports),h("div",{class:"commands"},
                r.state==="running"?button("Stoppen",()=>action(r,"stop","Container stoppen")):button("Starten",()=>action(r,"start","Container starten")),
                r.state==="running"?button("Neustart",()=>action(r,"restart","Container neu starten")):button("Entfernen",()=>action(r,"rm","Beendeten Container entfernen")),
                button("Protokoll",()=>logs(r)))])));
            refresh(imgs,cquery(S,"images",{engine:e}),rows=>table(["Image","ID","Größe"],rows.map(r=>[arr(r.names).join(", "),r.id,r.size])));
            refresh(vols,cquery(S,"volumes",{engine:e}),rows=>table(["Name","Treiber"],rows.map(r=>[r.name,r.driver])));
            refresh(nets,cquery(S,"networks",{engine:e}),rows=>table(["Name","Treiber"],rows.map(r=>[r.name,r.driver])));
            const pull=()=>ui.panel({title:"Image herunterladen",text:"Ziel: "+S.label+" · "+e+". Nur vertrauenswürdige Images auswählen; keine Anmeldung an privaten Registries im Browser.",ok:"Herunterladen",fields:[input("image","Image-Referenz","docker.io/library/nginx:stable"),input("confirm","Image-Referenz erneut eingeben")],run:v=>perform("pull",{engine:e,...v})}).then(ok=>{if(ok)reload();});
            const resource=kind=>ui.panel({title:kind==="volume"?"Lokales Volume anlegen":"Bridge-Netzwerk anlegen",text:"Ziel: "+S.label+" · "+e,fields:[input("name","Name"),input("confirm","Name erneut eingeben")],run:v=>perform("resource-create",{engine:e,kind,...v})}).then(ok=>{if(ok)reload();});
            ui.put(dest,h("div",{class:"commands"},button("Container erstellen",()=>preview("Container erstellen",formFields(),"run-plan","run-apply",{engine:e},p=>p.name,p=>JSON.stringify(p.args,null,2))),button("Image herunterladen",pull)));
            ui.put(dest,section("Container",list));ui.put(dest,section("Images",imgs));ui.put(dest,section("Volumes",[button("Volume anlegen",()=>resource("volume")),vols]));
            ui.put(dest,section("Netzwerke",[button("Bridge-Netzwerk anlegen",()=>resource("network")),nets]));return dest;
        }
        function compose(){
            const dest=h("div"),all=h("div",null,"Wird abgefragt …"),managed=h("div",null,"Wird abgefragt …");
            refresh(all,cquery(S,"compose-list"),rows=>table(["Projekt","Status","Dateien"],rows.map(r=>[r.Name,r.Status,r.ConfigFiles])));
            const act=(r,a,label)=>confirm(label,r.project,"project-action",{project:r.project,operation:a},a==="down"?"Entfernt nur Projektcontainer/Netzwerk, keine benannten Volumes.":"Keine Build-/Pull-Automatik; vorhandene Container werden nicht erzwungen neu erstellt.");
            refresh(managed,cquery(S,"projects"),rows=>table(["Projekt","Dienste","Aktionen"],rows.map(r=>[r.project,arr(r.services).join(", "),r.valid?h("div",{class:"commands"},
                button("Up",()=>act(r,"up","Projekt starten")),button("Stop",()=>act(r,"stop","Projekt stoppen")),button("Down",()=>act(r,"down","Projektcontainer entfernen"))):"Dateien geändert/ungültig"])));
            ui.put(dest,h("p",{class:"note"},"Docker Compose: vorhandene Projekte als Inventar. Eigene Projekte aus Formularen, gleiche Projektnamen für weitere Dienste (nur ohne vorhandene Projektcontainer). Nur lokale Images und vorhandene benannte Volumes; keine Bind-Mounts oder privilegierten Container."));
            ui.put(dest,button("Projekt erstellen / Dienst hinzufügen",()=>preview("Compose-Dienst hinzufügen",formFields(true),"project-plan","project-apply",{},p=>p.project,p=>p.config)));
            ui.put(dest,section("Verwaltete Projekte",managed));ui.put(dest,section("Alle Docker-Compose-Projekte",all));return dest;
        }
        return [title("Container"),h("div",{class:"commands"},button("Aktualisieren",reload)),ui.tabs([["Container-Host",host],["Docker",()=>enginePage("docker")],["Podman",()=>enginePage("podman")],["Docker Compose",compose]])];
    }
    tools.push({id:"containers",title:"Container",icon:"apps",open:containerPage});
    tools.push({id:"remoteapp",title:"RemoteApp / RD-Gateway",icon:"server",open(S){
        const dest=h("div"),svc=h("div",null,"Wird abgefragt …"),broker=h("div",null,"Wird abgefragt …"),gateway=h("div",null,"Wird abgefragt …");
        const queryUnits=(args,el)=>S.busy(S.run(args,{admin:false})).then(t=>{if(S.alive())ui.fill(el,block(t.trim()||"Keine passenden Dienste."));},ex=>{if(S.alive())ui.fill(el,h("p",{class:"note"},"Status nicht verfügbar: "+ui.message(ex)));});
        queryUnits(["systemctl","list-units","--all","--type=service","--no-legend","--plain","--no-pager","xrdp*.service","weston*.service"],svc);
        queryUnits(["systemctl","--user","list-units","--all","--type=service","--no-legend","--plain","--no-pager","ice2k-rdbroker@*.service"],broker);
        S.busy(containers(S,"docker")).then(rows=>{if(S.alive())ui.fill(gateway,table(["Container","Image","Status","Ports"],rows.filter(r=>/rdpgw|rdgateway/.test(r.image.toLowerCase()+" "+r.name.toLowerCase())).map(r=>[r.name,r.image,r.status||r.state,portText(r.ports)])));},
            ex=>{if(S.alive())ui.fill(gateway,h("p",{class:"note"},"Docker-Status nicht verfügbar: "+ui.message(ex)));});
        ui.put(dest,section("xrdp / Weston – Systemdienste",svc));ui.put(dest,section("Connection Broker – angemeldeter Benutzer",broker));ui.put(dest,section("RD-Gateway – passende Docker-Container",gateway));
        return [title("RemoteApp / RD-Gateway"),h("div",{class:"commands"},button("Aktualisieren",S.reload)),
            h("p",{class:"note"},"Inventar; kein Ende-zu-Ende-TLS-/OIDC-Test. Broker anderer Benutzer werden nicht abgefragt. Einrichtung in remoteapp / rdgateway."),dest];
    }});
})();
