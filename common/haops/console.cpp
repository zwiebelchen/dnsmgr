// console.cpp -- siehe launch.h
#include <fx.h>
#include "../ui/german.h"
#include "launch.h"
#include "haicons.h"
#include "../mmc3/worker.h"
#include "../remote/connect.h"
#include "../ui/wizard08.h"
#include "smbwizard.h"

#include <cstring>

using namespace ice2kui;
using mmc3::Field;
using worker::str;
using worker::arr;
using worker::get;
using worker::yes;
namespace json = boost::json;

namespace {

const char PACKAGE[] = "ice2k-cli";
const worker::Where SMB = { "haops", "smb_worker.py", PACKAGE, true, "-I", "result" };
const worker::Where DRBD = { "haops", "drbd_worker.py", PACKAGE, true, "-I", "result" };

std::string onoff(const std::string& v) { return v.empty() ? "Unbekannt" : v == "Yes" || v == "yes" || v == "Ja" ? "Ein" : v == "No" || v == "no" || v == "Nein" ? "Aus" : v; }
std::string service(const std::string& v) { return v == "active" ? "Wird ausgeführt" : v == "inactive" ? "Beendet" : v == "failed" ? "Fehler" : v == "activating" ? "Startet" : "Nicht installiert"; }
std::string encryption(const std::string& v) { return v == "required" ? "Immer" : v == "desired" ? "Wenn der Client es kann" : v == "if_required" || v == "default" ? "Nur auf Wunsch des Clients" : v == "off" ? "Aus" : v.empty() ? "Unbekannt" : v; }
const std::vector<std::pair<std::string, std::string> > ENCRYPT = { { "required", "Immer (ältere Clients werden abgewiesen)" }, { "desired", "Wenn der Client es kann" }, { "if_required", "Nur auf Wunsch des Clients" } };

// Paketliste zeigen, dann installieren
template <class F> bool packages(mmc3::Window& w, const char* title, const worker::Where& W, json::object d, F done) {
	worker::Reply p = worker::call(&w, "Die Pakete werden gesucht...", W, "package-plan", d, title);
	if (!p.ok) return false;
	std::string list;
	std::istringstream in(str(p.v, "plan"));
	for (std::string l; std::getline(in, l); ) if (l.compare(0, 5, "Inst ") == 0) list += l.substr(5) + "\n";
	if (list.empty()) { mmc3::tell(&w, title, "Alle Pakete sind schon auf dem neuesten Stand."); return false; }
	if (!mmc3::report(&w, "Pakete installieren", "Diese Pakete werden installiert oder aktualisiert. Dienste können dabei starten oder neu starten.", list, "&Installieren")) return false;
	d["hash"] = get(p.v, "hash");
	d["maintenance"] = true;
	worker::Reply r = worker::call(&w, "Die Pakete werden installiert...", W, "package-apply", d, title);
	if (r.ok) done(r.v);
	return r.ok;
}

// ---------------------------------------------------------------------
// SMB
// ---------------------------------------------------------------------
class Smb {
	static constexpr const char* TITLE = "SMB-Einstellungen";
	mmc3::Window& w;
	json::value data;
	int shares, haNode = 0;

	void take(const json::value& v) { data = v; w.status("Samba " + (str(data, "version").empty() ? "nicht installiert" : version()) + "   |   Dienst: " + service(str(get(data, "services"), "smbd"))); }
	std::string version() const { std::string o; for (auto& x : arr(data, "version")) o += (o.empty() ? "" : ".") + str(x); return o; }
	bool running(const char* s) const { return str(get(data, "services"), s) == "active"; }
	bool newer(int minor) const { const json::array& v = arr(data, "version"); return v.size() == 3 && (v[0].to_number<int>() > 4 || (v[0].to_number<int>() == 4 && v[1].to_number<int>() >= minor)); }
	std::string setting(const char* k) const { return str(get(data, "settings"), k); }
	const json::value& ha() const { return get(data, "ha"); }
	bool clustered() const { return yes(ha(), "managed"); }

