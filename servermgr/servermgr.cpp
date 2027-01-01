// servermgr.cpp -- "Server-Manager" für ice2k
//
// Aufbau, Symbole und Beschriftungen nach ServerManager.msc aus Windows
// Server 2008 R2: links Rollen, Features, Diagnose, Konfiguration und
// Speicher, in der Mitte Übersichtsseiten, rechts Aktionen. Rollen und
// Pläne liefert worker.py, die Konsole rahmt ../common/mmc3.

#include <fx.h>
#include <FXPNGIcon.h>
#include "../common/ui/german.h"
#include "res/foxres.h"
#include "servermgr.h"
#include "../common/edition/edition.h"
#include "../common/remote/connect.h"
#include "../common/ui/wizard08.h"

#include <algorithm>
#include <cstring>
#include <set>
#include <sys/wait.h>
#include <unistd.h>

using namespace ice2kui;
using worker::str;
using worker::arr;
using worker::get;
using worker::yes;

const worker::Where W_READ = { "servermgr", "worker.py", "ice2k-servermgr", false, "-I", "result" };
static const worker::Where W_ROOT = { "servermgr", "worker.py", "ice2k-servermgr", true, "-I", "result" };

static json::value g_state;               // letzte Antwort auf "inventory"
static std::string g_edition;             // Version, der der Katalog folgt

static int generation() { const json::value& g = get(g_state, "generation"); return g.is_int64() ? (int)g.get_int64() : 4; }
static bool combined() { return generation() >= 5; }                   // ab 2012 ein gemeinsamer Assistent
static std::string host() { const std::string h = str(get(g_state, "system"), "host"); std::string u = h.empty() ? remote::hostname() : h; for (char& c : u) c = (char)toupper((unsigned char)c); return u; }

static const char* stateText(const std::string& s) {
	static const std::map<std::string, const char*> T = { { "external", "Separat, nicht integriert" }, { "native", "Teil des Systems" }, { "unknown", "Unbekannt" }, { "configured", "Eingerichtet" }, { "running", "Installiert, Dienst läuft" },
		{ "setup", "Installiert, Einrichtung prüfen" }, { "installed", "Installiert" }, { "partial", "Teilweise installiert" }, { "missing", "Nicht installiert" } };
	auto i = T.find(s);
	return i == T.end() ? "" : i->second;
}
static bool present(const json::value& i) { const std::string s = str(i, "state"); return s == "configured" || s == "running" || s == "setup" || s == "installed" || s == "partial"; }
static const unsigned char* stateIcon(const std::string& s) {
	return s == "running" || s == "installed" ? resico_m3_server_ok : s == "configured" || s == "setup" ? resico_m3_server_warn : s == "partial" ? resico_m3_server_info : s == "external" || s == "unknown" ? resico_m3_server_stop : s == "native" ? resico_m3_server_ok : resico_m3_server_down;
}
static const json::value& byId(const std::string& id) { static const json::value none; for (auto& i : arr(g_state, "items")) if (str(i, "id") == id) return i; return none; }
static std::vector<const json::value*> items(const char* kind, const std::string& parent = "") {
	std::vector<const json::value*> v;
	for (auto& i : arr(g_state, "items")) if (str(i, "kind") == kind && (parent.empty() || str(i, "parent") == parent)) v.push_back(&i);
	return v;
}

// ---------------------------------------------------------------------
// Andere Programme
// ---------------------------------------------------------------------
void launch(FXWindow* w, const std::string& program, std::vector<std::string> args) {
	// Nur diese Programme verwalten den verbundenen Computer. Die übrigen
	// arbeiten immer am eigenen -- dort wäre "Rolle auf SRV2" ein Irrtum.
	static const std::set<std::string> FAR = { "services", "eventvwr", "compmgmt", "diskmgmt", "dnsmgr", "dhcpmgr", "rras", "printmgr", "inetmgr", "ias", "dfs", "certsrv", "termsvc", "tsadmin", "clustermgr", "servermgr" };
	if (remote::active() && !FAR.count(program)) { mmc3::tell(w, "Server-Manager", "\"" + program + "\" verwaltet nur den Computer, auf dem es läuft. Starten Sie es direkt auf " + remote::name() + "."); return; }
	std::string path;
	for (const char* d : { "/usr/bin/", "/usr/sbin/", "/usr/local/bin/", "/usr/local/sbin/" }) if (path.empty() && ::access((d + program).c_str(), X_OK) == 0) path = d + program;
	if (path.empty()) { mmc3::tell(w, "Server-Manager", "Das Programm \"" + program + "\" ist auf diesem Computer nicht installiert. Es gehört zum Paket ice2k-" + program + "."); return; }
	const pid_t pid = fork();
	if (pid == 0) {
		setsid();
		if (fork() == 0) {
			remote::exportEnv();
			if (!g_edition.empty()) setenv("ICE2K_TOOLS", g_edition.c_str(), 1);
			std::vector<char*> v = { &path[0] };
			for (auto& a : args) v.push_back(&a[0]);
			v.push_back(NULL);
			::execv(v[0], v.data());
			_exit(127);
		}
		_exit(0);
	}
	if (pid > 0) waitpid(pid, NULL, 0);
}

