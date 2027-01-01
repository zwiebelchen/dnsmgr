// adfs.cpp -- "AD FS": Active Directory-Verbunddienste für ice2k
//
// Gliederung und Symbole nach adfs.msc aus Windows Server 2008 R2 / 2012. Der
// Verbundserver ist Keycloak; die Konsole spricht mit dessen Verwaltungs-API
// (kcapi.py). Das Clientgeheimnis bleibt nur im Arbeitsspeicher.

#include <fx.h>
#include "../common/ui/german.h"
#include "res/foxres.h"
#include "../common/identitydeploy/deploy.h"
#include "../common/remote/connect.h"

#include <ctime>

using namespace ice2kui;
using mmc3::Field;
using worker::str;
using worker::arr;
using worker::get;
using worker::yes;
namespace json = boost::json;

static const char TITLE[] = "AD FS";
static const worker::Where W = { "adfs", "worker.py", "ice2k-adfs", false, "-I", "result" };
static const char DOWNLOAD[] = "https://github.com/privacyidea/privacyidea-credential-provider/releases";

class Federation {
	mmc3::Window& w;
	json::value data;
	mmc3::Values conn, pi;                // Verbindung; privacyIDEA
	time_t tested = 0;                    // letzter bestandener Test von privacyIDEA
	identity::Setup server, factor;
	int root, endpoints, claims, trusts, mfaNode;

	bool on() const { return data.is_object(); }
	worker::Reply ask(const std::string& busy, const std::string& action, json::object d = {}) {
		d["conn"] = worker::object(conn);
		return worker::call(&w, busy, W, action, d, TITLE);
	}
	bool act(const std::string& busy, const std::string& action, json::object d = {}) {
		worker::Reply r = ask(busy, action, std::move(d));
		if (r.ok) data = r.v;
		state();
		w.show();
		return r.ok;
	}
	void state() { w.status(on() ? "Verbunden mit " + str(data, "url") + ", Bereich " + str(data, "realm") + (yes(data, "enabled") ? "" : " (deaktiviert)") : "Nicht mit einem Verbundserver verbunden"); }
	bool needed() {
		if (on()) return true;
		w.page(w.label(w.current()), "", resico_fs_32);
		w.note(w.section("Verbundserver", { { "Mit Verbundserver verbinden...", [this] { connect(); } } }), "Verbinden Sie die Konsole zuerst mit einem Verbundserver.");
		return false;
	}