	void change(json::object d) {
		worker::Reply p = worker::call(&w, "Die Änderung wird geprüft...", SMB, "preview", d, TITLE);
		if (!p.ok) return;
		const bool on = running("smbd");
		if (on && !running("ctdb") && !mmc3::ask(&w, TITLE, "Samba muss für die Änderung kurz beendet werden. Offene Dateien auf den Freigaben werden dabei geschlossen.\n\nMöchten Sie fortfahren?")) return;
		d["hash"] = get(p.v, "hash");
		d["maintenance"] = true;
		d["restart"] = on;
		worker::Reply r = worker::call(&w, "Die Einstellungen werden gespeichert...", SMB, "apply", d, TITLE);
		if (r.ok) take(r.v);
		w.show();
	}

	void server() {
		w.page("SMB-Server", "Einstellungen, die für alle Freigaben dieses Servers gelten.", ha_smb32);
		FXVerticalFrame* s = w.section("Einstellungen", serverActs());
		if (str(data, "role").empty()) { w.note(s, "Samba ist nicht installiert oder nicht eingerichtet."); return; }
		std::string min = setting("server min protocol");
		w.lines(s, { { "Samba:", version() + ", " + (str(data, "role") == "ROLE_DOMAIN_MEMBER" || str(data, "role") == "member server" ? "Mitgliedsserver" : str(data, "role").find("domain controller") != std::string::npos ? "Domänencontroller" : "eigenständig") },
		             { "Verschlüsselung:", encryption(setting("server smb encrypt")) }, { "Ältestes Protokoll:", min.compare(0, 4, "SMB3") == 0 ? "SMB 3.0" : min.compare(0, 4, "SMB2") == 0 ? "SMB 2" : min.empty() ? "Unbekannt" : min + " (SMB 1 ist unsicher)" },
		             { "SMB-Multichannel:", onoff(setting("server multi channel support")) } });
		if (str(data, "role").find("domain controller") != std::string::npos) w.note(s, "Auf einem Domänencontroller lassen sich diese Einstellungen hier nicht ändern.", true);
		s = w.section("Dienste");
		w.lines(s, { { "Dateiserver (smbd):", service(str(get(data, "services"), "smbd")) }, { "Winbind:", service(str(get(data, "services"), "winbind")) }, { "CTDB:", service(str(get(data, "services"), "ctdb")) } });
	}
	mmc3::Acts serverActs() {
		return { { "&Einstellungen ändern...", [this] {
			mmc3::Values v;
			const std::string e = setting("server smb encrypt"), m = setting("server min protocol");
			auto enc = ENCRYPT;
			enc.insert(enc.begin(), { "", "Nicht ändern" });
			if (!mmc3::form(&w, "SMB-Einstellungen des Servers", "", { { "encryption", "&Verschlüsselung:", "", Field::CHOICE, enc }, { "multichannel", "SMB-&Multichannel:", onoff(setting("server multi channel support")) == "Aus" ? "no" : "yes", Field::CHOICE, { { "yes", "Ein" }, { "no", "Aus" } } },
			                { "min", "Nur SMB 3.0 und neuer zulassen (ab Windows 8 und Server 2012)", m.compare(0, 4, "SMB3") == 0 ? "1" : "", Field::CHECK } }, v)) return;
			json::object d = { { "multichannel", v["multichannel"] }, { "encryption", v["encryption"] }, { "min_protocol", v["min"].empty() ? "" : "SMB3_00" } };
			change(d);
		}, !str(data, "role").empty() }, { "Samba 4.25 &installieren...", [this] { upgrade(); }, !newer(25) && !clustered() } };
	}
	void upgrade() {
		worker::Reply p = worker::call(&w, "Die Pakete werden gesucht...", SMB, "upgrade-plan", {}, TITLE);
		if (!p.ok) return;
		std::string t = "Samba: " + str(p.v, "from") + "  ->  " + str(p.v, "to") + "\n\n";
		for (auto& n : arr(p.v, "notes")) t += "- " + str(n) + "\n";
		t += "\nPakete:\n";
		std::istringstream in(str(p.v, "plan"));
		for (std::string l; std::getline(in, l); ) if (l.compare(0, 5, "Inst ") == 0) t += l.substr(5) + "\n";
		if (!mmc3::report(&w, "Samba 4.25 installieren", "Samba aus trixie-backports. Offene Dateien werden geschlossen. Konfiguration und Datenbanken werden vorher nach /var/backups/ice2k-samba gesichert, entfallene Einstellungen in der smb.conf auskommentiert.", t, "&Installieren")) return;
		worker::Reply r = worker::call(&w, "Samba 4.25 wird installiert...", SMB, "upgrade", { { "hash", get(p.v, "hash") } }, TITLE);
		if (r.ok) mmc3::tell(&w, TITLE, "Samba 4.25 ist installiert." + (arr(r.v, "changed").empty() ? std::string() : "\n\nIn der smb.conf auskommentiert: " + worker::joined(r.v, "changed")) + "\n\nSicherung: " + str(r.v, "backup"));
		w.reload();
		w.show();
	}
	void list() {
		w.table("Freigaben", { { "Freigabe", 100 }, { "Pfad", 140 }, { "Verschlüsselung", 160 }, { "Kontinuierlich verfügbar", 120 } }, "Neue Freigaben und Berechtigungen legen Sie in der Computerverwaltung unter \"Freigegebene Ordner\" an.");
		for (auto& s : arr(data, "shares")) w.row({ str(s, "share"), str(s, "path"), encryption(str(s, "encryption")), get(s, "ca").is_null() ? "Nicht unterstützt" : onoff(str(s, "ca")) }, ha_smb16);
		w.rowName = [this](int r) { return str(arr(data, "shares")[r], "share"); };
		w.rowActs = [this](int r) -> mmc3::Acts {
			const json::value s = arr(data, "shares")[r];
			const std::string n = str(s, "share");
			const bool ca = onoff(str(s, "ca")) == "Ein";
			return { { "&Verschlüsselung...", [this, n, s] { mmc3::Values v; if (mmc3::form(&w, "Verschlüsselung", "Freigabe: " + n, { { "e", "Datenzugriff &verschlüsseln:", str(s, "encryption"), Field::CHOICE, ENCRYPT } }, v)) change({ { "share", n }, { "encryption", v["e"] } }); } },
			         { ca ? "&Kontinuierliche Verfügbarkeit ausschalten..." : "&Kontinuierliche Verfügbarkeit einschalten...", [this, n, ca] { available(n, !ca); }, clustered() } };
		};
	}
	void available(const std::string& n, bool on) {
		if (!mmc3::ask(&w, TITLE, on ? "Offene Dateien von \"" + n + "\" überstehen damit den Ausfall eines Servers. Schreiben wird langsamer, weil alles sofort auf dem Datenträger landet. Auf die Dateien darf nur noch über SMB zugegriffen werden, nicht über NFS oder lokale Programme.\n\nVerbundene Clients müssen die Freigabe danach neu verbinden.\n\nMöchten Sie fortfahren?"
		                             : "Offene Dateien von \"" + n + "\" gehen dann beim Ausfall eines Servers verloren.\n\nMöchten Sie die kontinuierliche Verfügbarkeit ausschalten?")) return;
		haRun("Die Freigabe wird geändert...", "share", { { "share", n }, { "off", !on } });
	}