// Admin Center: läuft in Cockpit; einschalten fragt vorher
static void openAdminCenter(FXWindow* w, const std::string& id) {
	const std::string page = id == "containers" ? "containers" : id == "jit" ? "users" : id == "migration" ? "files" : "overview";
	const std::string setup = "/usr/sbin/ice2k-wac-setup";
	if (remote::active()) { mmc3::tell(w, "Admin Center", "Öffnen Sie das Admin Center direkt auf " + remote::name() + " im Browser (Anschluss 9090)."); return; }
	if (::access(setup.c_str(), X_OK) != 0) { mmc3::tell(w, "Admin Center", "Das Admin Center ist nicht installiert. Es gehört zum Paket ice2k-wac."); return; }
	std::string on, sock;
	mmc3::work(w, "Das Admin Center wird geprüft...", [&] { remote::run({ setup, "status" }, on); remote::run({ "systemctl", "is-active", "cockpit.socket" }, sock); });
	if (on.compare(0, 2, "an") != 0 || sock.compare(0, 6, "active") != 0) {
		if (!mmc3::ask(w, "Admin Center", "Das Admin Center ist ausgeschaltet. Möchten Sie es einschalten?\n\nDabei wird Cockpit auf dem Anschluss 9090 (HTTPS) erreichbar und bekommt die Oberfläche des Admin Centers. Prüfen Sie vorher Firewall und Zertifikat.")) return;
		int rc = -1;
		std::string o, e;
		mmc3::work(w, "Das Admin Center wird eingeschaltet...", [&] { rc = remote::run({ "i2ksudo", setup, "on" }, o, &e); });
		if (rc != 0) { mmc3::fail(w, "Admin Center", "Das Admin Center konnte nicht eingeschaltet werden.\n\n" + (e.empty() ? o : e)); return; }
	}
	const std::string url = "https://localhost:9090/#/server/localhost/" + page;
	if (fork() == 0) { setsid(); execlp("xdg-open", "xdg-open", url.c_str(), (char*)NULL); _exit(127); }
}

static void openTool(FXWindow* w, const json::value& i) {
	const std::string id = str(i, "id"), tool = str(i, "tool");
	if (tool == "ice2k-wac-setup") { openAdminCenter(w, id); return; }
	if (id == "ipam") { ipamWindow(w); return; }
	launch(w, tool, id == "smb3" ? std::vector<std::string>{ "--smb-settings" } : id == "replica" ? std::vector<std::string>{ "--storage-replica" } : std::vector<std::string>());
}

// ---------------------------------------------------------------------
// Baum mit Kontrollkästchen: Leertaste oder Klick auf das Kästchen
// ---------------------------------------------------------------------
class CheckTree : public FXTreeList {
public:
	struct Entry { FXTreeItem* item; std::string id; bool checked, fixed; };
	std::vector<Entry> all;
	std::function<void()> changed, moved;
	CheckTree(FXComposite* p) : FXTreeList(p, NULL, 0, TREELIST_BROWSESELECT | TREELIST_SHOWS_LINES | TREELIST_SHOWS_BOXES | TREELIST_ROOT_BOXES | LAYOUT_FILL_X | LAYOUT_FILL_Y) {}
	Entry* at(FXTreeItem* i) { for (auto& e : all) if (e.item == i) return &e; return NULL; }
	Entry* at(const std::string& id) { for (auto& e : all) if (e.id == id) return &e; return NULL; }
	void add(const std::string& parent, const std::string& id, const std::string& text, bool on, bool fixed) {
		Entry* p = parent.empty() ? NULL : at(parent);
		FXIcon* i = mmc3::pngIcon(on ? resico_m3_check : resico_m3_uncheck);
		all.push_back({ appendItem(p ? p->item : NULL, fx(text), i, i), id, on, fixed });
		if (fixed) disableItem(all.back().item);
		if (p) expandTree(p->item);
	}
	void check(Entry& e, bool on) {
		if (e.fixed || e.checked == on) return;
		e.checked = on;
		FXIcon* i = mmc3::pngIcon(on ? resico_m3_check : resico_m3_uncheck);
		setItemOpenIcon(e.item, i);
		setItemClosedIcon(e.item, i);
		// Ein Rollendienst zieht seine Rolle mit, wie im Original
		if (on) { if (Entry* p = at(e.item->getParent())) check(*p, true); }
		else for (FXTreeItem* c = e.item->getFirst(); c; c = c->getNext()) if (Entry* k = at(c)) check(*k, false);
	}
	std::vector<std::string> chosen() const { std::vector<std::string> v; for (auto& e : all) if (e.checked && !e.fixed) v.push_back(e.id); return v; }
	virtual long handle(FXObject* s, FXSelector sel, void* p) {
		const FXEvent* ev = (const FXEvent*)p;
		if (sel == FXSEL(SEL_KEYPRESS, 0) && ev->code == KEY_space) { if (Entry* e = at(getCurrentItem())) { check(*e, !e->checked); if (changed) changed(); } return 1; }
		FXTreeItem* before = getCurrentItem();
		const long r = FXTreeList::handle(s, sel, p);
		if (sel == FXSEL(SEL_LEFTBUTTONRELEASE, 0) && !ev->moved) {
			FXTreeItem* i = getItemAt(ev->win_x, ev->win_y);
			if (i && hitItem(i, ev->win_x, ev->win_y) == 1) if (Entry* e = at(i)) { check(*e, !e->checked); if (changed) changed(); }
		}
		if (getCurrentItem() != before && moved) moved();
		return r;
	}
};

