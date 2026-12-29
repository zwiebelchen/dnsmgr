// Original SAN dialog shared by diskmgmt and compmgmt.
#pragma once
#include "../ui/dlg.h"
#include "sancore.h"

inline bool sanDialog(FXWindow* owner, disk::Runner run) {
	using namespace ice2kui;
	Dlg d(owner,"SAN-Speicher / iSCSI-Initiator");
	san::State state;
	bool changed=false;
	text(&d,"SAN-Inventar, Multipath-Zustand und iSCSI-Verbindungen. Keine LUN-Partitionierung oder Trennung.");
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
	p=page("FC / iSCSI-Geräte");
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
	auto* bottom=row(&d);

	auto refresh=[&]{
		d.getApp()->beginWaitCursor();
		state=san::collect(run);
		d.getApp()->endWaitCursor();
		maps->clearItems(); paths->clearItems(); devices->clearItems(); nodes->clearItems(); sessions->clearItems();
		for(auto& m:state.maps) maps->appendItem(fx(m.name+"\t"+m.wwid+"\t"+m.device+"\t"+m.state+"\t"+m.access+"\t"+m.size+"\t"+m.activePaths+"\t"+m.product));
		for(auto& a:state.paths) paths->appendItem(fx(a.device+"\t"+a.wwid+"\t"+a.hctl+"\t"+a.dmState+"\t"+a.checker+"\t"+a.state+"\t"+a.map));
		for(auto& a:state.devices) devices->appendItem(fx(a.path+"\t"+a.type+"\t"+a.transport+"\t"+a.wwid+"\t"+a.hctl+"\t"+disk::formatSize(a.size)));
		for(auto& t:state.nodes) nodes->appendItem(fx(t.portal+"\t"+t.tpg+"\t"+t.name));
		for(auto& s:state.sessions) sessions->appendItem(fx(s.id+"\t"+s.transport+"\t"+s.target.portal+"\t"+s.target.tpg+"\t"+s.target.name));
		mapStatus->setText(state.mapsOk?"Multipath-Maps (Kernel-/Daemonstatus)":"multipathd nicht erreichbar – multipath-tools separat einrichten.");
		pathStatus->setText(state.pathsOk?"Multipath-Pfade (Checker- und Gerätezustand)":"Multipath-Pfade nicht lesbar.");
		devStatus->setText(state.devicesOk?"Kernel-Geräte, auch einzelne FC-/iSCSI-Pfade":"lsblk-Abfrage fehlgeschlagen.");
		nodeStatus->setText(state.nodesOk?"Gespeicherte Zielportale; keine Anmeldedaten angezeigt.":"iscsiadm nicht verfügbar / Abfrage fehlgeschlagen.");
		sessionStatus->setText(state.sessionsOk?"Aktive Sitzungen; kein Logout in dieser Konsole.":"iSCSI-Sitzungen nicht lesbar.");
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
	d.button(bottom,"Aktualisieren",refresh);
	d.button(bottom,"Schließen",[&]{d.handle(&d,FXSEL(SEL_COMMAND,FXDialogBox::ID_ACCEPT),NULL);});
	refresh();
	d.execute(PLACEMENT_OWNER);
	return changed;
}