	// --- Dateiservercluster (CTDB) ---
	void haRun(const std::string& busy, const std::string& action, const json::object& o = {}) {
		worker::call(&w, busy, SMB, action, o, TITLE);
		w.reload();
		w.show();
	}
	void cluster() {
		w.page("Dateiservercluster", "Mehrere Server bieten dieselben Freigaben von einem gemeinsamen Datenträger an. Fällt einer aus, übernehmen die anderen, und offene Dateien bleiben offen.", ha_smb32);
		FXVerticalFrame* s = w.section("Status", clusterActs());
		if (!clustered()) { w.note(s, "Auf diesem Server ist kein Dateiservercluster eingerichtet. Der Assistent richtet alle Server von hier aus ein, auf Wunsch samt Samba 4.25 aus den Backports."); return; }
		const json::value& h = ha();
		const json::value& p = get(h, "plan");
		w.lines(s, { { "Name für Clients:", "\\\\" + str(p, "netbios") }, { "Ordner:", str(p, "mount") + (yes(h, "mounted") ? "" : " (nicht eingehängt)") }, { "CTDB:", service(str(h, "ctdb")) }, { "Sofortige Meldung an Clients:", service(str(h, "witness")) }, { "Ausfall erkennen nach:", "etwa " + str(h, "seconds") + " Sekunden" } });
		for (auto& x : arr(h, "warnings")) w.note(s, str(x), true);
		for (auto& n : arr(h, "nodes")) w.lines(w.section(str(n, "name") + (yes(n, "this") ? " (dieser Server)" : "")), { { "Status:", str(n, "state") }, { "Adresse:", str(n, "address") }, { "Zuständig für:", arr(n, "ips").empty() ? "Keine Clientadresse" : worker::joined(n, "ips") }, { "Samba:", str(n, "version") } });
	}
	void haShares() {
		w.table("Freigaben im Cluster", { { "Freigabe", 120 }, { "Pfad", 220 }, { "Kontinuierlich verfügbar", 150 } }, "Nur kontinuierlich verfügbare Freigaben überstehen einen Ausfall mit offenen Dateien. Änderungen an der smb.conf gelangen von selbst auf alle Server.");
		for (auto& s : arr(ha(), "shares")) w.row({ str(s, "share"), str(s, "path"), yes(s, "ca") ? "Ja" : yes(s, "inside") ? "Nein" : "Nein, liegt nicht auf dem gemeinsamen Datenträger" }, ha_smb16);
		w.rowName = [this](int r) { return str(arr(ha(), "shares")[r], "share"); };
		w.rowActs = [this](int r) -> mmc3::Acts {
			const json::value s = arr(ha(), "shares")[r];
			const std::string n = str(s, "share");
			const bool ca = yes(s, "ca");
			return { { ca ? "Kontinuierliche Verfügbarkeit &ausschalten..." : "Kontinuierliche Verfügbarkeit &einschalten...", [this, n, ca] { available(n, !ca); }, ca || yes(s, "inside") } };
		};
	}
	mmc3::Acts haShareActs() {
		return { { "&Neue Freigabe...", [this] {
			mmc3::Values v;
			if (!mmc3::form(&w, "Neue Freigabe im Cluster", "Der Ordner entsteht unter " + str(get(ha(), "plan"), "mount") + ". Die Freigabe ist sofort kontinuierlich verfügbar.", { { "share", "&Name der Freigabe:" }, { "group", "&Gruppe mit Zugriff:" } }, v, [](const mmc3::Values& x) -> std::string { return x.at("share").empty() || x.at("group").empty() ? "Geben Sie Name und Gruppe an." : ""; })) return;
			haRun("Die Freigabe wird angelegt...", "share", { { "share", v["share"] }, { "group", v["group"] }, { "create", true } });
		} } };
	}
	void haClients() {
		w.table("Verbundene Clients", { { "Client", 160 }, { "Benutzer", 160 }, { "Protokoll", 90 }, { "Übersteht einen Ausfall", 180 } }, "Clients, die gerade mit einem Server des Clusters verbunden sind.");
		worker::Reply r = worker::call(&w, "Die Verbindungen werden gelesen...", SMB, "clients", {}, TITLE);
		for (auto& c : arr(r.v, "clients")) w.row({ str(c, "client"), str(c, "user"), str(c, "dialect"), yes(c, "able") ? "Ja, auf passenden Freigaben" : "Nein, zu alt" }, ha_smb16);
	}
	mmc3::Acts clusterActs() {
		const bool m = clustered(), on = running("ctdb");
		bool here = true;
		for (auto& n : arr(ha(), "nodes")) if (yes(n, "this")) here = str(n, "state").find("Wartung") == std::string::npos;
		if (!m) return { { "Dateiservercluster &einrichten...", [this] { haops::ClusterWizard z(&w, mmc3::pngIcon(ha_smb32)); if (z.execute(PLACEMENT_OWNER)) mmc3::tell(&w, TITLE, "Der Dateiservercluster läuft. Legen Sie jetzt unter \"Freigaben im Cluster\" die Freigaben an, und testen Sie den Ausfall jedes Servers."); w.reload(); w.show(); } } };
		return { { "&Wartung beginnen...", [this] { if (mmc3::ask(&w, TITLE, "Dieser Server gibt seine Adressen an die anderen ab. Clients wechseln mit offenen Dateien dorthin. Danach können Sie ihn aktualisieren oder neu starten.\n\nMöchten Sie die Wartung beginnen?")) haRun("Die Clients werden verlagert...", "drain"); }, on && here },
		         { "Wartung &beenden", [this] { haRun("Der Server wird wieder aufgenommen...", "resume"); }, on && !here },
		         { "Cluster &starten", [this] { haRun("CTDB wird gestartet...", "ha-start"); }, !on },
		         { "Cluster &anhalten...", [this] { if (mmc3::ask(&w, TITLE, "Möchten Sie den Cluster auf diesem Server beenden? Läuft ein anderer Server, übernimmt er die Clients. Sonst sind die Freigaben nicht mehr erreichbar.")) haRun("CTDB wird beendet...", "ha-stop"); }, on },
		         { "Konfiguration jetzt a&bgleichen", [this] { haRun("Die smb.conf wird abgeglichen...", "sync"); }, on } };
	}

public:
	Smb(mmc3::Window& win, const std::string& share) : w(win) {
		const int root = w.add(0, TITLE, ha_smb16, [this] { server(); }, [this] { return serverActs(); });
		shares = w.add(root, "Freigaben", ha_folder_list, [this] { list(); }, nullptr);
		const int c = w.add(root, "Dateiservercluster", ha_servers, [this] { cluster(); }, [this] { return clusterActs(); });
		w.reload = [this, c] { worker::Reply r = worker::call(&w, "Die Einstellungen werden gelesen...", SMB, "status", {}, TITLE); take(r.v);
			if (clustered() == (haNode != 0)) return;
			w.clear(c);
			haNode = 0;
			if (clustered()) { haNode = w.add(c, "Freigaben im Cluster", ha_folder_list, [this] { haShares(); }, [this] { return haShareActs(); }); w.add(c, "Verbundene Clients", ha_smb16, [this] { haClients(); }); w.expand(c); }
		};
		if (!share.empty()) w.choose(shares);
	}
};

// ---------------------------------------------------------------------
// Speicherreplikat (DRBD)
// ---------------------------------------------------------------------
class Replica {
	static constexpr const char* TITLE = "Speicherreplikat";
	mmc3::Window& w;
	json::value data;
	int root;
	std::string key;

