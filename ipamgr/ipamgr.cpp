// ipamgr.cpp -- "Linux-Identitätsverwaltung": Benutzer, Gruppen und Rechte
// einer FreeIPA-Domäne für ice2k
//
// Ein direktes Vorbild in Windows gibt es nicht; der Aufbau folgt den übrigen
// Konsolen ab 2008. Angemeldet wird mit Kerberos, jede Anfrage prüft core.py.

#include <fx.h>
#include "../common/ui/german.h"
#include "res/foxres.h"
#include "../common/identitydeploy/deploy.h"
#include "../common/remote/connect.h"

using namespace ice2kui;
using mmc3::Field;
using worker::str;
using worker::arr;
using worker::get;
using worker::yes;
namespace json = boost::json;

static const char TITLE[] = "Linux-Identitätsverwaltung";
static const worker::Where W = { "ipamgr", "worker.py", "ice2k-ipamgr", false, "-E", "data" };

static std::string yesno(const std::string& v) { return v == "TRUE" || v == "True" || v == "true" ? "Ja" : v.empty() || v == "FALSE" || v == "False" || v == "false" ? "Nein" : v; }
static std::string all(const std::string& v, const std::string& list) { return v == "all" ? "Alle" : list; }

class Ipa {
	struct Kind { const char *op, *title, *what; const unsigned char* icon; };
	mmc3::Window& w;
	json::value who, rows;                // Anmeldung; Einträge der angezeigten Liste
	std::map<std::string, std::string> search;
	std::string uid;                      // Benutzer unter "Einmalkennwörter"
	mmc3::Values plan;                    // Angaben für die Vertrauensstellung
	identity::Setup server;

	bool on() const { return who.is_object(); }
	worker::Reply ask(const std::string& busy, const std::string& op, json::object d = {}) {
		if (op != "connect" && op != "login" && op != "plan") d["identity"] = who;
		return worker::call(&w, busy, W, op, d, TITLE);
	}
	void write(const std::string& busy, const std::string& op, json::object d) {
		d["confirm"] = true;
		worker::Reply r = ask(busy, op, std::move(d));
		if (r.ok) mmc3::tell(&w, TITLE, str(r.v, "message"));
		w.show();
	}
	void state() { w.status(on() ? "Angemeldet als " + str(who, "user") + "@" + str(who, "realm") + " an " + str(who, "server") : "Nicht angemeldet"); }
	bool needed() {
		if (on()) return true;
		w.page(w.label(w.current()), "", resico_ip_32);
		w.note(w.section("FreeIPA-Domäne", { { "Anmelden...", [this] { login(); } }, { "Vorhandenes Ticket verwenden", [this] { connect(false); } } }), "Melden Sie sich zuerst an der FreeIPA-Domäne an.");
		return false;
	}
	bool take(const worker::Reply& r) {
		who = r.ok ? get(r.v, "identity") : json::value();
		state();
		w.show();
		return r.ok;
	}
	void login() {
		mmc3::Values v;
		if (mmc3::form(&w, "Anmelden", "Konto in der FreeIPA-Domäne dieses Computers. Verlangt es ein Einmalkennwort, hängen Sie den Code an das Kennwort an.", { { "user", "&Benutzername:", "admin" }, { "password", "&Kennwort:", "", Field::SECRET } }, v))
			take(ask("Die Anmeldung läuft...", "login", worker::object(v)));
	}
	void connect(bool quiet) { take(worker::call(&w, "Die Anmeldung wird geprüft...", W, "connect", {}, quiet ? "" : TITLE)); }
	mmc3::Acts rootActs() {
		return { { "&Anmelden...", [this] { login(); } }, { "Vorhandenes &Ticket verwenden", [this] { connect(false); } }, { "&Webverwaltung öffnen", [this] { identity::open("https://" + str(who, "server") + "/ipa/ui/"); }, on() } };
	}
	void start() {
		w.page(TITLE, "FreeIPA verwaltet Konten und Rechte für Linux-Computer in einer eigenen Domäne: Benutzer, Gruppen, Anmelderechte und sudo-Regeln.", resico_ip_32);
		FXVerticalFrame* s = w.section("FreeIPA-Domäne", rootActs());
		if (on()) w.lines(s, { { "Domäne:", str(who, "domain") }, { "Server:", str(who, "server") }, { "Angemeldet als:", str(who, "user") } });
		else w.note(s, "Nicht angemeldet. Dieser Computer muss zu einer FreeIPA-Domäne gehören (ipa-client-install). Eine neue Domäne richten Sie unter FreeIPA-Server ein.");
		s = w.section("Zusammenspiel mit Active Directory");
		w.note(s, "Windows-Computer bleiben in der Active Directory-Domäne. Mit einer Vertrauensstellung können sich deren Benutzer an Linux-Computern der FreeIPA-Domäne anmelden.");
	}

