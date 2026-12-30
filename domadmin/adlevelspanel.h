// adlevelspanel.h -- Funktionsebenen heraufstufen, Adprep und das Snap-In
// "Active Directory-Schema" (nach schmmgmt.dll aus Server 2008 R2, nur Anzeige).
// Was geändert werden darf, entscheidet allein adlevels.py.
#pragma once
#include "../common/mmc3/worker.h"
#include "../common/ui/dlg.h"

namespace adlevelspanel {
namespace json = boost::json;
using namespace ice2kui;
using worker::str;
using worker::arr;
using worker::get;
using worker::yes;

struct Level { int n; const char *id, *name; };
inline const std::vector<Level>& levels() {
	static const std::vector<Level> l = { { 2, "2003", "Windows Server 2003" }, { 3, "2008", "Windows Server 2008" }, { 4, "2008_R2", "Windows Server 2008 R2" }, { 5, "2012", "Windows Server 2012" }, { 6, "2012_R2", "Windows Server 2012 R2" }, { 7, "2016", "Windows Server 2016" } };
	return l;
}
inline const char* profile() {
	using namespace ice2kedition;
	switch (tools()) {
	case Srv03: case Srv03R2: return "2003";
	case Srv08: return "2008";
	case Srv08R2: return "2008_R2";
	case Srv12: return "2012";
	case Srv12R2: return "2012_R2";
	case Srv16: return "2016";
	case Srv19: return "2019";
	case Srv22: return "2022";
	case Srv25: return "2025";
	default: return "2000";
	}
}
// Höchste Ebene, die diese Version der Werkzeuge kennt
inline int highest() { int m = 0; for (auto& l : levels()) if (!strcmp(l.id, profile())) m = l.n; return m ? m : ice2kedition::tools() > ice2kedition::Srv16 ? 7 : 0; }
inline std::string levelName(int n) { for (auto& l : levels()) if (l.n == n) return l.name; return n == 0 ? "Windows 2000" : n == 1 ? "Windows Server 2003 interim" : "Unbekannt (" + std::to_string(n) + ")"; }
inline int number(const json::value& v, const char* k) { const json::value& x = get(v, k); return x.is_int64() ? (int)x.get_int64() : -1; }

inline int run(FXWindow* owner, const std::string& busy, const std::vector<std::string>& args, std::string& out) {
	const char* helper = access("/usr/lib/ice2k/domadmin-adlevels", R_OK) == 0 ? "/usr/lib/ice2k/domadmin-adlevels" : "/usr/local/lib/ice2k/domadmin-adlevels";
	if (access(helper, R_OK) != 0) { out = "Das Hilfsprogramm fehlt. Installieren Sie das Paket ice2k-domadmin neu."; return 1; }
	std::vector<std::string> a = { "/usr/bin/python3", "-I", helper };
	a.insert(a.end(), args.begin(), args.end());
	out.clear();
	int rc = 1;
	mmc3::work(owner, busy, [&] { rc = runAsRootCaptured(a, out); });
	return rc;
}
inline std::string reason(std::string t) {
	const size_t i = t.find("ABBRUCH: ");
	return i == std::string::npos ? t.substr(t.size() > 800 ? t.size() - 800 : 0) : t.substr(i + 9);
}
inline bool query(FXWindow* owner, const char* title, const std::string& what, json::value& v) {
	std::string raw;
	boost::system::error_code ec;
	if (run(owner, "Das Active Directory wird gelesen...", { what }, raw) == 0) v = json::parse(raw, ec); else ec = boost::json::error::syntax;
	if (ec) mmc3::fail(owner, title, "Die Angaben lassen sich nicht lesen.\n\n" + reason(raw));
	return !ec;
}
inline std::string server(const json::value& s, const char* role) {
	const std::string dn = str(get(s, "roles"), role);
	for (auto& d : arr(s, "dcs")) if (str(d, "dn") == dn) return str(d, "host");
	return dn;
}
// Vorprüfung, Rückfrage, Änderung
inline bool change(FXWindow* owner, const char* title, const json::value& s, const std::string& op, const std::string& target, const std::string& warning) {
	const std::vector<std::string> what = { "--operation=" + op, "--target=" + target, "--profile=" + std::string(profile()) };
	std::vector<std::string> a = { "check" };
	a.insert(a.end(), what.begin(), what.end());
	std::string plan;
	if (run(owner, "Die Voraussetzungen werden geprüft. Das kann einige Minuten dauern...", a, plan)) { mmc3::fail(owner, title, reason(plan)); return false; }
	std::string token;
	for (auto& l : splitLines(plan)) if (l.rfind("ICE2K_PLAN=", 0) == 0) token = l.substr(11);
	if (token.size() != 64) { mmc3::fail(owner, title, "Die Prüfung lieferte kein eindeutiges Ergebnis. Es wurde nichts geändert."); return false; }
	mmc3::Values v;
	if (!mmc3::form(owner, title, warning, { { "ok", "Eine aktuelle Sicherung des Active Directory ist vorhanden, und ihre Wiederherstellung ist getestet.", "", mmc3::Field::CHECK } }, v,
	                [](const mmc3::Values& x) -> std::string { return x.at("ok").empty() ? "Bestätigen Sie die Sicherung." : ""; })) return false;
	a = { "apply", "--expect=" + token, "--confirm-host=" + str(s, "host"), "--verified-backup" };
	a.insert(a.end(), what.begin(), what.end());
	std::string out;
	if (run(owner, "Das Active Directory wird geändert. Unterbrechen Sie den Vorgang nicht...", a, out)) { mmc3::fail(owner, title, reason(out)); return false; }
	return true;
}

// "Domänenfunktionsebene heraufstufen" und "Gesamtstrukturfunktionsebene heraufstufen"
inline void raise(FXWindow* owner, bool forest) {
	const char* title = forest ? "Gesamtstrukturfunktionsebene heraufstufen" : "Domänenfunktionsebene heraufstufen";
	json::value s;
	if (!query(owner, title, "json", s)) return;
	const std::string kind = forest ? "Gesamtstrukturfunktionsebene" : "Domänenfunktionsebene";
	const int now = number(s, forest ? "ffl" : "dfl");
	std::vector<Level> can;
	for (auto& l : levels()) if (l.n > now && l.n <= highest()) can.push_back(l);
	Dlg d(owner, title);
	const std::string dn = str(s, forest ? "root" : "domain");
	std::string dns;
	for (size_t i = 0; i < dn.size(); ) { size_t e = dn.find(',', i); if (e == std::string::npos) e = dn.size(); const std::string p = dn.substr(i, e - i); if (p.rfind("dc=", 0) == 0) dns += (dns.empty() ? "" : ".") + p.substr(3); i = e + 1; }
	text(&d, forest ? "Gesamtstrukturname:" : "Domänenname:");
	new FXLabel(&d, fx(dns), NULL, JUSTIFY_LEFT, 0,0,0,0, 16,0,0,4);
	text(&d, fx("Aktuelle " + kind + ":"));
	new FXLabel(&d, fx(levelName(now)), NULL, JUSTIFY_LEFT, 0,0,0,0, 16,0,0,4);
	if (yes(s, "pending")) {
		text(&d, mmc3::wrap("Ein früherer Vorgang wurde nicht abgeschlossen. Klären Sie ihn zuerst; Angaben stehen in /var/lib/samba/ice2k-adlevels-pending.json.", 420));
		can.clear();
	} else if (can.empty()) text(&d, mmc3::wrap(now >= highest() ? "Diese " + std::string(forest ? "Gesamtstruktur" : "Domäne") + " wird auf der höchstmöglichen Funktionsebene ausgeführt." : "Es ist keine höhere Funktionsebene verfügbar.", 420));
	if (can.empty()) { d.button(d.buttons(), "Schließen", [&] { d.finish(false); }, BUTTON_DEFAULT | BUTTON_INITIAL); d.execute(PLACEMENT_OWNER); return; }
	text(&d, fx("&Wählen Sie eine verfügbare " + kind + " aus:"));
	FXListBox* box = new FXListBox(&d, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_FILL_X);
	for (auto& l : can) box->appendItem(l.name);
	box->setNumVisible((int)can.size());
	text(&d, mmc3::wrap("Klicken Sie auf \"Heraufstufen\", um die " + kind + " heraufzustufen. Dieser Vorgang kann nicht rückgängig gemacht werden. Alle Domänencontroller müssen die gewählte Ebene unterstützen; danach lassen sich keine älteren mehr aufnehmen.", 420));
	bool done = false;
	FXHorizontalFrame* b = d.buttons();
	d.button(b, "&Heraufstufen", [&] {
		const Level& l = can[box->getCurrentItem()];
		if (!change(&d, title, s, forest ? "forest" : "domain", l.id, std::string("Diese Änderung wirkt sich auf die gesamte ") + (forest ? "Gesamtstruktur" : "Domäne") + " aus und kann nicht rückgängig gemacht werden.\n\nNeue Ebene: " + l.name)) return;
		done = true;
		d.finish(true);
	});
	d.button(b, "Abbrechen", [&] { d.finish(false); }, BUTTON_DEFAULT | BUTTON_INITIAL);
	d.execute(PLACEMENT_OWNER);
	if (done) mmc3::tell(owner, title, "Die " + kind + " wurde heraufgestuft. Die neue Ebene wird jetzt auf alle Domänencontroller repliziert. Wie lange das dauert, hängt von der Replikationstopologie ab.");
}

// Was unter Windows adprep macht, dazu die Ebene des lokalen Domänencontrollers
inline void prepare(FXWindow* owner) {
	const char* title = "Active Directory vorbereiten";
	json::value s;
	if (!query(owner, title, "json", s)) return;
	Dlg d(owner, title);
	text(&d, mmc3::wrap("Bevor Sie die Funktionsebenen auf Windows Server 2012 oder neuer heraufstufen, müssen Schema, Gesamtstruktur und Domäne vorbereitet sein. Führen Sie die Schritte der Reihe nach aus, und warten Sie nach jedem die Replikation ab.", 600));
	mmc::List* l = listBox(&d, 118, { { "Schritt", 230 }, { "Stand", 175 }, { "Ausführen auf", 185 } });
	FXHorizontalFrame* r = row(&d);
	label(r, "&Ziel:");
	FXListBox* box = new FXListBox(r, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_CENTER_Y | LAYOUT_FIX_WIDTH, 0,0,230,0);
	struct Target { const char *id, *name; int need; };
	std::vector<Target> t;
	for (auto& x : { Target{ "2012", "Windows Server 2012", 56 }, Target{ "2012_R2", "Windows Server 2012 R2", 69 }, Target{ "2016", "Windows Server 2016", 87 } }) if (atoi(x.id) < 2016 ? highest() >= (strcmp(x.id, "2012") ? 6 : 5) : highest() >= 7) t.push_back(x);
	for (auto& x : t) box->appendItem(x.name);
	if (t.empty()) return;
	box->setNumVisible((int)t.size());
	box->setCurrentItem((int)t.size() - 1);
	auto fill = [&] {
		l->clearItems();
		int own = -1;
		for (auto& x : arr(s, "dcs")) if (str(x, "dn") == str(s, "own")) own = number(x, "level");
		static const std::vector<std::pair<int, const char*> > names = { { 13, "2000" }, { 30, "2003" }, { 31, "2003 R2" }, { 44, "2008" }, { 47, "2008 R2" }, { 56, "2012" }, { 69, "2012 R2" }, { 87, "2016" }, { 88, "2019" } };
		std::string sv = std::to_string(number(s, "schema"));
		for (auto& n : names) if (n.first == number(s, "schema")) sv = "Windows Server " + std::string(n.second);
		l->appendItem(fx("1. Dieser Domänencontroller\t" + levelName(own) + "\tjedem Domänencontroller"));
		l->appendItem(fx("2. Schema\t" + sv + "\t" + server(s, "schema")));
		l->appendItem(fx(std::string("3. Gesamtstruktur (forestprep)\t") + (yes(s, "forest_prepared") ? "Für 2016 vorbereitet" : "Revision " + std::to_string(number(s, "forest_revision"))) + "\t" + server(s, "schema")));
		l->appendItem(fx(std::string("4. Domäne (domainprep)\t") + (yes(s, "domain_prepared") ? "Für 2016 vorbereitet" : "Revision " + std::to_string(number(s, "domain_revision"))) + "\t" + server(s, "infrastructure")));
	};
	fill();
	l->selectRow(0);
	d.button(r, "&Ausführen...", [&] {
		const int i = l->currentRow();
		if (i < 0) { d.fail("Wählen Sie einen Schritt aus."); return; }
		static const char* op[] = { "dc", "schema", "forest-prep", "domain-prep" };
		const Target& x = t[box->getCurrentItem()];
		// Samba bringt das Schema gleich auf den Stand von 2019, wenn die Werkzeuge ihn kennen
		const std::string target = i == 1 && !strcmp(x.id, "2016") && ice2kedition::tools() >= ice2kedition::Srv19 ? "2019" : x.id;
		if (change(&d, title, s, op[i], target, i == 0 ? "Der Samba-Dienst dieses Domänencontrollers wird dabei neu gestartet." : "Diese Änderung wirkt sich auf die gesamte Gesamtstruktur aus und kann nicht rückgängig gemacht werden.")) {
			mmc3::tell(&d, title, "Der Schritt ist abgeschlossen. Warten Sie die Replikation auf alle Domänencontroller ab, bevor Sie fortfahren.");
			query(&d, title, "json", s);
			fill();
			l->selectRow(i);
		}
	});
	d.button(d.buttons(), "Schließen", [&] { d.finish(true); }, BUTTON_DEFAULT | BUTTON_INITIAL);
	d.execute(PLACEMENT_OWNER);
}

// ---------------------------------------------------------------------
// Snap-In "Active Directory-Schema"
// ---------------------------------------------------------------------
inline std::string syntaxName(const std::string& s, const std::string& om) {
	static const std::vector<std::pair<const char*, const char*> > n = { { "2.5.5.1", "Definierter Name" }, { "2.5.5.2", "Objektkennung" }, { "2.5.5.3", "Groß-/Kleinschreibung beachten" }, { "2.5.5.4", "Groß-/Kleinsch. nicht beachten" }, { "2.5.5.5", "IA5-Zeichenfolge" }, { "2.5.5.6", "Numerisch" }, { "2.5.5.7", "DN-Binärzahl" },
	                                                                     { "2.5.5.8", "Boolesche Operation" }, { "2.5.5.9", "Ganze Zahl" }, { "2.5.5.10", "Oktett" }, { "2.5.5.11", "UTC-codierte Uhrzeit" }, { "2.5.5.12", "Unicode-Zeichenfolge" }, { "2.5.5.13", "Adresse" }, { "2.5.5.14", "DN-Name mit Zeichenfolge" }, { "2.5.5.15", "NT-Sicherheitsbeschreibung" }, { "2.5.5.16", "Große ganze Zahl/Intervall" }, { "2.5.5.17", "SID" } };
	if (s == "2.5.5.9" && om == "10") return "Aufzählung";
	for (auto& x : n) if (s == x.first) return x.second;
	return "Unbekannt";
}
inline std::string category(int c) { return c == 1 ? "Strukturell" : c == 2 ? "Zusammenfassung" : c == 3 ? "Zusätzlich" : "88"; }

class Schema {
	mmc3::Window& w;
	json::value data;
	std::string filter;
	int classes, attributes;

