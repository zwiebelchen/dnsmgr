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
    };
    haViews.drbd=function(S){
        return workerPage(S,"drbd","DRBD Speicherreplikation","ice2k-cli",d=>[
            facts([["Kernelmodul",d.kernel],["Utilities",d.utilities||null],["DRBD-Dienst",d.drbd_service],["Konfigurierte Ressourcen",arr(d.configurations).join(", ")]]),
            h("p",{class:"note"},"Nur Status. Einrichtung in Datenträgerverwaltung / Failover-Cluster; keine Web-Promotion oder Initial-Synchronisation."),
            d.resources===null?h("p",{class:"error"},d.message||"Runtime-Status unbekannt."):table(["Ressource","Rolle","Minor","Disk-State","Quorum","Diskless"],arr(d.resources).flatMap(r=>arr(r.devices).map(x=>[r.name,r.role,x.minor,x["disk-state"],x.quorum,x.client]))),
            ...section("Replikation",table(["Ressource","Peer","Verbindung","Peer-Rolle","Replikation","Peer-Disk","Out of sync"],arr(d.resources).flatMap(r=>arr(r.connections).flatMap(c=>arr(c.peer_devices).map(x=>[r.name,c.name||c["peer-node-id"],c["connection-state"],c["peer-role"],x["replication-state"],x["peer-disk-state"],x["out-of-sync"]]))))),
            d.legacy ? block(d.legacy) : null]);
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
