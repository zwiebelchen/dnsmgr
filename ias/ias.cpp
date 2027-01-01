// ias.cpp -- "Internetauthentifizierungsdienst" (RADIUS) für ice2k
//
// Nachbau des Snap-Ins aus Windows 2000 Server; die Arbeit macht FreeRADIUS.
// Die Dateien des Originals lagen nicht vor, Aufbau und Beschriftungen folgen
// der Kenntnis des Originals.

#include <fx.h>
#include <FXPNGIcon.h>
#include <FXGIFIcon.h>
#include "../common/ui/german.h"
#include "res/foxres.h"
#include "iascore.h"
#include "../common/edition/edition.h"
#include "../common/mmc/ask.h"
#include "../common/mmc/mmc.h"
#include "../common/svcprobe/svcprompt.h"
#include "../common/sysrun/sysrun.h"
#include "../common/ui/certdlg.h"
#include "../common/ui/dlg.h"
#include "../common/ui/hours.h"
#include "../common/ui/wizard2k.h"
#include "../common/remote/connect.h"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>
#include <unistd.h>

using namespace ice2kui;
using ias::Strings;

static bool g_haveRoot = false;
static const FXString TITLE = "Internetauthentifizierungsdienst";
static bool srv03() { return ice2kedition::tools() >= ice2kedition::Srv03; }

static void fillCombo(FXComboBox* c, std::initializer_list<const char*> v) { for (const char* s : v) c->appendItem(s); c->setNumVisible((FXint)v.size()); }

// ---------------------------------------------------------------------
// Client
// ---------------------------------------------------------------------
static bool clientDialog(FXWindow* owner, ias::Client& c, const ias::Config& all, int self) {
	Dlg dlg(owner, self < 0 ? FXString("Client hinzufügen") : "Eigenschaften von " + fx(c.name));
	FXTextField *name, *address, *secret, *again;
	FXCheckButton* sig;
	dlg.okCancel([&] {
		ias::Client n;
		n.name = trimmed(name->getText());
		n.address = trimmed(address->getText());
		n.secret = secret->getText().text();
		n.signature = sig->getCheck();
		if (secret->getText() != again->getText()) return dlg.fail("Die eingegebenen Schlüssel stimmen nicht überein. Wiederholen Sie die Eingabe.");
		if (!dlg.fail(ias::check(n))) return false;
		for (int i = 0; i < (int)all.clients.size(); i++) if (i != self && all.clients[i].address == n.address) return dlg.fail("Für diese Adresse gibt es bereits einen Client: " + all.clients[i].name);
		c = n;
		return true;
	});
	FXMatrix* m = new FXMatrix(&dlg, 3, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 6,6);
	auto line = [&](const char* t, const std::string& v, FXuint opts = 0) {
		label(m, t);
		FXTextField* f = new FXTextField(m, 36, NULL, 0, FIELD | opts);
		f->setText(fx(v));
		return f;
	};
	name = line("&Angezeigter Name:", c.name);
	new FXFrame(m, 0);
	address = line("&Clientadresse (IP oder Netz):", c.address);
	dlg.button(m, "Überp&rüfen...", [&] {
		// Name im DNS nachschlagen
		std::string out;
		const std::string a = trimmed(address->getText());
		if (a.empty() || a[0] == '-') return;
		sysrun::run({ "getent", "ahostsv4", a }, out, false);
		const std::string ip = out.substr(0, out.find_first_of(" \t\n"));
		if (ip.empty()) dlg.fail("Der Name \"" + a + "\" konnte nicht aufgelöst werden.");
		else address->setText(fx(ip));
	});
	label(m, "Client-Hersteller:");
	label(m, "RADIUS Standard");
	new FXFrame(m, 0);
	label(m, "");
	sig = new FXCheckButton(m, "Client muss immer das &Signaturattribut mitsenden");
	sig->setCheck(c.signature);
	new FXFrame(m, 0);
	secret = line("&Gemeinsamer geheimer Schlüssel:", c.secret, TEXTFIELD_PASSWD);
	dlg.button(m, "&Erzeugen...", [&] {
		const std::string s = ias::randomSecret();
		secret->setText(fx(s));
		again->setText(fx(s));
		ice2kui::information(&dlg, MBOX_OK, TITLE.text(), "Tragen Sie diesen Schlüssel auch im Gerät ein:\n\n%s", s.c_str());
	});
	again = line("Schlüssel &bestätigen:", c.secret, TEXTFIELD_PASSWD);
	new FXFrame(m, 0);
	dlg.focus(name);
	return dlg.execute(PLACEMENT_OWNER);
}

// ---------------------------------------------------------------------
// Bedingungen
// ---------------------------------------------------------------------
static bool groupsDialog(FXWindow* owner, ias::Condition& c) {
	Dlg dlg(owner, "Gruppen");
	Strings v = c.values;
	mmc::List* l;
	dlg.okCancel([&] { ias::Condition n = c; n.values = v; if (!dlg.fail(ias::check(n))) return false; c = n; return true; });
	text(&dlg, "Die folgenden Gruppen werden zurzeit für diese Bedingung verwendet.\nEs genügt, zu einer davon zu gehören.");
	FXHorizontalFrame* h = row(&dlg);
	l = listBox(h, 150, { { "Gruppen", 260 } }, LAYOUT_FIX_WIDTH);
	l->getParent()->setWidth(280);
	FXVerticalFrame* b = new FXVerticalFrame(h, PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 0,6);
	auto fill = [&] { l->clearItems(); for (auto& g : v) l->appendItem(fx(g)); };
	dlg.button(b, "&Hinzufügen...", [&] {
		// Auswahl aus Domäne und Computer
		Dlg pick(&dlg, "Gruppen auswählen");
		FXTextField* f;
		mmc::List* all;
		pick.okCancel([&] {
			const std::string g = trimmed(f->getText());
			ias::Condition t;
			t.values = { g };
			if (!pick.fail(ias::check(t))) return false;
			std::string out;
			if (sysrun::run({ "getent", "group", g }, out, false) != 0 &&
			    ice2kui::question(&pick, MBOX_YES_NO, TITLE.text(), "Die Gruppe \"%s\" wurde nicht gefunden.\n\nMöchten Sie sie trotzdem verwenden?", g.c_str()) != MBOX_CLICKED_YES) return false;
			if (std::find(v.begin(), v.end(), g) == v.end()) v.push_back(g);
			return true;
		});
		all = listBox(&pick, 220, { { "Name", 230 }, { "Ort", 150 } });
		new FXFrame(&pick, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,410,1);
		std::vector<std::string> names;
		std::string out;
		sysrun::run({ "wbinfo", "-g" }, out, false);
		std::istringstream in(out);
		for (std::string g; std::getline(in, g); ) {
			if (g.find("could not") != std::string::npos || g.find("rror") != std::string::npos) continue;
			const size_t p = g.find('\\');
			all->appendItem(fx(p == std::string::npos ? g : g.substr(p + 1)) + "\t" + (p == std::string::npos ? FXString("Domäne") : fx(g.substr(0, p))));
			names.push_back(g);
		}
		out.clear();
		sysrun::readFile("/etc/group", out);
		std::istringstream local(out);
		for (std::string g; std::getline(local, g); ) {
			const size_t a = g.find(':'), p = g.find(':', a + 1);
			if (p == std::string::npos) continue;
			const int gid = atoi(g.c_str() + p + 1);
			if (gid < 1000 || gid >= 60000) continue;
			all->appendItem(fx(g.substr(0, a)) + "\tDieser Computer");
			names.push_back(g.substr(0, a));
		}
		FXHorizontalFrame* r = row(&pick);
		label(r, "&Name:");
		f = field(r, "");
		all->setTarget(pick.on([&] { const int i = all->currentRow(); if (i >= 0) f->setText(fx(names[i])); }, SEL_SELECTED));
		pick.focus(f);
		if (pick.execute(PLACEMENT_OWNER)) fill();
	});
	dlg.button(b, "&Entfernen", [&] { const int i = l->currentRow(); if (i >= 0) { v.erase(v.begin() + i); fill(); } });
	fill();
	return dlg.execute(PLACEMENT_OWNER);
}

