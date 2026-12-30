// deploy.h -- Verbundserver, privacyIDEA oder FreeIPA auf diesem Server
// einrichten (deploycore.py): Seite für eine mmc3-Konsole mit Status, Assistent,
// Starten und Beenden. Benutzt von adfs und ipamgr.
#pragma once

#include "../mmc3/worker.h"
#include "../ui/wizard08.h"
#include <fstream>
#include <unistd.h>

namespace identity {

inline void open(const std::string& url) {
	if (url.compare(0, 8, "https://")) return;
	if (fork() == 0) { setsid(); execlp("xdg-open", "xdg-open", url.c_str(), (char*)NULL); _exit(127); }
}

class Setup {
	mmc3::Window& w;
	const std::string role, name, title;
	const worker::Where where;
	const unsigned char* icon;
	boost::json::value state;
	bool asked = false;

	bool ipa() const { return role == "freeipa"; }
	worker::Reply call(const std::string& busy, const std::string& action, const boost::json::object& data = {}, FXWindow* owner = NULL, bool quiet = false) {
		return worker::call(owner ? owner : &w, busy, where, role + "/" + action, data, quiet ? "" : title);
	}
	void read(bool quiet) {
		asked = true;
		worker::Reply r = call("Der Status wird abgefragt...", "status", {}, NULL, quiet);
		state = r.v;
	}
	bool change(const std::string& busy, const std::string& action) {
		worker::Reply r = call(busy, action);
		if (r.ok) state = r.v;
		w.show();
		return r.ok;
	}
	// Docker oder Podman bereitstellen
	bool engine() {
		worker::Reply r = call("Die Voraussetzungen werden geprüft...", "engine");
		if (!r.ok) return false;
		if (!worker::arr(r.v, "packages").empty()) {
			if (!mmc3::ask(&w, title, "Folgende Pakete fehlen und müssen installiert werden:\n\n" + worker::joined(r.v, "packages") + "\n\nMöchten Sie sie jetzt installieren?")) return false;
			boost::json::object o;
			o["packages"] = worker::get(r.v, "packages");
			r = call("Die Pakete werden installiert...", "install-engine", o);
			if (!r.ok) return false;
		}
		if (!worker::yes(r.v, "running") && !ipa()) {
			if (!mmc3::ask(&w, title, "Der Docker-Dienst läuft nicht. Möchten Sie ihn jetzt und künftig bei jedem Systemstart starten?")) return false;
			r = call("Docker wird gestartet...", "start-engine");
		}
		if (r.ok && !worker::yes(r.v, "running")) { mmc3::fail(&w, title, ipa() ? "Podman ist nicht bereit." : "Docker lässt sich nicht starten. Näheres steht in der Ereignisanzeige."); return false; }
		return r.ok;
	}
	void create() {
		using mmc3::Field;
		if (!engine()) return;
		ice2kui::Wizard08 z(&w, ice2kui::fx("Assistent zum Einrichten von " + name), mmc3::pngIcon(icon), 700, 420);
		z.onlyAtEnd = true;
		mmc3::Fields net, cert, admin;
		FXVerticalFrame* p = z.page("Vorbemerkungen");
		ice2kui::text(p, mmc3::wrap(std::string("Dieser Assistent richtet ") + name + " auf diesem Server in Containern ein. Dabei werden Programme aus dem Internet geladen" + (role == "privacyidea" ? " und gebaut; das kann lange dauern." : ".") +
			"\n\nVorher nötig:\n- eine eigene IP-Adresse dieses Servers, auf der " + (ipa() ? "keine anderen Dienste laufen" : "der HTTPS-Anschluss frei ist") + "\n- ein DNS-Name mit passendem A- und PTR-Eintrag\n- eine abgeglichene Uhr (NTP)" + (ipa() ? "" : "\n- ein Zertifikat für den DNS-Namen") +
			"\n\nFirewall, DNS und Active Directory ändert der Assistent nicht. Eine vorhandene Einrichtung überschreibt er nicht.", 460));
		p = z.page("Server");
		if (ipa()) net.build(p, { { "host", "&DNS-Name des Servers:", "ipa1.ipa.firma.example" }, { "domain", "&IPA-Domäne:", "ipa.firma.example" }, { "ad_domain", "&AD-Domäne (falls vorhanden):" }, { "ip", "IP-A&dresse dieses Servers:" }, { "dns", "DNS-Dienst für die IPA-Domäne einrichten", "1", Field::CHECK }, { "forwarder", "DNS-&Weiterleitung an (wahlfrei):" } });
		else net.build(p, { { "host", "&DNS-Name:", role == "keycloak" ? "sso.firma.example" : "mfa.firma.example" }, { "ip", "&IP-Adresse dieses Servers:" }, { "port", "&HTTPS-Anschluss:", "443" } });
		z.leave([&] { return z.fail(net.get("host").empty() || net.get("ip").empty() ? "Geben Sie DNS-Namen und IP-Adresse an." : ""); }, net.widget("ip"));
		if (!ipa()) {
			p = z.page("Zertifikat");
			cert.build(p, { { "cert", "&Zertifikat mit Kette (PEM):", "", Field::FILE }, { "key", "&Privater Schlüssel (PEM):", "", Field::FILE }, { "ca", "&CA-Zertifikate (wahlfrei):", "", Field::FILE } });
			ice2kui::text(p, mmc3::wrap("Geben Sie CA-Zertifikate an, wenn HTTPS oder die LDAPS-Verbindung zum Domänencontroller eine eigene Zertifizierungsstelle verwendet.", 460));
			z.leave([&] { return z.fail(cert.get("cert").empty() || cert.get("key").empty() ? "Wählen Sie Zertifikat und Schlüssel." : ""); }, cert.widget("cert"));
		}
		p = z.page("Kennwörter");
		if (ipa()) admin.build(p, { { "admin", "Kennwort für \"&admin\":", "", Field::SECRET }, { "admin2", "&Bestätigen:", "", Field::SECRET }, { "dm", "Kennwort des &Verzeichnisses:", "", Field::SECRET }, { "dm2", "B&estätigen:", "", Field::SECRET } });
		else admin.build(p, { { "admin_user", "Vorläufiger &Administrator:", "bootstrap-admin" }, { "admin", "&Kennwort:", "", Field::SECRET }, { "admin2", "Kennwort &bestätigen:", "", Field::SECRET } });
		ice2kui::text(p, mmc3::wrap(ipa() ? "Mindestens 12 Zeichen. Das zweite Kennwort gehört dem Directory Manager; Sie brauchen es zur Wiederherstellung." : "Mindestens 12 Zeichen. Legen Sie danach in der Webverwaltung einen dauerhaften Administrator an und löschen Sie diesen.", 460));
		z.leave([&] {
			if (admin.get("admin").size() < 12 || (ipa() && admin.get("dm").size() < 12)) return z.fail("Jedes Kennwort braucht mindestens 12 Zeichen.");
			return z.fail(admin.get("admin") != admin.get("admin2") || admin.get("dm") != admin.get("dm2") ? "Die Kennwörter stimmen nicht überein." : "");
		}, admin.widget("admin"));
		p = z.page("Bestätigung");
		FXLabel* sum = ice2kui::text(p, " ");
		z.entering([&] {
			std::string t = "Server: https://" + net.get("host") + (ipa() || net.get("port") == "443" ? "" : ":" + net.get("port")) + "\nIP-Adresse: " + net.get("ip");
			if (ipa()) t += "\nIPA-Domäne: " + net.get("domain") + "\nDNS-Dienst: " + (net.get("dns").empty() ? "nein" : "ja"); else t += "\nZertifikat: " + cert.get("cert");
			sum->setText(mmc3::wrap(t + "\n\n\"Fertig stellen\" lädt die Abbilder und startet den Dienst. Das dauert einige Minuten" + (role == "privacyidea" ? ", beim Bauen auch länger." : "."), 460));
		});
		z.finishing([&] {
			boost::json::object o = worker::object(net.read());
			for (auto* f : { &cert, &admin }) for (auto& x : f->read()) o[x.first] = x.second;
			o.erase("admin2");
			o.erase("dm2");
			if (ipa()) o["dns"] = !net.get("dns").empty();
			worker::Reply r = call(name + " wird eingerichtet...", "create", o, &z);
			if (r.ok) state = r.v;
			return r.ok;
		});
		if (z.execute(PLACEMENT_OWNER)) w.show();
	}
	void ca() {
		worker::Reply r = call("Das Zertifikat wird gelesen...", "ca");
		if (!r.ok) return;
		const FXString f = FXFileDialog::getSaveFilename(&w, "CA-Zertifikat speichern", "freeipa-ca.crt", "Zertifikate (*.crt)\nAlle Dateien (*)");
		if (f.empty()) return;
		std::ofstream o(f.text());
		o << worker::str(r.v, "ca");
		o.close();
		if (!o) mmc3::fail(&w, title, "Die Datei lässt sich nicht speichern.");
	}
	std::string services() const {
		std::string t = worker::str(state, "services"), out;
		size_t i = 0;
		while (i < t.size()) {
			size_t e = t.find('\n', i);
			if (e == std::string::npos) e = t.size();
			const std::string line = t.substr(i, e - i);
			i = e + 1;
			boost::system::error_code ec;
			const boost::json::value v = boost::json::parse(line, ec);
			if (ec || !v.is_object()) { out += line + "\n"; continue; }
			const std::string s = worker::str(v, "State"), h = worker::str(v, "Health");
			out += worker::str(v, "Service") + ": " + (s == "running" ? "wird ausgeführt" : s == "exited" ? "beendet" : s) + (h == "healthy" ? ", fehlerfrei" : h == "unhealthy" ? ", fehlerhaft" : h == "starting" ? ", startet" : "") + "\n";
		}
		return out;
	}

public:
	// role: keycloak, privacyidea oder freeipa
	Setup(mmc3::Window& win, const std::string& r, const std::string& display, const std::string& tool, const std::string& t, const unsigned char* png32)
		: w(win), role(r), name(display), title(t), where{ tool, "deployworker.py", "ice2k-" + tool, true, "-I", "result" }, icon(png32) {}