	// ---------------------------------------------------------------
	// Verbindung
	// ---------------------------------------------------------------
	void connect() {
		FXRegistry& r = w.getApp()->reg();
		auto kept = [&](const char* k, const char* d) { return std::string(r.readStringEntry("Verbindung", k, d)); };
		mmc3::Values v;
		if (!mmc3::form(&w, "Mit Verbundserver verbinden", "Die Konsole meldet sich mit einem eigenen Client an, der nur für die Verwaltung da ist (Dienstkonto). Das Geheimnis wird nicht gespeichert.",
		                { { "url", "&Adresse:", kept("url", "https://") }, { "realm", "&Bereich (Realm):", kept("realm", "") }, { "auth", "Bereich des &Verwaltungsclients:", kept("auth", "") }, { "client", "&Client-ID:", kept("client", "ice2k-admin-api") }, { "secret", "Client-&Geheimnis:", "", Field::SECRET }, { "ca", "CA-&Zertifikat (wahlfrei):", kept("ca", ""), Field::FILE } }, v,
		                [](const mmc3::Values& x) -> std::string { return x.at("realm").empty() || x.at("client").empty() || x.at("secret").empty() ? "Geben Sie Bereich, Client-ID und Geheimnis ein." : ""; })) return;
		if (v["auth"].empty()) v["auth"] = v["realm"];
		const mmc3::Values before = conn;
		conn = v;
		worker::Reply a = ask("Die Verbindung wird hergestellt...", "load");
		if (!a.ok) { conn = before; return; }
		data = a.v;
		for (const char* k : { "url", "realm", "auth", "client", "ca" }) r.writeStringEntry("Verbindung", k, v[k].c_str());
		r.write();
		state();
		w.show();
	}
	void disconnect() { conn.clear(); data = nullptr; state(); w.show(); }
	void newRealm() {
		mmc3::Values v;
		if (!mmc3::form(&w, "Bereich erstellen", "Ein Bereich enthält eigene Benutzer, Anwendungen und Richtlinien. Der Verwaltungsclient braucht dafür das Recht \"create-realm\".", { { "realm", "&Name:" } }, v)) return;
		const std::string old = conn["realm"];
		conn["realm"] = v["realm"];
		if (!act("Der Bereich wird erstellt...", "create-realm")) conn["realm"] = old;
	}
	mmc3::Acts rootActs() {
		return { { "Mit &Verbundserver verbinden...", [this] { connect(); } }, { "Verbindung &trennen", [this] { disconnect(); }, on() }, { "&Bereich erstellen...", [this] { newRealm(); }, on() } };
	}
	void start() {
		w.page("AD FS", "Active Directory-Verbunddienste: Benutzer melden sich einmal mit ihrem Domänenkonto an und nutzen damit Webanwendungen im eigenen Netz und in der Cloud.", resico_fs_32);
		FXVerticalFrame* s = w.section("Verbundserver", rootActs());
		if (!on()) w.note(s, "Es besteht keine Verbindung. Gibt es noch keinen Verbundserver, richten Sie ihn unter Dienst, Server ein.");
		else w.lines(s, { { "Adresse:", str(data, "url") }, { "Bereich:", str(data, "realm") }, { "Anspruchsanbieter:", std::to_string(arr(data, "providers").size()) }, { "Vertrauende Seiten:", std::to_string(arr(data, "clients").size()) } });
		s = w.section("Einrichtung in dieser Reihenfolge");
		w.note(s, "1. Verbundserver einrichten oder verbinden\n2. Active Directory als Anspruchsanbieter hinzufügen\n3. Vertrauensstellung für jede Anwendung hinzufügen\n4. Anmeldung prüfen, dann die Vertrauensstellung aktivieren");
	}
	void endpointList() {
		if (!needed()) return;
		w.table("Endpunkte", { { "Verwendung", 210 }, { "Adresse", 420 } }, "Diese Adressen tragen Sie bei den Anwendungen ein.");
		const json::array& e = arr(data, "endpoints");
		for (auto& x : e) w.row({ str(x.as_array()[0]), str(x.as_array()[1]) }, resico_m3_net);
		auto url = [this](int r) { return str(arr(data, "endpoints")[r].as_array()[1]); };
		w.rowName = [this](int r) { return str(arr(data, "endpoints")[r].as_array()[0]); };
		w.rowOpen = [url](int r) { identity::open(url(r)); };
		w.rowActs = [this, url](int r) -> mmc3::Acts { return { { "Im &Browser öffnen", [url, r] { identity::open(url(r)); } }, { "&Adresse anzeigen...", [this, url, r] { mmc3::report(&w, TITLE, "", url(r)); } } }; };
	}