// ---------------------------------------------------------------------
// Assistenten "Rollen hinzufügen", "Features hinzufügen", "... entfernen"
// ---------------------------------------------------------------------
static const char* const BEFORE_ADD = "Mit diesem Assistenten installieren Sie %s auf diesem Server. Er installiert die Pakete und das passende Verwaltungsprogramm. Eingerichtet wird eine Rolle danach in ihrem eigenen Programm.\n\n"
	"Prüfen Sie vorher Folgendes:\n- Das Administratorkonto hat ein sicheres Kennwort.\n- Netzwerkeinstellungen, etwa feste IP-Adressen, sind eingerichtet.\n- Die neuesten Sicherheitsupdates sind installiert.\n\nPakete können beim Installieren Dienste starten.";

static bool setupWizard(FXWindow* owner, bool add, const std::string& scope, const std::string& preselect = "") {
	const bool feature = scope == "feature", both = scope == "all";
	const std::string what = both ? "Rollen und Features" : feature ? "Features" : generation() < 3 ? "Serverfunktionen" : "Rollen";
	const std::string title = both ? (add ? "Assistent zum Hinzufügen von Rollen und Features" : "Assistent zum Entfernen von Rollen und Features") : "Assistent \"" + what + (add ? " hinzufügen\"" : " entfernen\"");
	if (!yes(g_state, "packages_ok")) { mmc3::fail(owner, "Server-Manager", "Der Paketbestand kann nicht gelesen werden. Ohne ihn lassen sich keine " + what + " ändern."); return false; }

	Wizard08 w(owner, fx(title), mmc3::pngIcon(resico_sm_32), 740, 450);
	w.onlyAtEnd = true;
	json::value plan;
	bool applied = false, installed = false;

	FXVerticalFrame* p = w.page("Vorbemerkungen");
	char intro[1500];
	snprintf(intro, sizeof intro, add ? BEFORE_ADD : "Mit diesem Assistenten entfernen Sie %s von diesem Server.\n\nHier lassen sich nur Verwaltungsprogramme entfernen, die keine Daten enthalten. Active Directory sowie Routing und RAS bauen Sie in ihrem eigenen Programm zurück; der Assistent bietet es am Ende an.\n\nDienste, Konfigurationen und Daten anderer Rollen bleiben unverändert.", what.c_str());
	text(p, mmc3::wrap(intro, 490));

	p = w.page(fx(both ? "Rollen und Features" : feature ? "Features" : what == "Rollen" ? "Serverrollen" : what));
	text(p, mmc3::wrap(add ? "Wählen Sie aus, was Sie auf diesem Server installieren möchten." : "Wählen Sie aus, was Sie von diesem Server entfernen möchten.", 490));
	FXHorizontalFrame* h = new FXHorizontalFrame(p, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 12,0);
	FXPacker* tp = new FXPacker(h, FIELD | LAYOUT_FIX_WIDTH | LAYOUT_FILL_Y, 0,0,310,0, 0,0,0,0);
	CheckTree* tree = new CheckTree(tp);
	FXVerticalFrame* d = new FXVerticalFrame(h, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,6);
	text(d, "Beschreibung:");
	FXLabel* about = text(d, " ");
	for (auto& i : arr(g_state, "items")) {
		const std::string kind = str(i, "kind"), id = str(i, "id"), mode = str(i, "mode");
		if (!both && feature != (kind == "feature")) continue;
		const bool have = present(i), can = add ? yes(i, "add") : yes(i, "remove") && have;
		if (!add && !can) continue;
		tree->add(str(i, "parent"), id, str(i, "name") + (add && have ? "  (Installiert)" : mode == "external" ? "  (nicht verfügbar)" : ""), add && have, !can || (add && have));
	}
	if (tree->all.empty()) text(d, mmc3::wrap("Hier ist nichts installiert, was sich entfernen lässt.", 190));
	tree->moved = [&] {
		CheckTree::Entry* e = tree->at(tree->getCurrentItem());
		if (!e) return;
		const json::value& i = byId(e->id);
		std::string t = str(i, "note");
		if (!t.empty()) t += "\n\n";
		t += "Grundlage: " + str(i, "backend") + "\nZustand: " + stateText(str(i, "state"));
		if (!str(i, "manager").empty()) t += "\nVerwaltung: " + str(i, "manager");
		about->setText(mmc3::wrap(t, 185));
	};
	if (CheckTree::Entry* e = tree->at(preselect)) { tree->check(*e, true); tree->setCurrentItem(e->item); tree->makeItemVisible(e->item); }
	else if (tree->getFirstItem()) tree->setCurrentItem(tree->getFirstItem());
	tree->moved();
	w.leave([&]() -> bool {
		const std::vector<std::string> ids = tree->chosen();
		if (ids.empty()) return w.fail(std::string("Wählen Sie mindestens einen Eintrag aus.")), false;
		json::object q;
		q["edition"] = g_edition;
		q["action"] = add ? "add" : "remove";
		json::array a;
		for (auto& i : ids) a.push_back(json::value(i));
		q["ids"] = a;
		worker::Reply r = worker::call(&w, "Die Auswahl wird geprüft...", W_READ, "plan", q, title);
		if (r.ok) plan = r.v;
		return r.ok;
	}, tree);

	p = w.page("Bestätigung");
	text(p, mmc3::wrap(add ? "Die folgenden Komponenten werden installiert. Klicken Sie auf \"Weiter\", um zu beginnen." : "Die folgenden Komponenten werden entfernt. Klicken Sie auf \"Weiter\", um zu beginnen.", 490));
	FXPacker* cp = new FXPacker(p, FIELD | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	FXText* confirm = new FXText(cp, NULL, 0, TEXT_READONLY | TEXT_WORDWRAP | LAYOUT_FILL_X | LAYOUT_FILL_Y);
	w.entering([&] {
		std::string t;
		for (auto& i : arr(plan, "items")) t += str(i, "name") + "\n";
		if (!arr(plan, "setups").empty()) {
			t += add ? "\nDanach im eigenen Programm einzurichten:\n" : "\nIm eigenen Programm zurückzubauen:\n";
			for (auto& s : arr(plan, "setups")) t += "  " + str(byId(str(s)), "name") + "\n";
		}
		const std::string pk = worker::joined(plan, "packages");
		t += "\nPakete: " + (pk.empty() ? "keine Änderung" : pk) + "\n";
		if (!str(plan, "command").empty()) t += "Befehl: " + str(plan, "command") + "\n\nVorschau von APT:\n" + str(plan, "output");
		confirm->setText(fx(t));
	});
	w.leave([&]() -> bool {
		if (applied) return true;
		json::object q;
		q["edition"] = g_edition;
		q["action"] = add ? "add" : "remove";
		q["ids"] = json::array();
		for (auto& i : tree->chosen()) q["ids"].as_array().push_back(json::value(i));
		q["token"] = str(plan, "token");
		worker::Reply r;
		if (arr(plan, "packages").empty()) { r.ok = true; json::object o; o["code"] = 0; o["output"] = "Es waren keine Pakete zu ändern."; r.v = o; }
		else r = worker::call(&w, add ? "Die Installation läuft. Schalten Sie den Server nicht aus..." : "Das Entfernen läuft. Schalten Sie den Server nicht aus...", W_ROOT, "apply", q, title);
		if (!r.ok) return false;
		applied = true;
		installed = str(r.v, "code") == "0";
		plan.as_object()["result"] = r.v;
		return true;
	});

	p = w.page("Ergebnisse");
	FXLabel* head = text(p, " ");
	FXPacker* rp = new FXPacker(p, FIELD | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	FXText* log = new FXText(rp, NULL, 0, TEXT_READONLY | TEXT_WORDWRAP | LAYOUT_FILL_X | LAYOUT_FILL_Y);
	FXVerticalFrame* next = new FXVerticalFrame(p, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 0,4);
	w.entering([&] {
		head->setText(mmc3::wrap(!installed ? "Der Vorgang ist fehlgeschlagen. Die Ausgabe von APT zeigt den Grund." : add ? "Die Installation war erfolgreich. Eine Rolle arbeitet erst, wenn sie eingerichtet ist." : "Die Pakete wurden entfernt.", 490));
		log->setText(fx(str(get(plan, "result"), "output")));
		if (!installed || next->getFirst()) return;
		std::set<std::string> seen;
		for (auto& s : arr(plan, "setups")) {
			const std::string id = str(s), tool = str(byId(id), "tool");
			if (tool.empty() || !seen.insert(tool + (id == "smb3" || id == "replica" ? id : "")).second) continue;
			w.button(next, (str(byId(id), "name") + (add ? " einrichten..." : " zurückbauen...")).c_str(), [&w, id] { openTool(&w, byId(id)); });
		}
		next->create();
		next->recalc();
	});
	w.execute(PLACEMENT_OWNER);
	return applied;
}

// ---------------------------------------------------------------------
// Hauptfenster
// ---------------------------------------------------------------------
class Manager {
	mmc3::Window& w;
	int root, roles, features, diag, conf, store;
	std::string roleKey;

	void wizard(bool add, const std::string& scope, const std::string& id = "") { if (setupWizard(&w, add, combined() ? "all" : scope, id)) { load(); w.show(); } }
	void tool(const std::string& p, std::vector<std::string> a = {}) { launch(&w, p, a); }

	std::string roleWord() const { return generation() < 3 ? "Serverfunktionen" : "Rollen"; }

	mmc3::Acts mainActs() {
		mmc3::Acts a;
		if (combined()) {
			a.push_back({ "Rollen und Features &hinzufügen...", [this] { wizard(true, "all"); } });
			a.push_back({ "Rollen und Features &entfernen...", [this] { wizard(false, "all"); } });
		} else {
			a.push_back({ "Rollen &hinzufügen...", [this] { wizard(true, "role"); } });
			a.push_back({ "Features h&inzufügen...", [this] { wizard(true, "feature"); } });
		}
		if (!str(byId("ipam"), "id").empty()) a.push_back({ "IP-Adressverwaltung (IP&AM)...", [this] { ipamWindow(&w); } });
		mmc3::Act v { "&Windows-Version des Katalogs", nullptr };
		for (auto& x : arr(g_state, "versions")) {
			const std::string k = str(x, "key"), n = str(x, "name");
			v.sub.push_back({ "Windows Server " + n + (k == g_edition ? "  (gewählt)" : ""), [this, k] { g_edition = k; load(); w.show(); } });
		}
		a.push_back({ "-", nullptr });
		a.push_back(v);
		return a;
	}

	static std::string logonOff() { const char* h = getenv("HOME"); return std::string(h ? h : "/root") + "/.ice2k-srvcfg-off"; }
	static void toggleLogon() {
		const std::string f = logonOff();
		if (access(f.c_str(), F_OK) == 0) unlink(f.c_str());
		else { std::ofstream out(f); out << "Der Server-Manager wird bei der Anmeldung nicht angezeigt.\n"; }
	}
	void overview() {
		const json::value& s = get(g_state, "system");
		w.page("Server-Manager (" + host() + ")", "Verschaffen Sie sich einen Überblick über den Status dieses Servers, führen Sie häufig verwendete Verwaltungsaufgaben aus, und fügen Sie Serverrollen und Features hinzu, oder entfernen Sie sie.", resico_sm_32);
		FXVerticalFrame* c = w.section("Serverübersicht: Computerinformationen", { { "Computerverwaltung", [this] { tool("compmgmt"); } }, { "Remotedesktop konfigurieren", [this] { tool("termsvc"); } }, { "Aufgaben der Erstkonfiguration", [this] { tool("servermgr", { "--initial" }); } },
			// dieselbe Datei wie "Dialog beim Start anzeigen" in srvcfg; ausgewertet von ice2k (welcomewrap)
			{ access(logonOff().c_str(), F_OK) == 0 ? "Diese Konsole bei der Anmeldung wieder anzeigen" : "Diese Konsole bei der Anmeldung nicht anzeigen", [this] { toggleLogon(); w.show(); } } });
		std::string nets;
		for (auto& n : arr(s, "networks")) { const std::string ip = worker::joined(n, "addresses"); if (!ip.empty()) nets += (nets.empty() ? "" : "\n") + str(n, "name") + ": " + ip; }
		const bool dc = str(s, "role") == "active directory domain controller";
		w.lines(c, { { "Vollständiger Computername:", str(s, "fqdn") }, { "Domäne:", str(s, "realm").empty() ? "Keine" : str(s, "realm") + (dc ? " (Domänencontroller)" : "") }, { "Netzwerk:", nets },
		             { "Remotedesktop:", yes(s, "rdp") ? "Aktiviert" : "Deaktiviert" }, { "Verwaltung über SSH:", yes(s, "ssh") ? "Aktiviert" : "Deaktiviert" }, { "Betriebssystem:", str(s, "os") + "\nKernel " + str(s, "kernel") } });
		c = w.section("Serverübersicht: Sicherheitsinformationen", { { "Routing und RAS (Firewall)", [this] { tool("rras"); } }, { "Lokale Sicherheitsrichtlinie", [this] { tool("secpol", { "--local" }); } } });
		w.lines(c, { { "Firewall:", arr(s, "firewall").empty() ? "Kein Dienst aktiv" : worker::joined(s, "firewall") }, { "Verfügbare Updates:", get(s, "updates").is_null() ? "Nicht ermittelbar" : str(s, "updates") }, { "Paketlisten vom:", str(s, "updates_checked").empty() ? "Unbekannt" : str(s, "updates_checked") } });
		summary(roleWord() + "übersicht", "role");
		summary("Featureübersicht", "feature");
	}
	void summary(const std::string& title, const char* kind) {
		const bool f = !strcmp(kind, "feature");
		std::string have;
		int n = 0, all = 0;
		for (auto* i : items(kind)) { if (str(*i, "mode") == "external") continue; all++; if (present(*i)) { n++; have += "\n   " + str(*i, "name"); } }
		mmc3::Acts l = { { std::string("Zu ") + (f ? "Features" : "Rollen") + " wechseln", [this, f] { w.choose(f ? features : roles); w.show(); } } };
		if (combined()) l.push_back({ "Rollen und Features hinzufügen", [this] { wizard(true, "all"); } });
		else { l.push_back({ f ? "Features hinzufügen" : "Rollen hinzufügen", [this, f] { wizard(true, f ? "feature" : "role"); } }); l.push_back({ f ? "Features entfernen" : "Rollen entfernen", [this, f] { wizard(false, f ? "feature" : "role"); } }); }
		FXVerticalFrame* c = w.section(title, l);
		w.note(c, std::string(f ? "Features" : roleWord()) + ": " + std::to_string(n) + " von " + std::to_string(all) + " installiert" + have);
	}

	void listOf(const char* kind) {
		const bool f = !strcmp(kind, "feature");
		auto v = std::make_shared<std::vector<std::string> >();
		w.table(f ? "Features" : roleWord(), { { "Name", 280 }, { "Zustand", 180 }, { "Grundlage", 200 } }, f ? "Zeigt die Features dieses Servers an, fügt sie hinzu oder entfernt sie." : "Zeigt die Integrität der auf dem Server installierten Rollen an und fügt Rollen hinzu oder entfernt sie.");
		for (auto* i : items(kind)) {
			w.row({ str(*i, "name"), stateText(str(*i, "state")), str(*i, "backend") }, stateIcon(str(*i, "state")));
			v->push_back(str(*i, "id"));
			if (!f) for (auto* s : items("service", str(*i, "id"))) { w.row({ "      " + str(*s, "name"), stateText(str(*s, "state")), str(*s, "backend") }, stateIcon(str(*s, "state"))); v->push_back(str(*s, "id")); }
		}
		w.rowName = [v](int r) { return str(byId((*v)[r]), "name"); };
		w.rowFacts = [v](int r) {
			const json::value& i = byId((*v)[r]);
			std::string u;
			for (auto& x : arr(i, "units")) u += (u.empty() ? "" : ", ") + str(x, "name") + " (" + (str(x, "state") == "active" ? "läuft" : str(x, "state").empty() ? "nicht vorhanden" : "läuft nicht") + ")";
			return mmc3::Facts{ { "Zustand:", stateText(str(i, "state")) }, { "Grundlage:", str(i, "backend") }, { "Pakete:", worker::joined(i, "packages") }, { "Systemdienste:", u }, { "Verwaltung:", str(i, "manager") }, { "Ab Windows Server:", str(i, "since") }, { "Hinweis:", str(i, "note") } };
		};
		w.rowActs = [this, v](int r) { return itemActs((*v)[r]); };
		w.rowOpen = [this, v](int r) { const json::value& i = byId((*v)[r]); if (!str(i, "tool").empty() && present(i)) openTool(&w, i); };
	}
	mmc3::Acts itemActs(const std::string& id) {
		const json::value& i = byId(id);
		const bool have = present(i);
		mmc3::Acts a;
		if (!str(i, "tool").empty() && str(i, "mode") != "external") a.push_back({ have ? "&Verwalten..." : "Verwaltungsprogramm &öffnen...", [this, id] { openTool(&w, byId(id)); }, true });
		if (yes(i, "add") && !have) a.push_back({ "&Hinzufügen...", [this, id] { wizard(true, str(byId(id), "kind") == "feature" ? "feature" : "role", id); } });
		if (yes(i, "remove") && have) a.push_back({ "&Entfernen...", [this, id] { wizard(false, str(byId(id), "kind") == "feature" ? "feature" : "role", id); } });
		return a;
	}
	void rolePage(const std::string& id) {
		const json::value& i = byId(id);
		w.page(str(i, "name"), str(i, "note"), resico_sm_32);
		mmc3::Acts l;
		if (!str(i, "tool").empty()) l.push_back({ "Verwaltungsprogramm öffnen", [this, id] { openTool(&w, byId(id)); } });
		l.push_back({ "Zu Diensten wechseln", [this] { tool("services"); } });
		l.push_back({ "Zu Ereignissen wechseln", [this] { tool("eventvwr"); } });
		FXVerticalFrame* c = w.section("Zusammenfassung", l);
		mmc3::Facts f = { { "Zustand:", stateText(str(i, "state")) }, { "Grundlage:", str(i, "backend") } };
		for (auto& u : arr(i, "units")) if (!str(u, "state").empty()) f.push_back({ str(u, "name") + ":", str(u, "state") == "active" ? "Wird ausgeführt" : "Beendet" });
		w.lines(c, f);
		if (str(i, "state") == "setup") w.note(c, "Die Pakete sind da. Ob die Rolle fertig eingerichtet ist, zeigt ihr Verwaltungsprogramm.");
		auto kids = items("service", id);
		if (kids.empty()) return;
		c = w.section("Rollendienste", { { "Rollendienste hinzufügen", [this, id] { wizard(true, "role", id); } } });
		mmc3::Facts k;
		for (auto* s : kids) k.push_back({ str(*s, "name"), present(*s) ? "Installiert" : str(*s, "mode") == "external" ? "Nicht verfügbar" : "Nicht installiert" });
		w.lines(c, k);
	}
	void links(const std::string& title, const std::string& what, const mmc3::Acts& a) {
		w.page(title, what);
		FXVerticalFrame* c = w.section("Programme");
		for (auto& x : a) w.link(c, x);
	}

public:
	explicit Manager(mmc3::Window& win) : w(win) {
		root = w.add(0, "Server-Manager (" + host() + ")", resico_sm_16, [this] { overview(); }, [this] { return mainActs(); });
		roles = w.add(root, "Rollen", resico_m3_folder_server, [this] { listOf("role"); }, [this] { return mmc3::Acts{ { combined() ? "Rollen und Features &hinzufügen..." : "Rollen &hinzufügen...", [this] { wizard(true, "role"); } }, { combined() ? "Rollen und Features &entfernen..." : "Rollen &entfernen...", [this] { wizard(false, "role"); } } }; });
		features = w.add(root, "Features", resico_m3_folder_list, [this] { listOf("feature"); }, [this] { return mmc3::Acts{ { combined() ? "Rollen und Features &hinzufügen..." : "Features &hinzufügen...", [this] { wizard(true, "feature"); } }, { combined() ? "Rollen und Features &entfernen..." : "Features &entfernen...", [this] { wizard(false, "feature"); } } }; });
		const mmc3::Acts D = { { "Ereignisanzeige", [this] { tool("eventvwr"); } }, { "Leistung (Systemmonitor)", [this] { tool("perfmon"); } } };
		const mmc3::Acts C = { { "Dienste", [this] { tool("services"); } }, { "Lokale Benutzer und Gruppen (Computerverwaltung)", [this] { tool("compmgmt"); } }, { "Windows-Firewall (Routing und RAS)", [this] { tool("rras"); } } };
		const mmc3::Acts S = { { "Serversicherung", [this] { tool("ntbackup"); } }, { "Datenträgerverwaltung", [this] { tool("diskmgmt"); } } };
		diag = w.add(root, "Diagnose", resico_m3_filter, [=, this] { links("Diagnose", "Ereignisse und Leistung dieses Servers prüfen.", D); }, [=] { return D; });
		conf = w.add(root, "Konfiguration", resico_m3_folder, [=, this] { links("Konfiguration", "Dienste, Konten und Firewall dieses Servers einstellen.", C); }, [=] { return C; });
		store = w.add(root, "Speicher", resico_m3_folder_drive, [=, this] { links("Speicher", "Datenträger und Sicherungen dieses Servers verwalten.", S); }, [=] { return S; });
		w.reload = [this] { load(); };
		w.mmc()->canConnect = true;
	}
	void load() {
		json::object q;
		if (!g_edition.empty()) q["edition"] = g_edition;
		worker::Reply r = worker::call(&w, "Die Serverdaten werden gesammelt...", W_READ, "inventory", q, "Server-Manager");
		if (r.ok) g_state = r.v;
		g_edition = str(g_state, "edition").empty() ? g_edition : str(g_state, "edition");
		w.rename(root, "Server-Manager (" + host() + ")");
		w.rename(roles, roleWord());
		int n = 0;
		std::string key;
		for (auto* i : items("role")) if (present(*i)) { n++; key += str(*i, "id") + " "; }
		if (key != roleKey) {
			roleKey = key;
			w.clear(roles);
			for (auto* i : items("role")) if (present(*i)) { const std::string id = str(*i, "id"); w.add(roles, str(*i, "name"), resico_m3_server, [this, id] { rolePage(id); }, [this, id] { return itemActs(id); }); }
		}
		w.status(!r.ok ? "Die Serverdaten konnten nicht gelesen werden." : "Windows Server " + str(g_state, "edition_name") + "   |   " + std::to_string(n) + (n == 1 ? " Rolle" : " Rollen") + " installiert   |   " + (yes(g_state, "services_ok") ? "Dienststatus verfügbar" : "Dienststatus nicht verfügbar"));
	}
	void go(const std::string& page, bool wiz) {
		if (page == "role" || page == "feature") { w.choose(page == "role" ? roles : features); w.show(); }
		if (wiz) wizard(true, page == "feature" ? "feature" : page == "all" ? "all" : "role");
	}
};

// ---------------------------------------------------------------------
// "Aufgaben der Erstkonfiguration" (oobe.exe)
// ---------------------------------------------------------------------
static void initialPage(mmc3::Window& w) {
	auto tool = [&w](const char* p) { return [&w, p] { launch(&w, p); }; };
	const json::value& s = get(g_state, "system");
	w.page("Aufgaben der Erstkonfiguration", "Führen Sie die folgenden Aufgaben aus, um diesen Server zu konfigurieren.", resico_sm_32);
	std::string nets;
	for (auto& n : arr(s, "networks")) { const std::string ip = worker::joined(n, "addresses"); nets += (nets.empty() ? "" : "\n") + str(n, "name") + ": " + (ip.empty() ? "keine Adresse" : ip); }
	FXVerticalFrame* c = w.section("1  Computerinformationen bereitstellen", { { "Zeitzone festlegen", tool("timedate") }, { "Computername und Netzwerk", tool("sysdm") }, { "Active Directory installieren (dcpromo)", tool("dcpromo") } });
	w.lines(c, { { "Zeitzone:", str(s, "timezone") }, { "Netzwerk:", nets }, { "Vollständiger Computername:", str(s, "fqdn") }, { "Domäne:", str(s, "realm").empty() ? "Keine" : str(s, "realm") } });
	c = w.section("2  Diesen Server aktualisieren", { { "Updates herunterladen und installieren", tool("synaptic") } });
	w.lines(c, { { "Verfügbare Updates:", get(s, "updates").is_null() ? "Nicht ermittelbar" : str(s, "updates") }, { "Paketlisten vom:", str(s, "updates_checked").empty() ? "Unbekannt" : str(s, "updates_checked") } });
	auto wizard = [&w](const char* scope) { return [&w, scope] { if (setupWizard(&w, true, scope)) w.onRefresh(NULL, 0, NULL); }; };
	mmc3::Acts l;
	if (combined()) l.push_back({ "Rollen und Features hinzufügen", wizard("all") });
	else { l.push_back({ "Rollen hinzufügen", wizard("role") }); l.push_back({ "Features hinzufügen", wizard("feature") }); }
	l.push_back({ "Remotedesktop aktivieren", tool("termsvc") });
	l.push_back({ "Windows-Firewall konfigurieren", tool("rras") });
	c = w.section("3  Diesen Server anpassen", l);
	std::string r, f;
	for (auto* i : items("role")) if (present(*i)) r += (r.empty() ? "" : ", ") + str(*i, "name");
	for (auto* i : items("feature")) if (present(*i)) f += (f.empty() ? "" : ", ") + str(*i, "name");
	w.lines(c, { { "Rollen:", r.empty() ? "Keine" : r }, { "Features:", f.empty() ? "Keine" : f }, { "Remotedesktop:", yes(s, "rdp") ? "Aktiviert" : "Deaktiviert" }, { "Firewall:", arr(s, "firewall").empty() ? "Kein Dienst aktiv" : worker::joined(s, "firewall") } });
}

int main(int argc, char* argv[]) {
	remote::start(argc, argv);
	std::string page;
	bool wiz = false;
	for (int i = 1; i < argc; i++) {
		const std::string a = argv[i];
		if (a == "--roles") page = "role";
		else if (a == "--features") page = "feature";
		else if (a == "--all") page = "all";
		else if (a == "--initial" || a == "--ipam") page = a.substr(2);
		else if (a == "--wizard") wiz = true;
		else if (a == "--edition" && i + 1 < argc) g_edition = argv[++i];
	}
	FXApp app("ServerMgr", "Ice2KProj");
	ice2kui::Session ice2kSession(app);
	app.init(argc, argv);
	if (geteuid() == 0) { app.create(); ice2kui::error(app.getRootWindow(), MBOX_OK, "Server-Manager", "Starten Sie den Server-Manager als normaler Benutzer.\nFür Änderungen fragt er selbst nach dem Administratorkennwort."); return 1; }
	dialogTitle() = "Server-Manager";
	const bool initial = page == "initial";
	mmc3::Window* w = new mmc3::Window(&app, initial ? "Aufgaben der Erstkonfiguration" : "Server-Manager", resico_sm_32, resico_sm_16, initial ? 760 : 1024, initial ? 640 : 700);
	w->about = "Server-Manager für ice2k\n\nZeigt Rollen und Features dieses Servers und installiert sie über APT. Aufbau und Symbole nach dem Server-Manager aus Windows Server 2008 R2.";
	std::unique_ptr<Manager> m;
	if (initial) {
		w->plain();
		w->add(0, "Erstkonfiguration", resico_sm_16, [w] { initialPage(*w); });
		w->reload = [w] { json::object q; if (!g_edition.empty()) q["edition"] = g_edition; worker::Reply r = worker::call(w, "Die Serverdaten werden gesammelt...", W_READ, "inventory", q, "Server-Manager"); if (r.ok) { g_state = r.v; g_edition = str(g_state, "edition"); } };
	} else m.reset(new Manager(*w));
	app.create();
	if (page == "ipam") ipamWindow(w); else if (m) m->go(page, wiz);
	return app.run();
}