	mmc3::Acts acts() {
		const bool there = worker::yes(state, "deployed"), known = !state.is_null();
		mmc3::Acts a = { { name + " &einrichten...", [this] { create(); }, known && !there && !worker::yes(state, "partial") },
		                 { "&Starten", [this] { change(name + " wird gestartet...", "start"); }, there && !worker::yes(state, "ready") },
		                 { "&Beenden...", [this] { if (mmc3::ask(&w, title, "Möchten Sie " + name + " beenden? Solange der Dienst aus ist, schlagen Anmeldungen darüber fehl.")) change(name + " wird beendet...", "stop"); }, there } };
		if (ipa()) a.push_back({ "&CA-Zertifikat speichern...", [this] { ca(); }, worker::yes(state, "ready") });
		else a.push_back({ "&Vorläufige Anmeldedaten entfernen...", [this] { if (mmc3::ask(&w, title, "Haben Sie in der Webverwaltung einen dauerhaften Administrator angelegt, sich damit angemeldet und den vorläufigen gelöscht?\n\n\"Ja\" entfernt nur das gespeicherte Kennwort; der Dienst startet dabei neu.")) change("Die Anmeldedaten werden entfernt...", "clear-bootstrap"); }, worker::yes(state, "bootstrap_pending") });
		a.push_back({ "&Webverwaltung öffnen", [this] { open(worker::str(state, "url")); }, there });
		return a;
	}
	void page(const std::string& heading, const std::string& intro) {
		if (!asked) read(true);
		w.page(heading, intro, icon);
		mmc3::Acts a = acts();
		if (state.is_null()) a = { { "Status abrufen", [this] { read(false); w.show(); } } };
		FXVerticalFrame* s = w.section("Lokaler Server", a);
		if (state.is_null()) { w.note(s, "Der Status ist nicht bekannt. Zum Abfragen sind Root-Rechte nötig."); return; }
		if (!worker::yes(state, "deployed")) {
			w.note(s, worker::yes(state, "partial") ? "Eine Einrichtung wurde begonnen, aber nicht abgeschlossen. Prüfen Sie den Ordner /var/lib/ice2k/identity/" + role + " und entfernen Sie ihn, bevor Sie neu beginnen." : name + " ist auf diesem Server nicht eingerichtet.", worker::yes(state, "partial"));
			return;
		}
		w.lines(s, { { "Status:", worker::yes(state, "ready") ? "Bereit" : "Nicht bereit" }, { "Adresse:", worker::str(state, "url") } });
		if (worker::yes(state, "bootstrap_pending")) w.note(s, "Das vorläufige Administratorkennwort ist noch gespeichert. Legen Sie einen dauerhaften Administrator an und entfernen Sie es.", true);
		w.output(w.section("Dienste"), services());
	}
	void forget() { asked = false; state = nullptr; }
	void wizard() { if (!asked) read(false); if (worker::yes(state, "deployed")) mmc3::tell(&w, title, name + " ist auf diesem Server schon eingerichtet."); else if (!state.is_null()) create(); w.show(); }
};

} // namespace identity
