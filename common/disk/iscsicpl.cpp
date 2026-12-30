// iscsicpl.cpp -- "Eigenschaften von iSCSI-Initiator"
//
// Register, Texte und Anordnung nach iscsicpl.dll (Windows Server 2008 R2,
// deutsch). Es fehlen RADIUS, IPsec, iSNS und mehrere Verbindungen je Sitzung:
// Das kann open-iscsi nicht. Die Arbeit macht iscsi_core.py (ice2k-cli).

#include "sandlg.h"
#include "../mmc3/worker.h"
#include "../ui/dlg.h"

#include <fstream>

using namespace ice2kui;
using worker::str;
using worker::arr;
using worker::get;
using worker::yes;
namespace json = boost::json;

namespace {

const worker::Where W = { "haops", "iscsi_worker.py", "ice2k-cli", true, "-I", "result" };
const char TITLE[] = "iSCSI-Initiator";

FXVerticalFrame* page(FXTabBook* t, const char* name) {
	new FXTabItem(t, name, NULL, TAB_TOP_NORMAL, 0,0,0,0, 8,8,2,2);
	return new FXVerticalFrame(t, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10, 0,6);
}
// Hinweis links, Schaltfläche rechts
FXButton* line(Dlg* d, FXComposite* p, const char* hint, const char* name, std::function<void()> f) {
	FXHorizontalFrame* r = row(p);
	new FXLabel(r, mmc3::wrap(hint, 330), NULL, JUSTIFY_LEFT | LAYOUT_CENTER_Y | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
	return new FXButton(r, name, NULL, d->on(f), 0, BUTTON | LAYOUT_RIGHT | LAYOUT_CENTER_Y | LAYOUT_FIX_WIDTH, 0,0,130,0, 4,4,3,3);
}
void enable(FXButton* b, bool on) { if (on) b->enable(); else b->disable(); }
FXTextField* shown(FXComposite* m, const char* name, const std::string& v) {
	label(m, name);
	FXTextField* f = new FXTextField(m, 30, NULL, 0, FIELD | TEXTFIELD_READONLY | LAYOUT_FILL_X | LAYOUT_FILL_COLUMN);
	f->setText(fx(v));
	f->setBackColor(f->getApp()->getBaseColor());
	return f;
}
std::string size(const json::value& v) { return disk::formatSize(v.is_int64() ? (unsigned long long)v.get_int64() : 0); }
std::string digest(const std::string& v) { return v.empty() || v == "None" ? "Keine" : v == "CRC32C" ? "CRC32" : v; }

class Cpl {
	Dlg d;
	json::value data;
	std::vector<std::string> names;       // Ziele in der Reihenfolge der Liste
	std::vector<json::value> favorites;
	FXTextField *quick, *initiator;
	mmc::List *targets, *portals, *liked, *volumes;
	FXButton *connect, *disconnect, *props, *devs, *drop, *details, *unlike;

	bool take(const worker::Reply& r) {
		if (!r.ok) return false;
		data = r.v;
		fill();
		if (!str(r.v, "warning").empty()) ice2kui::warning(&d, MBOX_OK, TITLE, "%s", mmc3::wrap(str(r.v, "warning"), 420).text());
		return true;
	}
	bool act(const std::string& busy, const std::string& action, const json::object& o = {}) { return take(worker::call(&d, busy, W, action, o, TITLE)); }
	std::vector<json::value> sessions(const std::string& t) const { std::vector<json::value> v; for (auto& s : arr(data, "sessions")) if (str(s, "target") == t) v.push_back(s); return v; }
	std::string picked() const { const int r = targets->currentRow(); return r >= 0 && r < (int)names.size() ? names[r] : ""; }

	void fill() {
		const std::string old = picked();
		names.clear();
		for (const char* k : { "nodes", "sessions" }) for (auto& n : arr(data, k)) if (std::find(names.begin(), names.end(), str(n, "target")) == names.end()) names.push_back(str(n, "target"));
		targets->clearItems();
		for (auto& n : names) targets->appendItem(fx(n + "\t" + (sessions(n).empty() ? "Inaktiv" : "Verbunden")));
		for (int i = 0; i < (int)names.size(); i++) if (names[i] == old) { targets->selectRow(i); }
		portals->clearItems();
		for (auto& p : arr(data, "portals")) { const std::string s = str(p); const size_t c = s.rfind(':'); portals->appendItem(fx(s.substr(0, c) + "\t" + s.substr(c + 1) + "\tStandard")); }
		favorites.clear();
		liked->clearItems();
		for (auto& n : arr(data, "nodes")) if (yes(n, "automatic")) { favorites.push_back(n); liked->appendItem(fx(str(n, "target") + "\t" + str(n, "portal"))); }
		volumes->clearItems();
		for (auto& v : arr(data, "devices")) volumes->appendItem(fx(str(v, "path") + "\t" + size(get(v, "size")) + "\t" + (get(v, "mounts").is_array() && !arr(v, "mounts").empty() ? worker::joined(v, "mounts") : str(v, "multipath").empty() ? worker::joined(v, "uses") : "Multipfad " + str(v, "multipath"))));
		initiator->setText(fx(str(data, "initiator")));
		state();
	}
	void state() {
		const std::string t = picked();
		enable(connect, !t.empty());
		enable(disconnect, !t.empty() && !sessions(t).empty());
		enable(props, !t.empty() && !sessions(t).empty());
		enable(devs, !t.empty() && !sessions(t).empty());
		enable(drop, portals->currentRow() >= 0);
		enable(details, liked->currentRow() >= 0);
		enable(unlike, liked->currentRow() >= 0);
	}

	// --- Ziele ---
	void quickConnect() {
		const std::string a = trimmed(quick->getText());
		if (a.empty()) { d.fail("Geben Sie die IP-Adresse oder den DNS-Namen des Ziels ein."); return; }
		std::vector<std::string> before = names;
		if (!act("Ziel wird gesucht.", "discover", { { "portal", a } })) return;
		std::vector<std::string> found;
		for (auto& n : arr(data, "nodes")) { const std::string p = str(n, "portal"), t = str(n, "target"); const bool here = p.compare(0, a.size(), a) == 0 || std::find(before.begin(), before.end(), t) == before.end(); if (here && std::find(found.begin(), found.end(), t) == found.end()) found.push_back(t); }
		if (found.empty()) { ice2kui::information(&d, MBOX_OK, "Schnellverbindung", "Es sind keine Ziele für eine Anmeldung per Schnellverbindung verfügbar."); return; }
		if (found.size() > 1) { ice2kui::information(&d, MBOX_OK, "Schnellverbindung", "Es wurden mehrere Ziele gefunden.\nWählen Sie ein einzelnes Ziel in der Liste aus, und klicken Sie auf \"Verbinden\"."); return; }
		if (!sessions(found[0]).empty()) { ice2kui::information(&d, MBOX_OK, "Schnellverbindung", "Mit diesem Ziel besteht bereits eine Verbindung."); return; }
		if (act("Anmeldung an Ziel wird versucht.", "login", { { "target", found[0] }, { "favorite", true } })) ice2kui::information(&d, MBOX_OK, "Schnellverbindung", "Anmeldung war erfolgreich.");
	}
	bool advanced(FXWindow* owner, const std::string& target, json::object& o) {
		Dlg a(owner, "Erweiterte Einstellungen");
		FXVerticalFrame* g = group(&a, "Verbindung herstellen über");
		FXMatrix* m = new FXMatrix(g, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 8,6);
		label(m, "&Lokaler Adapter:");
		FXListBox* iface = new FXListBox(m, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_FILL_X | LAYOUT_FILL_COLUMN);
		for (auto& i : arr(data, "interfaces")) { iface->appendItem(str(i) == "default" ? FXString("Standard") : fx(str(i))); if (str(o["iface"]) == str(i)) iface->setCurrentItem(iface->getNumItems() - 1); }
		iface->setNumVisible(std::min(8, std::max(1, (int)iface->getNumItems())));
		label(m, "&Zielportal-IP:");
		FXListBox* portal = new FXListBox(m, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_FILL_X | LAYOUT_FILL_COLUMN);
		portal->appendItem("Standard");
		for (auto& n : arr(data, "nodes")) if (str(n, "target") == target && portal->findItem(fx(str(n, "portal"))) < 0) { portal->appendItem(fx(str(n, "portal"))); if (str(o["portal"]) == str(n, "portal")) portal->setCurrentItem(portal->getNumItems() - 1); }
		portal->setNumVisible(std::min(8, (int)portal->getNumItems()));
		FXHorizontalFrame* c = row(group(&a, "CRC/Prüfsumme"));
		FXCheckButton* dd = new FXCheckButton(c, "&Datendigest", NULL, 0, CHECKBUTTON_NORMAL | LAYOUT_FIX_WIDTH, 0,0,180,0);
		FXCheckButton* hd = new FXCheckButton(c, "&Headerdigest");
		dd->setCheck(yes(o, "data"));
		hd->setCheck(yes(o, "header"));
		FXCheckButton* chap = new FXCheckButton(&a, "&CHAP-Anmeldung aktivieren");
		chap->setCheck(yes(o, "chap"));
		g = group(&a, "CHAP-Anmeldeinformationen");
		text(g, mmc3::wrap("Durch CHAP wird die Verbindungssicherheit durch Authentifizierung zwischen einem Ziel und einem Initiator erhöht. Geben Sie den Namen und den Schlüssel an, die auf dem Ziel für diesen Initiator eingerichtet sind.", 440));
		m = new FXMatrix(g, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 8,6);
		label(m, "&Name:");
		FXTextField* user = new FXTextField(m, 34, NULL, 0, FIELD | LAYOUT_FILL_X | LAYOUT_FILL_COLUMN);
		label(m, "Zi&elschlüssel:");
		FXTextField* secret = new FXTextField(m, 34, NULL, 0, FIELD | TEXTFIELD_PASSWD | LAYOUT_FILL_X | LAYOUT_FILL_COLUMN);
		user->setText(fx(str(o["user"]).empty() ? str(data, "initiator") : str(o["user"])));
		secret->setText(fx(str(o["secret"])));
		setOn(g, chap->getCheck());
		chap->setTarget(a.on([&, g] { setOn(g, chap->getCheck()); }));
		chap->setSelector(0);
		a.okCancel([&] {
			if (chap->getCheck() && secret->getText().empty()) return a.fail("CHAP erfordert einen gültigen geheimen Zielschlüssel. Geben Sie ihn in das Feld \"Zielschlüssel\" ein, und klicken Sie dann auf \"OK\".");
			o["advanced"] = true;
			o["iface"] = str(arr(data, "interfaces")[iface->getCurrentItem()]);
			o["portal"] = portal->getCurrentItem() ? std::string(portal->getItem(portal->getCurrentItem()).text()) : "";
			o["data"] = (bool)dd->getCheck();
			o["header"] = (bool)hd->getCheck();
			o["chap"] = (bool)chap->getCheck();
			o["user"] = trimmed(user->getText());
			o["secret"] = chap->getCheck() ? std::string(secret->getText().text()) : "";
			return true;
		});
		return a.execute(PLACEMENT_OWNER);
	}
	void logon(FXWindow* owner, const std::string& target) {
		Dlg c(owner, "Mit Ziel verbinden");
		json::object o = { { "target", target }, { "iface", "default" }, { "portal", "" }, { "data", false }, { "header", false }, { "chap", false }, { "user", "" }, { "secret", "" } };
		text(&c, "Zielname:");
		FXTextField* n = new FXTextField(&c, 52, NULL, 0, FIELD | TEXTFIELD_READONLY | LAYOUT_FILL_X);
		n->setText(fx(target));
		n->setBackColor(c.getApp()->getBaseColor());
		FXCheckButton* fav = new FXCheckButton(&c, "&Diese Verbindung der Liste der bevorzugten Ziele hinzufügen.");
		fav->setCheck(TRUE);
		new FXLabel(&c, mmc3::wrap("Dies veranlasst das System, bei jedem Neustart dieses Computers automatisch eine Verbindungswiederherstellung zu versuchen.", 400), NULL, JUSTIFY_LEFT, 0,0,0,0, 20,0,0,2);
		FXCheckButton* mp = new FXCheckButton(&c, "&Multipfad aktivieren");
		new FXLabel(&c, "Verbindet über alle Portale des Ziels. Dafür muss multipath-tools eingerichtet sein.", NULL, JUSTIFY_LEFT, 0,0,0,0, 20,0,0,2);
		FXHorizontalFrame* b = c.buttons();
		c.button(b, "&Erweitert...", [&] { advanced(&c, target, o); });
		c.button(b, "OK", [&] {
			o["favorite"] = (bool)fav->getCheck();
			o["multipath"] = mp->getCheck() && str(o["portal"]).empty();
			worker::Reply r = worker::call(&c, "Anmeldung an Ziel wird versucht.", W, "login", o, "Am Ziel anmelden");
			if (!r.ok) return;
			c.finish(true);
			take(r);
		}, BUTTON_DEFAULT | BUTTON_INITIAL);
		c.button(b, "Abbrechen", [&] { c.finish(false); });
		c.execute(PLACEMENT_OWNER);
	}
	void trennen(FXWindow* owner, const json::object& o, int n) {
		if (ice2kui::question(owner, MBOX_YES_NO, "Trennung von allen Sitzungen ausführen", "%s", mmc3::wrap("Die gesamte Anzahl der aktiven Sitzungen ist " + std::to_string(n) + ".\nTrennen Sie durch Klicken auf \"Ja\" alle Sitzungen.", 420).text()) != MBOX_CLICKED_YES) return;
		act("Das Ziel wird getrennt...", "logout", o);
	}
	void devices(FXWindow* owner, const std::vector<json::value>& ses) {
		Dlg g(owner, "Geräte");
		text(&g, "Geräte:");
		mmc::List* l = listBox(&g, 140, { { "Name", 210 }, { "Adresse", 90 }, { "Größe", 90 }, { "Volume/Bereitstellungspunkt", 190 } });
		for (auto& v : arr(data, "devices")) for (auto& s : ses) for (auto& n : arr(s, "devices")) if (str(n) == str(v, "name")) {
			l->appendItem(fx(str(v, "path") + (str(v, "model").empty() ? "" : " (" + str(v, "model") + ")") + "\t" + str(v, "address") + "\t" + size(get(v, "size")) + "\t" + worker::joined(v, "mounts")));
		}
		text(&g, "Partitionen und Laufwerke richten Sie in der Datenträgerverwaltung ein.");
		g.button(g.buttons(), "OK", [&] { g.finish(true); }, BUTTON_DEFAULT | BUTTON_INITIAL);
		g.execute(PLACEMENT_OWNER);
	}
	void properties(const std::string& target) {
		Dlg p(&d, "Eigenschaften");
		p.button(p.buttons(), "OK", [&] { p.finish(true); }, BUTTON_DEFAULT | BUTTON_INITIAL);
		FXTabBook* t = new FXTabBook(&p, NULL, 0, TABBOOK_NORMAL | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
		FXVerticalFrame* v = page(t, "Sitzungen");
		mmc::List* l = listBox(v, 110, { { "Bezeichner", 80 }, { "Quellportal", 150 }, { "Zielportal", 180 } });
		std::vector<json::value> s;
		FXTextField* f[7];
		auto show = [&] {
			const int i = l->currentRow();
			const json::value none, &x = i >= 0 && i < (int)s.size() ? s[i] : none;
			const std::string st = str(x, "state");
			const std::string val[] = { str(x, "tpg"), st == "LOGGED_IN" ? "Verbunden" : st == "FAILED" ? "Verbindung wird wiederhergestellt..." : st.empty() ? "" : "Getrennt", x.is_null() ? "" : "1", x.is_null() ? "" : "1", x.is_null() ? "" : yes(x, "chap") ? "CHAP" : "Keine angegeben", x.is_null() ? "" : digest(str(x, "header")), x.is_null() ? "" : digest(str(x, "data")) };
			for (int n = 0; n < 7; n++) f[n]->setText(fx(val[n]));
		};
		auto load = [&] {
			s = sessions(target);
			l->clearItems();
			for (auto& x : s) l->appendItem(fx(str(x, "sid") + "\t" + str(x, "source") + "\t" + str(x, "portal")));
			if (!s.empty()) l->selectRow(0);
			show();
		};
		line(&p, v, "Klicken Sie zum Hinzufügen einer Sitzung auf \"Sitzung hinzufügen\".", "Sit&zung hinzufügen", [&] { logon(&p, target); load(); });
		line(&p, v, "Wählen Sie zum Trennen die Sitzung aus, und klicken Sie dann auf \"Trennen\".", "&Trennen", [&] { const int i = l->currentRow(); if (i < 0) return; trennen(&p, { { "sid", str(s[i], "sid") } }, 1); load(); });
		line(&p, v, "Wählen Sie zum Anzeigen von Geräten eine Sitzung aus, und klicken Sie dann auf \"Geräte\".", "Ge&räte...", [&] { const int i = l->currentRow(); if (i >= 0) devices(&p, { s[i] }); });
		FXMatrix* m = new FXMatrix(group(v, "Sitzungsinformationen"), 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 8,3);
		int n = 0;
		for (const char* c : { "Kennzeichen für Zielportalgruppe:", "Status:", "Verbindungsanzahl:", "Maximale Verbindungsanzahl:", "Authentifizierung:", "Headerdigest:", "Datendigest:" }) f[n++] = shown(m, c, "");
		l->setTarget(p.on(show, SEL_SELECTED));
		v = page(t, "Portalgruppen");
		text(v, "Zugeordnete Netzwerkportale:");
		mmc::List* g = listBox(v, 200, { { "Portal", 240 }, { "Portalgruppe", 100 } });
		for (auto& x : arr(data, "nodes")) if (str(x, "target") == target) g->appendItem(fx(str(x, "portal") + "\t" + str(x, "tpg")));
		load();
		p.execute(PLACEMENT_OWNER);
	}
	void tabTargets(FXTabBook* t) {
		FXVerticalFrame* v = page(t, "Ziele");
		FXVerticalFrame* g = group(v, "Schnell verbinden");
		text(g, mmc3::wrap("Geben Sie zum Ermitteln eines Ziels und zur Anmeldung an diesem Ziel über eine Basisverbindung die IP-Adresse oder den DNS-Namen des Ziels ein, und klicken Sie dann auf \"Schnell verbinden\".", 470));
		FXHorizontalFrame* r = row(g);
		label(r, "&Ziel:");
		quick = field(r, "");
		new FXButton(r, "S&chnell verbinden...", NULL, d.on([this] { quickConnect(); }), 0, BUTTON | LAYOUT_CENTER_Y | LAYOUT_FIX_WIDTH, 0,0,130,0, 4,4,3,3);
		g = group(v, "Erkannte Ziele", LAYOUT_FILL_X | LAYOUT_FILL_Y);
		line(&d, g, "", "A&ktualisieren", [this] { act("Die Ziele werden gelesen...", "rescan"); });
		targets = listBox(g, 120, { { "Name", 360 }, { "Status", 100 } });
		targets->setTarget(d.on([this] { state(); }, SEL_SELECTED));
		connect = line(&d, g, "Wenn Sie eine Verbindung mithilfe erweiterter Optionen herstellen möchten, wählen Sie ein Ziel aus, und klicken Sie dann auf \"Verbinden\".", "&Verbinden", [this] { if (!picked().empty()) logon(&d, picked()); });
		disconnect = line(&d, g, "Soll ein Ziel vollständig getrennt werden, wählen Sie das Ziel aus, und klicken Sie dann auf \"Trennen\".", "&Trennen", [this] { trennen(&d, { { "target", picked() } }, (int)sessions(picked()).size()); });
		props = line(&d, g, "Wählen Sie zum Anzeigen der Zieleigenschaften, einschließlich der Sitzungen, das Ziel aus, und klicken Sie auf \"Eigenschaften\".", "E&igenschaften...", [this] { properties(picked()); });
		devs = line(&d, g, "Wählen Sie zum Anzeigen von Geräten, die einem Ziel zugeordnet sind, das Ziel aus, und klicken Sie dann auf \"Geräte\".", "Ge&räte...", [this] { devices(&d, sessions(picked())); });
	}

	// --- Suche ---
	void tabDiscovery(FXTabBook* t) {
		FXVerticalFrame* g = group(page(t, "Suche"), "Zielportale");
		line(&d, g, "Auf den folgenden Portalen wird nach Zielen gesucht:", "Akt&ualisieren", [this] {
			json::array all = arr(data, "portals");
			for (auto& p : all) if (!act("Ziel wird gesucht.", "discover", { { "portal", p } })) break;
		});
		portals = listBox(g, 140, { { "Adresse", 220 }, { "Port", 70 }, { "Adapter", 150 } });
		portals->setTarget(d.on([this] { state(); }, SEL_SELECTED));
		line(&d, g, "Klicken Sie zum Hinzufügen eines Zielportals auf \"Portal ermitteln\".", "&Portal ermitteln...", [this] {
			Dlg p(&d, "Zielportal ermitteln");
			text(&p, mmc3::wrap("Geben Sie die IP-Adresse oder den DNS-Namen und die Portnummer des hinzuzufügenden Portals ein.", 400));
			FXMatrix* m = new FXMatrix(&p, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,6,0,0, 14,3);
			label(m, "&IP-Adresse oder DNS-Name:");
			label(m, "Port: (Standard: 3260)");
			FXTextField* a = new FXTextField(m, 28, NULL, 0, FIELD);
			FXTextField* o = new FXTextField(m, 10, NULL, 0, FIELD | TEXTFIELD_INTEGER);
			o->setText("3260");
			p.focus(a);
			p.okCancel([&] {
				std::string h = trimmed(a->getText());
				if (h.empty()) return p.fail("Geben Sie die IP-Adresse oder den DNS-Namen ein.");
				if (h[0] != '[' && std::count(h.begin(), h.end(), ':') > 1) h = "[" + h + "]";
				return take(worker::call(&p, "Ziel wird gesucht.", W, "discover", { { "portal", h + ":" + trimmed(o->getText()) } }, "Zielportal hinzufügen"));
			});
			p.execute(PLACEMENT_OWNER);
		});
		drop = line(&d, g, "Wenn Sie ein Zielportal entfernen möchten, wählen Sie die oben genannte Adresse aus, und klicken Sie dann auf \"Entfernen\".", "Ent&fernen", [this] {
			const int r = portals->currentRow();
			if (r < 0) return;
			const std::string p = str(arr(data, "portals")[r]);
			bool used = false;
			for (auto& s : arr(data, "sessions")) used |= str(s, "portal") == p;
			if (ice2kui::question(&d, MBOX_YES_NO, "Zielportal entfernen", "%sMöchten Sie das Portal %s entfernen?", used ? "Es sind aktive Sitzungen mit dem entfernten Zielportal vorhanden. Sie bleiben bestehen.\n\n" : "", p.c_str()) == MBOX_CLICKED_YES) act("Das Portal wird entfernt...", "remove-portal", { { "portal", p } });
		});
	}

	// --- Bevorzugte Ziele ---
	void tabFavorites(FXTabBook* t) {
		FXVerticalFrame* v = page(t, "Bevorzugte Ziele");
		text(v, mmc3::wrap("Mit einem bevorzugten Ziel stellt der iSCSI-Initiatordienst bei jedem Neustart dieses Computers die Verbindung wieder her.", 480));
		text(v, mmc3::wrap("Wenn Sie dieser Liste ein Ziel hinzufügen möchten, muss die Standardoption \"Diese Verbindung der Liste der bevorzugten Ziele hinzufügen\" aktiviert sein, wenn Sie versuchen, die Verbindung mit dem Ziel herzustellen.", 480));
		line(&d, v, "Bevorzugte Ziele:", "&Aktualisieren", [this] { act("Die Ziele werden gelesen...", "status"); });
		liked = listBox(v, 160, { { "Name", 320 }, { "Portal", 160 } });
		liked->setTarget(d.on([this] { state(); }, SEL_SELECTED));
		details = line(&d, v, "Wählen Sie zum Anzeigen der Zieldetails ein Ziel aus, und klicken Sie dann auf \"Details\".", "&Details", [this] {
			const int r = liked->currentRow();
			if (r < 0) return;
			const json::value n = favorites[r];
			Dlg p(&d, "Details zum bevorzugten Ziel");
			FXMatrix* m = new FXMatrix(&p, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 8,4);
			const std::string a = str(n, "portal");
			shown(m, "Zielname:", str(n, "target"))->setNumColumns(40);
			shown(m, "IP-Adresse oder DNS-Name:", a.substr(0, a.rfind(':')));
			shown(m, "Port:", a.substr(a.rfind(':') + 1));
			shown(m, "Lokaler Adapter:", str(n, "iface") == "default" ? "Standard" : str(n, "iface"));
			shown(m, "Headerdigest:", digest(str(n, "header")));
			shown(m, "Datendigest:", digest(str(n, "data")));
			shown(m, "Authentifizierung:", str(n, "chap").empty() ? "Keine angegeben" : "CHAP (" + str(n, "chap") + ")");
			p.button(p.buttons(), "&OK", [&] { p.finish(true); }, BUTTON_DEFAULT | BUTTON_INITIAL);
			p.execute(PLACEMENT_OWNER);
		});
		unlike = line(&d, v, "Wenn die Verbindung mit einem Ziel nach dem Neustart des Systems nicht wiederhergestellt werden soll, wählen Sie das Ziel aus, und klicken Sie auf \"Entfernen\".", "&Entfernen", [this] {
			const int r = liked->currentRow();
			if (r < 0) return;
			const json::value n = favorites[r];
			if (ice2kui::question(&d, MBOX_YES_NO, TITLE, "%s", mmc3::wrap("Dieses System stellt dann nicht mehr automatisch eine Verbindung mit diesem Ziel her, wenn das System neu gestartet wird. Eine bestehende Verbindung bleibt.\n\nMöchten Sie den Vorgang fortsetzen?", 420).text()) == MBOX_CLICKED_YES)
				act("Das Ziel wird entfernt...", "favorite", { { "target", get(n, "target") }, { "portal", get(n, "portal") }, { "iface", get(n, "iface") }, { "on", false } });
		});
	}

	void tabVolumes(FXTabBook* t) {
		FXVerticalFrame* v = page(t, "Volumes und Geräte");
		text(v, mmc3::wrap("Diese Datenträger kommen von verbundenen iSCSI-Zielen. Damit ein Laufwerk nach dem Neustart wieder da ist, muss sein Ziel in der Liste der bevorzugten Ziele stehen; in /etc/fstab braucht es die Option _netdev.", 480));
		text(v, "Volumeliste:");
		volumes = listBox(v, 200, { { "Gerät", 130 }, { "Größe", 90 }, { "Verwendung", 250 } });
	}

	// --- Konfiguration ---
	void tabConfig(FXTabBook* t) {
		FXVerticalFrame* v = page(t, "Konfiguration");
		text(v, mmc3::wrap("Die vorliegenden Konfigurationseinstellungen sind global und betreffen alle künftigen Verbindungen mit dem Initiator.", 480));
		text(v, "Initiatorname:");
		initiator = new FXTextField(v, 40, NULL, 0, FIELD | TEXTFIELD_READONLY | LAYOUT_FILL_X);
		initiator->setBackColor(d.getApp()->getBaseColor());
		line(&d, v, "Klicken Sie auf \"Ändern\", um den Namen des Initiators zu ändern.", "Än&dern...", [this] {
			Dlg p(&d, "iSCSI-Initiatorname");
			text(&p, mmc3::wrap("Der Initiatorname wird von iSCSI verwendet, um diesen Computer eindeutig zu bezeichnen. Nach einer Änderung lehnen Ziele den Zugriff ab, bis Sie ihn auch dort ändern.", 440));
			text(&p, "Neuer Initiatorname:");
			FXTextField* f = new FXTextField(&p, 54, NULL, 0, FIELD | LAYOUT_FILL_X);
			f->setText(fx(str(data, "initiator")));
			p.focus(f);
			p.okCancel([&] { return take(worker::call(&p, "Der Name wird geändert...", W, "rename", { { "name", trimmed(f->getText()) } }, "Initiatorknotennamen ändern")); });
			p.execute(PLACEMENT_OWNER);
		});
		line(&d, v, "Klicken Sie zum Generieren eines Berichts zu allen angeschlossenen Zielen und Geräten im System auf die Berichtsoption.", "B&ericht", [this] {
			worker::Reply r = worker::call(&d, "Der Bericht wird erstellt...", W, "report", {}, "iSCSI-Initiatorbericht");
			if (!r.ok) return;
			const FXString f = FXFileDialog::getSaveFilename(&d, "iSCSI-Initiatorbericht", "iscsi-bericht.txt", "Textdateien (*.txt)\nAlle Dateien (*)");
			if (f.empty()) return;
			std::ofstream o(f.text());
			o << str(r.v, "text");
			o.close();
			if (!o) d.fail("Fehler beim Erstellen der Berichtsdatei.");
		});
	}

public:
	explicit Cpl(FXWindow* owner) : d(owner, "Eigenschaften von iSCSI-Initiator") {
		d.button(d.buttons(), "OK", [this] { d.finish(true); });
		FXTabBook* t = new FXTabBook(&d, NULL, 0, TABBOOK_NORMAL | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
		tabTargets(t);
		tabDiscovery(t);
		tabFavorites(t);
		tabVolumes(t);
		tabConfig(t);
		d.focus(quick);
		state();
	}
	void run(FXWindow* owner) {
		worker::Reply r = worker::call(owner, "Die Einstellungen werden gelesen...", W, "status", {}, TITLE);
		if (!r.ok) return;
		if (!yes(r.v, "installed")) {
			if (!mmc3::ask(owner, "iSCSI-Dienst konfigurieren", "Der iSCSI-Dienst (open-iscsi) ist nicht installiert. Für iSCSI ist er erforderlich.\n\nMöchten Sie ihn jetzt installieren?")) return;
			worker::Reply p = worker::call(owner, "Die Pakete werden gesucht...", W, "package-plan", {}, TITLE);
			if (!p.ok) return;
			r = worker::call(owner, "open-iscsi wird installiert...", W, "package-apply", { { "hash", get(p.v, "hash") } }, TITLE);
			if (!r.ok) return;
		}
		data = r.v;
		fill();
		d.execute(PLACEMENT_OWNER);
	}
};

} // namespace

namespace san {
bool iscsiAvailable() { return remote::exists("/usr/lib/ice2k/haops/iscsi_worker.py") || remote::exists("/usr/local/lib/ice2k/haops/iscsi_worker.py"); }
void iscsiDialog(FXWindow* owner) {
	if (!iscsiAvailable()) { mmc3::fail(owner, TITLE, "Das Paket ice2k-cli ist auf diesem Computer nicht installiert."); return; }
	Cpl c(owner);
	c.run(owner);
}
}