static bool timesDialog(FXWindow* owner, ias::Condition& c) {
	Dlg dlg(owner, "Tageszeitbeschränkungen");
	HourGrid* g;
	dlg.okCancel([&] {
		ias::Condition n = c;
		n.values.clear();
		for (int d = 0; d < 7; d++) for (int h = 0; h < 24; h++) if (g->get(d, h)) n.values.push_back(std::to_string((d + 1) % 7) + (h < 10 ? ":0" : ":") + std::to_string(h));
		if (n.values.empty()) return dlg.fail("Wählen Sie mindestens eine Stunde aus.");
		c = n;
		return true;
	});
	text(&dlg, "Markieren Sie mit der Maus die Stunden, in denen die Bedingung zutrifft (blau).");
	g = new HourGrid(&dlg);
	for (auto& v : c.values) if (v.size() == 4) g->set((v[0] - '0' + 6) % 7, atoi(v.c_str() + 2), true);
	return dlg.execute(PLACEMENT_OWNER);
}

static bool editCondition(FXWindow* owner, ias::Condition& c) {
	if (c.kind == ias::GROUPS) return groupsDialog(owner, c);
	if (c.kind == ias::TIMES) return timesDialog(owner, c);
	Dlg dlg(owner, ias::kindName(c.kind));
	FXComboBox* box = NULL;
	FXTextField* f = NULL;
	dlg.okCancel([&] {
		ias::Condition n = c;
		n.values = { trimmed(box ? box->getText() : f->getText()) };
		if (!dlg.fail(ias::check(n))) return false;
		c = n;
		return true;
	});
	const FXString v = c.values.empty() ? FXString() : fx(c.values[0]);
	if (c.kind == ias::PORT_TYPE || c.kind == ias::SERVICE) {
		text(&dlg, "Geben Sie einen Wert ein oder wählen Sie ihn aus:");
		box = new FXComboBox(&dlg, 44, NULL, 0, FIELD | COMBOBOX_NORMAL | LAYOUT_FILL_X);
		if (c.kind == ias::PORT_TYPE) fillCombo(box, { "Wireless-802.11", "Ethernet", "Virtual", "Async", "ISDN" });
		else fillCombo(box, { "Framed-User", "Login-User", "Administrative-User", "NAS-Prompt-User" });
		box->setText(v);
	} else {
		text(&dlg, "Geben Sie ein Wort oder ein Muster ein (regulärer Ausdruck, ohne Unterscheidung von\nGroß- und Kleinschreibung), z.B. ^192\\.168\\.1\\. für alle Adressen, die so beginnen:");
		f = field(&dlg, v.text());
		dlg.focus(f);
	}
	return dlg.execute(PLACEMENT_OWNER);
}

static bool newCondition(FXWindow* owner, ias::Condition& c) {
	Dlg dlg(owner, "Attribut auswählen");
	mmc::List* l;
	int kind = -1;
	auto ok = [&] { kind = l->currentRow(); return kind >= 0; };
	FXHorizontalFrame* b = dlg.buttons();
	dlg.button(b, "&Hinzufügen...", [&] { if (ok()) dlg.finish(true); }, BUTTON_DEFAULT | BUTTON_INITIAL);
	dlg.button(b, "Abbrechen", [&] { dlg.finish(false); });
	text(&dlg, "Wählen Sie das Attribut aus, das Sie als Bedingung verwenden möchten:");
	l = listBox(&dlg, 200, { { "Name", 170 }, { "Beschreibung", 400 } });
	new FXFrame(&dlg, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,600,1);
	for (int i = 0; i < ias::KINDS; i++) l->appendItem(FXString(ias::kindName((ias::Kind)i)) + "\t" + ias::kindText((ias::Kind)i));
	l->setTarget(dlg.on([&] { if (ok()) dlg.finish(true); }, SEL_DOUBLECLICKED));
	l->selectRow(0);
	dlg.focus(l);
	if (!dlg.execute(PLACEMENT_OWNER)) return false;
	c = ias::Condition();
	c.kind = (ias::Kind)kind;
	return editCondition(owner, c);
}

// Liste der Bedingungen mit Schaltflächen, für Assistent und Eigenschaften
class ConditionList {
	Dlg* dlg;
	mmc::List* l;
	std::vector<ias::Condition>* v;
	void fill() { l->clearItems(); for (size_t i = 0; i < v->size(); i++) l->appendItem(fx(ias::describe((*v)[i])) + (i + 1 < v->size() ? " UND" : "")); }
	void edit() { const int i = l->currentRow(); if (i >= 0 && editCondition(dlg, (*v)[i])) fill(); }
public:
	ConditionList(Dlg* d, FXComposite* p, std::vector<ias::Condition>& values, FXint height) : dlg(d), v(&values) {
		l = listBox(p, height, { { "Bedingungen", 700 } });
		l->setTarget(d->on([this] { edit(); }, SEL_DOUBLECLICKED));
		FXHorizontalFrame* b = new FXHorizontalFrame(p, PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 6,0);
		d->button(b, "&Hinzufügen...", [this] { ias::Condition c; if (newCondition(dlg, c)) { v->push_back(c); fill(); } });
		d->button(b, "&Entfernen", [this] { const int i = l->currentRow(); if (i >= 0) { v->erase(v->begin() + i); fill(); } });
		d->button(b, "Bearbei&ten...", [this] { edit(); });
		fill();
	}
};