	// ---------------------------------------------------------------
	// Vertrauensstellungen
	// ---------------------------------------------------------------
	void addAd() {
		mmc3::Values v;
		if (mmc3::form(&w, "Anspruchsanbieter-Vertrauensstellung hinzufügen", "Bindet ein Active Directory über LDAPS an. Der Verbundserver liest nur; er muss dem Zertifikat des Domänencontrollers vertrauen.",
		               { { "name", "&Anzeigename:", "Active Directory" }, { "url", "&Domänencontroller:", "ldaps://dc1.firma.example" }, { "bind_dn", "D&ienstkonto (DN):", "CN=svc-adfs,CN=Users,DC=firma,DC=example" }, { "password", "&Kennwort:", "", Field::SECRET }, { "users_dn", "&Benutzercontainer (DN):", "CN=Users,DC=firma,DC=example" } }, v))
			act("Active Directory wird angebunden...", "add-ad", worker::object(v));
	}
	void providers() {
		if (!needed()) return;
		w.table("Anspruchsanbieter-Vertrauensstellungen", { { "Anzeigename", 300 }, { "Art", 200 } }, "Von hier kommen die Benutzerkonten.");
		for (auto& p : arr(data, "providers")) w.row({ str(p, "name"), "Active Directory / LDAP" }, resico_m3_server);
		w.rowName = [this](int r) { return str(arr(data, "providers")[r], "name"); };
		w.rowActs = [this](int r) -> mmc3::Acts {
			const std::string id = str(arr(data, "providers")[r], "id"), name = str(arr(data, "providers")[r], "name");
			return { { "&Gruppen übernehmen...", [this, id] {
				mmc3::Values v;
				if (!mmc3::form(&w, "Gruppen übernehmen", "Gruppen aus Active Directory stehen danach als Ansprüche zur Verfügung. Verschachtelte Gruppen werden nicht aufgelöst.", { { "name", "&Name:", "AD-Gruppen" }, { "groups_dn", "&Gruppencontainer (DN):", "CN=Users,DC=firma,DC=example" } }, v)) return;
				json::object o = worker::object(v);
				o["provider"] = id;
				act("Die Zuordnung wird angelegt...", "add-groups", o);
			} }, { "&Benutzer synchronisieren...", [this, id, name] {
				mmc3::Values v;
				if (!mmc3::form(&w, "Benutzer synchronisieren", "Übernimmt die Benutzer aus \"" + name + "\" in den Bereich. Kennwörter bleiben im Active Directory.", { { "changed", "Nur Änderungen seit dem letzten Mal", "1", Field::CHECK } }, v)) return;
				worker::Reply a = ask("Die Benutzer werden synchronisiert...", "sync", { { "provider", id }, { "changed", !v["changed"].empty() } });
				if (a.ok) mmc3::tell(&w, TITLE, "Hinzugefügt: " + n(a.v, "added") + "\nAktualisiert: " + n(a.v, "updated") + "\nEntfernt: " + n(a.v, "removed") + "\nFehlgeschlagen: " + n(a.v, "failed"));
			} } };
		};
	}
	static std::string n(const json::value& v, const char* k) { const std::string s = str(v, k); return s.empty() ? "nicht gemeldet" : s; }
	static std::string method(const std::string& m) { return m == "totp" ? "Code (TOTP)" : m == "webauthn" ? "Sicherheitsschlüssel" : m == "either" ? "Code oder Sicherheitsschlüssel" : "Nicht verlangt"; }