	bool ready() const { return get(data, "resources").is_array(); }
	const json::value* active(const std::string& n) const { for (auto& r : arr(data, "resources")) if (str(r, "name") == n) return &r; return nullptr; }
	static std::string disk(const std::string& s) { return s == "UpToDate" ? "Aktuell" : s == "Inconsistent" ? "Unvollständig" : s == "Outdated" ? "Veraltet" : s == "Diskless" ? "Kein Volume (Zeuge)" : s == "Consistent" ? "Vollständig, Aktualität unbekannt" : s == "DUnknown" ? "Unbekannt" : s; }
	static std::string link(const std::string& s) { return s == "Connected" ? "Verbunden" : s == "Connecting" ? "Verbindet" : s == "StandAlone" ? "Getrennt" : s; }

	void take(const json::value& v) {
		data = v;
		std::string k;
		for (auto& c : arr(data, "configurations")) k += str(c) + "\n";
		w.status(ready() ? "DRBD " + str(data, "kernel") + "   |   Aktive Replikate: " + std::to_string(arr(data, "resources").size()) : str(data, "message"));
		if (k == key) return;
		key = k;
		w.clear(root);
		for (auto& c : arr(data, "configurations")) { const std::string n = str(c); w.add(root, n, ha_drive, [this, n] { one(n); }, [this, n] { return acts(n); }); }
	}
	bool run(const std::string& busy, const std::string& action, const json::object& o) {
		worker::Reply r = worker::call(&w, busy, DRBD, action, o, TITLE);
		if (r.ok) take(r.v);
		w.show();
		return r.ok;
	}