	// ---------------------------------------------------------------
	// Listen
	// ---------------------------------------------------------------
	bool load(const std::string& op, json::object d) {
		worker::Reply r = ask("Die Einträge werden gelesen...", op, std::move(d));
		rows = r.v;
		return r.ok;
	}
	void list(const std::string& op, const std::string& title, const mmc3::Columns& cols, const unsigned char* icon, std::function<std::vector<std::string>(const json::value&)> cells) {
		if (!needed()) return;
		load(op, { { "search", search[op] } });
		std::string note;
		if (!search[op].empty()) note = "Suche nach \"" + search[op] + "\".";
		if (yes(rows, "truncated")) note += (note.empty() ? "" : " ") + std::string("Es gibt mehr Einträge, als hier stehen. Grenzen Sie die Suche ein.");
		w.table(title, cols, note);
		for (auto& x : arr(rows, "rows")) w.row(cells(x), icon);
	}
	const json::value& at(int r) const { return arr(rows, "rows")[r]; }
	mmc3::Act find(const std::string& op) {
		return { "&Suchen...", [this, op] { mmc3::Values v; if (mmc3::form(&w, "Suchen", "Leer lassen, um alle Einträge zu zeigen.", { { "s", "&Suchen nach:", search[op] } }, v)) { search[op] = v["s"]; w.show(); } }, on() };
	}
	void users() {
		list("users", "Benutzer", { { "Anmeldename", 110 }, { "Vorname", 90 }, { "Nachname", 100 }, { "Status", 85 }, { "Anmeldung mit", 160 } }, resico_m3_user, [](const json::value& x) {
			const std::string t = str(x, "ipauserauthtype");
			return std::vector<std::string>{ str(x, "uid"), str(x, "givenname"), str(x, "sn"), yesno(str(x, "nsaccountlock")) == "Ja" ? "Deaktiviert" : "Aktiviert", t.empty() ? "Vorgabe der Domäne" : t == "otp" ? "Kennwort und Code" : t == "password" ? "Kennwort" : t == "password, otp" || t == "otp, password" ? "Kennwort, auch mit Code" : t };
		});
		if (!on()) return;
		w.rowName = [this](int r) { return str(at(r), "uid"); };
		w.rowActs = [this](int r) -> mmc3::Acts { const std::string u = str(at(r), "uid"); return { { "&Einmalkennwörter...", [this, u] { uid = u; w.choose(otpNode); w.show(); } } }; };
		w.rowOpen = [this](int r) { uid = str(at(r), "uid"); w.choose(otpNode); w.show(); };
	}
	void groups() {
		list("groups", "Gruppen", { { "Name", 140 }, { "Beschreibung", 200 }, { "GID", 90 }, { "Mitglieder", 260 } }, resico_m3_user, [](const json::value& x) {
			const std::string a = str(x, "member_user"), b = str(x, "member_group");
			return std::vector<std::string>{ str(x, "cn"), str(x, "description"), str(x, "gidnumber"), a + (a.empty() || b.empty() ? "" : ", ") + b };
		});
		if (!on()) return;
		w.rowName = [this](int r) { return str(at(r), "cn"); };
		w.rowActs = [this](int r) -> mmc3::Acts {
			const std::string g = str(at(r), "cn");
			auto member = [this, g](bool add) {
				mmc3::Values v;
				if (mmc3::form(&w, add ? "Mitglied hinzufügen" : "Mitglied entfernen", "Gruppe: " + g, { { "uid", "&Benutzername:" } }, v)) write("Die Mitgliedschaft wird geändert...", add ? "member_add" : "member_remove", { { "group", g }, { "uid", v["uid"] } });
			};
			return { { "Mitglied &hinzufügen...", [member] { member(true); } }, { "Mitglied &entfernen...", [member] { member(false); } } };
		};
	}
	void hosts() { list("hosts", "Computer", { { "Name", 260 }, { "Beschreibung", 200 }, { "Aufgenommen", 100 } }, resico_m3_pc, [](const json::value& x) { return std::vector<std::string>{ str(x, "fqdn"), str(x, "description"), yesno(str(x, "has_keytab")) }; }); }
	void hbac() { list("hbac", "Anmelderechte", { { "Regel", 170 }, { "Aktiviert", 70 }, { "Benutzer", 170 }, { "Computer", 170 } }, resico_m3_check, [](const json::value& x) { return std::vector<std::string>{ str(x, "cn"), yesno(str(x, "ipaenabledflag")), all(str(x, "usercategory"), str(x, "memberuser_user")), all(str(x, "hostcategory"), str(x, "memberhost_host")) }; }); }
	void sudo() { list("sudo", "sudo-Regeln", { { "Regel", 160 }, { "Aktiviert", 70 }, { "Benutzer", 150 }, { "Computer", 150 }, { "Befehle", 90 } }, resico_m3_check, [](const json::value& x) { return std::vector<std::string>{ str(x, "cn"), yesno(str(x, "ipaenabledflag")), all(str(x, "usercategory"), str(x, "memberuser_user")), all(str(x, "hostcategory"), str(x, "memberhost_host")), str(x, "cmdcategory") == "all" ? "Alle" : "Einzelne" }; }); }
	void trusts() { list("trusts", "Vertrauensstellungen", { { "Domäne", 200 }, { "Richtung", 160 }, { "SID", 300 } }, resico_m3_servers, [](const json::value& x) { return std::vector<std::string>{ str(x, "cn"), str(x, "trustdirection"), str(x, "ipanttrusteddomainsid") }; }); }

