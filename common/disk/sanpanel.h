// Original SAN dialog shared by diskmgmt and compmgmt.
#pragma once
#include "../ui/dlg.h"
#include "sancore.h"

inline bool sanDialog(FXWindow* owner, disk::Runner run) {
	using namespace ice2kui;
	Dlg d(owner,"SAN-Speicher / iSCSI / NVMe-oF");
	san::State state;
	bool changed=false;
	text(&d,"SAN-Inventar, Multipath, iSCSI und NVMe-oF. Keine LUN-Partitionierung oder Trennung.");
	auto* tabs=new FXTabBook(&d,NULL,0,TABBOOK_NORMAL|LAYOUT_FILL_X|LAYOUT_FILL_Y);
	auto page=[&](const char* name){
		new FXTabItem(tabs,name,NULL);
		return new FXVerticalFrame(tabs,FRAME_RAISED|FRAME_THICK|LAYOUT_FILL_X|LAYOUT_FILL_Y,0,0,0,0,6,6,6,6,0,4);
	};
	auto* p=page("LUNs / Multipath");
	auto* maps=listBox(p,140,{{"Map",110},{"WWID",260},{"Kernel",75},{"Zustand",80},{"Zugriff",55},{"Größe",75},{"Aktive Pfade",90},{"Hersteller",130}});
	auto* mapStatus=new FXLabel(p,"",NULL,JUSTIFY_LEFT);
	p=page("Multipath-Pfade");
	auto* paths=listBox(p,200,{{"Gerät",90},{"WWID",240},{"H:C:T:L",90},{"DM",75},{"Checker",90},{"Gerät",80},{"Map",100}});
	auto* pathStatus=new FXLabel(p,"",NULL,JUSTIFY_LEFT);
	p=page("SAN-Geräte");
	auto* devices=listBox(p,200,{{"Gerät",180},{"Typ",75},{"Transport",85},{"WWN",220},{"H:C:T:L",90},{"Größe",85}});
	auto* devStatus=new FXLabel(p,"",NULL,JUSTIFY_LEFT);
	p=page("iSCSI-Ziele");
	auto* top=row(p);
	label(top,"Portal:");
	auto* portalField=field(top,"",24);
	label(top,"Hostname/IP[:Port]");
	auto* nodes=listBox(p,150,{{"Portal",200},{"TPGT",65},{"Target",510}});
	auto* nodeStatus=new FXLabel(p,"",NULL,JUSTIFY_LEFT);
	auto* controls=row(p);
	label(controls,"iSCSI-Interface:");
	auto* ifaceField=field(controls,"default",16);
	p=page("iSCSI-Sitzungen");
	auto* sessions=listBox(p,170,{{"SID",55},{"Transport",80},{"Portal",200},{"TPGT",60},{"Target",430}});
	auto* sessionStatus=new FXLabel(p,"",NULL,JUSTIFY_LEFT);
	auto* sessionButtons=row(p);
    p=page("NVMe-oF-Pfade");
    auto* npaths=listBox(p,170,{{"Subsystem",125},{"NQN",240},{"Controller",90},{"Transport",75},{"Adresse",210},{"Zustand",80},{"ANA",80}});
    auto* nvmeStatus=new FXLabel(p,"",NULL,JUSTIFY_LEFT);
    auto* hostStatus=new FXLabel(p,"",NULL,JUSTIFY_LEFT);
    auto* nvmeButtons=row(p);
    p=page("NVMe-oF-Ziele");
    auto* nfields=row(p);
    label(nfields,"Transport (tcp/rdma):");auto* ntransport=field(nfields,"tcp",7);
    label(nfields,"Discovery-IP:");auto* naddress=field(nfields,"",19);
    label(nfields,"Port:");auto* nport=field(nfields,"4420",6);
    auto* nsourceRow=row(p);
    label(nsourceRow,"Lokale Quell-IP (optional):");auto* nsource=field(nsourceRow,"",23);
    auto* ntargets=listBox(p,150,{{"Transport",80},{"Ziel-IP",180},{"Port",60},{"NQN",310},{"Typ",120},{"Sicherheit",125}});
    auto* nTargetStatus=new FXLabel(p,"Nur TCP/RDMA, isoliertes vertrauenswürdiges SAN. Keine TLS-/DH-CHAP-Einrichtung.",NULL,JUSTIFY_LEFT);
    auto* ncontrols=row(p);
    std::vector<disk::NvmeTarget> discovered;
    std::vector<disk::NvmePath> fabricPaths;
    std::vector<std::string> lastDiscovery;
    std::string lastSource;
	auto* bottom=row(&d);

	auto refresh=[&]{
		d.getApp()->beginWaitCursor();
		state=san::collect(run);
		d.getApp()->endWaitCursor();
		maps->clearItems(); paths->clearItems(); devices->clearItems(); nodes->clearItems(); sessions->clearItems(); npaths->clearItems();
		for(auto& m:state.maps) maps->appendItem(fx(m.name+"\t"+m.wwid+"\t"+m.device+"\t"+m.state+"\t"+m.access+"\t"+m.size+"\t"+m.activePaths+"\t"+m.product));
		for(auto& a:state.paths) paths->appendItem(fx(a.device+"\t"+a.wwid+"\t"+a.hctl+"\t"+a.dmState+"\t"+a.checker+"\t"+a.state+"\t"+a.map));
		for(auto& a:state.devices) devices->appendItem(fx(a.path+"\t"+a.type+"\t"+a.transport+"\t"+a.wwid+"\t"+a.hctl+"\t"+disk::formatSize(a.size)));
		for(auto& t:state.nodes) nodes->appendItem(fx(t.portal+"\t"+t.tpg+"\t"+t.name));
		for(auto& s:state.sessions) sessions->appendItem(fx(s.id+"\t"+s.transport+"\t"+s.target.portal+"\t"+s.target.tpg+"\t"+s.target.name));
		mapStatus->setText(state.mapsOk?"Multipath-Maps (Kernel-/Daemonstatus)":"multipathd nicht erreichbar – multipath-tools separat einrichten.");
		pathStatus->setText(state.pathsOk?"Multipath-Pfade (Checker- und Gerätezustand)":"Multipath-Pfade nicht lesbar.");
		devStatus->setText(state.devicesOk?"Kernel-Geräte, FC/iSCSI/NVMe-oF; unbekannte NVMe-Transporte geschützt.":"lsblk-Abfrage fehlgeschlagen.");
		nodeStatus->setText(state.nodesOk?"Gespeicherte Zielportale; keine Anmeldedaten angezeigt.":"iscsiadm nicht verfügbar / Abfrage fehlgeschlagen.");
		sessionStatus->setText(state.sessionsOk?"Aktive Sitzungen; kein Logout in dieser Konsole.":"iSCSI-Sitzungen nicht lesbar.");
        fabricPaths.clear();
        for(auto& q:state.nvmePaths) if(q.transport!="pcie") {
            fabricPaths.push_back(q);
            npaths->appendItem(fx(q.subsystem+"\t"+q.nqn+"\t"+q.controller+"\t"+q.transport+"\t"+q.address+"\t"+q.state+"\t"+q.ana));
        }
        nvmeStatus->setText(fx(state.nvmeOk?"NVMe-Fabrics-Subsysteme / Pfade; native Multipath: "+state.nvmeMultipath:"nvme-cli nicht verfügbar oder Status nicht lesbar."));
        hostStatus->setText(fx("Host-NQN: "+(state.nvmeHost.empty()?"nicht verfügbar":state.nvmeHost)));
	};
	auto action=[&](const std::vector<std::string>& args){
		if(args.empty()) { d.fail("Ungültige Eingabe."); return; }
		d.getApp()->beginWaitCursor();
		std::string raw;
		int rc=run(args,raw);
		d.getApp()->endWaitCursor();
		if(rc!=0) ice2kui::error(&d,MBOX_OK,"SAN","Vorgang meldet Fehler %d. Ziel, Dienst, Berechtigungen und Systemprotokoll prüfen.\nNach einem Timeout kann der Vorgang noch laufen; zuerst aktualisieren.",rc);
		changed=true;
		refresh();
	};
	d.button(top,"Suchen / SendTargets",[&]{
		auto args=san::discovery(trimmed(portalField->getText()));
		if(args.empty()) { d.fail("Geben Sie einen gültigen Portal-Host oder eine IPv4/IPv6-Adresse ein.");return; }
		if(question(&d,MBOX_YES_NO,"iSCSI","SendTargets-Discovery starten und nur neue Node-Einträge anlegen? Keine automatische Anmeldung.")==MBOX_CLICKED_YES)
			action(args);
	});
	d.button(controls,"Ausgewähltes Ziel verbinden",[&]{
		int i=nodes->currentRow();
		if(i<0 || i>=(int)state.nodes.size()) { d.fail("Ziel auswählen.");return; }
		auto t=state.nodes[i];
		const auto iface=trimmed(ifaceField->getText());
		auto args=san::login(t,iface);
		if(args.empty()) { d.fail("Ungültiges Target oder iSCSI-Interface.");return; }
		if(question(&d,MBOX_YES_NO,"iSCSI","Mit %s über %s, Interface %s verbinden?\nNur für diesen Host zugewiesene LUNs verbinden. Keine Änderungen am Dateisystem.",t.name.c_str(),t.portal.c_str(),iface.c_str())!=MBOX_CLICKED_YES) return;
		std::string raw;
		if(run({"timeout","15","iscsiadm","-m","node"},raw)!=0) { d.fail("Ziel konnte nicht erneut geprüft werden.");return; }
		auto current=san::parseTargets(raw);
		if(std::none_of(current.begin(),current.end(),[&](const auto& a){return san::same(a,t);})) { d.fail("Ziel hat sich geändert. Aktualisieren.");return; }
		action(args);
	});
	d.button(sessionButtons,"Ausgewählte Sitzung neu einlesen",[&]{
		int i=sessions->currentRow();
		if(i<0 || i>=(int)state.sessions.size()) { d.fail("Sitzung auswählen.");return; }
		auto s=state.sessions[i];
		if(question(&d,MBOX_YES_NO,"iSCSI","Sitzung %s auf neue LUNs prüfen?",s.id.c_str())!=MBOX_CLICKED_YES) return;
		std::string raw;
		if(run({"timeout","15","iscsiadm","-m","session"},raw)!=0) { d.fail("Sitzung nicht mehr lesbar.");return; }
		auto current=san::parseSessions(raw);
		if(std::none_of(current.begin(),current.end(),[&](const auto& a){return a.id==s.id && san::same(a.target,s.target);})) { d.fail("Sitzung hat sich geändert. Aktualisieren.");return; }
		action(san::rescan(s));
	});
    d.button(nvmeButtons,"SMART / Health lesen",[&]{
        int i=npaths->currentRow();if(i<0||i>=(int)fabricPaths.size()){d.fail("Controller auswählen.");return;}
        auto q=fabricPaths[i];
        if(q.controller.rfind("nvme",0)!=0||!san::digits(q.controller.substr(4))){d.fail("Ungültiger Controller.");return;}
        std::string raw;
        if(run({"timeout","15","nvme","list-subsys","-o","json"},raw)!=0){d.fail("Controllerstatus nicht lesbar.");return;}
        auto cur=disk::parseNvmePaths(raw);
        if(std::none_of(cur.begin(),cur.end(),[&](const auto& a){return a.controller==q.controller&&a.nqn==q.nqn&&a.transport==q.transport&&a.address==q.address;})){d.fail("Controller geändert. Aktualisieren.");return;}
        raw.clear();
        if(run({"timeout","20","nvme","smart-log","/dev/"+q.controller,"-o","json"},raw)!=0){d.fail("SMART-/Health-Log nicht verfügbar.");return;}
        ice2kui::information(&d,MBOX_OK,"NVMe Health","%s",raw.c_str());
    });
    d.button(nvmeButtons,"nvme-cli installieren...",[&]{
        std::string plan;
        if(run({"apt-get","-s","--no-remove","install","nvme-cli"},plan)!=0 || plan.find("\nRemv ")!=std::string::npos || plan.find("\nPurg ")!=std::string::npos){d.fail("APT-Vorschau fehlgeschlagen oder Paketentfernung geplant.");return;}
        if(question(&d,MBOX_YES_NO,"NVMe-oF","Debian-APT-Paket installieren? Dienst-/Host-NQN-Änderungen durch Paket möglich. Wartungsfenster prüfen.\n\n%s",plan.c_str())!=MBOX_CLICKED_YES)return;
        std::string now;
        if(run({"apt-get","-s","--no-remove","install","nvme-cli"},now)!=0||now!=plan){d.fail("Paketplan geändert. Erneut prüfen.");return;}
        action({"env","DEBIAN_FRONTEND=noninteractive","apt-get","-y","--no-remove","install","nvme-cli"});
    });
    auto formDiscovery=[&]{
        return san::nvmeDiscover(trimmed(ntransport->getText()),trimmed(naddress->getText()),trimmed(nport->getText()),trimmed(nsource->getText()));
    };
    d.button(nsourceRow,"Discovery",[&]{
        auto args=formDiscovery();
        if(args.empty()){d.fail("TCP/RDMA, gültige IP-Adressen und Port angeben.");return;}
        if(question(&d,MBOX_YES_NO,"NVMe-oF","Discovery am angegebenen Speicher-Portal starten? Keine automatische Anmeldung; nur vertrauenswürdiges SAN.")!=MBOX_CLICKED_YES)return;
        d.getApp()->beginWaitCursor();
        std::string raw;int rc=run(args,raw);
        d.getApp()->endWaitCursor();
        ntargets->clearItems();discovered.clear();lastDiscovery.clear();
        if(rc!=0){d.fail("NVMe Discovery fehlgeschlagen. Netzwerk, Host-NQN und ggf. Authentifizierung am Storage prüfen.");return;}
        discovered=disk::parseNvmeDiscovery(raw);
        lastDiscovery=args;lastSource=trimmed(nsource->getText());
        for(const auto& t:discovered)ntargets->appendItem(fx(t.transport+"\t"+t.address+"\t"+t.service+"\t"+t.nqn+"\t"+t.subtype+"\t"+t.security+" "+t.sectype));
        nTargetStatus->setText(discovered.empty()?"Keine lesbaren Discovery-Einträge.":"Nur explizit ausgewähltes, zulässiges Subsystem verbinden.");
    });
    d.button(ncontrols,"Ausgewähltes Subsystem verbinden",[&]{
        int i=ntargets->currentRow();
        if(i<0||i>=(int)discovered.size()||lastDiscovery.empty()||formDiscovery()!=lastDiscovery){d.fail("Discovery neu ausführen und Ziel auswählen.");return;}
        auto t=discovered[i];auto args=san::nvmeConnect(t,lastSource);
        if(args.empty()){d.fail("Discovery-Eintrag nicht zulässig. Keine Verbindungen mit erforderlicher/unklarer Sicherheit oder unbekanntem Transport.");return;}
        if(question(&d,MBOX_YES_NO,"NVMe-oF","Subsystem %s über %s %s:%s verbinden?\nNur diesem Host zugewiesene Namespace-LUNs, isoliertes Netz und Zugriffsrechte geprüft. Keine automatische Persistenz.",t.nqn.c_str(),t.transport.c_str(),t.address.c_str(),t.service.c_str())!=MBOX_CLICKED_YES)return;
        std::string raw;
        if(run(lastDiscovery,raw)!=0){d.fail("Discovery konnte nicht erneut geprüft werden.");return;}
        auto fresh=disk::parseNvmeDiscovery(raw);
        if(std::none_of(fresh.begin(),fresh.end(),[&](const auto& a){return san::sameNvme(a,t);})){d.fail("Ziel hat sich geändert. Aktualisieren.");return;}
        action(args);
    });
	d.button(bottom,"Aktualisieren",refresh);
	d.button(bottom,"Schließen",[&]{d.handle(&d,FXSEL(SEL_COMMAND,FXDialogBox::ID_ACCEPT),NULL);});
	refresh();
	d.execute(PLACEMENT_OWNER);
	return changed;
}
