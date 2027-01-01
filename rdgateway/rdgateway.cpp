// rdgateway.cpp -- "Remotedesktopgateway-Manager" und
// "Remotedesktopverbindungs-Manager" für ice2k
//
// Gliederung, Titel und Symbole nach tsgateway.msc und sbmgr.msc aus Windows
// Server 2008 R2. Das Gateway ist rdpgw in einem Docker-Container; wer sich
// verbinden darf, entscheidet ein Anmeldedienst (OpenID Connect, z.B. Keycloak).

#include <fx.h>
#include "../common/ui/german.h"
#include "res/foxres.h"
#include "../common/mmc3/worker.h"
#include "../common/remote/connect.h"
#include "../common/ui/wizard08.h"

#include <memory>

using namespace ice2kui;
using mmc3::Field;
using worker::str;
using worker::arr;
using worker::get;
using worker::yes;
namespace json = boost::json;

static const char TITLE[] = "Remotedesktopgateway-Manager", BROKER[] = "Remotedesktopverbindungs-Manager";
static const worker::Where W = { "rdgateway", "worker.py", "ice2k-rdgateway", false, "-E", "result" };

class Gateways {
	mmc3::Window& w;
	json::value data, farm;               // Übersicht; Stand der zuletzt angezeigten Farm
	std::string farmOf, key;
	int root, broker;

	const json::array& all() const { return arr(data, "gateways"); }
	const json::value& at(const std::string& path) const { static const json::value none; for (auto& g : all()) if (str(g, "path") == path) return g; return none; }
	static std::string name(const json::value& g) { return yes(g, "ok") ? str(g, "address") : str(g, "path"); }
	static std::string state(const json::value& g) { const std::string s = str(g, "state"); return !yes(g, "ok") ? "Fehler" : s == "running" ? "Wird ausgeführt" : s == "restarting" ? "Startet neu" : s == "unknown" ? "Unbekannt" : "Beendet"; }
	static const unsigned char* sign(const json::value& g) { const std::string s = state(g); return s == "Wird ausgeführt" ? resico_m3_server_ok : s == "Beendet" ? resico_m3_server_stop : s == "Startet neu" ? resico_m3_server_wait : resico_m3_server_error; }

	worker::Reply ask(const std::string& busy, const std::string& action, json::object d, const std::string& path = "") {
		if (!path.empty()) d["path"] = path;
		return worker::call(&w, busy, W, action, d, TITLE);
	}
	bool act(const std::string& busy, const std::string& action, json::object d, const std::string& path = "") {
		worker::Reply r = ask(busy, action, std::move(d), path);
		if (r.ok) data = r.v;
		tree();
		w.show();
		return r.ok;
	}
	bool farmAct(const std::string& busy, const std::string& action, json::object d, const std::string& path) {
		worker::Reply r = ask(busy, action, std::move(d), path);
		if (r.ok) farm = r.v;
		w.show();
		return r.ok;
	}

	void tree() {
		std::string k;
		for (auto& g : all()) k += str(g, "path") + name(g) + (yes(g, "farm") ? "f\n" : "\n");
		int on = 0;
		for (auto& g : all()) if (str(g, "state") == "running") on++;
		w.status(std::to_string(all().size()) + (all().size() == 1 ? " Gateway, " : " Gateways, ") + std::to_string(on) + " in Betrieb   |   Docker Compose: " + (str(data, "docker").empty() ? "nicht verfügbar" : str(data, "docker")));
		if (k == key) return;
		key = k;
		w.clear(root);
		w.clear(broker);
		for (auto& g : all()) {
			const std::string p = str(g, "path");
			const int n = w.add(root, name(g), resico_m3_server, [this, p] { server(p); }, [this, p] { return serverActs(p); });
			if (!yes(g, "ok")) continue;
			const int r = w.add(n, "Richtlinien", resico_m3_folder, [this, p] { policies(p); }, nullptr);
			w.add(r, "Verbindungsautorisierungsrichtlinien", resico_m3_folder_list, [this, p] { access(p); }, nullptr);
			w.add(r, "Ressourcenautorisierungsrichtlinien", resico_m3_folder_list, [this, p] { resources(p); }, [this, p] { return mmc3::Acts{ { "Sitzungs&hosts bearbeiten...", [this, p] { editHosts(p); } } }; });
			w.add(n, "Überwachung", resico_m3_pc_clock, [this, p] { watch(p); }, nullptr);
			if (!yes(g, "farm")) continue;
			const int b = w.add(broker, name(g), resico_m3_servers, [this, p] { brokerPage(p); }, [this, p] { return brokerActs(p); });
			w.add(b, "Sitzungshosts", resico_m3_folder_server, [this, p] { hostList(p); }, nullptr);
			w.add(b, "Zuordnungen", resico_m3_folder_list, [this, p] { assignments(p); }, nullptr);
		}
	}