	// ---------------------------------------------------------------
	// Einmalkennwörter
	// ---------------------------------------------------------------
	static std::string when(const std::string& t) { return t.size() >= 8 && t.find_first_not_of("0123456789") == std::string::npos ? t.substr(6, 2) + "." + t.substr(4, 2) + "." + t.substr(0, 4) : t.size() >= 10 && t[4] == '-' ? t.substr(8, 2) + "." + t.substr(5, 2) + "." + t.substr(0, 4) : t.size() >= 14 && isdigit((unsigned char)t[7]) ? t.substr(6, 2) + "." + t.substr(4, 2) + "." + t.substr(0, 4) : t; }
	void otp() {
		if (!needed()) return;
		if (uid.empty()) {
			w.page("Einmalkennwörter", "Code aus einer App oder einem Token zusätzlich zum Kennwort. Gilt für Konten der FreeIPA-Domäne, nicht für Windows-Anmeldungen.", resico_ip_32);
			w.note(w.section("Benutzer", { { "Benutzer auswählen...", [this] { pickUser(); } } }), "Wählen Sie einen Benutzer aus.");
			return;
		}
		if (!load("otp", { { "uid", uid } })) { uid.clear(); rows = nullptr; }
		std::string t = worker::joined(rows, "auth_types");
		w.table("Einmalkennwörter von " + uid, { { "Token", 230 }, { "Art", 70 }, { "Beschreibung", 150 }, { "Deaktiviert", 80 }, { "Gültig bis", 100 } },
		        t == "otp" ? "Kennwort und Einmalkennwort sind nötig." : t == "password" ? "Das Kennwort genügt." : t == "otp, password" || t == "password, otp" ? "Das Einmalkennwort ist erlaubt, aber das Kennwort allein genügt noch." : "Anmeldearten: " + t);
		for (auto& x : arr(rows, "rows")) w.row({ str(x, "ipatokenuniqueid"), str(x, "type"), str(x, "description"), yesno(str(x, "ipatokendisabled")), when(str(x, "ipatokennotafter")) }, resico_m3_clock);
	}
	void pickUser() { mmc3::Values v; if (mmc3::form(&w, "Benutzer auswählen", "", { { "uid", "&Benutzername:", uid } }, v)) { uid = v["uid"]; w.show(); } }
	mmc3::Acts otpActs() {
		const bool u = on() && !uid.empty();
		return { { "&Benutzer auswählen...", [this] { pickUser(); }, on() },
		         { "Einmalkennwort &erlauben...", [this] { if (mmc3::ask(&w, TITLE, "Möchten Sie \"" + uid + "\" das Einmalkennwort zusätzlich erlauben?\n\nDas Kennwort allein genügt zunächst weiter. Der Benutzer registriert danach sein Token in der Webverwaltung.")) write("Die Einstellung wird geändert...", "otp_prepare", { { "uid", uid }, { "attested", false } }); }, u },
		         { "Einmalkennwort &verlangen...", [this] { if (mmc3::typed(&w, "Einmalkennwort verlangen", "\"" + uid + "\" kann sich danach nur noch mit Kennwort und Code anmelden. Voraussetzung: Die Anmeldung mit Code ist getestet, und ein anderer Administrator kann das Konto wiederherstellen.", uid)) write("Die Einstellung wird geändert...", "otp_require", { { "uid", uid }, { "attested", true } }); }, u } };
	}