	std::vector<json::value> rows(const char* k) const {
		std::vector<json::value> v;
		auto low = [](std::string s) { for (char& c : s) c = tolower((unsigned char)c); return s; };
		for (auto& x : arr(data, k)) if (filter.empty() || low(str(x, "name")).find(low(filter)) != std::string::npos || str(x, "oid") == filter) v.push_back(x);
		return v;
	}
	mmc3::Act find() { return { "&Suchen...", [this] { mmc3::Values v; if (mmc3::form(&w, "Suchen", "Teil des Namens oder die vollständige X.500-OID. Leer: alles anzeigen.", { { "q", "&Suchen nach:", filter } }, v)) { filter = v["q"]; w.show(); } } }; }
	static FXTextField* shown(FXComposite* m, const char* name, const std::string& v) {
		label(m, name);
		FXTextField* f = new FXTextField(m, 38, NULL, 0, FIELD | TEXTFIELD_READONLY | LAYOUT_FILL_X | LAYOUT_FILL_COLUMN);
		f->setText(fx(v));
		f->setBackColor(f->getApp()->getBaseColor());
		return f;
	}
	static FXVerticalFrame* page(FXTabBook* t, const char* n) { new FXTabItem(t, n, NULL, TAB_TOP_NORMAL, 0,0,0,0, 8,8,2,2); return new FXVerticalFrame(t, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10, 0,6); }
	static void head(FXComposite* p, const unsigned char* icon, const std::string& name) {
		FXHorizontalFrame* r = row(p);
		new FXLabel(r, FXString::null, mmc3::pngIcon(icon), 0, 0,0,0,0, 0,10,0,0);
		label(r, fx(name));
		new FXHorizontalSeparator(p);
	}
	static void check(FXComposite* p, const char* t, bool on) { FXCheckButton* c = new FXCheckButton(p, t); c->setCheck(on); c->disable(); }
	static void names(FXComposite* p, const char* t, const json::value& v, const char* k, int h) {
		text(p, t);
		FXPacker* f = new FXPacker(p, FIELD | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,h, 0,0,0,0);
		FXList* l = new FXList(f, NULL, 0, LIST_BROWSESELECT | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		for (auto& x : arr(v, k)) l->appendItem(fx(str(x)));
	}
	void properties(const json::value& x, bool cls) {
		Dlg d(&w, fx("Eigenschaften von " + str(x, "name")));
		d.button(d.buttons(), "OK", [&] { d.finish(true); }, BUTTON_DEFAULT | BUTTON_INITIAL);
		FXTabBook* t = new FXTabBook(&d, NULL, 0, TABBOOK_NORMAL | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
		FXVerticalFrame* p = page(t, "Allgemein");
		head(p, cls ? resico_sch_class32 : resico_sch_32, str(x, "name"));
		FXMatrix* m = new FXMatrix(p, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 8,5);
		shown(m, "Beschreibung:", str(x, "description"));
		shown(m, "Allgemeiner Name:", str(x, "cn"));
		shown(m, "X.500-OID:", str(x, "oid"));
		if (cls) {
			shown(m, "Klassentyp:", category(number(x, "category")));
			check(p, "Klasse ist aktiv", !yes(x, "defunct"));
			if (yes(x, "system")) text(p, "Dies ist eine Systemklasse.");
			p = page(t, "Beziehung");
			head(p, resico_sch_class32, str(x, "name"));
			shown(new FXMatrix(p, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 8,5), "Übergeordnete Klasse:", str(x, "parent"));
			names(p, "Erweiterungsklassen:", x, "auxiliary", 80);
			names(p, "Zugelassene Oberklasse:", x, "superiors", 90);
			p = page(t, "Attribute");
			head(p, resico_sch_class32, str(x, "name"));
			names(p, "Verbindlich:", x, "must", 80);
			names(p, "Optional:", x, "may", 160);
		} else {
			FXVerticalFrame* g = group(p, "Syntax und Bereich");
			m = new FXMatrix(g, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 8,5);
			shown(m, "Syntax:", syntaxName(str(x, "syntax"), str(x, "om")));
			shown(m, "Minimum:", str(x, "lower"));
			shown(m, "Maximum:", str(x, "upper"));
			text(g, yes(x, "single") ? "Dieses Attribut ist einwertig." : "Dieses Attribut ist mehrwertig.");
			const int f = number(x, "flags");
			check(p, "Attribut ist aktiv", !yes(x, "defunct"));
			check(p, "Dieses Attribut indizieren", f & 1);
			check(p, "Auflösung mehrdeutiger Namen (ANR, Ambiguous Name Resolution)", f & 4);
			check(p, "Attribut in den globalen Katalog replizieren", yes(x, "gc"));
			check(p, "Attribut wird kopiert, wenn ein Benutzer dupliziert wird", f & 16);
			check(p, "Dieses Attribut für Containersuche indizieren", f & 2);
			if (yes(x, "system")) text(p, "Dies ist ein Systemattribut.");
		}
		d.execute(PLACEMENT_OWNER);
	}
	void list(bool cls) {
		const std::vector<json::value> v = rows(cls ? "classes" : "attributes");
		w.table(cls ? "Klassen" : "Attribute", { { "Name", 210 }, { cls ? "Typ" : "Syntax", 180 }, { "Status", 70 }, { "Beschreibung", 260 } }, filter.empty() ? "" : "Suche nach \"" + filter + "\".");
		for (auto& x : v) w.row({ str(x, "name"), cls ? category(number(x, "category")) : syntaxName(str(x, "syntax"), str(x, "om")), yes(x, "defunct") ? "Außer Kraft" : "Aktiv", str(x, "description") }, cls ? resico_sch_class : resico_sch_attr);
		w.status(std::to_string(v.size()) + (cls ? " Klassen" : " Attribute"));
		w.rowName = [v](int r) { return str(v[r], "name"); };
		w.rowOpen = [this, v, cls](int r) { properties(v[r], cls); };
		w.rowActs = [this, v, cls](int r) -> mmc3::Acts { return { { "&Eigenschaften", [this, v, cls, r] { properties(v[r], cls); } } }; };
	}
public:
	Schema(mmc3::Window& win, const json::value& v) : w(win), data(v) {
		const int root = w.add(0, "Active Directory-Schema", resico_m3_folder, [this] {
			w.table("Active Directory-Schema", { { "Name", 200 }, { "Anzahl", 100 } });
			w.row({ "Klassen", std::to_string(arr(data, "classes").size()) }, resico_m3_folder);
			w.row({ "Attribute", std::to_string(arr(data, "attributes").size()) }, resico_m3_folder);
			w.rowOpen = [this](int r) { w.choose(r ? attributes : classes); w.show(); };
			w.status("Das Schema wird nur angezeigt.");
		}, nullptr);
		classes = w.add(root, "Klassen", resico_m3_folder, [this] { list(true); }, [this] { return mmc3::Acts{ find() }; });
		attributes = w.add(root, "Attribute", resico_m3_folder, [this] { list(false); }, [this] { return mmc3::Acts{ find() }; });
		w.reload = [this] { json::value n; if (get(data, "read").is_null() || query(&w, "Active Directory-Schema", "schema", n)) { if (!n.is_null()) data = n; } if (data.is_object()) data.as_object()["read"] = true; };
	}
};
inline void schema(FXApp* app, FXWindow* owner) {
	json::value v;
	if (!query(owner, "Active Directory-Schema", "schema", v)) return;
	mmc3::Window* w = new mmc3::Window(app, "Active Directory-Schema", resico_sch_32, resico_sch_attr, 960, 600);
	w->about = "Active Directory-Schema für ice2k\n\nZeigt Klassen und Attribute. Aufbau nach schmmgmt.dll aus Windows Server 2008 R2.";
	new Schema(*w, v);                 // lebt so lange wie das Programm
	w->secondary = true;
	w->create();
}
}
