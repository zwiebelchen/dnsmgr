// exgroups.h -- Exchange-Teile für Gruppen und Kontakte: abfragebasierte
// Verteilergruppe (Exchange 2003, siehe common/exchange/dynlist.h) und die
// Eigenschaften eines Kontakts mit seiner externen E-Mail-Adresse.
// Wird nur von dsadmin.cpp eingebunden.
#pragma once
#include "../common/ui/dlg.h"
#include "../common/exchange/dynlist.h"

namespace exgroups {

using ice2kui::Dlg;

// Empfängertabellen gleich neu schreiben statt auf den Zeitplan (5 Minuten) zu warten
static void updateRecipients() {
	runAsRoot({ FXString("systemctl"), FXString("start"), FXString("--no-block"), FXString("ice2k-exchange-rus.service") });
}

static bool addressInUse(const DomainInfo& d, const std::string& addr, const std::string& ownDn) {
	std::string v;
	for (char c : addr) if (strchr("()*\\", c)) { char b[4]; snprintf(b, sizeof(b), "\\%02x", c); v += b; } else v += c;
	for (auto& r : ldapiSearch(d.baseDN.text(), "sub", "(|(proxyAddresses=SMTP:" + v + ")(mail=" + v + "))", { "dn" }))
		if (lowerCopy(ldifFirst(r, "dn")) != lowerCopy(ownDn)) return true;
	return false;
}

// Vorschläge für die Domäne: aus den Adressen, die es schon gibt
static std::string mailDomain(const DomainInfo& d) {
	std::ifstream in("/etc/ice2k/exchange.conf");
	std::string l;
	while (std::getline(in, l)) if (l.compare(0, 11, "maildomain=") == 0) return trimStr(l.substr(11));
	return lowerCopy(d.realm.text());
}

struct FilterPanel {
	std::vector<FXCheckButton*> boxes;
	FXRadioButton *simple, *custom;
	FXTextField *extra, *filter, *base;
	FilterPanel(Dlg* dlg, FXComposite* p, const std::string& f, const std::string& b) {
		int bits = dynlist::MAILBOX_USERS;
		std::string more;
		const bool known = f.empty() || dynlist::parseFilter(f, bits, more);
		ice2kui::text(p, "&Suchen in (Container):");
		base = ice2kui::field(p, b, 58);
		simple = new FXRadioButton(p, "In diesem Filter enthalten:");
		for (auto& k : dynlist::kinds()) {
			boxes.push_back(new FXCheckButton(p, k.text, NULL, 0, CHECKBUTTON_NORMAL, 0,0,0,0, 20,0,0,0));
			boxes.back()->setCheck((bits & k.bit) != 0);
		}
		FXHorizontalFrame* r = new FXHorizontalFrame(p, LAYOUT_FILL_X, 0,0,0,0, 20,0,0,0, 6,0);
		ice2kui::label(r, "&Und zusätzlich (LDAP), z.B. (department=Vertrieb):");
		extra = ice2kui::field(r, more);
		custom = new FXRadioButton(p, "Benutzer&definierter Filter (LDAP):");
		filter = ice2kui::field(p, known ? "" : f, 58);
		auto sync = [this] {
			for (auto* c : boxes) ice2kui::setOn(c, simple->getCheck());
			ice2kui::setOn(extra, simple->getCheck()); ice2kui::setOn(filter, custom->getCheck());
		};
		dlg->radios({ simple, custom }, sync);
		(known ? simple : custom)->setCheck(TRUE);
		sync();
	}
	std::string value() const {
		if (custom->getCheck()) return ice2kui::trimmed(filter->getText());
		int bits = 0;
		for (size_t i = 0; i < boxes.size(); i++) if (boxes[i]->getCheck()) bits |= dynlist::kinds()[i].bit;
		return bits ? dynlist::buildFilter(bits, ice2kui::trimmed(extra->getText())) : "";
	}
	// leer = in Ordnung
	std::string check() const {
		if (simple->getCheck() && value().empty()) return "Wählen Sie mindestens eine Art von Empfängern aus.";
		const std::string e = ice2kui::trimmed(extra->getText());
		if ((simple->getCheck() && !e.empty() && !dynlist::validFilter(e)) || !dynlist::validFilter(value()))
			return "Der LDAP-Filter ist ungültig. Er steht in Klammern, z.B. (department=Vertrieb).";
		const std::string b = ice2kui::trimmed(base->getText());
		if (b.empty() || ldapiSearch(b, "base", "(objectClass=*)", { "dn" }).empty()) return "Der Container \"" + b + "\" wurde nicht gefunden.";
		return "";
	}
};

static void preview(Dlg* owner, const FilterPanel& p) {
	std::string e = p.check();
	if (!e.empty()) { owner->fail(e); return; }
	Dlg d(owner, "Vorschau");
	new FXFrame(&d, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,480,1);   // Mindestbreite
	mmc::List* l = ice2kui::listBox(&d, 240, { { "Name", 200 }, { "E-Mail-Adresse", 260 } });
	int n = 0, without = 0;
	for (auto& r : ldapiSearch(ice2kui::trimmed(p.base->getText()), "sub", p.value(), { "cn", "displayName", "mail", "proxyAddresses" })) {
		std::vector<std::string> px;
		auto range = r.equal_range("proxyaddresses");
		for (auto it = range.first; it != range.second; ++it) px.push_back(it->second);
		std::string mail = exch::primarySmtp(px), name = ldifFirst(r, "displayName");
		if (mail.empty()) mail = ldifFirst(r, "mail");
		if (name.empty()) name = ldifFirst(r, "cn");
		if (mail.empty()) { without++; continue; }
		l->appendItem(FXString(name.c_str()) + "\t" + mail.c_str());
		n++;
	}
	ice2kui::text(&d, FXStringVal(n) + " Empfänger" + (without ? ", " + FXStringVal(without) + " Treffer ohne E-Mail-Adresse" : FXString("")));
	d.button(d.buttons(), "Schließen", [&d] { d.finish(false); }, BUTTON_DEFAULT | BUTTON_INITIAL);
	d.execute(PLACEMENT_OWNER);
}

// Neu -> Abfragebasierte Verteilergruppe; liefert LDIF zum Anlegen
static bool createDialog(FXWindow* owner, const DomainInfo& dom, const std::string& container, const FXString& folder, std::string& ldif) {
	Dlg d(owner, "Neues Objekt - Abfragebasierte Verteilergruppe");
	newObjectHeader(&d, resico_users, folder);
	FXMatrix* m = new FXMatrix(&d, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 8,6);
	ice2kui::label(m, "&Name der abfragebasierten Verteilergruppe:");
	FXTextField* name = ice2kui::field(m, "", 30);
	ice2kui::label(m, "&Alias (vor dem @):");
	FXTextField* alias = ice2kui::field(m, "", 30);
	new FXHorizontalSeparator(&d, SEPARATOR_GROOVE | LAYOUT_FILL_X);
	FilterPanel p(&d, &d, "", dom.baseDN.text());
	FXHorizontalFrame* r = ice2kui::row(&d);
	d.button(r, "&Vorschau...", [&] { preview(&d, p); });
	d.focus(name);
	std::string n, a;
	d.okCancel([&] {
		n = ice2kui::trimmed(name->getText()); a = ice2kui::trimmed(alias->getText());
		if (n.empty()) return d.fail("Geben Sie einen Namen ein.");
		std::string mail = a + "@" + mailDomain(dom);
		if (a.empty() || !exch::validSmtp(mail)) return d.fail("Der Alias darf nur Zeichen enthalten, die in E-Mail-Adressen erlaubt sind.");
		if (addressInUse(dom, mail, "")) return d.fail("Die E-Mail-Adresse " + mail + " ist bereits vergeben.");
		return d.fail(p.check());
	});
	if (!d.execute(PLACEMENT_OWNER)) return false;
	const std::string mail = a + "@" + mailDomain(dom);
	ldif = "dn: CN=" + rdnEscape(n) + "," + container + "\nchangetype: add\nobjectClass: group\ngroupType: 8\n" +
	       ldifAttrLine("sAMAccountName", n.substr(0, 250)) + ldifAttrLine("displayName", n) + ldifAttrLine("mail", mail) +
	       ldifAttrLine("proxyAddresses", "SMTP:" + mail) + ldifAttrLine(dynlist::ATTR_FILTER, p.value()) +
	       ldifAttrLine(dynlist::ATTR_BASE, ice2kui::trimmed(p.base->getText()));
	return true;
}

static bool isDynamic(const DomainInfo& dom, const DirObject& obj) {
	auto r = ldapiSearch(std::string((obj.dn + "," + dom.baseDN).text()), "base", "(objectClass=group)", { dynlist::ATTR_FILTER });
	return !r.empty() && !ldifFirst(r[0], dynlist::ATTR_FILTER).empty();
}

static std::string change(const char* attr, const std::string& was, const std::string& now) {
	if (was == now) return "";
	return std::string("replace: ") + attr + "\n" + (now.empty() ? "" : ldifAttrLine(attr, now)) + "-\n";
}

static void dynamicProperties(FXWindow* owner, const DomainInfo& dom, const DirObject& obj) {
	const std::string dn = (obj.dn + "," + dom.baseDN).text();
	auto rs = ldapiSearch(dn, "base", "(objectClass=group)", { "displayName", "description", "mail", dynlist::ATTR_FILTER, dynlist::ATTR_BASE });
	if (rs.empty()) return;
	auto& r = rs[0];
	const std::string display = ldifFirst(r, "displayName"), desc = ldifFirst(r, "description"), mail = ldifFirst(r, "mail"),
	                  flt = ldifFirst(r, dynlist::ATTR_FILTER), base = ldifFirst(r, dynlist::ATTR_BASE);
	Dlg d(owner, "Eigenschaften von " + obj.name);
	FXMatrix* m = new FXMatrix(&d, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 8,6);
	ice2kui::label(m, "&Anzeigename:"); FXTextField* f1 = ice2kui::field(m, display, 40);
	ice2kui::label(m, "&Beschreibung:"); FXTextField* f2 = ice2kui::field(m, desc, 40);
	ice2kui::label(m, "&E-Mail:"); FXTextField* f3 = ice2kui::field(m, mail, 40);
	new FXHorizontalSeparator(&d, SEPARATOR_GROOVE | LAYOUT_FILL_X);
	FilterPanel p(&d, &d, flt, base.empty() ? dom.baseDN.text() : base);
	FXHorizontalFrame* row = ice2kui::row(&d);
	d.button(row, "&Vorschau...", [&] { preview(&d, p); });
	d.okCancel([&] {
		const std::string m2 = ice2kui::trimmed(f3->getText());
		if (!exch::validSmtp(m2)) return d.fail("Diese E-Mail-Adresse ist ungültig.");
		if (addressInUse(dom, m2, dn)) return d.fail("Die E-Mail-Adresse " + m2 + " ist bereits vergeben.");
		if (!d.fail(p.check())) return false;
		std::string l = change("displayName", display, ice2kui::trimmed(f1->getText())) + change("description", desc, ice2kui::trimmed(f2->getText())) +
		                change("mail", mail, m2) + (m2 == mail ? "" : "replace: proxyAddresses\n" + ldifAttrLine("proxyAddresses", "SMTP:" + m2) + "-\n") +
		                change(dynlist::ATTR_FILTER, flt, p.value()) + change(dynlist::ATTR_BASE, base, ice2kui::trimmed(p.base->getText()));
		if (l.empty()) return true;
		std::string log; FXString error;
		if (!runLdapChange(&d, dom.realm, ldifAttrLine("dn", dn) + "changetype: modify\n" + l, false, log, error)) return d.fail(error.text());
		updateRecipients();
		return true;
	});
	d.execute(PLACEMENT_OWNER);
}

// Eigenschaften eines Kontakts; mit E-Mail-Adresse kann er Mitglied von Verteilergruppen sein
static void contactProperties(FXWindow* owner, const DomainInfo& dom, const DirObject& obj) {
	const std::string dn = (obj.dn + "," + dom.baseDN).text();
	struct A { const char *attr, *label; std::string was; FXTextField* f; };
	std::vector<A> as = { { "givenName", "&Vorname:", "", nullptr }, { "sn", "&Nachname:", "", nullptr }, { "displayName", "&Anzeigename:", "", nullptr },
	                      { "description", "&Beschreibung:", "", nullptr }, { "company", "&Firma:", "", nullptr },
	                      { "telephoneNumber", "&Rufnummer:", "", nullptr }, { "mail", "&E-Mail:", "", nullptr } };
	std::vector<std::string> names;
	for (auto& a : as) names.push_back(a.attr);
	auto rs = ldapiSearch(dn, "base", "(objectClass=contact)", names);
	if (rs.empty()) return;
	Dlg d(owner, "Eigenschaften von " + obj.name);
	FXMatrix* m = new FXMatrix(&d, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 8,6);
	for (auto& a : as) { a.was = ldifFirst(rs[0], a.attr); ice2kui::label(m, a.label); a.f = ice2kui::field(m, a.was, 40); }
	d.okCancel([&] {
		const std::string mail = ice2kui::trimmed(as.back().f->getText());
		if (!mail.empty() && !exch::validSmtp(mail)) return d.fail("Diese E-Mail-Adresse ist ungültig.");
		if (!mail.empty() && addressInUse(dom, mail, dn)) return d.fail("Die E-Mail-Adresse " + mail + " ist bereits vergeben.");
		std::string l;
		for (auto& a : as) l += change(a.attr, a.was, ice2kui::trimmed(a.f->getText()));
		if (l.empty()) return true;
		std::string log; FXString error;
		if (!runLdapChange(&d, dom.realm, ldifAttrLine("dn", dn) + "changetype: modify\n" + l, false, log, error)) return d.fail(error.text());
		if (mail != as.back().was) updateRecipients();
		return true;
	});
	d.execute(PLACEMENT_OWNER);
}

} // namespace exgroups