	void addTrust() {
		Wizard08 z(&w, "Assistent zum Hinzufügen von Vertrauensstellungen der vertrauenden Seite", mmc3::pngIcon(resico_fs_32), 700, 380);
		z.onlyAtEnd = true;
		mmc3::Fields kind, oidc, saml;
		FXVerticalFrame* p = z.page("Willkommen");
		text(p, mmc3::wrap("Eine vertrauende Seite ist eine Anwendung, die Anmeldungen vom Verbundserver annimmt. Der Assistent legt sie deaktiviert an, damit Sie die Anmeldung in Ruhe vorbereiten können.", 460));
		p = z.page("Profil");
		kind.build(p, { { "kind", "&Protokoll:", "oidc", Field::CHOICE, { { "oidc", "OpenID Connect" }, { "saml", "SAML 2.0" } } } });
		text(p, mmc3::wrap("Welches Protokoll nötig ist, steht in der Anleitung der Anwendung.", 460));
		p = z.page("Bezeichner und URL");
		FXSwitcher* sw = new FXSwitcher(p, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 0, 0, 0, 0);
		FXVerticalFrame* a = new FXVerticalFrame(sw, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 0, 0, 0, 0), *b = new FXVerticalFrame(sw, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0, 0, 0, 0, 0, 0, 0, 0);
		oidc.build(a, { { "client_id", "&Client-ID:" }, { "redirect", "&Rückadresse der Anwendung:", "https://" }, { "public", "Die Anwendung läuft im Browser und kann kein Geheimnis bewahren", "", Field::CHECK } });
		saml.build(b, { { "entity_id", "&Bezeichner (Entity-ID):" }, { "acs", "&Assertionsverbraucher (ACS):", "https://" }, { "cert", "&Signaturzertifikat der Anwendung:", "", Field::FILE } });
		z.entering([&] { sw->setCurrent(kind.get("kind") == "saml" ? 1 : 0); });
		z.leave([&] {
			if (kind.get("kind") == "saml") return z.fail(saml.get("entity_id").empty() || saml.get("cert").empty() ? "Geben Sie Bezeichner und Zertifikat an." : "");
			return z.fail(oidc.get("client_id").empty() || oidc.get("redirect") == "https://" ? "Geben Sie Client-ID und Rückadresse an." : "");
		});
		p = z.page("Bestätigung");
		FXLabel* sum = text(p, " ");
		z.entering([&] {
			const bool s = kind.get("kind") == "saml";
			sum->setText(mmc3::wrap((s ? "Protokoll: SAML 2.0\nBezeichner: " + saml.get("entity_id") + "\nAdresse: " + saml.get("acs") + "\n\nAnfragen müssen signiert sein, Antworten werden signiert." : "Protokoll: OpenID Connect (Authorization Code Flow, PKCE S256)\nClient-ID: " + oidc.get("client_id") + "\nRückadresse: " + oidc.get("redirect")) + "\n\nDie Vertrauensstellung ist zunächst deaktiviert.", 460));
		});
		z.finishing([&] {
			const bool s = kind.get("kind") == "saml";
			json::object o = worker::object((s ? saml : oidc).read());
			if (!s) o["public"] = !oidc.get("public").empty();
			o["conn"] = worker::object(conn);
			worker::Reply r = worker::call(&z, "Die Vertrauensstellung wird angelegt...", W, s ? "add-saml" : "add-oidc", o, TITLE);
			if (r.ok) data = r.v;
			return r.ok;
		});
		if (z.execute(PLACEMENT_OWNER)) w.show();
	}
	void clients() {
		if (!needed()) return;
		w.table("Vertrauensstellungen der vertrauenden Seite", { { "Bezeichner", 260 }, { "Aktiviert", 70 }, { "Protokoll", 110 }, { "Zweiter Faktor", 160 } });
		for (auto& c : arr(data, "clients")) w.row({ str(c, "name"), yes(c, "enabled") ? "Ja" : "Nein", str(c, "protocol") == "saml" ? "SAML 2.0" : "OpenID Connect", yes(c, "managed") ? method(str(c, "mfa")) : "" }, !yes(c, "enabled") ? resico_m3_pc_off : resico_m3_pc);
		w.rowName = [this](int r) { return str(arr(data, "clients")[r], "name"); };
		w.rowFacts = [this](int r) -> mmc3::Facts {
			const json::value& c = arr(data, "clients")[r];
			return { { "Angelegt von:", yes(c, "managed") ? "dieser Konsole" : "Keycloak oder einem anderen Programm; hier nicht änderbar" }, { "Art:", str(c, "protocol") == "saml" ? "SAML-Anwendung" : yes(c, "public") ? "öffentlich (Browser)" : "vertraulich (Server)" } };
		};
		w.rowActs = [this](int r) -> mmc3::Acts {
			const json::value c = arr(data, "clients")[r];
			const std::string id = str(c, "id"), name = str(c, "name");
			const bool m = yes(c, "managed"), e = yes(c, "enabled");
			return { { "&Aktivieren...", [this, id, name] { if (mmc3::ask(&w, TITLE, "Möchten Sie \"" + name + "\" aktivieren? Benutzer können sich danach dort anmelden.")) act("Die Vertrauensstellung wird aktiviert...", "enable", { { "id", id }, { "on", true } }); }, m && !e },
			         { "&Deaktivieren...", [this, id, name] { if (mmc3::ask(&w, TITLE, "Möchten Sie \"" + name + "\" deaktivieren? Neue Anmeldungen schlagen dann fehl; laufende Sitzungen der Anwendung bleiben bestehen.")) act("Die Vertrauensstellung wird deaktiviert...", "enable", { { "id", id }, { "on", false } }); }, m && e },
			         { "&Geheimnis anzeigen...", [this, id, name] { if (!mmc3::ask(&w, TITLE, "Möchten Sie das Geheimnis von \"" + name + "\" anzeigen? Es gehört nur in die Konfiguration dieser Anwendung.")) return; worker::Reply a = ask("Das Geheimnis wird gelesen...", "secret", { { "id", id } }); if (a.ok) mmc3::report(&w, "Client-Geheimnis", "", str(a.v, "secret")); }, m && !yes(c, "public") && str(c, "protocol") != "saml" },
			         { "Mehrstufige A&uthentifizierung...", [this] { w.choose(mfaNode); w.show(); }, m } };
		};
	}