// ---------------------------------------------------------------------
// Profil und Richtlinie
// ---------------------------------------------------------------------
static bool profileDialog(FXWindow* owner, ias::Policy& p) {
	Dlg dlg(owner, "Einwählprofil bearbeiten", 8);
	ias::Policy t = p;
	FXCheckButton *idle, *session, *pap, *ms2, *peap;
	FXTextField *idleN, *sessionN, *vlan;
	mmc::List* l;
	dlg.okCancel([&] {
		ias::Policy n = t;
		n.idle = idle->getCheck() ? std::max(1, FXIntVal(idleN->getText())) : 0;
		n.session = session->getCheck() ? std::max(1, FXIntVal(sessionN->getText())) : 0;
		n.vlan = trimmed(vlan->getText());
		n.pap = pap->getCheck(); n.mschap2 = ms2->getCheck(); n.peap = peap->getCheck();
		ias::Policy probe = n;
		probe.name = "x";
		if (probe.conditions.empty()) { ias::Condition c; c.values = { "x" }; probe.conditions = { c }; }
		if (!dlg.fail(ias::check(probe))) return false;
		if (n.pap && !p.pap && ice2kui::warning(&dlg, MBOX_YES_NO, TITLE.text(), "Bei der unverschlüsselten Authentifizierung schützt nur der gemeinsame geheime\nSchlüssel das Kennwort auf dem Weg vom Gerät zu diesem Server. Verwenden Sie\nsie nur in einem vertrauenswürdigen Netz.\n\nMöchten Sie den Vorgang fortsetzen?") != MBOX_CLICKED_YES) return false;
		p = n;
		return true;
	});
	FXTabBook* tabs = new FXTabBook(&dlg, NULL, 0, TABBOOK_TOPTABS | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	auto tab = [&](const char* n) {
		new FXTabItem(tabs, n, NULL, TAB_TOP_NORMAL, 0,0,0,0, 6,6,2,3);
		return new FXVerticalFrame(tabs, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10, 0,8);
	};
	FXVerticalFrame* f = tab("Einwähleinschränkungen");
	auto limit = [&](const char* text, int v, FXCheckButton*& on, FXTextField*& n) {
		FXHorizontalFrame* r = row(f);
		on = new FXCheckButton(r, text, NULL, 0, CHECKBUTTON_NORMAL | JUSTIFY_LEFT | LAYOUT_CENTER_Y | LAYOUT_FIX_WIDTH, 0,0,260,0);
		n = field(r, std::to_string(v ? v : 30), 6);
		label(r, "Min.");
		FXCheckButton* c = on;
		FXTextField* e = n;
		auto upd = [c, e] { setOn(e, c->getCheck()); };
		c->setCheck(v > 0);
		c->setTarget(dlg.on(upd));
		upd();
	};
	limit("Verbindung &trennen bei Leerlauf von:", t.idle, idle, idleN);
	limit("&Sitzungshöchstdauer beschränken auf:", t.session, session, sessionN);
	FXHorizontalFrame* r = row(f);
	label(r, "&VLAN für diese Verbindung (leer: keins):", 260);
	vlan = field(r, t.vlan, 6);

	f = tab("Authentifizierung");
	text(f, "Aktivieren Sie die Authentifizierungsmethoden, die für diese Verbindung\nzugelassen sind.");
	peap = new FXCheckButton(f, "&Geschütztes EAP (PEAP) und EAP-TTLS -- WLAN und Netzwerkanschlüsse (802.1X)");
	ms2 = new FXCheckButton(f, "&Microsoft-verschlüsselte Authentifizierung, Version 2 (MS-CHAP v2) -- VPN");
	pap = new FXCheckButton(f, "&Unverschlüsselte Authentifizierung (PAP) -- Anmeldung an Netzwerkgeräten");
	text(f, "MS-CHAP (Version 1), CHAP und MD5 sind nicht möglich: Sie gelten als gebrochen\noder brauchen Kennwörter im Klartext auf dem Server.");
	peap->setCheck(t.peap); ms2->setCheck(t.mschap2); pap->setCheck(t.pap);

	f = tab("Erweitert");
	text(f, "Zusätzliche Verbindungsattribute, die an den RADIUS-Client zurückgegeben werden:");
	l = listBox(f, 130, { { "Name", 200 }, { "Wert", 230 } });
	auto fill = [&] { l->clearItems(); for (auto& a : t.attributes) l->appendItem(fx(a.first + "\t" + a.second)); };
	r = new FXHorizontalFrame(f, PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 6,0);
	auto edit = [&](std::pair<std::string, std::string> a, int at) {
		Dlg d(&dlg, "Attributinformationen");
		FXComboBox* n;
		FXTextField* v;
		d.okCancel([&] {
			ias::Policy q;
			q.name = "x";
			ias::Condition c;
			c.values = { "x" };
			q.conditions = { c };
			q.attributes = { { trimmed(n->getText()), trimmed(v->getText()) } };
			if (!d.fail(ias::check(q))) return false;
			if (at < 0) t.attributes.push_back(q.attributes[0]); else t.attributes[at] = q.attributes[0];
			return true;
		});
		FXMatrix* m = new FXMatrix(&d, 2, MATRIX_BY_COLUMNS, 0,0,0,0, 0,0,0,0, 6,6);
		label(m, "Attribut&name:");
		n = new FXComboBox(m, 34, NULL, 0, FIELD | COMBOBOX_NORMAL);
		fillCombo(n, { "Service-Type", "Framed-Protocol", "Filter-Id", "Class", "Reply-Message", "Cisco-AVPair", "Mikrotik-Group", "Termination-Action" });
		n->setText(fx(a.first));
		label(m, "Attribut&wert:");
		v = new FXTextField(m, 36, NULL, 0, FIELD);
		v->setText(fx(a.second));
		if (d.execute(PLACEMENT_OWNER)) fill();
	};
	dlg.button(r, "&Hinzufügen...", [&] { edit({ "", "" }, -1); });
	dlg.button(r, "&Bearbeiten...", [&] { const int i = l->currentRow(); if (i >= 0) edit(t.attributes[i], i); });
	dlg.button(r, "&Entfernen", [&] { const int i = l->currentRow(); if (i >= 0) { t.attributes.erase(t.attributes.begin() + i); fill(); } });
	fill();
	return dlg.execute(PLACEMENT_OWNER);
}

static bool policyDialog(FXWindow* owner, ias::Policy& p, const ias::Config& all, int self) {
	Dlg dlg(owner, "Eigenschaften von " + fx(p.name));
	ias::Policy t = p;
	FXTextField* name;
	FXCheckButton* on;
	FXRadioButton *grant, *deny;
	dlg.okCancel([&] {
		t.name = trimmed(name->getText());
		t.enabled = on->getCheck();
		t.grant = grant->getCheck();
		if (!dlg.fail(ias::check(t))) return false;
		for (int i = 0; i < (int)all.policies.size(); i++) if (i != self && all.policies[i].name == t.name) return dlg.fail("Eine Richtlinie mit diesem Namen ist bereits vorhanden.");
		p = t;
		return true;
	});
	FXHorizontalFrame* r = row(&dlg);
	label(r, "&Richtlinienname:");
	name = field(r, t.name);
	on = new FXCheckButton(&dlg, "Richtlinie &aktiviert");
	on->setCheck(t.enabled);
	text(&dlg, "Geben Sie die Bedingungen an, die übereinstimmen müssen:");
	ConditionList list(&dlg, &dlg, t.conditions, 130);
	new FXFrame(&dlg, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,480,1);
	dlg.button(&dlg, "&Profil bearbeiten...", [&] { profileDialog(&dlg, t); });
	FXVerticalFrame* g = group(&dlg, "Wenn ein Benutzer die Bedingungen erfüllt");
	grant = new FXRadioButton(g, "RAS-Berechtigung er&teilen");
	deny = new FXRadioButton(g, "RAS-Berechtigung &verweigern");
	dlg.radios({ grant, deny });
	grant->setCheck(t.grant);
	deny->setCheck(!t.grant);
	return dlg.execute(PLACEMENT_OWNER);
}

class PolicyWizard : public Wizard {
	ias::Policy p;
	FXTextField* name;
	std::unique_ptr<ConditionList> list;
	FXRadioButton *grant, *deny;
public:
	PolicyWizard(FXWindow* owner, const ias::Config& all, std::function<bool(FXWindow*, const ias::Policy&)> create) : Wizard(owner, "RAS-Richtlinie hinzufügen", resico_ias_wizard, resico_ias_head) {
		outer("Willkommen", "Mit einer RAS-Richtlinie legen Sie fest, wer sich über einen\nRADIUS-Client anmelden darf: am WLAN, am VPN oder an einem\nNetzwerkgerät.\n\nDie Richtlinien gelten der Reihe nach. Die erste, deren\nBedingungen zutreffen, entscheidet.\n\nKlicken Sie auf \"Weiter\", um den Vorgang fortzusetzen.");
		FXVerticalFrame* f = inner("Richtlinienname", "Geben Sie einen angezeigten Namen für diese Richtlinie an.");
		text(f, "Eine Richtlinie ist ein Satz von Aktionen, die auf eine Gruppe von Benutzern\nangewendet werden, die bestimmte Bedingungen erfüllen.");
		text(f, "&Angezeigter Name:");
		name = field(f, "");
		leave([this, &all] {
			p.name = trimmed(name->getText());
			if (p.name.empty()) return fail("Geben Sie einen Namen für die Richtlinie ein.");
			for (auto& x : all.policies) if (x.name == p.name) return fail("Eine Richtlinie mit diesem Namen ist bereits vorhanden.");
			return true;
		}, name);
		f = inner("Bedingungen", "Legen Sie die Bedingungen fest, die übereinstimmen müssen.");
		list.reset(new ConditionList(this, f, p.conditions, 150));
		leave([this] {
			if (p.conditions.empty()) return fail("Die Richtlinie braucht mindestens eine Bedingung, zum Beispiel \"Windows-Groups\".");
			return fail(ias::check(p));
		});
		f = inner("Berechtigungen", "Mit einer Richtlinie können Sie den Zugriff gewähren oder verweigern.");
		text(f, "Wenn ein Benutzer die angegebenen Bedingungen erfüllt:");
		grant = new FXRadioButton(f, "RAS-Berechtigung er&teilen");
		deny = new FXRadioButton(f, "RAS-Berechtigung &verweigern");
		radios({ grant, deny });
		grant->setCheck(TRUE);
		leave([this] { p.grant = grant->getCheck(); return true; });
		f = inner("Benutzerprofil", "Legen Sie Zeitgrenzen, VLAN und Authentifizierungsmethoden fest.");
		text(f, "Das Profil gilt für Benutzer, die die Bedingungen erfüllen. Ohne Änderung sind\nPEAP (WLAN, 802.1X) und MS-CHAP v2 (VPN) zugelassen.");
		button(f, "&Profil bearbeiten...", [this] { profileDialog(this, p); });
		leave([this, create] { return create(this, p); });
		outer("Der Vorgang ist abgeschlossen", "Die Richtlinie wurde hinzugefügt. Sie steht am Ende der Liste;\ndie Reihenfolge ändern Sie mit \"Nach oben\" und \"Nach unten\".\n\nKlicken Sie auf \"Fertig stellen\".");
	}
};

// ---------------------------------------------------------------------
// Hauptfenster
// ---------------------------------------------------------------------
class IasWindow : public FXMainWindow {
	FXDECLARE(IasWindow)
	enum Page { ROOT, CLIENTS, LOGGING, POLICIES, EVENTS };
	FXTreeList* tree = NULL;
	mmc::List* list = NULL;
	mmc::Console* console = NULL;
	FXLabel* status = NULL;
	FXTreeItem* items[5] = {};
	FXIcon *icoOn, *icoOff, *icoFolder, *icoClient, *icoPolicy, *icoLog, *icoUser;
	ias::Config conf;
	std::string domain;                       // NetBIOS-Name, falls Mitglied oder DC
	bool isDc = false, running = false, configured = false, asked = false, fresh = true;
protected:
	IasWindow() {}
public:
	enum { ID_TREE = FXMainWindow::ID_LAST, ID_LIST, ID_REFRESH, ID_ABOUT, ID_START, ID_STOP, ID_NEW_CLIENT, ID_NEW_POLICY, ID_DELETE, ID_RENAME, ID_UP, ID_DOWN, ID_PROPS, ID_FIRST };
	IasWindow(FXApp* a);
	virtual void create();
	virtual ~IasWindow() { getApp()->removeChore(this, ID_FIRST); }
	long onTree(FXObject*, FXSelector, void*) { showList(); return 1; }
	long onTreeRight(FXObject*, FXSelector, void* p) { return console->treeRightClick(p); }
	long onListRight(FXObject*, FXSelector, void* p) { return console->listRightClick(p); }
	long onListDouble(FXObject*, FXSelector, void*);
	long onRefresh(FXObject*, FXSelector, void*) { reload(); return 1; }
	long onFirst(FXObject*, FXSelector, void*) { checkService(); return 1; }
	long onService(FXObject*, FXSelector, void*);
	long onNewClient(FXObject*, FXSelector, void*);
	long onNewPolicy(FXObject*, FXSelector, void*);
	long onDelete(FXObject*, FXSelector, void*);
	long onRename(FXObject*, FXSelector, void*);
	long onMove(FXObject*, FXSelector, void*);
	long onProps(FXObject*, FXSelector, void*);
	long onAbout(FXObject*, FXSelector, void*);
private:
	Page page() const { for (int i = 0; i < 5; i++) if (items[i] == tree->getCurrentItem()) return (Page)i; return ROOT; }
	void checkService();
	void reload();
	void showList(int select = -1);
	void menu(FXMenuPane* m, bool item);
	bool save(FXWindow* owner, const ias::Config& neu);
	bool allowNtlm(FXWindow* owner);
	bool allowed(FXWindow* w) { if (!g_haveRoot) ice2kui::error(w, MBOX_OK, TITLE.text(), "Ohne Root-Rechte kann nichts geändert werden."); return g_haveRoot; }
	void serverProperties();
	void logProperties();
};

FXDEFMAP(IasWindow) IasWindowMap[] = {
	FXMAPFUNC(SEL_CHANGED, IasWindow::ID_TREE, IasWindow::onTree),
	FXMAPFUNC(SEL_RIGHTBUTTONRELEASE, IasWindow::ID_TREE, IasWindow::onTreeRight),
	FXMAPFUNC(SEL_RIGHTBUTTONRELEASE, IasWindow::ID_LIST, IasWindow::onListRight),
	FXMAPFUNC(SEL_DOUBLECLICKED, IasWindow::ID_LIST, IasWindow::onListDouble),
	FXMAPFUNC(SEL_COMMAND, IasWindow::ID_REFRESH, IasWindow::onRefresh),
	FXMAPFUNC(SEL_CHORE, IasWindow::ID_FIRST, IasWindow::onFirst),
	FXMAPFUNCS(SEL_COMMAND, IasWindow::ID_START, IasWindow::ID_STOP, IasWindow::onService),
	FXMAPFUNC(SEL_COMMAND, IasWindow::ID_NEW_CLIENT, IasWindow::onNewClient),
	FXMAPFUNC(SEL_COMMAND, IasWindow::ID_NEW_POLICY, IasWindow::onNewPolicy),
	FXMAPFUNC(SEL_COMMAND, IasWindow::ID_DELETE, IasWindow::onDelete),
	FXMAPFUNC(SEL_COMMAND, IasWindow::ID_RENAME, IasWindow::onRename),
	FXMAPFUNCS(SEL_COMMAND, IasWindow::ID_UP, IasWindow::ID_DOWN, IasWindow::onMove),
	FXMAPFUNC(SEL_COMMAND, IasWindow::ID_PROPS, IasWindow::onProps),
	FXMAPFUNC(SEL_COMMAND, IasWindow::ID_ABOUT, IasWindow::onAbout),
};
FXIMPLEMENT(IasWindow, FXMainWindow, IasWindowMap, ARRAYNUMBER(IasWindowMap))

IasWindow::IasWindow(FXApp* a) : FXMainWindow(a, TITLE, NULL, NULL, DECOR_ALL, 0,0, 840,480) {
	auto png = [&](const unsigned char* d) { FXIcon* i = new FXPNGIcon(a, d, 0, IMAGE_NEAREST); i->create(); return i; };
	icoOn = png(resico_ias_on); icoOff = png(resico_ias_off); icoFolder = png(resico_ias_folder); icoClient = png(resico_ias_client);
	icoPolicy = png(resico_ias_policy); icoLog = png(resico_ias_log); icoUser = png(resico_ias_user);
	setMiniIcon(png(resico_ias_root));
	setIcon(new FXGIFIcon(a, resico_ias_32));
	console = new mmc::Console(this, ID_REFRESH, ID_ABOUT);
	console->canConnect = true;
	console->treeMenu = [this](FXMenuPane* m) { menu(m, false); };
	console->listMenu = [this](FXMenuPane* m) { if (list->currentRow() >= 0) menu(m, true); };
	FXMenuBar* bar = new FXMenuBar(this, LAYOUT_SIDE_TOP | LAYOUT_FILL_X);
	new FXMenuTitle(bar, "V&organg", NULL, console->actionMenu());
	new FXMenuTitle(bar, "&Ansicht", NULL, console->viewPane());
	FXMenuPane* help = new FXMenuPane(this);
	new FXMenuTitle(bar, "&?", NULL, help);
	new FXMenuCommand(help, "&Info", NULL, this, ID_ABOUT);
	FXToolBar* tools = new FXToolBar(this, LAYOUT_SIDE_TOP | LAYOUT_FILL_X | FRAME_RAISED);
	console->toolbar(tools);
	new FXToolTip(getApp());
	status = new FXLabel(this, " ", NULL, FRAME_SUNKEN | LAYOUT_SIDE_BOTTOM | LAYOUT_FILL_X | JUSTIFY_LEFT, 0,0,0,0, 4,4,2,2);
	FXSplitter* sp = new FXSplitter(this, LAYOUT_FILL_X | LAYOUT_FILL_Y | SPLITTER_TRACKING);
	FXPacker* tf = new FXPacker(sp, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_Y, 0,0,270,0, 0,0,0,0);
	tree = new FXTreeList(tf, this, ID_TREE, LAYOUT_FILL_X | LAYOUT_FILL_Y | TREELIST_SHOWS_BOXES | TREELIST_SHOWS_LINES | TREELIST_BROWSESELECT | TREELIST_ROOT_BOXES);
	FXPacker* lf = new FXPacker(sp, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	list = new mmc::List(lf, this, ID_LIST, LAYOUT_FILL_X | LAYOUT_FILL_Y);
	console->attach(tree, tf, list);
	console->part("Standardsym&bolleiste", tools);
	console->part("&Statusleiste", status);
	items[ROOT] = tree->appendItem(0, fx(remote::label(TITLE.text())), icoOff, icoOff);
	items[CLIENTS] = tree->appendItem(items[ROOT], srv03() ? "RADIUS-Clients" : "Clients", icoFolder, icoFolder);
	items[LOGGING] = tree->appendItem(items[ROOT], "RAS-Protokollierung", icoFolder, icoFolder);
	items[POLICIES] = tree->appendItem(items[ROOT], "RAS-Richtlinien", icoFolder, icoFolder);
	items[EVENTS] = tree->appendItem(items[ROOT], "Letzte Anmeldungen (Zusatz)", icoFolder, icoFolder);
	tree->expandTree(items[ROOT]);
}

void IasWindow::create() {
	FXMainWindow::create();
	tree->setCurrentItem(items[ROOT]);
	tree->selectItem(items[ROOT]);
	reload();
	show(PLACEMENT_SCREEN);
	getApp()->addChore(this, ID_FIRST);
}

void IasWindow::checkService() {
	if (asked) return;
	asked = true;
	svcprompt::Service s;
	s.caption = TITLE.text();
	s.what = "Der RADIUS-Server (FreeRADIUS)";
	s.unit = "freeradius";
	s.pkgs = { "freeradius" };
	s.missingHint = "Ohne ihn kann sich niemand über RADIUS anmelden.";
	const auto o = svcprompt::ensure(this, s, [](const std::vector<std::string>& a, std::string& out) { return sysrun::run(a, out, true); }, g_haveRoot, [this](const char* t) { status->setText(t); });
	if (o != svcprompt::Running) reload();
}

static std::string samba(const char* key) {
	std::string out;
	sysrun::run({ "sh", "-c", "testparm -s --parameter-name=\"$1\" 2>/dev/null", "sh", key }, out, false);
	return trimmed(out.c_str());
}

void IasWindow::reload() {
	getApp()->beginWaitCursor();
	std::string t;
	configured = sysrun::run({ "cat", "/etc/ice2k/ias.conf" }, t, true) == 0;
	conf = configured ? ias::parse(t) : ias::Config();
	const std::string role = samba("server role"), sec = samba("security");
	isDc = role.find("domain controller") != std::string::npos;
	domain = isDc || sec == "ADS" || sec == "ads" || role.find("member") != std::string::npos ? samba("workgroup") : "";
	running = svcprobe::unitState(svcprobe::localRunner(), "freeradius").running();
	FXIcon* i = running ? icoOn : icoOff;
	tree->setItemOpenIcon(items[ROOT], i);
	tree->setItemClosedIcon(items[ROOT], i);
	getApp()->endWaitCursor();
	showList();
}

void IasWindow::showList(int select) {
	const Page p = page();
	while (list->getNumHeaders() > 0) list->removeHeader(0);
	list->clearItems();
	auto head = [&](std::initializer_list<std::pair<const char*, int> > v) { for (auto& c : v) list->appendHeader(c.first, NULL, c.second); };
	FXString s = running ? " Der Dienst wird ausgeführt." : " Der Dienst ist beendet.";
	if (p == ROOT) {
		head({ { "Name", 230 }, { "Beschreibung", 330 } });
		static const char* const D[] = { "", "Geräte, die Anmeldungen an diesen Server weiterleiten", "Wo Anmeldungen und Kontoführung aufgezeichnet werden", "Wer sich unter welchen Bedingungen anmelden darf", "Auszug aus dem Protokoll" };
		for (int i = 1; i < 5; i++) list->appendItem(items[i]->getText() + "\t" + D[i], icoFolder, icoFolder);
	} else if (p == CLIENTS) {
		head({ { "Angezeigter Name", 180 }, { "Adresse", 160 }, { "Protokoll", 90 }, { "Client-Hersteller", 130 } });
		for (auto& c : conf.clients) list->appendItem(fx(c.name) + "\t" + fx(c.address) + "\tRADIUS\tRADIUS Standard", icoClient, icoClient);
		s = " " + FXStringVal((FXint)conf.clients.size()) + " Client(s)";
	} else if (p == LOGGING) {
		head({ { "Protokollierungsmethode", 180 }, { "Beschreibung", 330 } });
		list->appendItem(FXString("Lokale Datei\t") + fx(conf.settings.logDir), icoLog, icoLog);
	} else if (p == POLICIES) {
		head({ { "Name", 230 }, { "Reihenfolge", 80 }, { "Zugriff", 90 }, { "Status", 90 } });
		for (size_t i = 0; i < conf.policies.size(); i++) {
			const ias::Policy& x = conf.policies[i];
			list->appendItem(fx(x.name) + "\t" + FXStringVal((FXint)i + 1) + "\t" + (x.grant ? "Erteilt" : "Verweigert") + "\t" + (x.enabled ? "Aktiviert" : "Deaktiviert"), icoPolicy, icoPolicy);
		}
		s = conf.policies.empty() ? FXString(" Ohne Richtlinie wird jede Anmeldung abgelehnt.") : " Die erste zutreffende Richtlinie entscheidet. Trifft keine zu, wird abgelehnt.";
	} else {
		head({ { "Zeit", 140 }, { "Ergebnis", 90 }, { "Benutzer", 130 }, { "Client", 110 }, { "Anschluss", 110 }, { "Richtlinie", 130 }, { "Grund", 330 } });
		std::string out;
		sysrun::run({ "sh", "-c", "f=$(ls -t \"$1\"/*.log 2>/dev/null | head -2 | sort) && [ -n \"$f\" ] && cat $f | tail -500", "sh", conf.settings.logDir }, out, true);
		std::istringstream in(out);
		std::vector<ias::LogEntry> v;
		ias::LogEntry e;
		for (std::string l; std::getline(in, l); ) if (ias::parseLog(l, e)) v.push_back(e);
		for (size_t i = v.size(); i-- > 0; ) {
			const std::string& w = v[i].when;
			const std::string when = w.size() >= 19 ? w.substr(8, 2) + "." + w.substr(5, 2) + "." + w.substr(0, 4) + " " + w.substr(11, 8) : w;
			list->appendItem(fx(when + "\t" + v[i].type + "\t" + v[i].user + "\t" + v[i].client + "\t" + v[i].port + "\t" + v[i].policy + "\t" + v[i].reason), icoUser, icoUser);
		}
		s = v.empty() ? FXString(" Noch keine Anmeldungen aufgezeichnet.") : " " + FXStringVal((FXint)v.size()) + " Einträge, neueste zuerst";
	}
	if (select >= 0) list->selectRow(select);
	status->setText(s);
}

void IasWindow::menu(FXMenuPane* m, bool item) {
	const Page p = page();
	if (!item) {
		if (p == ROOT) {
			FXMenuCommand* a = new FXMenuCommand(m, "Dienst &starten", NULL, this, ID_START);
			FXMenuCommand* b = new FXMenuCommand(m, "Dienst &beenden", NULL, this, ID_STOP);
			(running ? a : b)->disable();
			new FXMenuCommand(m, "&Eigenschaften", NULL, this, ID_PROPS);
		} else if (p == CLIENTS || p == POLICIES) {
			FXMenuPane* neu = console->submenu(m, "&Neu");
			if (p == CLIENTS) new FXMenuCommand(neu, "&Client...", NULL, this, ID_NEW_CLIENT);
			else new FXMenuCommand(neu, "&RAS-Richtlinie...", NULL, this, ID_NEW_POLICY);
		}
		return;
	}
	if (p == POLICIES) {
		new FXMenuCommand(m, "Nach &oben", NULL, this, ID_UP);
		new FXMenuCommand(m, "Nach &unten", NULL, this, ID_DOWN);
	}
	if (p == POLICIES || p == CLIENTS) {
		new FXMenuCommand(m, "&Löschen", NULL, this, ID_DELETE);
		new FXMenuCommand(m, "U&mbenennen", NULL, this, ID_RENAME);
	}
	if (p == POLICIES || p == CLIENTS || p == LOGGING) new FXMenuCommand(m, "&Eigenschaften", NULL, this, ID_PROPS);
}

long IasWindow::onListDouble(FXObject*, FXSelector, void*) {
	if (page() == ROOT) { if (list->currentRow() >= 0) console->openChild(items[list->currentRow() + 1]->getText()); return 1; }
	return page() == EVENTS ? 1 : onProps(NULL, 0, NULL);
}

// Samba lehnt MS-CHAP v2 seit 4.5 in der Vorgabe ab
bool IasWindow::allowNtlm(FXWindow* owner) {
	const std::string v = samba("ntlm auth");
	if (!isDc || (v != "ntlmv2-only" && v != "no" && v != "disabled")) return true;
	if (ice2kui::question(owner, MBOX_YES_NO, TITLE.text(), "Die Domäne lässt zurzeit kein MS-CHAP v2 zu; PEAP und MS-CHAP v2 schlagen damit fehl.\n\nSoll in der smb.conf \"ntlm auth = mschapv2-and-ntlmv2-only\" gesetzt werden? Samba\nwird dafür neu gestartet, Benutzer werden kurz getrennt.") != MBOX_CLICKED_YES) return true;
	std::string out;
	getApp()->beginWaitCursor();
	const int rc = sysrun::run({ "bash", "-c", "C=/etc/samba/smb.conf; T=$(mktemp) && cp \"$C\" \"$T\" || exit 1\n"
		"sed -i '/^[[:space:]]*ntlm auth[[:space:]]*=/Id' \"$C\" && sed -i '0,/^[[:space:]]*\\[global\\]/I{/^[[:space:]]*\\[global\\]/Ia\\\tntlm auth = mschapv2-and-ntlmv2-only\n}' \"$C\"\n"
		"if ! testparm -s --parameter-name='ntlm auth' 2>/dev/null | grep -q mschapv2; then cat \"$T\" >\"$C\"; rm -f \"$T\"; echo 'Die smb.conf konnte nicht geändert werden.'; exit 1; fi\n"
		"rm -f \"$T\"; systemctl restart samba-ad-dc" }, out, true);
	getApp()->endWaitCursor();
	if (rc != 0) ice2kui::error(owner, MBOX_OK, TITLE.text(), "Die Einstellung konnte nicht geändert werden.\n\n%s", svcprompt::tail(out).c_str());
	return true;
}

bool IasWindow::save(FXWindow* owner, const ias::Config& neu) {
	if (!allowed(owner)) return false;
	const std::string bad = ias::checkAll(neu);
	if (!bad.empty()) { ice2kui::error(owner, MBOX_OK, TITLE.text(), "%s", bad.c_str()); return false; }
	if (remote::access("/etc/freeradius/3.0/radiusd.conf", F_OK) != 0 && sysrun::run({ "test", "-f", "/etc/freeradius/3.0/radiusd.conf" }, true) != 0) {
		ice2kui::error(owner, MBOX_OK, TITLE.text(), "FreeRADIUS ist nicht installiert.\n\n\"Aktualisieren\" bietet die Installation erneut an.");
		asked = false;
		return false;
	}
	if (!configured && sysrun::run({ "test", "-e", "/etc/freeradius/3.0/sites-enabled/default" }, true) == 0 &&
	    ice2kui::question(owner, MBOX_YES_NO, TITLE.text(), "Beim ersten Speichern wird die mitgelieferte Konfiguration von FreeRADIUS (Site\n\"default\") abgeschaltet, weil sie dieselben Anschlüsse belegt. Die Datei selbst bleibt\nerhalten.\n\nMöchten Sie den Vorgang fortsetzen?") != MBOX_CLICKED_YES) return false;
	bool chap = false;
	for (auto& p : neu.policies) if (p.enabled && p.grant && (p.mschap2 || p.peap)) chap = true;
	if (chap && fresh) { fresh = false; allowNtlm(owner); }
	char dir[] = "/tmp/ice2k-ias.XXXXXX";
	if (!mkdtemp(dir)) return false;
	const std::string d = dir;
	auto put = [&](const char* n, const std::string& t) { std::ofstream(d + "/" + n) << t; };
	put("conf", ias::format(neu));
	put("modules", ias::modulesFile(neu, domain));
	put("site", ias::siteFile(neu));
	put("policy", ias::policyFile(neu));
	std::string out;
	getApp()->beginWaitCursor();
	const int rc = remote::push(d, out) ? sysrun::run({ "bash", "-c", ias::APPLY, "bash", d, domain.empty() ? "0" : "1" }, out, true) : 3;
	remote::drop(d);
	getApp()->endWaitCursor();
	if (rc != 0) {
		ice2kui::error(owner, MBOX_OK, TITLE.text(), "%s\n\n%s\n\nDer vorherige Stand wurde wiederhergestellt.", rc == 1 ? "FreeRADIUS lehnt die Konfiguration ab:" : "Die Änderung ist fehlgeschlagen:", svcprompt::tail(out).c_str());
		return false;
	}
	conf = neu;
	if (!configured) { configured = true; asked = false; getApp()->addChore(this, ID_FIRST); }     // läuft der Dienst schon?
	return true;
}

long IasWindow::onService(FXObject*, FXSelector sel, void*) {
	if (!allowed(this)) return 1;
	const char* const verb = FXSELID(sel) == ID_START ? "start" : "stop";
	std::string out;
	getApp()->beginWaitCursor();
	const int rc = sysrun::run({ "systemctl", verb, "freeradius" }, out, true);
	getApp()->endWaitCursor();
	if (rc != 0) ice2kui::error(this, MBOX_OK, TITLE.text(), "Der Dienst konnte nicht %s werden.\n\n%s", FXSELID(sel) == ID_START ? "gestartet" : "beendet", svcprompt::tail(out).c_str());
	reload();
	return 1;
}

long IasWindow::onNewClient(FXObject*, FXSelector, void*) {
	ias::Client c;
	if (!allowed(this) || !clientDialog(this, c, conf, -1)) return 1;
	ias::Config n = conf;
	n.clients.push_back(c);
	save(this, n);
	showList((int)conf.clients.size() - 1);
	return 1;
}

long IasWindow::onNewPolicy(FXObject*, FXSelector, void*) {
	if (!allowed(this)) return 1;
	PolicyWizard w(this, conf, [this](FXWindow* o, const ias::Policy& p) { ias::Config n = conf; n.policies.push_back(p); return save(o, n); });
	w.execute(PLACEMENT_OWNER);
	showList((int)conf.policies.size() - 1);
	return 1;
}

long IasWindow::onDelete(FXObject*, FXSelector, void*) {
	const Page p = page();
	const int i = list->currentRow();
	if (i < 0 || (p != CLIENTS && p != POLICIES) || !allowed(this)) return 1;
	const std::string name = p == CLIENTS ? conf.clients[i].name : conf.policies[i].name;
	if (ice2kui::question(this, MBOX_YES_NO, TITLE.text(), p == CLIENTS ? "Möchten Sie den Client \"%s\" wirklich löschen?\n\nEr kann danach keine Anmeldungen mehr weiterleiten." : "Möchten Sie die Richtlinie \"%s\" wirklich löschen?", name.c_str()) != MBOX_CLICKED_YES) return 1;
	ias::Config n = conf;
	if (p == CLIENTS) n.clients.erase(n.clients.begin() + i); else n.policies.erase(n.policies.begin() + i);
	save(this, n);
	showList();
	return 1;
}

long IasWindow::onRename(FXObject*, FXSelector, void*) {
	const Page p = page();
	const int i = list->currentRow();
	if (i < 0 || (p != CLIENTS && p != POLICIES) || !allowed(this)) return 1;
	ias::Config n = conf;
	std::string& name = p == CLIENTS ? n.clients[i].name : n.policies[i].name;
	FXString v = fx(name);
	if (!mmc::askText(this, "Umbenennen", "Name:", v)) return 1;
	name = v.text();
	save(this, n);
	showList(i);
	return 1;
}

long IasWindow::onMove(FXObject*, FXSelector sel, void*) {
	const int i = list->currentRow(), j = i + (FXSELID(sel) == ID_UP ? -1 : 1);
	if (page() != POLICIES || i < 0 || j < 0 || j >= (int)conf.policies.size() || !allowed(this)) return 1;
	ias::Config n = conf;
	std::swap(n.policies[i], n.policies[j]);
	showList(save(this, n) ? j : i);
	return 1;
}

void IasWindow::logProperties() {
	Dlg dlg(this, "Eigenschaften von Lokale Datei");
	ias::Settings s = conf.settings;
	FXCheckButton *acct, *auth;
	FXRadioButton* per[3];
	FXTextField* dir;
	dlg.okCancel([&] {
		s.logAcct = acct->getCheck();
		s.logAuth = auth->getCheck();
		for (int i = 0; i < 3; i++) if (per[i]->getCheck()) s.logPeriod = i;
		s.logDir = trimmed(dir->getText());
		if (!dlg.fail(ias::check(s))) return false;
		ias::Config n = conf;
		n.settings = s;
		return save(&dlg, n);
	});
	FXVerticalFrame* g = group(&dlg, "Protokollieren");
	acct = new FXCheckButton(g, "&Kontoführungsanforderungen, z.B. Start und Ende einer Sitzung");
	auth = new FXCheckButton(g, "&Authentifizierungsanforderungen, z.B. gewährter oder verweigerter Zugriff");
	acct->setCheck(s.logAcct);
	auth->setCheck(s.logAuth);
	g = group(&dlg, "Neue Protokolldatei");
	static const char* const N[] = { "&Täglich", "&Monatlich", "&Unbegrenzt" };
	for (int i = 0; i < 3; i++) { per[i] = new FXRadioButton(g, N[i]); per[i]->setCheck(i == s.logPeriod); }
	dlg.radios({ per[0], per[1], per[2] });
	FXHorizontalFrame* r = row(&dlg);
	label(r, "&Verzeichnis:");
	dir = field(r, s.logDir);
	dlg.button(r, "&Durchsuchen...", [&] { browseDir(&dlg, dir); });
	dlg.execute(PLACEMENT_OWNER);
	showList();
}

void IasWindow::serverProperties() {
	Dlg dlg(this, "Eigenschaften von " + fx(remote::label(TITLE.text())), 8);
	FXTextField *desc, *auth, *acct;
	std::string cert, key;
	dlg.okCancel([&] {
		ias::Config n = conf;
		n.settings.description = trimmed(desc->getText());
		n.settings.authPorts = trimmed(auth->getText());
		n.settings.acctPorts = trimmed(acct->getText());
		if (!cert.empty()) {
			std::string out;
			if (sysrun::run({ "bash", "-c", "D=/etc/freeradius/3.0/ice2k; install -d -o root -g freerad -m 750 $D && install -o root -g freerad -m 640 \"$1\" $D/server.crt && install -o root -g freerad -m 640 \"${2:-$1}\" $D/server.key", "bash", cert, key }, out, true) != 0) return dlg.fail("Das Zertifikat konnte nicht übernommen werden.\n\n" + out);
		}
		return save(&dlg, n);
	});
	FXTabBook* tabs = new FXTabBook(&dlg, NULL, 0, TABBOOK_TOPTABS | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	auto tab = [&](const char* n) {
		new FXTabItem(tabs, n, NULL, TAB_TOP_NORMAL, 0,0,0,0, 6,6,2,3);
		return new FXVerticalFrame(tabs, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10, 0,8);
	};
	FXVerticalFrame* f = tab("Dienst");
	text(f, "&Beschreibung:");
	desc = field(f, conf.settings.description);
	text(f, domain.empty() ? FXString("Geprüft werden die Konten dieses Computers.") : "Geprüft werden die Konten der Domäne " + fx(domain) + " und dieses Computers.");
	f = tab("RADIUS");
	text(f, "UDP-Anschlüsse, auf denen der Server Anforderungen annimmt. Trennen Sie mehrere\nAnschlüsse durch Komma.");
	FXHorizontalFrame* r = row(f);
	label(r, "&Authentifizierung:", 110);
	auth = field(r, conf.settings.authPorts);
	r = row(f);
	label(r, "&Kontoführung:", 110);
	acct = field(r, conf.settings.acctPorts);
	f = tab("Zertifikat");
	text(f, "Mit diesem Zertifikat weist sich der Server bei PEAP (WLAN, 802.1X) aus:");
	std::string info;
	sysrun::run({ "openssl", "x509", "-noout", "-subject", "-issuer", "-enddate", "-in", "/etc/freeradius/3.0/ice2k/server.crt" }, info, true);
	if (info.find("subject") == std::string::npos) info = "Noch keins. Beim ersten Speichern entsteht eins, wenn möglich aus der\nZertifizierungsstelle dieses Servers.";
	for (auto& x : { std::make_pair("subject=", "Ausgestellt für: "), std::make_pair("issuer=", "Ausgestellt von: "), std::make_pair("notAfter=", "Gültig bis: ") }) { const size_t p = info.find(x.first); if (p != std::string::npos) info.replace(p, strlen(x.first), x.second); }
	FXLabel* l = text(f, fx(info));
	dlg.button(f, "&Zertifikat wählen...", [&, l] { if (certDialog(&dlg, cert, key) && !cert.empty()) l->setText("Neu: " + fx(cert) + "\n(wird mit OK übernommen)"); });
	text(f, "Clients sollten das Zertifikat der ausstellenden Stelle kennen und prüfen, sonst\nkann sich ein fremder Zugangspunkt als dieser Server ausgeben.");
	dlg.execute(PLACEMENT_OWNER);
	reload();
}

long IasWindow::onProps(FXObject*, FXSelector, void*) {
	const Page p = page();
	if (p == ROOT) { if (allowed(this)) serverProperties(); return 1; }
	if (p == LOGGING) { if (allowed(this)) logProperties(); return 1; }
	const int i = list->currentRow();
	if (i < 0 || !allowed(this)) return 1;
	ias::Config n = conf;
	if (p == CLIENTS ? clientDialog(this, n.clients[i], conf, i) : p == POLICIES && policyDialog(this, n.policies[i], conf, i)) save(this, n);
	showList(i);
	return 1;
}

long IasWindow::onAbout(FXObject*, FXSelector, void*) {
	ice2kui::information(this, MBOX_OK, "Info", "%s\n\nNachbau des Snap-Ins aus Windows 2000 Server für ice2k.\nRADIUS-Server ist FreeRADIUS.", TITLE.text());
	return 1;
}

int main(int argc, char* argv[]) {
	remote::start(argc, argv);
	FXApp app("Ias", "Ice2KProj");
	ice2kui::Session ice2kSession(app);
	app.init(argc, argv);
	dialogTitle() = TITLE;
	g_haveRoot = sysrun::run({ "true" }, true) == 0;
	IasWindow* w = new IasWindow(&app);
	app.create();
	if (!g_haveRoot) ice2kui::warning(w, MBOX_OK, "Keine Root-Rechte", "Es wurden keine Root-Rechte erlangt. Einstellungen und Protokoll sind nur für root\nlesbar, deshalb kann nichts angezeigt werden.");
	return app.run();
}
