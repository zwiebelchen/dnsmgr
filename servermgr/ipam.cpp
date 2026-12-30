// ipam.cpp -- "IP-Adressverwaltung" (IPAM, ab Windows Server 2012)
//
// Gliederung wie im Original: Serverbestand, IP-Adressblöcke und
// IP-Adressbestand. Gelesen wird nur; geändert wird allein die eigene
// Datenbank des angemeldeten Benutzers, nie DHCP oder DNS.

#include <fx.h>
#include "res/foxres.h"
#include "servermgr.h"
#include "../common/remote/remote.h"

#include <fstream>
#include <memory>

using worker::str;
using worker::arr;
using mmc3::Field;

static const char TITLE[] = "IP-Adressverwaltung (IPAM)";
static const std::vector<std::pair<std::string, std::string> > KINDS = { { "static", "Statisch" }, { "planned", "Geplant" }, { "excluded", "Ausgeschlossen" }, { "reservation", "DHCP-Reservierung" }, { "lease", "DHCP-Lease" }, { "lease-history", "DHCP-Verlauf" }, { "dns-a", "DNS A" }, { "dns-aaaa", "DNS AAAA" }, { "dns-ptr", "DNS PTR" } };
static const std::vector<std::pair<std::string, std::string> > STATES = { { "active", "Aktiv" }, { "expired", "Abgelaufen" }, { "declined", "Abgelehnt" }, { "reclaimed", "Freigegeben" }, { "unknown", "Unbekannt" }, { "configured", "Eingerichtet" }, { "documented", "Eingetragen" }, { "observed", "Gelesen" } };
static const std::vector<std::pair<std::string, std::string> > FLAGS = { { "unverified/stale", "ungeprüft oder veraltet" }, { "different DHCP identifiers", "verschiedene DHCP-Kennungen" }, { "documented address in DHCP pool", "eingetragene Adresse liegt im DHCP-Pool" }, { "manual/DHCP overlap", "eingetragen und per DHCP vergeben" }, { "PTR/forward discrepancy", "PTR passt nicht zum Namen" }, { "lease has since expired", "Lease inzwischen abgelaufen" } };
static std::string word(const std::vector<std::pair<std::string, std::string> >& t, std::string s) {
	for (auto& x : t) if (x.first == s) return x.second;
	for (auto& x : t) for (size_t p; (p = s.find(x.first)) != std::string::npos; ) s.replace(p, x.first.size(), x.second);
	return s;
}

class Ipam {
	mmc3::Window& w;
	json::value data, rows;
	int root, servers, blocks, stock;
	std::string filter, treeKey;
	bool onlyFlags = false;
	std::map<int, std::string> nets;      // Knoten -> Netz

	bool ask(const std::string& q) { return mmc3::ask(&w, TITLE, q); }
	bool send(const std::string& busy, const char* action, const json::object& d) {
		worker::Reply r = worker::call(&w, busy, W_READ, std::string("ipam-") + action, d, TITLE);
		if (r.ok) { data = r.v; tree(); w.show(); }
		return r.ok;
	}
	const json::value& net(const std::string& cidr) { static const json::value none; for (auto& n : arr(data, "networks")) if (str(n, "cidr") == cidr) return n; return none; }

	void tree() {
		std::string key;
		for (auto& n : arr(data, "networks")) key += str(n, "cidr") + str(n, "label") + "\n";
		w.status(std::to_string(arr(data, "networks").size()) + " Netze, " + str(data, "total") + " Adresseinträge. Gespeichert wird nur in Ihrer IPAM-Datenbank; DHCP und DNS bleiben unverändert.");
		if (key == treeKey) return;
		treeKey = key;
		w.clear(stock);
		nets.clear();
		for (auto& n : arr(data, "networks")) {
			const std::string c = str(n, "cidr");
			nets[w.add(stock, c + (str(n, "label").empty() ? "" : "  " + str(n, "label")), resico_m3_net, [this, c] { addresses(c); }, [this, c] { return stockActs(c); })] = c;
		}
	}

