// w2003.h -- was Windows Server 2003 in "Active Directory-Benutzer und
// -Computer" neu brachte: gespeicherte Abfragen (common/ad/savedquery.h)
// und Eigenschaften für mehrere Benutzer auf einmal.
// Wird nur von dsadmin.cpp eingebunden.
#pragma once
#include <sys/stat.h>
#include "../common/ui/dlg.h"
#include "../common/ad/savedquery.h"

namespace w2003 {

using ice2kui::Dlg;
using ice2kui::trimmed;
namespace sq = savedquery;

static std::string storePath() {
	const char* x = getenv("XDG_CONFIG_HOME");
	const char* h = getenv("HOME");
	return (x && *x ? std::string(x) : std::string(h ? h : "/root") + "/.config") + "/ice2k/gespeicherte-abfragen";
}
static std::string slurp(const std::string& path) {
	std::ifstream in(path);
	return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}
static sq::Store load() { return sq::parse(slurp(storePath())); }
static bool save(FXWindow* owner, const sq::Store& s) {
	const std::string p = storePath(), tmp = p + ".neu";
	for (size_t i = 1; (i = p.find('/', i)) != std::string::npos; i++) mkdir(p.substr(0, i).c_str(), 0700);
	std::ofstream out(tmp);
	out << sq::render(s);
	out.close();
	if (out.good() && rename(tmp.c_str(), p.c_str()) == 0) return true;
	ice2kui::error(owner, MBOX_OK, "Active Directory", "Die gespeicherten Abfragen konnten nicht nach\n%s\ngeschrieben werden.", p.c_str());
	return false;
}

// Meldung des Verzeichnisdienstes zu Stamm und Filter; leer = in Ordnung
static std::string queryError(const std::string& base, const std::string& filter) {
	std::string out;
	int rc = runAsRootCaptured({ FXString("ldapsearch"), FXString("-x"), FXString("-LLL"), FXString("-H"), FXString(SAMBA_LDAPI_URL), FXString("-z"), FXString("1"),
	                             FXString("-b"), FXString(base.c_str()), FXString(sq::expand(filter).c_str()), FXString("dn") }, out);
	if (rc == 0 || rc == 4) return "";          // 4: mehr als ein Treffer
	if (rc == 32) return "Der Abfragestamm \"" + base + "\" wurde nicht gefunden.";
	return "Der Verzeichnisdienst lehnt die Abfrage ab:\n" + trimStr(out);
}

static std::vector<DirObject> run(const DomainInfo& dom, const sq::Query& q, std::string& error) {
	std::vector<DirObject> out;
	const std::string base = q.base.empty() ? dom.baseDN.text() : q.base;
	auto recs = ldapiSearch(base, q.recursive ? "sub" : "one", sq::expand(q.filter),
	                        { "objectClass", "sAMAccountName", "description", "groupType", "userAccountControl" });
	if (recs.empty()) error = queryError(base, q.filter);
	for (auto& r : recs) {
		std::string cls;
		auto range = r.equal_range("objectclass");
		for (auto it = range.first; it != range.second; ++it)
			if (!msa::managedClass(cls) || msa::managedClass(it->second)) cls = lowerCopy(it->second);
		ObjType t = cls == "user" ? OBJ_USER : cls == "computer" ? OBJ_COMPUTER : cls == "group" ? OBJ_GROUP : cls == "organizationalunit" ? OBJ_OU
		          : isContainerClass(cls) ? OBJ_CONTAINER : OBJ_OTHER;
		DirObject o = dirObjectFromDn(ldifFirst(r, "dn"), dom, t, ldifFirst(r, "sAMAccountName"));
		o.description = ldifFirst(r, "description").c_str();
		o.groupType = strtol(ldifFirst(r, "groupType").c_str(), NULL, 10);
		o.disabled = (t == OBJ_USER || t == OBJ_COMPUTER) && (strtoul(ldifFirst(r, "userAccountControl").c_str(), NULL, 10) & 2);
		o.objectClass = cls.c_str();
		out.push_back(o);
	}
	std::sort(out.begin(), out.end(), [](const DirObject& a, const DirObject& b) { return germanLess(a.name.text(), b.name.text()); });
	return out;
}

// "Abfrage definieren" -> Allgemeine Abfragen
struct FormPage {
	FXListBox *nameOp, *descOp;
	FXTextField *name, *desc;
	FXCheckButton *disabled = nullptr, *never = nullptr;
	FXListBox* days = nullptr;
	FormPage(Dlg* dlg, FXTabBook* tabs, const char* title, int kind, const sq::Form& f) {
		new FXTabItem(tabs, title, NULL);
		FXVerticalFrame* p = new FXVerticalFrame(tabs, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 12,12,12,12, 0,8);
		FXMatrix* m = new FXMatrix(p, 3, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 8,8);
		auto line = [&](const char* text, FXListBox*& op, FXTextField*& v, int o, const std::string& s) {
			ice2kui::label(m, text);
			op = new FXListBox(m, NULL, 0, ice2kui::FIELD | LISTBOX_NORMAL);
			for (int i = 0; i < sq::OP_COUNT; i++) op->appendItem(sq::opText(i));
			op->setNumVisible(sq::OP_COUNT);
			op->setCurrentItem(o);
			v = ice2kui::field(m, s, 30);
			FXListBox* l = op; FXTextField* t = v;
			auto sync = [l, t] { ice2kui::setOn(t, l->getCurrentItem() >= sq::STARTS && l->getCurrentItem() <= sq::IS_NOT); };
			op->setTarget(dlg->on(sync)); op->setSelector(0);
			sync();
		};
		const bool mine = f.kind == kind;
		line("&Name:", nameOp, name, mine ? f.nameOp : 0, mine ? f.name : "");
		line("&Beschreibung:", descOp, desc, mine ? f.descOp : 0, mine ? f.desc : "");
		if (kind != sq::GROUPS) { disabled = new FXCheckButton(p, "&Deaktivierte Konten"); disabled->setCheck(mine && f.disabled); }
		if (kind == sq::USERS) {
			never = new FXCheckButton(p, "Nicht ablaufende &Kennwörter"); never->setCheck(mine && f.neverExpires);
			FXHorizontalFrame* r = ice2kui::row(p);
			ice2kui::label(r, "&Tage seit letzter Anmeldung:");
			days = new FXListBox(r, NULL, 0, ice2kui::FIELD | LISTBOX_NORMAL);
			static const int D[] = { 0, 30, 60, 90, 120, 180, 365 };
			for (int d : D) { days->appendItem(d ? FXStringVal(d) : FXString(" "), NULL, (void*)(FXival)d); if (mine && d == f.days) days->setCurrentItem(days->getNumItems() - 1); }
			days->setNumVisible(7);
			ice2kui::label(r, "(auf etwa zwei Wochen genau)");
		}
	}
	sq::Form get(int kind) const {
		sq::Form f;
		f.kind = kind;
		f.nameOp = nameOp->getCurrentItem(); f.name = trimmed(name->getText());
		f.descOp = descOp->getCurrentItem(); f.desc = trimmed(desc->getText());
		f.disabled = disabled && disabled->getCheck(); f.neverExpires = never && never->getCheck();
		if (days) f.days = (int)(FXival)days->getItemData(days->getCurrentItem());
		return f;
	}
};

static bool defineDialog(FXWindow* owner, sq::Form& f) {
	Dlg d(owner, "Allgemeine Abfragen suchen");
	sq::Form r;
	FXTabBook* tabs = nullptr;
	FormPage* pages[3];
	FXText* custom = nullptr;
	d.okCancel([&] {
		if (tabs->getCurrent() == 3) {
			r = sq::Form(); r.kind = sq::CUSTOM; r.custom = ice2kui::trimmed(custom->getText());
			if (!sq::validFilter(r.custom)) return d.fail("Die LDAP-Abfrage ist ungültig. Sie steht in Klammern,\nz.B. (&(objectClass=user)(department=Vertrieb)).");
		} else r = pages[tabs->getCurrent()]->get(tabs->getCurrent());
		return true;
	});
	tabs = new FXTabBook(&d, NULL, 0, TABBOOK_NORMAL | LAYOUT_FILL_X | LAYOUT_FILL_Y);
	FormPage users(&d, tabs, "Benutzer", sq::USERS, f), computers(&d, tabs, "Computer", sq::COMPUTERS, f), groups(&d, tabs, "Gruppen", sq::GROUPS, f);
	pages[0] = &users; pages[1] = &computers; pages[2] = &groups;
	new FXTabItem(tabs, "Benutzerdefinierte Suche", NULL);
	FXVerticalFrame* p = new FXVerticalFrame(tabs, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 12,12,12,12, 0,6);
	ice2kui::text(p, "Geben Sie die LDAP-Abfrage ein:");
	FXPacker* tf = new FXPacker(p, ice2kui::FIELD | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	custom = new FXText(tf, NULL, 0, TEXT_WORDWRAP | LAYOUT_FILL_X | LAYOUT_FILL_Y);
	custom->setText(f.custom.c_str());
	tabs->setCurrent(f.kind);
	if (!d.execute(PLACEMENT_OWNER)) return false;
	f = r;
	return true;
}

// Container der Domäne zur Auswahl; "" = ganze Domäne
static bool pickContainer(FXWindow* owner, const DomainInfo& dom, std::string& dn) {
	Dlg d(owner, "Container suchen");
	std::vector<std::string> dns = { "" };
	FXList* l = nullptr;
	d.okCancel([&] { dn = dns[std::max(0, l->getCurrentItem())]; return true; });
	ice2kui::text(&d, "Wählen Sie den Container aus, in dem gesucht werden soll:");
	FXPacker* f = new FXPacker(&d, ice2kui::FIELD | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,380,260, 0,0,0,0);
	l = new FXList(f, NULL, 0, LIST_BROWSESELECT | LAYOUT_FILL_X | LAYOUT_FILL_Y);
	l->appendItem(FXString(lowerCopy(dom.realm.text()).c_str()), sharedPngIcon(resico_dsadmin_domain));
	std::vector<std::pair<FXString, std::string> > v;
	for (auto& r : ldapiSearch(dom.baseDN.text(), "sub", "(|(objectClass=organizationalUnit)(cn=Users)(cn=Computers))", { "objectClass" }))
		v.push_back({ dnToFolder("CN=x," + ldifFirst(r, "dn")), ldifFirst(r, "dn") });
	std::sort(v.begin(), v.end(), [](const std::pair<FXString, std::string>& a, const std::pair<FXString, std::string>& b) { return strcasecmp(a.first.text(), b.first.text()) < 0; });
	for (auto& x : v) { l->appendItem(x.first, sharedPngIcon(resico_folder)); dns.push_back(x.second); }
	for (size_t i = 0; i < dns.size(); i++) if (lowerCopy(dns[i]) == lowerCopy(dn)) { l->setCurrentItem((FXint)i); l->selectItem((FXint)i); }
	return d.execute(PLACEMENT_OWNER);
}

static std::string nameProblem(const std::string& n) {
	if (n.empty()) return "Geben Sie einen Namen ein.";
	return n.find('/') != std::string::npos ? "Der Name darf keinen Schrägstrich enthalten." : "";
}

// Neue Abfrage bzw. Abfrage bearbeiten
static bool queryDialog(FXWindow* owner, const DomainInfo& dom, sq::Store& store, sq::Query& q, bool isNew) {
	Dlg d(owner, isNew ? "Neue Abfrage" : "Abfrage bearbeiten");
	sq::Form form = sq::parseForm(q);
	std::string filter = q.filter, base = q.base;
	const std::string oldName = q.name;
	FXTextField *name = nullptr, *desc = nullptr;
	FXCheckButton* rec = nullptr;
	d.okCancel([&] {
		const std::string n = trimmed(name->getText());
		if (!d.fail(nameProblem(n))) return false;
		if (n != oldName && store.taken(q.folder, n)) return d.fail("In diesem Ordner gibt es bereits einen Eintrag mit dem Namen \"" + n + "\".");
		if (filter.empty()) return d.fail("Legen Sie mit \"Abfrage definieren\" fest, wonach gesucht werden soll.");
		if (!d.fail(queryError(base.empty() ? dom.baseDN.text() : base, filter))) return false;
		q.name = n; q.description = trimmed(desc->getText()); q.base = base; q.recursive = rec->getCheck(); q.filter = filter; q.form = sq::renderForm(form);
		return true;
	});
	FXMatrix* m = new FXMatrix(&d, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 8,6);
	ice2kui::label(m, "&Name:"); name = ice2kui::field(m, q.name, 42);
	ice2kui::label(m, "&Beschreibung:"); desc = ice2kui::field(m, q.description, 42);
	new FXHorizontalSeparator(&d, SEPARATOR_GROOVE | LAYOUT_FILL_X);
	ice2kui::text(&d, "Abfragestamm:");
	FXHorizontalFrame* r = ice2kui::row(&d);
	FXTextField* root = ice2kui::field(r, "");
	root->setEditable(FALSE); root->setBackColor(d.getApp()->getBaseColor());
	auto show = [&] { root->setText(dnToFolder("CN=x," + (base.empty() ? std::string(dom.baseDN.text()) : base))); };
	show();
	d.button(r, "&Durchsuchen...", [&] { if (pickContainer(&d, dom, base)) show(); });
	rec = new FXCheckButton(&d, "&Untergeordnete Container einbeziehen");
	rec->setCheck(q.recursive);
	ice2kui::text(&d, "Abfragezeichenfolge:");
	FXPacker* tf = new FXPacker(&d, ice2kui::FIELD | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,90, 0,0,0,0);
	FXText* t = new FXText(tf, NULL, 0, TEXT_READONLY | TEXT_WORDWRAP | LAYOUT_FILL_X | LAYOUT_FILL_Y);
	t->setText(filter.c_str()); t->setBackColor(d.getApp()->getBaseColor());
	d.button(&d, "&Abfrage definieren...", [&] {
		if (!defineDialog(&d, form)) return;
		filter = sq::buildFilter(form);
		t->setText(filter.c_str());
	});
	d.focus(name);
	return d.execute(PLACEMENT_OWNER);
}

// ---------------------------------------------------------------------
// Eigenschaften für mehrere Objekte: Nur angehakte Zeilen werden geschrieben.
// ---------------------------------------------------------------------
struct MultiField { const char *attr, *label; FXCheckButton* on; FXTextField* f; };
struct MultiFlag { unsigned long bit; const char* label; FXCheckButton *on, *value; };

static std::string withUser(std::string v, const std::string& user) {     // %username% wie im Original
	std::string l = lowerCopy(v);
	for (size_t p; (p = l.find("%username%")) != std::string::npos; l = lowerCopy(v)) v.replace(p, 10, user);
	return v;
}

static bool multiProperties(FXWindow* owner, const DomainInfo& dom, const std::vector<DirObject>& users, FXString& error) {
	Dlg d(owner, "Eigenschaften für mehrere Objekte");
	std::vector<MultiField> fields;
	std::vector<MultiFlag> flags = { { 0x2, "Konto ist deaktiviert", nullptr, nullptr }, { 0x10000, "Kennwort läuft nie ab", nullptr, nullptr },
	                                 { 0x40000, "Benutzer muss sich mit einer Smartcard anmelden", nullptr, nullptr },
	                                 { 0x100000, "Konto ist vertraulich und kann nicht delegiert werden", nullptr, nullptr } };
	MultiFlag must = { 0, "Benutzer muss Kennwort bei der nächsten Anmeldung ändern", nullptr, nullptr };
	FXCheckButton *expOn = nullptr, *homeOn = nullptr;
	FXRadioButton *expNever = nullptr, *expAt = nullptr;
	FXTextField *expDate = nullptr, *homePath = nullptr;
	FXListBox* drive = nullptr;
	std::string ldif;
	auto date = [&](long long& ft) {
		int day, mon, year;
		if (sscanf(trimmed(expDate->getText()).c_str(), "%d.%d.%d", &day, &mon, &year) != 3) return false;
		struct tm tm = {};
		tm.tm_mday = day + 1; tm.tm_mon = mon - 1; tm.tm_year = year - 1900; tm.tm_isdst = -1;   // gilt bis zum Ende des Tages
		struct tm chk = tm; chk.tm_mday = day;
		if (mktime(&chk) == -1 || chk.tm_mday != day || chk.tm_mon != mon - 1 || year < 2000 || year > 2200) return false;
		ft = ((long long)mktime(&tm) + 11644473600LL) * 10000000LL;
		return true;
	};
	auto collect = [&]() -> bool {
		ldif.clear();
		long long expires = 0;
		if (expOn->getCheck() && expAt->getCheck() && !date(expires)) return d.fail("Geben Sie das Datum in der Form 31.12.2027 ein.");
		const std::string home = trimmed(homePath->getText());
		const std::string letter = drive->getItemText(drive->getCurrentItem()).text();
		if (homeOn->getCheck() && !home.empty() && home.compare(0, 2, "\\\\") != 0) return d.fail("Der Basisordner muss ein Netzwerkpfad sein, z.B. \\\\srv1\\Benutzer$\\%username%.");
		if (must.on->getCheck() && must.value->getCheck() && flags[1].on->getCheck() && flags[1].value->getCheck())
			return d.fail("\"Kennwort läuft nie ab\" und \"Benutzer muss Kennwort ... ändern\" schließen sich aus.");
		for (auto& u : users) {
			const std::string dn = (u.dn + "," + dom.baseDN).text(), sam = u.accountName.text();
			std::string m;
			auto put = [&](const char* a, const std::string& v) { m += std::string("replace: ") + a + "\n" + (v.empty() ? "" : ldifAttrLine(a, v)) + "-\n"; };
			for (auto& f : fields) if (f.on->getCheck()) put(f.attr, withUser(trimmed(f.f->getText()), sam));
			if (homeOn->getCheck()) { put("homeDirectory", withUser(home, sam)); put("homeDrive", home.empty() ? "" : letter); }
			if (expOn->getCheck()) put("accountExpires", expAt->getCheck() ? std::to_string(expires) : "0");
			bool anyFlag = false;
			for (auto& f : flags) anyFlag |= f.on->getCheck() != 0;
			if (anyFlag) {
				const unsigned long was = strtoul(ldapiReadAttr(dn, "userAccountControl").c_str(), NULL, 10);
				if (!was) return d.fail("Die Kontooptionen von " + std::string(u.name.text()) + " konnten nicht gelesen werden.");
				unsigned long now = was;
				for (auto& f : flags) if (f.on->getCheck()) now = f.value->getCheck() ? now | f.bit : now & ~f.bit;
				if (now != was) put("userAccountControl", std::to_string(now));
			}
			if (must.on->getCheck()) put("pwdLastSet", must.value->getCheck() ? "0" : "-1");
			if (!m.empty()) ldif += adops::dnLine(dn) + "changetype: modify\n" + m + "\n";
		}
		if (ldif.empty()) return true;
		d.getApp()->beginWaitCursor();
		const bool ok = adops::ldbChange(&d, ldif, error);
		d.getApp()->endWaitCursor();
		return ok ? true : d.fail(std::string("Die Änderungen konnten nicht geschrieben werden:\n") + error.text());
	};
	d.okCancel(collect);
	ice2kui::text(&d, FXStringFormat("Ändern Sie eine Eigenschaft für alle %d ausgewählten Benutzer: Haken davor setzen,\ndann den Wert eingeben. Ein leeres Feld löscht den bisherigen Wert.", (int)users.size()));
	FXTabBook* tabs = new FXTabBook(&d, NULL, 0, TABBOOK_NORMAL | LAYOUT_FILL_X | LAYOUT_FILL_Y);
	auto page = [&](const char* t) { new FXTabItem(tabs, t, NULL); return new FXVerticalFrame(tabs, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 12,12,12,12, 0,6); };
	auto bind = [&](FXCheckButton* c, std::vector<FXWindow*> w) {
		auto sync = [c, w] { for (FXWindow* x : w) ice2kui::setOn(x, c->getCheck()); };
		c->setTarget(d.on(sync)); c->setSelector(0); sync();
	};
	auto text = [&](const char* title, std::vector<std::pair<const char*, const char*> > v) {
		FXVerticalFrame* p = page(title);
		FXMatrix* m = new FXMatrix(p, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 10,6);
		for (auto& x : v) {
			MultiField f = { x.first, x.second, new FXCheckButton(m, x.second, NULL, 0, CHECKBUTTON_NORMAL | LAYOUT_CENTER_Y), nullptr };
			f.f = ice2kui::field(m, "", 36);
			bind(f.on, { f.f });
			fields.push_back(f);
		}
		return p;
	};
	text("Allgemein", { { "description", "&Beschreibung:" }, { "physicalDeliveryOfficeName", "B&üro:" }, { "telephoneNumber", "&Rufnummer:" },
	                    { "facsimileTelephoneNumber", "&Fax:" }, { "wWWHomePage", "&Webseite:" } });
	{
		FXVerticalFrame* p = page("Konto");
		ice2kui::text(p, "Links: Einstellung ändern. Rechts: neuer Wert.");
		FXMatrix* m = new FXMatrix(p, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 6,4);
		auto flag = [&](MultiFlag& f) {
			f.on = new FXCheckButton(m, "", NULL, 0, CHECKBUTTON_NORMAL | LAYOUT_CENTER_Y);
			f.value = new FXCheckButton(m, f.label);
			bind(f.on, { f.value });
		};
		flag(must);
		for (auto& f : flags) flag(f);
		new FXHorizontalSeparator(p, SEPARATOR_GROOVE | LAYOUT_FILL_X);
		expOn = new FXCheckButton(p, "Konto läuft &ab:");
		FXVerticalFrame* v = new FXVerticalFrame(p, LAYOUT_FILL_X, 0,0,0,0, 20,0,0,0, 0,4);
		expNever = new FXRadioButton(v, "&Nie");
		FXHorizontalFrame* r = ice2kui::row(v);
		expAt = new FXRadioButton(r, "&Am Ende des (TT.MM.JJJJ):", NULL, 0, RADIOBUTTON_NORMAL | LAYOUT_CENTER_Y);
		expDate = ice2kui::field(r, "", 12);
		expNever->setCheck(TRUE);
		d.radios({ expNever, expAt });
		bind(expOn, { expNever, expAt, expDate });
	}
	text("Adresse", { { "streetAddress", "&Straße:" }, { "postOfficeBox", "&Postfach:" }, { "l", "&Ort:" }, { "st", "&Bundesland/Kanton:" }, { "postalCode", "Post&leitzahl:" } });
	{
		FXVerticalFrame* p = text("Profil", { { "profilePath", "&Profilpfad:" }, { "scriptPath", "&Anmeldeskript:" } });
		homeOn = new FXCheckButton(p, "&Basisordner verbinden:");
		FXHorizontalFrame* r = ice2kui::row(p);
		drive = new FXListBox(r, NULL, 0, ice2kui::FIELD | LISTBOX_NORMAL);
		for (char c = 'Z'; c >= 'D'; c--) drive->appendItem(FXString(c, 1) + ":");
		drive->setNumVisible(8); drive->setCurrentItem('Z' - 'H');
		ice2kui::label(r, "mit");
		homePath = ice2kui::field(r, "", 40);
		bind(homeOn, { drive, homePath });
		ice2kui::text(p, "%username% steht für den Anmeldenamen des jeweiligen Benutzers. Legt die\nFreigabe Basisordner nicht selbst an, müssen sie auf dem Server schon vorhanden sein.");
	}
	text("Organisation", { { "title", "&Anrede:" }, { "department", "A&bteilung:" }, { "company", "&Firma:" } });
	return d.execute(PLACEMENT_OWNER);
}

} // namespace w2003