	// ---------------------------------------------------------------
	// Vertrauensstellung mit Active Directory (Samba)
	// ---------------------------------------------------------------
	struct Step { const char *id, *title; };
	static const std::vector<Step>& steps() {
		static const std::vector<Step> s = { { "inspect", "1. Neuen IPA-Server prüfen" }, { "install", "2. FreeIPA installieren" }, { "prepare", "3. FreeIPA auf die Vertrauensstellung vorbereiten" }, { "check-ipa", "4. DNS vom IPA-Server aus prüfen" }, { "check-ad", "5. DNS vom Domänencontroller aus prüfen" },
		                                     { "trust", "6. Vertrauensstellung erstellen" }, { "fetch", "7. Domänen der Gesamtstruktur abrufen" }, { "verify", "8. Ergebnis prüfen" } };
		return s;
	}
	void setPlan() {
		auto d = [&](const char* k, const char* v) { return plan.count(k) ? plan[k] : std::string(v); };
		mmc3::Values v;
		if (!mmc3::form(&w, "Beteiligte Server", "Beide Domänen brauchen eigene, voneinander unabhängige DNS-Namen.",
		                { { "ipa_host", "&IPA-Server:", d("ipa_host", "ipa1.ipa.firma.example") }, { "ipa_domain", "IPA-&Domäne:", d("ipa_domain", "ipa.firma.example") }, { "ad_host", "Domänen&controller (Samba):", d("ad_host", "dc1.ad.firma.example") }, { "ad_domain", "&AD-Domäne:", d("ad_domain", "ad.firma.example") },
		                  { "login", "&SSH-Benutzer mit sudo:", d("login", "") }, { "admin", "IPA-Administrator für die &Vertrauensstellung:", d("admin", "admin") }, { "ipa_operator", "IPA-Konto zum &Prüfen:", d("ipa_operator", "admin") }, { "dns", "DNS-Dienst auf dem IPA-Server einrichten", d("dns", "1"), Field::CHECK } }, v)) return;
		const mmc3::Values old = plan;
		plan = v;
		if (!make("inspect").ok) plan = old;
		w.show();
	}
	worker::Reply make(const std::string& step) {
		json::object o = worker::object(plan);
		o["dns"] = !plan["dns"].empty();
		o["step"] = step;
		return ask("Die Befehle werden zusammengestellt...", "plan", o);
	}
	void runStep(const Step& s) {
		worker::Reply r = make(s.id);
		if (!r.ok) return;
		const std::string host = str(r.v, "host");
		const bool changes = yes(r.v, "changes");
		if (!mmc3::report(&w, s.title, std::string("Diese Befehle laufen in einem Terminal über SSH als ") + str(r.v, "login") + " auf " + host + ". Kennwörter fragt nur das Terminal ab." + (changes ? " Der Schritt ändert den Server." : " Der Schritt prüft nur."), str(r.v, "script"), "&Ausführen")) return;
		if (changes && !mmc3::typed(&w, s.title, "Der Schritt ändert " + host + ". Haben Sie eine Sicherung?", host)) return;
		std::vector<std::string> a = { "x-terminal-emulator", "-e", "sh", "-c", "\"$@\"; rc=$?; printf '\\nEnde (Code %s). Eingabetaste schliesst das Fenster. ' \"$rc\"; read -r _", "ipa-setup" };
		for (auto& x : arr(r.v, "ssh")) a.push_back(str(x));
		std::vector<char*> v;
		for (auto& x : a) v.push_back(const_cast<char*>(x.c_str()));
		v.push_back(NULL);
		if (access("/usr/bin/x-terminal-emulator", X_OK)) { mmc3::fail(&w, TITLE, "Es ist kein Terminal installiert (x-terminal-emulator)."); return; }
		if (fork() == 0) { setsid(); execvp(v[0], v.data()); _exit(127); }
	}
	void trustSetup() {
		w.table("Vertrauensstellung einrichten", { { "Schritt", 310 }, { "Server", 170 }, { "Wirkung", 65 } },
		        plan.empty() ? "Benutzer aus Active Directory (Samba) können sich danach an Linux-Computern der FreeIPA-Domäne anmelden. Geben Sie zuerst die beteiligten Server an." : "Führen Sie die Schritte der Reihe nach aus. Vorher nötig: Namensauflösung zwischen beiden Domänen, gleiche Uhrzeit, geprüfte SSH-Hostschlüssel, Sicherungen. Ist FreeIPA schon installiert, beginnen Sie mit Schritt 3.");
		if (plan.empty()) return;
		for (auto& s : steps()) {
			const std::string id = s.id;
			w.row({ s.title, id == "check-ad" || id == "trust" ? plan["ad_host"] : plan["ipa_host"], id == "install" || id == "prepare" || id == "trust" || id == "fetch" ? "ändert" : "prüft" }, resico_m3_list);
		}
		w.rowName = [](int r) { return std::string(steps()[r].title); };
		w.rowActs = [this](int r) -> mmc3::Acts { return { { "&Ausführen...", [this, r] { runStep(steps()[r]); } } }; };
		w.rowOpen = [this](int r) { runStep(steps()[r]); };
	}

public:
	int otpNode, serverNode;
	explicit Ipa(mmc3::Window& win) : w(win), server(win, "freeipa", "FreeIPA", "ipamgr", TITLE, resico_ip_32) {
		const int root = w.add(0, TITLE, resico_ip_16, [this] { start(); }, [this] { return rootActs(); });
		w.add(root, "Benutzer", resico_m3_folder_list, [this] { users(); }, [this] { return mmc3::Acts{ { "&Neuer Benutzer...", [this] {
			mmc3::Values v;
			if (mmc3::form(&w, "Neuer Benutzer", "Legt das Konto ohne Kennwort an.", { { "uid", "&Anmeldename:" }, { "given", "&Vorname:" }, { "surname", "&Nachname:" } }, v)) write("Der Benutzer wird angelegt...", "user_add", worker::object(v));
		}, on() }, find("users") }; });
		w.add(root, "Gruppen", resico_m3_folder_list, [this] { groups(); }, [this] { return mmc3::Acts{ { "&Neue Gruppe...", [this] {
			mmc3::Values v;
			if (mmc3::form(&w, "Neue Gruppe", "", { { "group", "&Name:" }, { "description", "&Beschreibung:" } }, v)) write("Die Gruppe wird angelegt...", "group_add", worker::object(v));
		}, on() }, find("groups") }; });
		w.add(root, "Computer", resico_m3_folder_list, [this] { hosts(); }, [this] { return mmc3::Acts{ find("hosts") }; });
		w.add(root, "Anmelderechte", resico_m3_folder_list, [this] { hbac(); }, [this] { return mmc3::Acts{ find("hbac") }; });
		w.add(root, "sudo-Regeln", resico_m3_folder_list, [this] { sudo(); }, [this] { return mmc3::Acts{ find("sudo") }; });
		otpNode = w.add(root, "Einmalkennwörter", resico_m3_folder_list, [this] { otp(); }, [this] { return otpActs(); });
		const int t = w.add(root, "Vertrauensstellungen", resico_m3_folder_list, [this] { trusts(); }, [this] { return mmc3::Acts{ find("trusts") }; });
		w.add(t, "Vertrauensstellung einrichten", resico_m3_list, [this] { trustSetup(); }, [this] { return mmc3::Acts{ { "&Server angeben...", [this] { setPlan(); } } }; });
		serverNode = w.add(root, "FreeIPA-Server", resico_m3_server, [this] { server.page("FreeIPA-Server", "FreeIPA in einem Container auf diesem Computer. Für eine Vertrauensstellung mit Active Directory eignet sich ein eigener Server besser."); }, [this] { return server.acts(); });
		w.mmc()->canConnect = true;
		w.reload = [this] { server.forget(); if (on()) { worker::Reply r = worker::call(&w, "Die Anmeldung wird geprüft...", W, "connect", {}, TITLE); who = r.ok ? get(r.v, "identity") : json::value(); } state(); };
		state();
	}
	void first() { connect(true); }
	void setup() { w.choose(serverNode); server.wizard(); }
};

int main(int argc, char* argv[]) {
	remote::start(argc, argv);
	FXApp app("Ipamgr", "Ice2KProj");
	ice2kui::Session ice2kSession(app);
	app.init(argc, argv);
	dialogTitle() = TITLE;
	if (geteuid() == 0) { app.create(); ice2kui::error(app.getRootWindow(), MBOX_OK, TITLE, "Starten Sie das Programm als normaler Benutzer, nicht als root."); return 1; }
	mmc3::Window* w = new mmc3::Window(&app, TITLE, resico_ip_32, resico_ip_16, 1040, 640);
	w->about = "Linux-Identitätsverwaltung für ice2k\n\nBenutzer, Gruppen und Rechte einer FreeIPA-Domäne.";
	Ipa i(*w);
	app.create();
	if (argc > 1 && !strcmp(argv[1], "--setup")) i.setup(); else i.first();
	return app.run();
}