	// --- Serverbestand ---
	void addServer(const std::string& kind) {
		mmc3::Values v;
		std::vector<Field> f;
		std::string t, intro;
		if (kind == "kea-local") { json::object o; o["kind"] = kind; send("Der Server wird aufgenommen...", "add-source", o); return; }
		if (kind == "kea-ssh") { t = "DHCP-Server hinzufügen"; intro = "Der Zugriff läuft über SSH mit einem vorhandenen Schlüssel und einem bekannten Hostschlüssel. Auf dem Server müssen ice2k-servermgr installiert und der Lesehelfer mit \"sudo -n\" erlaubt sein."; f = { { "target", "&Server (benutzer@rechner):" } }; }
		else if (kind == "dns-zone") { t = "DNS-Zone hinzufügen"; intro = "Die Zone wird vollständig übertragen (AXFR). Der DNS-Server muss das für diesen Computer erlauben."; f = { { "target", "&DNS-Server (IP-Adresse):", "127.0.0.1" }, { "param", "&Zone:" } }; }
		else { t = "Einzelne Adresse im DNS abfragen"; f = { { "target", "&DNS-Server (IP-Adresse):", "127.0.0.1" }, { "param", "&IP-Adresse:" }, { "extra", "&Hostname (wahlfrei):" } }; }
		if (!mmc3::form(&w, t, intro, f, v)) return;
		json::object o = worker::object(v);
		o["kind"] = kind;
		send("Der Server wird aufgenommen...", "add-source", o);
	}
	void read(const std::string& id) {
		json::object o;
		if (!id.empty()) o["id"] = id;
		send("Die Daten werden abgerufen. Für den lokalen DHCP-Server kann das Administratorkennwort nötig sein...", "refresh", o);
	}
	mmc3::Acts serverActs() {
		return { { "DHCP-Server hin&zufügen", nullptr, true, NULL, { { "Dieser Computer", [this] { addServer("kea-local"); } }, { "Anderer Server über SSH...", [this] { addServer("kea-ssh"); } } } },
		         { "&DNS-Quelle hinzufügen", nullptr, true, NULL, { { "Zone...", [this] { addServer("dns-zone"); } }, { "Einzelne Adresse...", [this] { addServer("dns-ip"); } } } },
		         { "Daten von &allen Servern abrufen", [this] { read(""); }, !arr(data, "sources").empty() } };
	}
	void inventory() {
		w.table("Serverbestand", { { "Server", 240 }, { "Status", 260 }, { "Letzter Abruf", 130 } }, "DHCP- und DNS-Server, aus denen IPAM liest. Abgerufen wird nur, wenn Sie es anfordern.");
		for (auto& s : arr(data, "sources")) w.row({ str(s, "id"), str(s, "status"), str(s, "time") }, str(s, "time").empty() ? resico_m3_server : str(s, "error").empty() ? resico_m3_server_ok : resico_m3_server_warn);
		w.rowName = [this](int r) { return str(arr(data, "sources")[r], "id"); };
		w.rowFacts = [this](int r) { const json::value& s = arr(data, "sources")[r]; return mmc3::Facts{ { "Status:", str(s, "status") }, { "Letzter Abruf:", str(s, "time").empty() ? "Noch nie" : str(s, "time") }, { "Hinweise:", str(s, "detail").empty() ? "Keine" : str(s, "detail") } }; };
		w.rowActs = [this](int r) -> mmc3::Acts {
			const std::string id = str(arr(data, "sources")[r], "id");
			return { { "Daten &abrufen", [this, id] { read(id); } }, { "&Löschen", [this, id] { if (ask("Möchten Sie \"" + id + "\" aus dem Serverbestand entfernen?\n\nDie zuletzt gelesenen Daten entfallen. Auf dem Server selbst ändert sich nichts.")) { json::object o; o["id"] = id; send("Der Server wird entfernt...", "delete-source", o); } } } };
		};
	}

