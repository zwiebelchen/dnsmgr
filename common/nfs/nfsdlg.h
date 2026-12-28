// nfsdlg.h -- Dialoge für NFS-Freigaben (siehe nfscore.h)
#pragma once
#include "../ui/dlg.h"
#include "nfscore.h"

namespace nfs {

inline const std::vector<std::pair<std::string, std::string> >& securities() {
	static const std::vector<std::pair<std::string, std::string> > v = {
		{ "sys", "Benutzerkennungen des Clients (AUTH_SYS)" }, { "krb5", "Kerberos: Anmeldung" },
		{ "krb5i", "Kerberos: Anmeldung und Integrität" }, { "krb5p", "Kerberos: Anmeldung und Verschlüsselung" } };
	return v;
}
inline std::string securityText(const std::string& s) {
	return s == "sys" ? "Benutzerkennungen" : s.compare(0, 4, "krb5") == 0 && s.find(':') == std::string::npos ? (s == "krb5p" ? "Kerberos, verschlüsselt" : s == "krb5i" ? "Kerberos, Integrität" : "Kerberos") : s;
}

// Zugriff eines Computers oder Netzes
inline bool editClient(FXWindow* owner, Client& c, bool fresh) {
	using namespace ice2kui;
	Dlg d(owner, fresh ? "Zugriff hinzufügen" : "Zugriff bearbeiten");
	FXTextField *host, *uid, *gid;
	FXRadioButton *ro, *rw;
	FXCheckButton *root, *all;
	FXComboBox* sec;
	std::vector<std::string> keys;
	d.okCancel([&] {
		const std::string h = trimmed(host->getText()), u = trimmed(uid->getText()), g = trimmed(gid->getText());
		if (!d.fail(checkHost(h)) || !d.fail(checkId(u)) || !d.fail(checkId(g))) return false;
		if (h == "*" && rw->getCheck() && keys[sec->getCurrentItem()] == "sys" &&
		    question(&d, MBOX_YES_NO, dialogTitle().text(), "Jeder Computer, der diesen Server erreicht, darf dann schreiben, ohne sich anzumelden.\n\nMöchten Sie das wirklich?") != MBOX_CLICKED_YES) return false;
		c.host = h;
		c.flag("rw", "ro", rw->getCheck(), false);
		c.flag("no_root_squash", "root_squash", root->getCheck(), false);
		c.flag("all_squash", "no_all_squash", all->getCheck(), false);
		c.set("anonuid", u); c.set("anongid", g);
		c.set("sec", keys[sec->getCurrentItem()] == "sys" && c.value("sec").empty() ? "" : keys[sec->getCurrentItem()]);
		return true;
	});
	text(&d, "&Computer, Adresse oder Netz:");
	host = field(&d, c.host, 40);
	text(&d, "Beispiele: pc5.firma.example, 192.168.1.0/24, *.firma.example, * für alle");
	FXVerticalFrame* g = ice2kui::group(&d, "Zugriff");
	ro = new FXRadioButton(g, "&Nur lesen");
	rw = new FXRadioButton(g, "&Lesen und schreiben");
	(c.writable() ? rw : ro)->setCheck(TRUE);
	d.radios({ ro, rw });
	root = new FXCheckButton(g, "&Stammzugriff zulassen (root auf dem Client ist auch hier root)");
	root->setCheck(c.rootAccess());
	FXVerticalFrame* a = ice2kui::group(&d, "Anonymer Zugriff");
	all = new FXCheckButton(a, "&Alle Benutzer als anonym behandeln");
	all->setCheck(c.allAnonymous());
	FXHorizontalFrame* r = row(a);
	label(r, "Anonyme &UID:"); uid = field(r, c.value("anonuid"), 8);
	label(r, "&GID:"); gid = field(r, c.value("anongid"), 8);
	label(r, "(leer: 65534, nobody)");
	r = row(&d);
	label(r, "S&icherheit:");
	sec = new FXComboBox(r, 44, NULL, 0, COMBOBOX_STATIC | FIELD);
	for (auto& s : securities()) { keys.push_back(s.first); sec->appendItem(fx(s.second)); }
	size_t cur = 0;
	while (cur < keys.size() && keys[cur] != c.security()) cur++;
	if (cur == keys.size()) { keys.push_back(c.security()); sec->appendItem(fx(c.security())); }
	sec->setNumVisible(sec->getNumItems());
	sec->setCurrentItem(cur);
	d.focus(host);
	return d.execute(PLACEMENT_OWNER);
}

inline bool editExport(FXWindow* owner, Export& e, const std::vector<Export>& all) {
	using namespace ice2kui;
	const bool fresh = !e.count;
	Dlg d(owner, fresh ? "Neue NFS-Freigabe" : fx("Eigenschaften von " + e.path));
	Export now = e;
	FXTextField* path;
	mmc::List* list;
	d.okCancel([&] {
		std::string p = trimmed(path->getText());
		while (p.size() > 1 && p.back() == '/') p.pop_back();
		if (!d.fail(checkPath(p))) return false;
		if (now.clients.empty()) return d.fail("Fügen Sie mindestens einen Computer oder ein Netz hinzu.");
		if (fresh || p != e.path) for (auto& x : all) if (x.path == p) return d.fail("Der Ordner " + p + " ist schon über NFS freigegeben.");
		now.path = p;
		return true;
	});
	FXHorizontalFrame* r = row(&d);
	label(r, "&Ordner:");
	path = field(r, now.path, 52);
	d.button(r, "&Durchsuchen...", [&] { browseDir(&d, path); });
	text(&d, "Wer darf zugreifen? Für einen Client gilt der genaueste Eintrag.");
	list = listBox(&d, 150, { { "Computer oder Netz", 170 }, { "Zugriff", 125 }, { "Stamm", 50 }, { "Sicherheit", 145 } });
	auto fill = [&](int row) {
		list->clearItems();
		for (auto& c : now.clients) list->appendItem(fx((c.host == "*" ? "* (alle)" : c.host) + "\t" + (c.writable() ? "Lesen und schreiben" : "Nur lesen") + "\t" + (c.rootAccess() ? "ja" : "nein") + "\t" + securityText(c.security()) + (c.allAnonymous() ? ", anonym" : "")));
		if (row >= 0 && row < list->getNumItems()) list->selectRow(row);
	};
	auto edit = [&] { const int i = list->currentRow(); if (i >= 0 && editClient(&d, now.clients[i], false)) fill(i); };
	list->setTarget(d.on(edit, SEL_DOUBLECLICKED));
	r = row(&d);
	d.button(r, "&Hinzufügen...", [&] {
		Client c; c.host = ""; c.options = { "ro", "sync", "no_subtree_check" };
		if (editClient(&d, c, true)) { now.clients.push_back(c); fill((int)now.clients.size() - 1); }
	});
	d.button(r, "&Bearbeiten...", edit);
	d.button(r, "&Entfernen", [&] { const int i = list->currentRow(); if (i >= 0) { now.clients.erase(now.clients.begin() + i); fill(std::min<int>(i, (int)now.clients.size() - 1)); } });
	fill(0);
	d.focus(path);
	if (!d.execute(PLACEMENT_OWNER)) return false;
	e = now;
	return true;
}

} // namespace nfs