	// ---------------------------------------------------------------
	// Gateway
	// ---------------------------------------------------------------
	mmc3::Acts rootActs() { return { { "RD-Gateway &erstellen...", [this] { create(); } }, { "&Vorhandenes RD-Gateway hinzufügen...", [this] { mmc3::Values v; if (mmc3::form(&w, "Vorhandenes RD-Gateway hinzufügen", "Nimmt ein früher angelegtes Gateway in die Liste auf.", { { "path", "&Ordner:", std::string(getenv("HOME") ? getenv("HOME") : "") + "/rdgateway" } }, v)) act("Das Gateway wird gelesen...", "add", worker::object(v)); } } }; }
	void start() {
		w.page(TITLE, "Ein Remotedesktopgateway lässt berechtigte Benutzer aus dem Internet über HTTPS auf Remotedesktops und RemoteApp-Programme im internen Netz zugreifen, ganz ohne VPN.", resico_ts_32);
		FXVerticalFrame* s = w.section("RD-Gateways", rootActs());
		if (all().empty()) w.note(s, "Auf diesem Computer ist noch kein RD-Gateway eingerichtet.");
		mmc3::Facts f;
		for (auto& g : all()) f.push_back({ name(g), state(g) });
		w.lines(s, f);
		if (str(data, "docker").empty()) w.note(s, "Docker mit Compose ist nicht installiert, oder Ihr Benutzer darf es nicht verwenden (Gruppe \"docker\").", true);
		s = w.section("Voraussetzungen");
		w.note(s, "- eigener DNS-Name mit vertrauenswürdigem Zertifikat\n- Anmeldedienst mit OpenID Connect, z.B. die Verbunddienste (adfs)\n- Sitzungshosts mit eigenem Zertifikat\n- in der Firewall nur der HTTPS-Anschluss dieses Gateways offen");
	}
	void create() {
		Wizard08 z(&w, "Assistent für RD-Gateway", mmc3::pngIcon(resico_ts_32), 720, 430);
		z.onlyAtEnd = true;
		mmc3::Fields net, cert, idp, res, last;
		FXVerticalFrame* p = z.page("Vorbemerkungen");
		text(p, mmc3::wrap("Dieser Assistent legt ein neues RD-Gateway in einem eigenen Ordner an. Er ändert weder Firewall noch DNS und startet nichts.\n\nLegen Sie vorher im Anmeldedienst einen vertraulichen Client an (Authorization Code Flow, Bereiche openid, profile und email). Die Rückadresse nennt der Assistent am Ende. Beschränken Sie den Client auf berechtigte Benutzer, und verlangen Sie dort einen zweiten Faktor.", 470));
		p = z.page("Netzwerk");
		net.build(p, { { "name", "Öffentlicher &DNS-Name:", "gateway.firma.example" }, { "port", "&HTTPS-Anschluss:", "443" }, { "bind", "&IP-Adresse dieses Servers:", "127.0.0.1" }, { "directory", "&Neuer Ordner:", std::string(getenv("HOME") ? getenv("HOME") : "") + "/rdgateway" } });
		text(p, mmc3::wrap("Mit 127.0.0.1 ist das Gateway nur auf diesem Server erreichbar, etwa zum Testen.", 470));
		z.leave([&] { return z.fail(net.get("name").empty() || net.get("directory").empty() ? "Füllen Sie alle Felder aus." : ""); }, net.widget("name"));
		p = z.page("Serverzertifikat");
		cert.build(p, { { "cert", "&Zertifikat mit Kette (PEM):", "", Field::FILE }, { "key", "&Privater Schlüssel (PEM):", "", Field::FILE } });
		text(p, mmc3::wrap("Das Zertifikat muss für den DNS-Namen des Gateways gelten und den Clients als vertrauenswürdig bekannt sein. Der Schlüssel darf kein Kennwort haben.", 470));
		z.leave([&] { return z.fail(cert.get("cert").empty() || cert.get("key").empty() ? "Wählen Sie Zertifikat und Schlüssel." : ""); }, cert.widget("cert"));
		p = z.page("Autorisierung");
		idp.build(p, { { "issuer", "&Anmeldedienst (Issuer-URL):", "https://sso.firma.example/realms/firma" }, { "client", "&Client-ID:", "rdpgw" }, { "secret", "Client-&Geheimnis:", "", Field::SECRET } });
		z.leave([&] { return z.fail(idp.get("client").empty() || idp.get("secret").empty() ? "Geben Sie Client-ID und Geheimnis ein." : ""); }, idp.widget("issuer"));
		p = z.page("Sitzungshosts");
		res.build(p, { { "hosts", "&Sitzungshosts, je Zeile einer (Name:Anschluss):", "srv1.firma.example:3389", Field::LINES }, { "alias", "&RemoteApp-Programm (wahlfrei):", "" }, { "farm", "Farm: Ein Verbindungsbroker verteilt die Benutzer auf die Hosts.", "", Field::CHECK } });
		text(p, mmc3::wrap("Benutzer erreichen über das Gateway nur diese Hosts. Verwenden Sie die Namen aus den Zertifikaten der Hosts.", 470));
		z.leave([&] { return z.fail(words(res.get("hosts")).empty() ? "Geben Sie mindestens einen Sitzungshost an." : ""); });
		p = z.page("Bestätigung");
		FXLabel* sum = text(p, " ");
		z.entering([&] { sum->setText(mmc3::wrap("Name: " + net.get("name") + ", Anschluss " + net.get("port") + " auf " + net.get("bind") + "\nOrdner: " + net.get("directory") + "\nAnmeldedienst: " + idp.get("issuer") + "\nClient: " + idp.get("client") + "\nSitzungshosts: " + joined(words(res.get("hosts")), ", ") + "\nVerbindungsbroker: " + (res.get("farm").empty() ? "nein" : "ja, danach einzurichten"), 470)); });
		std::string redirect;
		z.finishing([&] {
			json::object o = worker::object(net.read());
			for (auto* f : { &cert, &idp, &res }) for (auto& x : f->read()) o[x.first] = x.second;
			o["hosts"] = joined(words(res.get("hosts")), " ");
			o["farm"] = !res.get("farm").empty();
			worker::Reply r = worker::call(&z, "Das Gateway wird angelegt...", W, "create", o, TITLE);
			if (!r.ok) return false;
			data = r.v;
			redirect = str(r.v, "redirect");
			return true;
		});
		if (!z.execute(PLACEMENT_OWNER)) return;
		tree();
		w.show();
		mmc3::report(&w, TITLE, "Das Gateway ist angelegt, aber noch nicht gestartet. Tragen Sie zuerst im Anmeldedienst diese Rückadresse ein:", redirect);
	}
	mmc3::Acts serverActs(const std::string& p) {
		const json::value& g = at(p);
		const bool ok = yes(g, "ok"), on = str(g, "state") == "running";
		mmc3::Acts a;
		if (ok) {
			a.push_back({ "&Starten", [this, p] { act("Das Gateway wird gestartet. Beim ersten Mal wird das Abbild geladen...", "compose", { { "what", "start" } }, p); }, !on });
			a.push_back({ "&Beenden...", [this, p] { if (mmc3::ask(&w, TITLE, "Möchten Sie das Gateway \"" + name(at(p)) + "\" beenden?\n\nLaufende Verbindungen werden getrennt.")) act("Das Gateway wird beendet...", "compose", { { "what", "stop" } }, p); }, on });
			a.push_back({ "Sitzungs&hosts bearbeiten...", [this, p] { editHosts(p); } });
		}
		a.push_back({ "Aus der &Konsole entfernen...", [this, p] { if (mmc3::ask(&w, TITLE, "Möchten Sie \"" + name(at(p)) + "\" aus der Konsole entfernen?\n\nDer Ordner mit Konfiguration und Schlüsseln bleibt erhalten, ebenso ein laufendes Gateway.")) act("Der Eintrag wird entfernt...", "forget", {}, p); } });
		return a;
	}
	void server(const std::string& p) {
		const json::value& g = at(p);
		w.page(name(g), "", resico_ts_32);
		FXVerticalFrame* s = w.section("RD-Gatewayserverstatus", serverActs(p));
		if (!yes(g, "ok")) { w.note(s, str(g, "error"), true); w.lines(s, { { "Ordner:", p } }); return; }
		w.lines(s, { { "Status:", state(g) }, { "Lauscht auf:", str(g, "listen") }, { "Zertifikat gültig bis:", str(g, "cert_until") }, { "Verbindungsbroker:", !yes(g, "farm") ? "Nicht vorgesehen" : get(g, "broker").is_null() ? "Noch nicht eingerichtet" : str(get(g, "broker"), "state") == "active" ? "Wird ausgeführt" : "Beendet" }, { "Ordner:", p } });
		if (!str(g, "state_error").empty()) w.note(s, "Docker: " + str(g, "state_error"), true);
		if (!get(g, "cert_days").is_null() && atoi(str(g, "cert_days").c_str()) < 30) w.note(s, "Das Zertifikat läuft in weniger als 30 Tagen ab.", true);
		s = w.section("Konfigurationsstatus");
		w.lines(s, { { "Verbindungsrichtlinie:", "Anmeldung bei " + str(g, "issuer") }, { "Ressourcenrichtlinie:", std::to_string(arr(g, "hosts").size()) + " Sitzungshosts" }, { "RemoteApp-Programm:", str(g, "alias").empty() ? "Ganzer Desktop" : str(g, "alias") }, { "Geräteumleitung:", "Aus (Zwischenablage, Drucker, Laufwerke, Smartcards)" } });
	}
	void policies(const std::string& p) {
		w.page("Richtlinien", "Zwei Arten von Richtlinien legen fest, wer sich verbinden darf und womit.", resico_ts_32);
		FXVerticalFrame* s = w.section("Verbindungsautorisierungsrichtlinien");
		w.note(s, "Wer darf sich am Gateway anmelden? Das entscheidet der Anmeldedienst, zusammen mit dem zweiten Faktor.");
		s = w.section("Ressourcenautorisierungsrichtlinien", { { "Sitzungshosts bearbeiten...", [this, p] { editHosts(p); } } });
		w.note(s, "Welche Computer sind über das Gateway erreichbar? Nur die eingetragenen Sitzungshosts.");
	}
	void access(const std::string& p) {
		const json::value& g = at(p);
		w.page("Verbindungsautorisierungsrichtlinien", "", resico_ts_32);
		FXVerticalFrame* s = w.section("Anmeldung über OpenID Connect", { { "Verbunddienste öffnen", [] { launch("adfs"); } } });
		w.lines(s, { { "Anmeldedienst:", str(g, "issuer") }, { "Client-ID:", str(g, "client") }, { "Rückadresse:", "https://" + str(g, "address") + "/callback" } });
		w.note(s, "Benutzer, Gruppen und zweiten Faktor legen Sie im Anmeldedienst bei diesem Client fest. Danach meldet sich der Benutzer zusätzlich am Sitzungshost an; dort gelten weiter dessen eigene Rechte.");
	}
	static void launch(const char* prog) { if (fork() == 0) { setsid(); execlp(prog, prog, (char*)NULL); _exit(127); } }
	void resources(const std::string& p) {
		w.table("Ressourcenautorisierungsrichtlinien", { { "Computer", 300 }, { "Anschluss", 90 } }, "Benutzer erreichen über das Gateway nur diese Sitzungshosts.");
		auto h = std::make_shared<std::vector<std::string> >();
		for (auto& x : arr(at(p), "hosts")) { const std::string s = str(x); h->push_back(s); w.row({ s.substr(0, s.rfind(':')), s.substr(s.rfind(':') + 1) }, resico_m3_pc); }
		w.rowName = [h](int r) { return (*h)[r]; };
		w.rowActs = [this, p, h](int r) -> mmc3::Acts {
			const std::string x = (*h)[r];
			return { { "&Löschen", [this, p, h, x] { if (!mmc3::ask(&w, TITLE, "Möchten Sie \"" + x + "\" aus der Richtlinie entfernen?")) return; std::string rest; for (auto& y : *h) if (y != x) rest += y + " "; setHosts(p, rest); }, h->size() > 1 } };
		};
	}
	void editHosts(const std::string& p) {
		mmc3::Values v;
		if (mmc3::form(&w, "Sitzungshosts bearbeiten", "Je Zeile ein Host mit dem Namen aus seinem Zertifikat, z.B. srv1.firma.example:3389.", { { "hosts", "&Sitzungshosts:", worker::joined(at(p), "hosts", "\n"), Field::LINES } }, v)) setHosts(p, v["hosts"]);
	}
	void setHosts(std::string p, std::string hosts) {
		json::array a;
		for (auto& h : words(hosts)) a.push_back(json::value(h));
		const bool on = str(at(p), "state") == "running";
		if (!act("Die Sitzungshosts werden gespeichert...", "hosts", { { "hosts", a } }, p) || !on) return;
		if (mmc3::ask(&w, TITLE, "Die Änderung gilt erst nach einem Neustart des Gateways. Möchten Sie es jetzt neu starten?\n\nLaufende Verbindungen werden dabei getrennt.")) act("Das Gateway wird neu gestartet...", "compose", { { "what", "restart" } }, p);
	}
	void watch(const std::string& p) {
		w.page("Überwachung", "Die letzten Meldungen des Gateways.", resico_ts_32);
		worker::Reply r = ask("Das Protokoll wird gelesen...", "compose", { { "what", "logs" } }, p);
		w.output(w.section("Protokoll"), r.ok ? str(r.v, "output").empty() ? "Keine Einträge." : str(r.v, "output") : r.error, 420);
	}