	// --- IP-Adressblöcke ---
	void editBlock(const std::string& cidr) {
		const json::value& n = net(cidr);
		mmc3::Values v;
		const bool old = !cidr.empty();
		if (!mmc3::form(&w, old ? "Eigenschaften von " + cidr : "IP-Adressblock hinzufügen", "", { { "cidr", "&Netzwerk-ID:", cidr, old ? Field::FIXED : Field::TEXT }, { "label", "N&ame:", str(n, "label") }, { "site", "&Standort:", str(n, "site") }, { "vlan", "&VLAN:", str(n, "vlan") }, { "note", "&Beschreibung:", str(n, "note") } }, v)) return;
		json::object o = worker::object(v);
		o["replace"] = old && worker::yes(n, "documented");
		send("Der Adressblock wird gespeichert...", "save-network", o);
	}
	void blockList() {
		w.table("IP-Adressblöcke", { { "Netzwerk", 150 }, { "Name", 140 }, { "Standort", 100 }, { "VLAN", 50 }, { "Einträge", 65 }, { "DHCP-Auslastung", 110 } });
		for (auto& n : arr(data, "networks")) {
			long used = 0, cap = 0;
			for (auto& s : arr(n, "scopes")) { used += atol(str(s, "used").c_str()); cap += atol(str(s, "capacity").c_str()); }
			w.row({ str(n, "cidr"), str(n, "label"), str(n, "site"), str(n, "vlan"), str(n, "count"), cap ? std::to_string(used) + " von " + std::to_string(cap) : "" }, worker::yes(n, "documented") ? resico_m3_net : resico_m3_folder);
		}
		w.rowName = [this](int r) { return str(arr(data, "networks")[r], "cidr"); };
		w.rowFacts = [this](int r) {
			const json::value& n = arr(data, "networks")[r];
			mmc3::Facts f = { { "Beschreibung:", str(n, "note") } };
			if (!worker::yes(n, "documented")) f.push_back({ "Herkunft:", "Aus dem DHCP gelesen, noch nicht eingetragen" });
			for (auto& s : arr(n, "scopes")) f.push_back({ str(s, "source") + ":", "Bereich " + str(s, "id") + ", Pools " + worker::joined(s, "pools") + (arr(s, "pd").empty() ? "" : ", Präfixe " + worker::joined(s, "pd")) + "; belegt " + str(s, "used") + " von " + str(s, "capacity") + (worker::yes(s, "live") ? "" : " (unvollständig oder veraltet)") });
			return f;
		};
		w.rowActs = [this](int r) -> mmc3::Acts {
			const std::string c = str(arr(data, "networks")[r], "cidr");
			const bool doc = worker::yes(arr(data, "networks")[r], "documented");
			return { { "&Adressen anzeigen", [this, c] { for (auto& x : nets) if (x.second == c) { w.choose(x.first); w.show(); return; } } }, { "&Freie Adressen suchen...", [this, c] { freeOnes(c); } }, { "&Löschen", [this, c] { if (ask("Möchten Sie den Adressblock " + c + " aus IPAM löschen?\n\nDHCP-Bereiche bleiben unverändert.")) { json::object o; o["cidr"] = c; send("Der Adressblock wird gelöscht...", "delete-network", o); } }, doc }, { "&Eigenschaften", [this, c] { editBlock(c); } } };
		};
	}
	void freeOnes(const std::string& c) {
		json::object o;
		o["network"] = c;
		worker::Reply r = worker::call(&w, "Freie Adressen werden gesucht...", W_READ, "ipam-free", o, TITLE);
		if (!r.ok) return;
		const std::string l = worker::joined(r.v, "addresses", "\n");
		mmc3::report(&w, "Freie Adressen in " + c, "Diese Adressen liegen außerhalb der bekannten DHCP-Pools und tauchen in keiner Quelle auf. Das ist keine Garantie: Geräte, die niemand eingetragen hat, sind hier nicht sichtbar. Prüfen Sie die Adresse vor dem Vergeben.", l.empty() ? "Keine gefunden." : l);
	}