	// ---------------------------------------------------------------
	// Authentifizierungsrichtlinien
	// ---------------------------------------------------------------
	std::vector<json::value> managed() const { std::vector<json::value> v; for (auto& c : arr(data, "clients")) if (yes(c, "managed")) v.push_back(c); return v; }
	void policies() {
		w.page("Authentifizierungsrichtlinien", "Legen fest, wann neben dem Kennwort ein zweiter Faktor nötig ist.", resico_fs_32);
		w.note(w.section("Mehrstufige Authentifizierung"), "Zweiter Faktor für einzelne Webanwendungen, die sich über den Verbundserver anmelden.");
		w.note(w.section("Windows-Anmeldung"), "Zweiter Faktor am Windows-Computer selbst, mit privacyIDEA. Bisher nur für einen Testcomputer.");
	}
	void mfa() {
		if (!needed()) return;
		w.table("Mehrstufige Authentifizierung", { { "Vertrauende Seite", 280 }, { "Aktiviert", 70 }, { "Zweiter Faktor", 200 } }, "Wer keinen zweiten Faktor registriert hat, wird abgewiesen.");
		for (auto& c : managed()) w.row({ str(c, "name"), yes(c, "enabled") ? "Ja" : "Nein", method(str(c, "mfa")) }, str(c, "mfa").empty() ? resico_m3_uncheck : resico_m3_check);
		w.rowName = [this](int r) { return str(managed()[r], "name"); };
		w.rowActs = [this](int r) -> mmc3::Acts {
			const json::value c = managed()[r];
			return { { "Methoden &bearbeiten...", [this, c] { setMfa(c); } }, { "Richtlinie &prüfen", [this, c] {
				worker::Reply a = ask("Die Richtlinie wird geprüft...", "mfa-status", { { "id", get(c, "id") } });
				if (a.ok) mmc3::tell(&w, TITLE, str(c, "mfa").empty() ? "Für diese Anwendung wird kein zweiter Faktor verlangt." : "Die Richtlinie ist unverändert vorhanden: " + method(str(c, "mfa")) + ".\n\nOb die Anmeldung wirklich wie erwartet abläuft, zeigt nur ein Test mit einem Benutzer.");
			} } };
		};
	}
	void setMfa(const json::value& c) {
		if (yes(c, "enabled")) { mmc3::tell(&w, TITLE, "Deaktivieren Sie die Vertrauensstellung \"" + str(c, "name") + "\" zuerst."); return; }
		mmc3::Values v;
		if (!mmc3::form(&w, "Mehrstufige Authentifizierung", "Zweiter Faktor für \"" + str(c, "name") + "\":",
		                { { "mode", "&Methode:", str(c, "mfa").empty() ? "totp" : str(c, "mfa"), Field::CHOICE, { { "totp", "Code aus einer App (TOTP)" }, { "webauthn", "Sicherheitsschlüssel (WebAuthn)" }, { "either", "Code oder Sicherheitsschlüssel" } } },
		                  { "a", "Die Testbenutzer haben ihren Faktor schon registriert, und ihre Identität ist geprüft.", "", Field::CHECK },
		                  { "b", "Ein anderer Administrator und die Wiederherstellung sind getestet.", "", Field::CHECK },
		                  { "c", "Andere Wege zur Anwendung und zur Registrierung sind abgesichert.", "", Field::CHECK } }, v,
		                [](const mmc3::Values& x) -> std::string { return x.at("a").empty() || x.at("b").empty() || x.at("c").empty() ? "Bestätigen Sie alle drei Punkte. Sonst sperren Sie womöglich Benutzer aus, oder der zweite Faktor lässt sich umgehen." : ""; })) return;
		act("Die Richtlinie wird eingerichtet...", "mfa", { { "id", get(c, "id") }, { "mode", v["mode"] }, { "attested", true } });
	}
	void credentials() {
		mmc3::Values v;
		if (!mmc3::form(&w, "Registrierte Faktoren", "Zeigt, welche Faktoren ein Benutzer registriert hat.", { { "username", "&Benutzername:" } }, v)) return;
		worker::Reply a = ask("Der Benutzer wird gelesen...", "credentials", worker::object(v));
		if (a.ok) mmc3::tell(&w, TITLE, str(a.v, "username") + (yes(a.v, "enabled") ? "" : " (deaktiviert)") + "\n\nCode-Generatoren: " + str(a.v, "otp") + "\nSicherheitsschlüssel: " + str(a.v, "webauthn"));
	}

