// Eigenschaften eines Computerkontos: Allgemein, Betriebssystem, Mitglied von,
// Kennwortreplikationsrichtlinie (nur RODC), Standort, Verwaltet von.
// Texte aus dsprop.dll und dsadmin.dll (Windows Server 2008 R2).
#pragma once
#include "rodcpanel.h"

namespace computerprops {
using namespace ice2kui;
inline void show(FXWindow* owner, const DomainInfo& domain, const DirObject& obj) {
	const std::string dn = (obj.dn + "," + domain.baseDN).text();
	std::vector<pso::Record> rows;
	if (!psopanel::search(dn, "base", "(objectClass=computer)", { "objectClass", "sAMAccountName", "dNSHostName", "description", "userAccountControl", "operatingSystem", "operatingSystemVersion",
	                      "operatingSystemServicePack", "memberOf", "location", "managedBy", "primaryGroupID", "serverReferenceBL" }, rows) || rows.size() != 1) {
		ice2kui::error(owner, MBOX_OK, "Active Directory", "Das Active Directory-Objekt konnte nicht angezeigt werden.");
		return;
	}
	const pso::Record r = rows[0];
	auto v = [&](const char* k) { return pso::first(r, k); };
	int64_t uac = 0;
	pso::integer(v("useraccountcontrol"), uac);
	const bool ro = uac & 0x04000000, dc = uac & 0x2000;
	const std::vector<GroupEntry> candidates = listMemberCandidates(domain);

	Dlg d(owner, "Eigenschaften von " + obj.name);
	FXHorizontalFrame* buttons = d.buttons();
	FXTabBook* tabs = new FXTabBook(&d, NULL, 0, TABBOOK_NORMAL | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	auto page = [&](const char* t) { new FXTabItem(tabs, t, NULL, TAB_TOP_NORMAL, 0,0,0,0, 8,8,2,2); return new FXVerticalFrame(tabs, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10, 0,6); };
	auto shown = [&](FXComposite* p, const char* t, const std::string& x) { FXTextField* f = propLabeledField(p, t, 210); f->setText(x.c_str()); f->setEditable(FALSE); f->setBackColor(f->getApp()->getBaseColor()); return f; };

	FXVerticalFrame* p = page("Allgemein");
	FXHorizontalFrame* head = row(p);
	new FXLabel(head, "", sharedPngIcon(resico_server), LAYOUT_CENTER_Y);
	label(head, obj.name);
	new FXHorizontalSeparator(p, SEPARATOR_GROOVE | LAYOUT_FILL_X);
	shown(p, "Computername (Prä-Windows 2000):", v("samaccountname").substr(0, v("samaccountname").find('$')));
	shown(p, "DNS-&Name:", v("dnshostname"));
	shown(p, "&Funktion:", ro ? "Schreibgeschützter Domänencontroller" : dc ? "Domänencontroller" : "Arbeitsstation oder Server");
	// CN=RODC1,CN=Servers,CN=<Standort>,CN=Sites,...
	const std::string ref = v("serverreferencebl");
	if (!ref.empty()) shown(p, "Standort:", dnLeafName(adops::dnRest(adops::dnRest(ref))).text());
	FXTextField* desc = propLabeledField(p, "Be&schreibung:", 210);
	desc->setText(v("description").c_str());

	p = page("Betriebssystem");
	shown(p, "Na&me:", v("operatingsystem"));
	shown(p, "V&ersion:", v("operatingsystemversion"));
	shown(p, "&Service Pack:", v("operatingsystemservicepack"));

	std::vector<std::string> groups;
	auto range = r.equal_range("memberof");
	for (auto i = range.first; i != range.second; ++i) groups.push_back(i->second);
	new FXTabItem(tabs, "Mitglied von", NULL, TAB_TOP_NORMAL, 0,0,0,0, 8,8,2,2);
	DnListPanel* member = new DnListPanel(tabs, "&Mitglied von:", groups, candidates, "Gruppen auswählen", true, dn, domain.realm);
	const std::string pg = v("primarygroupid");
	text(member, fx("Primäre Gruppe: " + std::string(pg == "515" ? "Domänencomputer" : pg == "516" ? "Domänencontroller" : pg == "521" ? "Schreibgeschützte Domänencontroller" : "RID " + pg)));

	if (ro && ice2kedition::tools() >= ice2kedition::Srv08) rodcpanel::page(d, tabs, domain, dn, candidates);

	p = page("Standort");
	FXTextField* loc = propLabeledField(p, "&Standort:");
	loc->setText(v("location").c_str());

	new FXTabItem(tabs, "Verwaltet von", NULL, TAB_TOP_NORMAL, 0,0,0,0, 8,8,2,2);
	ManagedByPanel* by = new ManagedByPanel(tabs, domain, v("managedby"));

	auto save = [&]() -> bool {
		std::string mods, others;
		auto attr = [&](const char* n, const std::string& old, const std::string& now) {
			if (old == now) return;
			mods += std::string("replace: ") + n + "\n" + (now.empty() ? "" : ldifAttrLine(n, now)) + "-\n";
		};
		attr("description", v("description"), trimmed(desc->getText()));
		attr("location", v("location"), trimmed(loc->getText()));
		if (lowerCopy(by->getManagerDn()) != lowerCopy(v("managedby"))) attr("managedBy", v("managedby"), by->getManagerDn());
		if (!mods.empty()) others = ldifAttrLine("dn", dn) + "changetype: modify\n" + mods + "\n";
		for (auto& g : dnsMissingIn(member->getDns(), groups)) others += ldifAttrLine("dn", g) + "changetype: modify\nadd: member\n" + ldifAttrLine("member", dn) + "-\n\n";
		for (auto& g : dnsMissingIn(groups, member->getDns())) others += ldifAttrLine("dn", g) + "changetype: modify\ndelete: member\n" + ldifAttrLine("member", dn) + "-\n\n";
		if (others.empty()) return true;
		std::string log;
		FXString e;
		if (runLdapChange(&d, domain.realm, others, false, log, e)) return true;
		ice2kui::error(&d, MBOX_OK, "Active Directory", "%s", e.text());
		return false;
	};
	d.button(buttons, "OK", [&] { if (save()) d.finish(true); }, BUTTON_DEFAULT | BUTTON_INITIAL);
	d.button(buttons, "Abbrechen", [&] { d.finish(false); });
	d.execute(PLACEMENT_OWNER);
}
}