	// --- IP-Adressbestand ---
	void editAddress(const std::string& cidr, const json::value& old) {
		std::vector<std::pair<std::string, std::string> > n;
		for (auto& x : arr(data, "networks")) if (worker::yes(x, "documented")) n.push_back({ str(x, "cidr"), str(x, "cidr") + "  " + str(x, "label") });
		if (n.empty()) { mmc3::tell(&w, TITLE, "Legen Sie zuerst einen IP-Adressblock an, oder übernehmen Sie die Netze aus dem DHCP."); return; }
		const bool manual = str(old, "source") == "manual";
		std::string in = cidr;
		if (in.empty()) in = str(old, "subnet");
		mmc3::Values v;
		if (!mmc3::form(&w, manual ? "Eigenschaften von " + str(old, "address") : "IP-Adresse hinzufügen", "", { { "cidr", "IP-Adress&block:", in, Field::CHOICE, n }, { "value", "&IP-Adresse:", str(old, "address"), manual ? Field::FIXED : Field::TEXT }, { "kind", "&Art:", manual ? str(old, "kind") : "static", Field::CHOICE, { KINDS[0], KINDS[1], KINDS[2] } }, { "hostname", "&Gerätename:", str(old, "hostname") }, { "identity", "&Kennung (z.B. MAC-Adresse):", str(old, "identity") }, { "note", "Be&schreibung:", str(old, "note") } }, v)) return;
		json::object o = worker::object(v);
		o["replace"] = manual;
		send("Die Adresse wird gespeichert...", "save-address", o);
	}
	void exportCsv(const std::string& c) {
		json::object o;
		o["network"] = c;
		o["search"] = filter;
		o["flags"] = onlyFlags;
		worker::Reply r = worker::call(&w, "Der Bestand wird zusammengestellt...", W_READ, "ipam-export", o, TITLE);
		if (!r.ok) return;
		const FXString n = FXFileDialog::getSaveFilename(&w, "IP-Adressbestand exportieren", "ip-adressen.csv", "CSV-Dateien (*.csv)");
		if (n.empty()) return;
		std::ofstream f(n.text());
		f << "\xEF\xBB\xBF" << str(r.v, "csv");
		f.close();
		if (!f) mmc3::fail(&w, TITLE, std::string("Die Datei ") + n.text() + " konnte nicht geschrieben werden.");
	}
	mmc3::Acts stockActs(const std::string& c) {
		mmc3::Acts a = { { "IP-Adresse hin&zufügen...", [this, c] { editAddress(c, json::value()); } } };
		if (!c.empty()) a.push_back({ "&Freie Adressen suchen...", [this, c] { freeOnes(c); } });
		a.push_back({ filter.empty() ? "&Suchen..." : "&Suche ändern (\"" + filter + "\")...", [this] { mmc3::Values v; if (mmc3::form(&w, "Suchen", "Durchsucht Adressen, Namen, Kennungen, Quellen und Beschreibungen. Leer zeigt alles.", { { "q", "S&uchen nach:", filter } }, v)) { filter = v["q"]; w.show(); } } });
		a.push_back({ onlyFlags ? "&Alle Einträge anzeigen" : "&Nur Einträge mit Hinweis anzeigen", [this] { onlyFlags = !onlyFlags; w.show(); } });
		a.push_back({ "Als &CSV exportieren...", [this, c] { exportCsv(c); } });
		return a;
	}
	void addresses(const std::string& c) {
		json::object o;
		o["network"] = c;
		o["search"] = filter;
		o["flags"] = onlyFlags;
		worker::Reply r = worker::call(&w, "Die Adressen werden gelesen...", W_READ, "ipam-rows", o, TITLE);
		rows = r.v;
		const size_t shown = arr(rows, "rows").size();
		std::string n = str(rows, "hits") + " Einträge";
		if (std::to_string(shown) != str(rows, "hits")) n += ", die ersten " + std::to_string(shown) + " werden angezeigt";
		if (!filter.empty()) n += ", Suche nach \"" + filter + "\"";
		if (onlyFlags) n += ", nur mit Hinweis";
		w.table(c.empty() ? "IP-Adressbestand" : "IP-Adressbestand von " + c, { { "IP-Adresse", 120 }, { "Art", 110 }, { "Gerätename", 140 }, { "Kennung", 120 }, { "Quelle", 100 }, { "Zustand", 85 }, { "Ablauf", 115 }, { "Hinweis", 220 } }, n + ".");
		for (auto& x : arr(rows, "rows")) w.row({ str(x, "address"), word(KINDS, str(x, "kind")), str(x, "hostname"), str(x, "identity"), str(x, "source") == "manual" ? "Eingetragen" : str(x, "source"), word(STATES, str(x, "state")), str(x, "expires"), word(FLAGS, str(x, "flags")) }, !str(x, "flags").empty() ? resico_m3_server_warn : str(x, "source") == "manual" ? resico_m3_pc : resico_m3_pc_ok);
		w.rowName = [this](int i) { return str(arr(rows, "rows")[i], "address"); };
		w.rowFacts = [this](int i) { const json::value& x = arr(rows, "rows")[i]; return mmc3::Facts{ { "Art:", word(KINDS, str(x, "kind")) }, { "Gerätename:", str(x, "hostname") }, { "Kennung:", str(x, "identity") }, { "Quelle:", str(x, "source") == "manual" ? "In IPAM eingetragen" : str(x, "source") + ", gelesen " + str(x, "time") }, { "Hinweis:", str(x, "flags").empty() ? "Keiner" : word(FLAGS, str(x, "flags")) }, { "Beschreibung:", str(x, "note") } }; };
		w.rowActs = [this, c](int i) -> mmc3::Acts {
			const json::value x = arr(rows, "rows")[i];
			if (str(x, "source") != "manual") return { { "In IPAM &eintragen...", [this, c, x] { editAddress(c, x); }, str(x, "address").find('/') == std::string::npos }, { "&DHCP-Verwaltung öffnen", [this] { launch(&w, "dhcpmgr"); } }, { "D&NS-Verwaltung öffnen", [this] { launch(&w, "dnsmgr"); } } };
			return { { "&Löschen", [this, x] { if (ask("Möchten Sie den Eintrag für " + str(x, "address") + " löschen?")) { json::object o; o["address"] = str(x, "address"); send("Der Eintrag wird gelöscht...", "delete-address", o); } } }, { "&Eigenschaften", [this, c, x] { editAddress(c, x); } } };
		};
	}