	// ---------------------------------------------------------------
	// Verbindungsbroker
	// ---------------------------------------------------------------
	void brokerStart() {
		w.page(BROKER, "Der Verbindungsbroker verteilt Benutzer auf mehrere Sitzungshosts und führt sie bei der nächsten Anmeldung zu ihrer Sitzung zurück.", resico_sb_32);
		FXVerticalFrame* s = w.section("Farmen");
		mmc3::Facts f;
		for (auto& g : all()) if (yes(g, "farm")) f.push_back({ name(g), get(g, "broker").is_null() ? "Noch nicht eingerichtet" : str(get(g, "broker"), "state") == "active" ? "Wird ausgeführt" : "Beendet" });
		if (f.empty()) w.note(s, "Es gibt noch keine Farm. Kreuzen Sie beim Erstellen eines RD-Gateways \"Farm\" an."); else w.lines(s, f);
	}
	mmc3::Acts brokerActs(const std::string& p) {
		const json::value& b = get(at(p), "broker");
		const bool have = b.is_object(), on = str(b, "state") == "active";
		return { { "&Einrichten...", [this, p] { configure(p); }, !have }, { "&Starten", [this, p] { act("Der Broker wird gestartet...", "broker-start", {}, p); }, have && !on },
		         { "&Beenden...", [this, p] { if (mmc3::ask(&w, BROKER, "Möchten Sie den Verbindungsbroker beenden? Neue Verbindungen über ihn sind dann nicht möglich; laufende Sitzungen bleiben.")) act("Der Broker wird beendet...", "broker-stop", {}, p); }, have && on },
		         { "&RemoteApp-Sitzungen anzeigen...", [this, p] { sessions(p); } } };
	}
	void brokerPage(const std::string& p) {
		const json::value& b = get(at(p), "broker");
		w.page(name(at(p)), "", resico_sb_32);
		FXVerticalFrame* s = w.section("Verbindungsbroker", brokerActs(p));
		if (!b.is_object()) { w.note(s, "Der Broker ist noch nicht eingerichtet. Er braucht einen eigenen Client im Anmeldedienst."); return; }
		w.lines(s, { { "Status:", str(b, "state") == "active" ? "Wird ausgeführt" : "Beendet" }, { "Adresse:", str(b, "url") }, { "Client-ID:", str(b, "client") }, { "Bei Ausfall:", yes(b, "failover") ? "Benutzer wechselt auf einen anderen" : "Benutzer wartet, bis er wieder da ist" } });
	}
	void configure(const std::string& p) {
		mmc3::Values v;
		if (!mmc3::form(&w, "Verbindungsbroker einrichten", "Legen Sie im Anmeldedienst einen zweiten vertraulichen Client an, für dieselben Benutzer wie beim Gateway.",
		                { { "bind", "&IP-Adresse dieses Servers:", "127.0.0.1" }, { "port", "&HTTPS-Anschluss (ab 1024):", "8443" }, { "client", "&Client-ID:", "rd-broker" }, { "secret", "Client-&Geheimnis:", "", Field::SECRET }, { "failover", "Fällt ein Sitzungshost aus, bekommen seine Benutzer einen anderen. Eine Sitzung auf dem alten Host geht dabei verloren.", "1", Field::CHECK } }, v)) return;
		json::object o = worker::object(v);
		o["failover"] = !v["failover"].empty();
		if (act("Der Broker wird eingerichtet...", "broker-configure", o, p)) mmc3::report(&w, BROKER, "Der Broker ist eingerichtet, aber noch nicht gestartet. Tragen Sie im Anmeldedienst diese Rückadresse ein:", str(data, "redirect"));
	}
	bool loadFarm(const std::string& p) {
		worker::Reply r = ask("Die Farm wird abgefragt...", "farm", {}, p);
		farm = r.v;
		farmOf = p;
		return r.ok;
	}
	void hostList(const std::string& p) {
		loadFarm(p);
		w.table("Sitzungshosts", { { "Name", 260 }, { "Status", 140 }, { "Benutzer", 80 } });
		for (auto& h : arr(farm, "hosts")) w.row({ str(h, "name"), !yes(h, "ready") ? yes(h, "drained") ? "Aus, in Wartung" : "Nicht erreichbar" : yes(h, "drained") ? "Wartung" : "Bereit", str(h, "count") }, !yes(h, "ready") ? resico_m3_server_error : yes(h, "drained") ? resico_m3_server_stop : resico_m3_server_ok);
		w.rowName = [this](int r) { return str(arr(farm, "hosts")[r], "name"); };
		w.rowActs = [this, p](int r) -> mmc3::Acts {
			const std::string h = str(arr(farm, "hosts")[r], "name");
			const bool d = yes(arr(farm, "hosts")[r], "drained");
			return { { "Neue Verbindungen &verweigern", [this, p, h] { farmAct("Der Host geht in Wartung...", "drain", { { "host", json::value(h) } }, p); }, !d }, { "Neue Verbindungen &zulassen", [this, p, h] { farmAct("Der Host wird freigegeben...", "resume", { { "host", json::value(h) } }, p); }, d } };
		};
	}
	void assignments(const std::string& p) {
		loadFarm(p);
		w.table("Zuordnungen", { { "Benutzer", 110 }, { "Sitzungshost", 180 }, { "Seit", 125 }, { "Letzte Anmeldung", 125 } }, "Jeder Benutzer kommt immer wieder auf denselben Host. Eine Zuordnung heißt nicht, dass er gerade angemeldet ist.");
		for (auto& a : arr(farm, "assignments")) w.row({ str(a, "user"), str(a, "host"), str(a, "created"), str(a, "last") }, resico_m3_user);
		w.rowName = [this](int r) { return str(arr(farm, "assignments")[r], "user"); };
		w.rowActs = [this, p](int r) -> mmc3::Acts {
			const json::value a = arr(farm, "assignments")[r];
			return { { "&Löschen", [this, p, a] { if (mmc3::ask(&w, BROKER, "Möchten Sie die Zuordnung von \"" + str(a, "user") + "\" löschen?\n\nBeim nächsten Mal kann er auf einem anderen Host landen. Prüfen Sie vorher, dass seine Sitzung auf " + str(a, "host") + " abgemeldet ist; das Löschen beendet sie nicht.")) farmAct("Die Zuordnung wird gelöscht...", "release", { { "identity", get(a, "identity") } }, p); } } };
		};
	}
	void sessions(const std::string& p) {
		mmc3::Values v;
		if (!mmc3::form(&w, "RemoteApp-Sitzungen anzeigen", "Fragt jeden Sitzungshost über SSH ab. Das Konto braucht dort nur das Recht, \"sudo -n /usr/local/bin/weston-rail-sessions --json\" auszuführen.", { { "user", "&SSH-Konto:", "railinfo" }, { "key", "SSH-S&chlüssel (wahlfrei):", "", Field::FILE } }, v)) return;
		worker::Reply r = ask("Die Sitzungshosts werden abgefragt...", "sessions", worker::object(v), p);
		if (!r.ok) return;
		std::string t;
		for (auto& h : arr(r.v, "hosts")) {
			t += str(h, "target") + "\n";
			if (!str(h, "error").empty()) t += "   " + str(h, "error") + "\n";
			else if (arr(h, "sessions").empty()) t += "   Keine Sitzungen\n";
			for (auto& s : arr(h, "sessions")) t += "   " + str(s, "user") + (get(s, "connected").is_null() ? "" : yes(s, "connected") ? ", verbunden" : ", getrennt") + "\n";
		}
		mmc3::report(&w, "RemoteApp-Sitzungen", "", t);
	}

public:
	explicit Gateways(mmc3::Window& win) : w(win) {
		root = w.add(0, TITLE, resico_ts_16, [this] { start(); }, [this] { return rootActs(); });
		broker = w.add(0, BROKER, resico_sb_16, [this] { brokerStart(); }, nullptr);
		w.mmc()->canConnect = true;
		w.reload = [this] { worker::Reply r = ask("Die Gateways werden gelesen...", "list", {}); if (r.ok) data = r.v; tree(); };
	}
	void showBroker() { w.choose(broker); w.show(); }
};

int main(int argc, char* argv[]) {
	remote::start(argc, argv);
	FXApp app("TsGateway", "Ice2KProj");
	ice2kui::Session ice2kSession(app);
	app.init(argc, argv);
	dialogTitle() = TITLE;
	if (geteuid() == 0) { app.create(); ice2kui::error(app.getRootWindow(), MBOX_OK, TITLE, "Starten Sie das Programm als der Benutzer, dem die Gateways gehören, nicht als root."); return 1; }
	mmc3::Window* w = new mmc3::Window(&app, TITLE, resico_ts_32, resico_ts_16, 1040, 660);
	w->about = "Remotedesktopgateway-Manager für ice2k\n\nVerwaltet rdpgw in Docker und den Verbindungsbroker. Aufbau und Symbole nach tsgateway.msc und sbmgr.msc aus Windows Server 2008 R2.";
	Gateways g(*w);
	app.create();
	if (argc > 1 && !strcmp(argv[1], "--broker")) g.showBroker();
	return app.run();
}