	bool fresh() const { return tested && time(NULL) - tested < 900; }
	void piSettings() {
		mmc3::Values v;
		if (!mmc3::form(&w, "privacyIDEA-Server", "", { { "url", "&Adresse:", pi.count("url") ? pi["url"] : "https://mfa.firma.example" }, { "realm", "&Bereich (Realm):", pi["realm"] }, { "domain", "&NetBIOS-Name der Domäne:", pi["domain"] }, { "ca", "&CA-Zertifikat (wahlfrei):", pi["ca"], Field::FILE } }, v)) return;
		worker::Reply r = worker::call(&w, "Die Angaben werden geprüft...", W, "pi-check", worker::object(v), TITLE);
		if (!r.ok) return;
		for (const char* k : { "url", "realm", "domain" }) v[k] = str(r.v, k);
		pi = v;
		tested = 0;
		w.show();
	}
	void piTest() {
		mmc3::Values v;
		if (!mmc3::form(&w, "privacyIDEA prüfen", "Prüft, ob der Server richtige Codes annimmt und alles andere ablehnt. Nehmen Sie nur Testkonten; die Fehlversuche werden gezählt.",
		                { { "enrolled", "Testkonto &mit Token:" }, { "unenrolled", "Testkonto &ohne Token:" }, { "unknown", "Name, den es &nicht gibt:" }, { "otp", "Aktueller &Code:", "", Field::SECRET } }, v)) return;
		json::object o = worker::object(pi);
		for (auto& x : v) o[x.first] = x.second;
		tested = 0;
		worker::Reply r = worker::call(&w, "privacyIDEA wird geprüft...", W, "pi-test", o, TITLE);
		if (r.ok) { tested = time(NULL); mmc3::tell(&w, TITLE, "Der Test ist bestanden:\n\n" + worker::joined(r.v, "lines", "\n")); }
		w.show();
	}
	bool save(const std::string& name, const char* pattern, const std::string& textOut, bool utf16) {
		const FXString f = FXFileDialog::getSaveFilename(&w, "Speichern unter", name.c_str(), pattern);
		if (f.empty()) return false;
		std::ofstream o(f.text(), std::ios::binary);
		if (utf16) { o << "\xff\xfe"; for (char c : textOut) { o.put(c); o.put('\0'); } } else o << textOut;       // nur ASCII, siehe pimfa.py
		o.close();
		if (!o) mmc3::fail(&w, TITLE, "Die Datei lässt sich nicht speichern.");
		return (bool)o;
	}
	void profile(const std::string& mode) {
		if (mode == "enforce" && !mmc3::ask(&w, TITLE, "Nur für den einen Testcomputer!\n\nDas Profil verlangt den zweiten Faktor bei jeder Anmeldung. Ist privacyIDEA nicht erreichbar, kommt niemand mehr hinein. Haben Sie Anmeldung, Sperren, Remotedesktop, Ausfall und die Wiederherstellung ohne Netz erfolgreich getestet?")) return;
		json::object o = worker::object(pi);
		o["mode"] = mode;
		o["attested"] = mode == "enforce";
		worker::Reply r = worker::call(&w, "Das Profil wird erzeugt...", W, "pi-profile", o, TITLE);
		if (r.ok) save("privacyidea-" + std::string(mode == "pilot" ? "test" : mode == "enforce" ? "erzwingen" : "wiederherstellung") + ".reg", "Registrierungsdateien (*.reg)", str(r.v, "text"), true);
	}
	void gpo() {
		mmc3::Values v;
		if (!mmc3::form(&w, "Startskript für den Testcomputer", "Das Skript installiert den Anmeldeanbieter auf genau einem Computer, ohne ihn zu erzwingen. Fügen Sie es in der Gruppenrichtlinienverwaltung als Startskript ein, verknüpft nur mit einer Test-OU.",
		                { { "computer", "&Computername:" }, { "dns_domain", "&DNS-Name der Domäne:" }, { "msi", "&MSI-Paket (privacyIDEA 3.8, 64 Bit):", "", Field::FILE }, { "unc", "Dasselbe Paket auf einer &Freigabe:", "\\\\srv1\\software\\provider.msi" }, { "signer", "Finger&abdruck der Signatur:" },
		                  { "a", "Herausgeber, Signatur und Lizenz des Pakets sind geprüft.", "", Field::CHECK }, { "b", "Die Wiederherstellung ohne Netz ist an diesem Computer getestet.", "", Field::CHECK } }, v,
		                [](const mmc3::Values& x) -> std::string { return x.at("a").empty() || x.at("b").empty() ? "Bestätigen Sie beide Punkte." : ""; })) return;
		json::object o = worker::object(pi);
		for (auto& x : v) o[x.first] = x.second;
		worker::Reply r = worker::call(&w, "Das Paket wird geprüft...", W, "pi-gpo", o, TITLE);
		if (r.ok) save("privacyidea-" + v["computer"] + ".cmd", "Startskripts (*.cmd)", str(r.v, "text"), false);
	}
	mmc3::Acts piActs() {
		const bool set = !pi["url"].empty() && !pi["domain"].empty();
		return { { "privacyIDEA-Server an&geben...", [this] { piSettings(); } }, { "privacyIDEA &prüfen...", [this] { piTest(); }, set },
		         { "Profil zum &Testen speichern...", [this] { profile("pilot"); }, set && fresh() }, { "&Startskript erstellen...", [this] { gpo(); }, set && fresh() },
		         { "Profil zum &Erzwingen speichern...", [this] { profile("enforce"); }, set && fresh() }, { "Profil zur &Wiederherstellung speichern...", [this] { profile("recovery"); } },
		         { "&Anmeldeanbieter herunterladen", [] { identity::open(DOWNLOAD); } } };
	}
	void windowsLogon() {
		w.page("Windows-Anmeldung", "Zweiter Faktor bei der Anmeldung am Windows-Computer, ohne Smartcards. Windows prüft weiter das Kennwort, privacyIDEA den Code.", resico_fs_32);
		FXVerticalFrame* s = w.section("Test mit einem Computer", piActs());
		w.lines(s, { { "privacyIDEA:", pi["url"].empty() ? "Nicht angegeben" : pi["url"] }, { "Domäne:", pi["domain"].empty() ? "Nicht angegeben" : pi["domain"] }, { "Letzte Prüfung:", fresh() ? "Bestanden" : tested ? "Älter als 15 Minuten" : "Noch keine" } });
		w.note(s, "Geschützt sind nur Anmeldung, Entsperren und Remotedesktop am Computer mit dem Anmeldeanbieter. Zugriffe über Kerberos, NTLM, SMB und LDAP brauchen weiterhin nur das Kennwort.", true);
		s = w.section("Ablauf");
		w.note(s, "1. In privacyIDEA einen eigenen Bereich mit LDAPS zum Active Directory und TOTP einrichten\n2. Server angeben und prüfen\n3. Profil zur Wiederherstellung speichern und ohne Netz testen\n4. Anmeldeanbieter und Testprofil auf einem Testcomputer einrichten\n5. Alle Anmeldewege testen, erst dann erzwingen");
	}

public:
	explicit Federation(mmc3::Window& win) : w(win), server(win, "keycloak", "Keycloak", "adfs", TITLE, resico_fs_32), factor(win, "privacyidea", "privacyIDEA", "adfs", TITLE, resico_fs_32) {
		root = w.add(0, TITLE, resico_fs_16, [this] { start(); }, [this] { return rootActs(); });
		const int service = w.add(root, "Dienst", resico_m3_folder, [this] { w.page("Dienst", "Adressen und Server der Verbunddienste.", resico_fs_32); }, nullptr);
		endpoints = w.add(service, "Endpunkte", resico_m3_folder_list, [this] { endpointList(); }, nullptr);
		srv = w.add(service, "Server", resico_m3_server, [this] { server.page("Server", "Der Verbundserver (Keycloak) auf diesem Computer. Ein Verbundserver auf einem anderen Computer braucht hier keine Einrichtung."); }, [this] { return server.acts(); });
		const int trust = w.add(root, "Vertrauensstellungen", resico_m3_folder, [this] { w.page("Vertrauensstellungen", "Anspruchsanbieter liefern die Benutzer, vertrauende Seiten sind die Anwendungen.", resico_fs_32); }, nullptr);
		claims = w.add(trust, "Anspruchsanbieter-Vertrauensstellungen", resico_m3_folder_list, [this] { providers(); }, [this] { return mmc3::Acts{ { "&Anspruchsanbieter-Vertrauensstellung hinzufügen...", [this] { addAd(); }, on() } }; });
		trusts = w.add(trust, "Vertrauensstellungen der vertrauenden Seite", resico_m3_folder_list, [this] { clients(); }, [this] { return mmc3::Acts{ { "&Vertrauensstellung der vertrauenden Seite hinzufügen...", [this] { addTrust(); }, on() } }; });
		const int pol = w.add(root, "Authentifizierungsrichtlinien", resico_m3_folder, [this] { policies(); }, nullptr);
		mfaNode = w.add(pol, "Mehrstufige Authentifizierung", resico_m3_folder_list, [this] { mfa(); }, [this] { return mmc3::Acts{ { "&Registrierte Faktoren eines Benutzers...", [this] { credentials(); }, on() } }; });
		const int win10 = w.add(pol, "Windows-Anmeldung", resico_m3_pc, [this] { windowsLogon(); }, [this] { return piActs(); });
		w.add(win10, "privacyIDEA-Server", resico_m3_server, [this] { factor.page("privacyIDEA-Server", "Prüft die Codes für die Windows-Anmeldung. Läuft getrennt vom Verbundserver."); }, [this] { return factor.acts(); });
		w.mmc()->canConnect = true;
		w.reload = [this] {
			server.forget();
			factor.forget();
			if (on()) { worker::Reply r = ask("Die Verbunddienste werden gelesen...", "load"); if (r.ok) data = r.v; }
			state();
		};
		state();
	}
	int srv;
	void setup() { w.choose(srv); server.wizard(); }
};

int main(int argc, char* argv[]) {
	remote::start(argc, argv);
	FXApp app("Adfs", "Ice2KProj");
	ice2kui::Session ice2kSession(app);
	app.init(argc, argv);
	dialogTitle() = TITLE;
	mmc3::Window* w = new mmc3::Window(&app, TITLE, resico_fs_32, resico_fs_16, 1040, 660);
	w->about = "AD FS für ice2k\n\nVerwaltet Verbunddienste mit Keycloak und den zweiten Faktor mit privacyIDEA. Gliederung und Symbole nach adfs.msc.";
	Federation f(*w);
	app.create();
	if (argc > 1 && !strcmp(argv[1], "--setup")) f.setup();
	return app.run();
}