	void start() {
		w.page(TITLE, "Spiegelt ein logisches Volume laufend auf einen zweiten Server (DRBD 9). Immer nur ein Server kann das Volume verwenden.", ha_drbd32);
		FXVerticalFrame* s = w.section("Dieser Server", rootActs());
		w.lines(s, { { "Kernelmodul:", str(data, "kernel").empty() ? "Nicht vorhanden" : "DRBD " + str(data, "kernel") }, { "Werkzeuge:", str(data, "utilities").empty() ? "Nicht installiert" : str(data, "utilities") }, { "Replikate:", std::to_string(arr(data, "configurations").size()) } });
		if (!ready()) w.note(s, str(data, "message") + " Der Debian-Kernel enthält nur DRBD 8.4; installieren Sie das Modul gesondert.", true);
		s = w.section("Einrichtung");
		w.note(s, "Nötig sind drei Server: zwei mit einem gleich großen, leeren Volume auf eigenen Festplatten und ein dritter als Zeuge.\n\n1. Auf jedem Server mit denselben Angaben: Replikat erstellen\n2. Auf den Servern mit Volume: Metadaten anlegen\n3. Auf allen Servern: Starten\n4. Die erste Synchronisierung von Hand mit drbdadm auslösen; nur Sie wissen, welcher Server die richtigen Daten hat\n5. Beenden und in den Failovercluster aufnehmen");
	}
	mmc3::Acts rootActs() {
		return { { "&Replikat erstellen...", [this] { create(); }, ready() }, { "&Werkzeuge installieren...", [this] { packages(w, TITLE, DRBD, {}, [this](const json::value& v) { take(v); w.show(); }); }, str(data, "utilities").empty() },
		         { "Kernelmodul &laden", [this] { run("Das Kernelmodul wird geladen...", "load", { { "confirm", true } }); }, !str(data, "kernel").empty() && !str(data, "utilities").empty() && !ready() } };
	}
	void create() {
		Wizard08 z(&w, "Assistent für Speicherreplikate", mmc3::pngIcon(ha_drbd32), 720, 420);
		z.onlyAtEnd = true;
		mmc3::Fields base, node, ok;
		FXVerticalFrame* p = z.page("Vorbemerkungen");
		text(p, mmc3::wrap("Führen Sie diesen Assistenten auf allen drei Servern mit denselben Angaben aus. Er schreibt nur die Konfiguration; Daten verändert er nicht.\n\nDie Volumes müssen leer und auf das Byte gleich groß sein und auf getrennten Festplatten liegen, nicht auf einem gemeinsamen SAN.", 480));
		p = z.page("Name");
		base.build(p, { { "name", "&Name:", "daten" }, { "bytes", "&Größe des Volumes in Byte:" }, { "minor", "Geräten&ummer:", "0" }, { "port", "&Anschluss für die Replikation:", "7789" } });
		text(p, mmc3::wrap("Die Größe zeigt: lvs --units b --noheadings -o lv_size VG/LV. Der Anschluss darf nur zwischen den drei Servern offen sein.", 480));
		z.leave([&] { return z.fail(base.get("name").empty() || base.get("bytes").empty() ? "Geben Sie Name und Größe an." : ""); }, base.widget("bytes"));
		p = z.page("Server");
		node.build(p, { { "h1", "1. Server (&Hostname):" }, { "a1", "    Adresse:" }, { "d1", "    Volume:", "/dev/vg0/daten" }, { "h2", "&2. Server (Hostname):" }, { "a2", "    Adresse:" }, { "d2", "    Volume:", "/dev/vg0/daten" }, { "h3", "&3. Server (Hostname):" }, { "a3", "    Adresse:" }, { "d3", "    Volume (leer: nur Zeuge):" } });
		z.leave([&] { for (const char* k : { "h1", "a1", "d1", "h2", "a2", "d2", "h3", "a3" }) if (node.get(k).empty()) return z.fail("Geben Sie alle drei Server an."); return true; });
		p = z.page("Bestätigung");
		FXLabel* sum = text(p, " ");
		ok.build(p, { { "a", "Die Volumes sind neu und leer und liegen auf getrennten Festplatten.", "", Field::CHECK }, { "b", "Auf allen drei Servern verwende ich dieselben Angaben.", "", Field::CHECK } });
		auto object = [&] {
			json::object o = worker::object(base.read());
			std::string n;
			for (const char* i : { "1", "2", "3" }) { const std::string d = node.get(std::string("d") + i); n += (n.empty() ? "" : " ") + node.get(std::string("h") + i) + "," + node.get(std::string("a") + i) + "," + (d.empty() ? "none" : d); }
			o["nodes"] = n;
			return o;
		};
		z.entering([&] { std::string t = "Name: " + base.get("name") + "\n"; for (const char* i : { "1", "2", "3" }) { const std::string d = node.get(std::string("d") + i); t += node.get(std::string("h") + i) + " (" + node.get(std::string("a") + i) + "): " + (d.empty() ? "Zeuge" : d) + "\n"; } sum->setText(mmc3::wrap(t, 480)); });
		z.finishing([&] {
			if (ok.get("a").empty() || ok.get("b").empty()) return z.fail("Bestätigen Sie beide Punkte.");
			json::object o = object();
			worker::Reply r = worker::call(&z, "Die Angaben werden geprüft...", DRBD, "preview", o, TITLE);
			if (!r.ok) return false;
			o["hash"] = get(r.v, "hash");
			o["independent"] = o["all_nodes"] = true;
			o["confirm"] = o["name"];
			r = worker::call(&z, "Die Konfiguration wird geschrieben...", DRBD, "create", o, TITLE);
			if (r.ok) take(r.v);
			return r.ok;
		});
		if (z.execute(PLACEMENT_OWNER)) w.show();
	}
	void one(const std::string& n) {
		const json::value* r = active(n);
		w.page(n, "", ha_drbd32);
		FXVerticalFrame* s = w.section("Dieser Server", acts(n));
		if (!r) { w.lines(s, { { "Status:", ready() ? "Beendet" : "Unbekannt" } }); return; }
		mmc3::Facts f = { { "Aufgabe:", str(*r, "role") == "Primary" ? "Primär (Volume in Gebrauch)" : str(*r, "role") == "Secondary" ? "Sekundär" : str(*r, "role") } };
		for (auto& d : arr(*r, "devices")) { f.push_back({ "Volume:", disk(str(d, "disk-state")) }); f.push_back({ "Quorum:", yes(d, "quorum") ? "Vorhanden" : "Fehlt, Zugriff gesperrt" }); f.push_back({ "Gerät:", "/dev/drbd" + str(d, "minor") }); }
		w.lines(s, f);
		for (auto& c : arr(*r, "connections")) {
			mmc3::Facts g = { { "Verbindung:", link(str(c, "connection-state")) }, { "Aufgabe:", str(c, "peer-role") == "Primary" ? "Primär" : str(c, "peer-role") == "Secondary" ? "Sekundär" : "Unbekannt" } };
			for (auto& d : arr(c, "peer_devices")) {
				const std::string sync = str(d, "replication-state"), pc = str(d, "percent-in-sync");
				g.push_back({ "Volume:", disk(str(d, "peer-disk-state")) });
				g.push_back({ "Replikation:", sync == "Established" ? "Laufend" : sync == "SyncSource" || sync == "SyncTarget" ? "Synchronisiert, " + pc + " %" : sync == "Off" ? "Aus" : sync });
				if (str(d, "out-of-sync") != "0" && !str(d, "out-of-sync").empty()) g.push_back({ "Noch offen:", str(d, "out-of-sync") + " KB" });
			}
			w.lines(w.section(str(c, "name")), g);
		}
	}
	mmc3::Acts acts(const std::string& n) {
		const bool on = active(n) != nullptr;
		return { { "&Metadaten anlegen...", [this, n] { if (mmc3::typed(&w, "Metadaten anlegen", "Dabei wird auf das Volume dieses Servers geschrieben. Das Volume muss leer sein.", n)) run("Die Metadaten werden angelegt...", "metadata", { { "name", n }, { "confirm", n }, { "empty", true } }); }, ready() && !on },
		         { "&Starten...", [this, n] { if (mmc3::ask(&w, TITLE, "Möchten Sie das Replikat \"" + n + "\" auf diesem Server starten? Auf den anderen Servern müssen Konfiguration und Metadaten vorhanden sein.")) run("Das Replikat wird gestartet...", "up", { { "name", n }, { "confirm", n }, { "ready", true } }); }, ready() && !on },
		         { "&Beenden...", [this, n] { if (mmc3::ask(&w, TITLE, "Möchten Sie das Replikat \"" + n + "\" auf diesem Server beenden? Das geht nur, wenn kein Server das Volume verwendet.")) run("Das Replikat wird beendet...", "down", { { "name", n }, { "confirm", n }, { "ready", true } }); }, on },
		         { "In den &Failovercluster aufnehmen...", [this, n] {
			mmc3::Values v;
			if (!mmc3::form(&w, "In den Failovercluster aufnehmen", "Legt die Ressource deaktiviert an. Dateisystem, Dienst und Adresse kommen danach von Hand dazu.",
			                { { "id", "&Name der Ressource:", "drbd-" + n }, { "a", "Die erste Synchronisierung ist abgeschlossen, und das Replikat ist auf allen Servern beendet.", "", Field::CHECK }, { "b", "Das Fencing ist auf allen Knoten getestet.", "", Field::CHECK } }, v,
			                [](const mmc3::Values& x) -> std::string { return x.at("a").empty() || x.at("b").empty() ? "Bestätigen Sie beide Punkte." : ""; })) return;
			if (run("Die Ressource wird angelegt...", "cluster", { { "name", n }, { "id", v["id"] }, { "confirm", v["id"] }, { "all_nodes", true }, { "fencing_tested", true } })) mmc3::tell(&w, TITLE, "Die Ressource ist angelegt und noch deaktiviert. Weiter geht es im Failovercluster-Manager.");
		}, ready() && !on } };
	}

public:
	explicit Replica(mmc3::Window& win) : w(win) {
		root = w.add(0, TITLE, ha_drbd16, [this] { start(); }, [this] { return rootActs(); });
		w.reload = [this] { worker::Reply r = worker::call(&w, "Der Status wird gelesen...", DRBD, "status", {}, TITLE); if (r.ok) take(r.v); else data = nullptr; };
	}
};

mmc3::Window* build(FXApp* app, haops::Dialog d, const std::string& share) {
	const bool smb = d == haops::Dialog::SMB;
	mmc3::Window* w = new mmc3::Window(app, smb ? "SMB-Einstellungen" : "Speicherreplikat", smb ? ha_smb32 : ha_drbd32, smb ? ha_smb16 : ha_drbd16, 1000, 600);
	w->about = smb ? "SMB-Einstellungen für ice2k\n\nVerschlüsselung, Multichannel und Dateiservercluster mit Samba." : "Speicherreplikat für ice2k\n\nSpiegelt logische Volumes mit DRBD 9.";
	if (smb) new Smb(*w, share); else new Replica(*w);     // leben so lange wie das Programm
	return w;
}

} // namespace

namespace haops {

bool available(Dialog d) {
	const std::string f = d == Dialog::SMB ? "haops/smb_worker.py" : "haops/drbd_worker.py";
	return remote::exists("/usr/lib/ice2k/" + f) || remote::exists("/usr/local/lib/ice2k/" + f);
}
bool open(FXApp* app, Dialog d, const std::string& share) {
	if (!available(d)) return false;
	mmc3::Window* w = build(app, d, share);
	w->secondary = true;
	w->create();
	return true;
}
int direct(int argc, char** argv, Dialog d, const char* flag) {
	if (argc < 2 || strcmp(argv[1], flag)) return -1;
	FXApp app("Haops", "Ice2KProj");
	ice2kui::Session ice2kSession(app);
	app.init(argc, argv);
	if (!available(d)) {
		app.create();
		ice2kui::error(app.getRootWindow(), MBOX_OK, "ice2k", "Das Paket ice2k-cli ist auf %s nicht installiert.", remote::active() ? remote::name().c_str() : "diesem Computer");
		return 1;
	}
	mmc3::Window* w = build(&app, d, "");
	w->mmc()->canConnect = true;
	app.create();
	return app.run();
}

} // namespace haops