	void overview() {
		w.page("IP-Adressverwaltung (IPAM)", "Führt Adressblöcke, DHCP-Bereiche, DNS-Einträge und selbst eingetragene Adressen zusammen.", resico_sm_32);
		FXVerticalFrame* c = w.section("Schnellstart", { { "Zum Serverbestand", [this] { w.choose(servers); w.show(); } }, { "Zu den Adressblöcken", [this] { w.choose(blocks); w.show(); } } });
		w.note(c, "1. DHCP- und DNS-Server in den Serverbestand aufnehmen.\n2. Daten von den Servern abrufen.\n3. Gelesene Netze als Adressblöcke übernehmen und beschreiben.\n4. Feste Adressen im Adressbestand eintragen.");
		size_t warn = 0;
		for (auto& s : arr(data, "sources")) if (!str(s, "error").empty()) warn++;
		c = w.section("Zusammenfassung", { { "Daten von allen Servern abrufen", [this] { read(""); }, !arr(data, "sources").empty() } });
		w.lines(c, { { "Server im Bestand:", std::to_string(arr(data, "sources").size()) + (warn ? ", " + std::to_string(warn) + " mit Fehler" : "") }, { "Adressblöcke:", std::to_string(arr(data, "networks").size()) }, { "Adresseinträge:", str(data, "total") } });
	}
public:
	explicit Ipam(mmc3::Window& win) : w(win) {
		root = w.add(0, "IPAM", resico_m3_net, [this] { overview(); }, [this] { return mmc3::Acts{ { "Daten von &allen Servern abrufen", [this] { read(""); }, !arr(data, "sources").empty() } }; });
		servers = w.add(root, "Serverbestand", resico_m3_servers, [this] { inventory(); }, [this] { return serverActs(); });
		blocks = w.add(root, "IP-Adressblöcke", resico_m3_folder, [this] { blockList(); }, [this] { return mmc3::Acts{ { "IP-Adressblock hin&zufügen...", [this] { editBlock(""); } }, { "Netze aus dem &DHCP übernehmen", [this] { send("Die Netze werden übernommen...", "import", json::object()); } } }; });
		stock = w.add(root, "IP-Adressbestand", resico_m3_folder_list, [this] { addresses(""); }, [this] { return stockActs(""); });
		w.reload = [this] { worker::Reply r = worker::call(&w, "Die IPAM-Datenbank wird gelesen...", W_READ, "ipam-list", json::object(), TITLE); if (r.ok) { data = r.v; tree(); } };
	}
};

void ipamWindow(FXWindow* owner) {
	static mmc3::Window* w = NULL;
	static std::unique_ptr<Ipam> p;
	if (remote::active()) { mmc3::tell(owner, TITLE, "Die IPAM-Datenbank liegt auf Ihrem eigenen Computer. Öffnen Sie IPAM ohne Verbindung mit einem anderen Computer; DHCP- und DNS-Server nehmen Sie dort in den Serverbestand auf."); return; }
	if (!w) {
		w = new mmc3::Window(owner->getApp(), TITLE, resico_sm_32, resico_sm_16, 1060, 640);
		w->secondary = true;
		w->about = "IP-Adressverwaltung für ice2k\n\nGliederung nach IPAM aus Windows Server 2012. Liest Kea und DNS, ändert dort aber nichts.";
		p.reset(new Ipam(*w));
		w->create();
	} else { ((FXMainWindow*)w)->FXMainWindow::show(PLACEMENT_DEFAULT); w->raise(); }
}
