// clustermgr.cpp -- "Failovercluster-Manager" für ice2k
//
// Aufbau, Titel und Symbole nach CluAdmin.msc aus Windows Server 2008 R2.
// Die Arbeit machen Pacemaker, Corosync und PCS; worker.py prüft jede
// Änderung selbst noch einmal und führt sie als root aus.

#include <fx.h>
#include "../common/ui/german.h"
#include "res/foxres.h"
#include "../common/edition/edition.h"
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

static const char TITLE[] = "Failovercluster-Manager";
static const worker::Where W = { "clustermgr", "worker.py", "ice2k-clustermgr", true, "-I", "result" };
static const std::vector<std::pair<std::string, std::string> > SERVICES = { { "apache2", "Apache (apache2)" }, { "nginx", "nginx" }, { "haproxy", "HAProxy" }, { "caddy", "Caddy" } };

static json::object obj(std::initializer_list<std::pair<const char*, json::value> > l) { json::object o; for (auto& x : l) o[x.first] = x.second; return o; }
static json::object with(const mmc3::Values& v, std::initializer_list<const char*> flags) { json::object o = worker::object(v); for (const char* f : flags) o[f] = true; return o; }
// Punkte, die man vor einer Änderung bestätigen muss
static std::string checked(const mmc3::Values& v) { for (auto& x : v) if (x.first.compare(0, 3, "ok_") == 0 && x.second.empty()) return "Bestätigen Sie zuerst alle Punkte."; return ""; }
static Field confirm(const char* key, const std::string& text) { return { std::string("ok_") + key, text, "", Field::CHECK }; }
static const char FENCE[] = "Fencing ist auf allen Knoten mit einem echten Neustart getestet.";

class Cluster {
	mmc3::Window& w;
	json::value data;
	bool detailed = false;
	int root, item = 0, services = 0, members = 0, quorum = 0, fencing = 0, updating = 0, events = 0;
	int balance;

	const json::value& c() const { return get(data, "cluster"); }
	bool running() const { return c().is_object(); }
	std::string rolling(const char* k) const { return str(get(data, "rolling"), k); }

	// Führt einen Vorgang aus; der Worker antwortet mit dem neuen Status.
	bool act(const std::string& busy, const std::string& action, const json::object& d = json::object()) {
		worker::Reply r = worker::call(&w, busy, W, action, d, TITLE);
		if (r.ok && r.v.is_object()) data = r.v;
		else if (!r.ok) load(false);           // auch ein Fehler kann etwas verändert haben
		tree();
		w.show();
		return r.ok;
	}
	void load(bool tell) {
		worker::Reply r = worker::call(&w, "Der Clusterstatus wird gelesen...", W, detailed ? "rolling-status" : "status", json::object(), tell ? TITLE : "");
		if (r.ok) data = r.v;
	}

	// ---------------------------------------------------------------
	// Baum
	// ---------------------------------------------------------------
	void tree() {
		if (running() && !item) {
			item = w.add(root, "Cluster auf " + remote::hostname(), resico_cl_16, [this] { summary(); }, [this] { return clusterActs(); });
			services = w.add(item, "Dienste und Anwendungen", resico_m3_folder_server, [this] { serviceList(); }, [this] { return serviceActs(); });
			members = w.add(item, "Knoten", resico_m3_servers, [this] { nodeList(); }, nullptr);
			quorum = w.add(item, "Quorum", resico_m3_folder_drive, [this] { quorumPage(); }, [this] { return quorumActs(); });
			fencing = w.add(item, "Fencing", resico_m3_folder, [this] { fenceList(); }, [this] { return fenceActs(); });
			if (ice2kedition::tools() >= ice2kedition::Srv12) updating = w.add(item, "Clusterfähiges Aktualisieren", resico_m3_folder_list, [this] { updatePage(); }, [this] { return updateActs(); });
			events = w.add(item, "Clusterereignisse", resico_m3_doc, [this] { eventList(); }, nullptr);
			w.choose(item);
		} else if (!running() && item) { w.clear(root); item = services = members = quorum = fencing = updating = events = 0; }
		if (!data.is_object()) { w.status("Der Clusterstatus ist nicht bekannt."); return; }
		if (!running()) { w.status(str(data, "message")); return; }
		int on = 0;
		for (auto& n : arr(c(), "nodes")) if (yes(n, "online")) on++;
		w.status(std::to_string(on) + " von " + std::to_string(arr(c(), "nodes").size()) + " Knoten online   |   Quorum: " + (yes(c(), "quorate") ? "vorhanden" : "FEHLT") + "   |   Fencing: " + (yes(c(), "stonith_enabled") && !arr(c(), "fence_devices").empty() ? "eingerichtet" : "nicht eingerichtet"));
	}

	// ---------------------------------------------------------------
	// Startseite
	// ---------------------------------------------------------------
	mmc3::Acts rootActs() {
		return { { "Konfiguration &überprüfen...", [this] { validate(); } }, { "Cluster &erstellen...", [this] { createWizard(); }, !running() },
		         { "Diesen Server als &Zeugen einrichten...", [this] { witnessHost(); }, !running() } };
	}
	void start() {
		w.page(TITLE, "Erstellen Sie Failovercluster, überprüfen Sie Hardware für potenzielle Failovercluster, und führen Sie Konfigurationsänderungen am Failovercluster aus.", resico_cl_32);
		FXVerticalFrame* s = w.section("Übersicht");
		w.note(s, "Ein Failovercluster besteht aus unabhängigen Computern, die zusammen die Verfügbarkeit von Diensten erhöhen. Fällt ein Knoten aus, übernimmt ein anderer seine Aufgaben.");
		s = w.section("Cluster", running() ? mmc3::Acts{ { "Zum Cluster wechseln", [this] { w.choose(item); w.show(); } } } : mmc3::Acts());
		w.note(s, running() ? "Dieser Server ist Mitglied eines Clusters." : str(data, "message").empty() ? "Der Clusterstatus ist nicht bekannt." : str(data, "message"));
		s = w.section("Verwaltung");
		w.note(s, "Überprüfen Sie zuerst die Konfiguration. Bereiten Sie dann jeden Knoten vor, und erstellen Sie den Cluster auf einem davon.");
		for (auto& a : rootActs()) w.link(s, a);
		mmc3::Facts f;
		for (auto& x : { std::make_pair("pcsd", "Clusterverwaltung (pcsd)"), std::make_pair("corosync", "Clusterkommunikation (corosync)"), std::make_pair("pacemaker", "Clusterdienst (pacemaker)"), std::make_pair("corosync-qnetd", "Zeugendienst (qnetd)") }) f.push_back({ std::string(x.second) + ":", serviceState(str(get(data, "services"), x.first)) });
		s = w.section("Clusterdienste auf diesem Server");
		w.lines(s, f);
	}
	static std::string serviceState(const std::string& s) { return s == "active" ? "Wird ausgeführt" : s == "failed" ? "Fehlgeschlagen" : s.empty() || s == "unknown" ? "Unbekannt" : "Beendet"; }

	// "Konfigurationsüberprüfungs-Assistent": was der Worker feststellen kann
	void validate() {
		w.reload();
		w.show();
		std::string t = "Pakete\n";
		const std::string missing = worker::joined(data, "missing");
		t += missing.empty() ? "   Erfolgreich: Alle benötigten Pakete sind installiert.\n" : "   Fehler: Es fehlen " + missing + ".\n";
		t += "\nCluster\n";
		if (!running()) t += "   Information: " + str(data, "message") + "\n";
		else {
			auto line = [&](bool ok, const char* good, const char* bad) { t += std::string("   ") + (ok ? "Erfolgreich: " : "Fehler: ") + (ok ? good : bad) + "\n"; };
			line(yes(c(), "quorate"), "Der Cluster hat Quorum.", "Der Cluster hat kein Quorum.");
			line(yes(c(), "quorum_policy_safe"), "Ohne Quorum werden Dienste beendet.", "Die Quorumrichtlinie lässt Dienste ohne Quorum weiterlaufen.");
			line(arr(c(), "nodes").size() >= 3 || yes(get(c(), "witness"), "connected"), "Die Stimmen reichen für den Ausfall eines Knotens.", "Zwei Knoten ohne verbundenen Zeugen können sich nicht einigen.");
			line(yes(c(), "stonith_enabled") && !arr(c(), "fence_devices").empty(), "Fencing ist eingeschaltet, und es gibt ein Gerät.", "Fencing fehlt oder ist ausgeschaltet.");
			line(!yes(c(), "maintenance"), "Der Cluster ist nicht im Wartungsmodus.", "Der Cluster ist im Wartungsmodus und überwacht nichts.");
			line(!yes(c(), "failures"), "Es sind keine Fehler verzeichnet.", "Im Cluster sind Fehler verzeichnet.");
			for (auto& n : arr(c(), "nodes")) line(yes(n, "online") && !yes(n, "unclean"), (str(n, "name") + " ist online.").c_str(), (str(n, "name") + " ist nicht erreichbar oder in unklarem Zustand.").c_str());
		}
		t += "\nNicht automatisch prüfbar\n   Fencing mit einem echten Neustart, getrennte Netze, gleiche Uhrzeit auf allen Knoten.\n";
		mmc3::report(&w, "Konfigurationsüberprüfungs-Assistent", "Ergebnis für " + remote::hostname() + ":", t);
	}

	bool install() {
		const std::string missing = worker::joined(data, "missing");
		if (missing.empty()) return true;
		if (!mmc3::ask(&w, TITLE, "Auf diesem Server fehlen Pakete:\n\n" + missing + "\n\nMöchten Sie sie jetzt installieren? Dabei können Dienste starten.")) return false;
		return act("Die Clusterpakete werden installiert...", "install", obj({ { "packages", get(data, "missing") } }));
	}
	bool optional(const char* group, const char* what) {
		const json::value& m = get(get(data, "optional"), group);
		if (!m.is_array()) { mmc3::tell(&w, TITLE, "Der Paketbestand ist nicht bekannt. Aktualisieren Sie die Anzeige."); return false; }
		if (m.get_array().empty()) return true;
		if (!mmc3::ask(&w, TITLE, std::string(what) + " braucht noch Pakete:\n\n" + worker::joined(get(data, "optional"), group) + "\n\nMöchten Sie sie jetzt installieren?")) return false;
		return act("Die Pakete werden installiert...", "optional-install", obj({ { "group", group }, { "packages", m } }));
	}

	// "Clustererstellungs-Assistent"
	void createWizard() {
		if (!install()) return;
		Wizard08 z(&w, "Clustererstellungs-Assistent", mmc3::pngIcon(resico_cl_32), 700, 420);
		z.onlyAtEnd = true;
		mmc3::Fields role, names, pass, last;
		FXVerticalFrame* p = z.page("Vorbemerkungen");
		text(p, mmc3::wrap("Dieser Assistent bereitet einen Knoten vor oder erstellt aus vorbereiteten Knoten einen Cluster.\n\nAuf jedem Knoten:\n- eigener DNS-Name mit genau einer IPv4-Adresse und gleiche Uhrzeit\n- abgeschottetes Verwaltungsnetz (Anschluss 2224)\n- dasselbe Kennwort für das Konto \"hacluster\"\n\nZuerst bereiten Sie jeden Knoten vor. Danach erstellen Sie den Cluster einmal, auf einem beliebigen Knoten. Ein Cluster mit zwei Knoten braucht zusätzlich einen Zeugen auf einem dritten Server.", 450));
		p = z.page("Aufgabe wählen");
		role.build(p, { { "what", "&Aufgabe:", str(get(data, "services"), "pcsd") == "active" ? "setup" : "prepare", Field::CHOICE, { { "prepare", "Diesen Knoten vorbereiten" }, { "setup", "Cluster aus vorbereiteten Knoten erstellen" } } } });
		text(p, mmc3::wrap("Vorbereiten setzt das Kennwort des Kontos \"hacluster\" und startet die Clusterverwaltung. Server, auf denen schon ein Cluster eingerichtet ist, bleiben unverändert.", 450));
		p = z.page("Server auswählen");
		names.build(p, { { "name", "&Clustername:", "CLUSTER1" }, { "nodes", "&Knoten (DNS-Namen, mit Leerzeichen getrennt):", remote::hostname() + " " } });
		text(p, mmc3::wrap("Geben Sie alle Knoten an, auch diesen Server. Beim Vorbereiten können Sie diese Seite überspringen.", 450));
		z.leave([&] {
			if (role.get("what") == "prepare") return true;
			const size_t n = words(names.get("nodes")).size();
			return z.fail(names.get("name").empty() ? "Geben Sie einen Clusternamen ein." : n < 2 || n > 16 ? "Geben Sie 2 bis 16 Knoten an." : "");
		}, names.widget("name"));
		p = z.page("Anmeldung");
		pass.build(p, { { "password", "K&ennwort für \"hacluster\":", "", Field::SECRET }, { "again", "Kennwort &bestätigen:", "", Field::SECRET } });
		text(p, mmc3::wrap("12 bis 128 Zeichen, kein Doppelpunkt. Beim Erstellen des Clusters ist es das Kennwort, das Sie beim Vorbereiten vergeben haben.", 450));
		z.leave([&] { return z.fail(pass.get("password").size() < 12 ? "Das Kennwort muss mindestens 12 Zeichen lang sein." : pass.get("password") != pass.get("again") ? "Die Kennwörter stimmen nicht überein." : ""); }, pass.widget("password"));
		p = z.page("Bestätigung");
		FXLabel* sum = text(p, " ");
		last.build(p, { { "witness", "Ein Zeuge auf einem unabhängigen Server ist eingeplant (nur bei zwei Knoten nötig).", "", Field::CHECK } });
		z.entering([&] { sum->setText(mmc3::wrap(role.get("what") == "prepare" ? "Dieser Server (" + remote::hostname() + ") wird als Clusterknoten vorbereitet." : "Der Cluster \"" + names.get("name") + "\" wird mit diesen Knoten erstellt und gestartet:\n\n" + joined(words(names.get("nodes")), "\n") + "\n\nEs werden noch keine Dienste eingerichtet. Danach folgen Zeuge und Fencing.", 450)); setOn(last.widget("witness"), role.get("what") == "setup"); });
		z.finishing([&] {
			if (role.get("what") == "prepare") return act("Der Knoten wird vorbereitet...", "prepare", obj({ { "password", json::value(pass.get("password")) } }));
			const bool two = words(names.get("nodes")).size() == 2;
			if (two && last.get("witness").empty()) return z.fail("Zwei Knoten allein können sich bei einer Netztrennung nicht einigen. Planen Sie einen Zeugen ein, und bestätigen Sie das.");
			return act("Der Cluster wird erstellt. Das kann einige Minuten dauern...", "setup", obj({ { "name", json::value(names.get("name")) }, { "nodes", json::value(joined(words(names.get("nodes")), " ")) }, { "password", json::value(pass.get("password")) }, { "witness_planned", two } }));
		});
		if (!z.execute(PLACEMENT_OWNER)) return;
		if (role.get("what") == "prepare") mmc3::tell(&w, TITLE, "Der Knoten ist vorbereitet. Wiederholen Sie das auf den übrigen Knoten, und erstellen Sie dann auf einem davon den Cluster.");
	}
	void witnessHost() {
		if (!optional("witness", "Der Zeuge")) return;
		mmc3::Values v;
		if (!mmc3::form(&w, "Zeugen einrichten", "Dieser Server gibt bei zwei Knoten die entscheidende dritte Stimme ab. Er darf selbst kein Clusterknoten sein und sollte nicht mit ihnen zusammen ausfallen können. Er braucht die Anschlüsse 2224 und 5403 im Verwaltungsnetz.",
		                { { "password", "Neues K&ennwort für \"hacluster\":", "", Field::SECRET }, confirm("alone", "Dieser Server ist unabhängig von den Clusterknoten.") }, v, checked)) return;
		if (act("Der Zeugendienst wird eingerichtet...", "witness-setup", with({ { "password", v["password"] } }, { "independent" }))) mmc3::tell(&w, TITLE, "Der Zeugendienst läuft. Verbinden Sie ihn jetzt auf einem Clusterknoten unter \"Quorum\".");
	}

	// ---------------------------------------------------------------
	// Cluster
	// ---------------------------------------------------------------
	mmc3::Acts clusterActs() {
		mmc3::Acts a = serviceActs();
		a.push_back({ "Konfiguration ü&berprüfen...", [this] { validate(); } });
		a.push_back({ "Weitere Akti&onen", nullptr, true, NULL, { { "Clusterquorumeinstellungen konfigurieren...", [this] { attach(); } }, { "Fencing-Gerät hinzufügen...", [this] { addFence(); } } } });
		return a;
	}
	void summary() {
		w.page(w.label(item), "", resico_cl_32);
		FXVerticalFrame* s = w.section("Zusammenfassung", { { "Dienst oder Anwendung konfigurieren", [this] { newService(); } }, { "Cluster überprüfen", [this] { validate(); } } });
		w.lines(s, { { "Quorum:", yes(c(), "quorate") ? "Vorhanden" : "Fehlt - Dienste werden beendet" }, { "Quorumkonfiguration:", majority() }, { "Fencing:", !yes(c(), "stonith_enabled") ? "Ausgeschaltet" : arr(c(), "fence_devices").empty() ? "Kein Gerät eingerichtet" : worker::joined(c(), "fence_devices") }, { "Wartungsmodus:", yes(c(), "maintenance") ? "Ein" : "Aus" }, { "Fehler:", yes(c(), "failures") ? "Ja, siehe Clusterereignisse" : "Keine" } });
		if (!yes(c(), "stonith_enabled") || arr(c(), "fence_devices").empty()) w.note(s, "Ohne Fencing lassen sich keine Dienste einrichten: Der Cluster könnte einen hängenden Knoten nicht sicher abschalten.", true);
		s = w.section("Navigieren");
		for (int n : { services, members, quorum, fencing, updating, events }) if (n) w.link(s, { w.label(n), [this, n] { w.choose(n); w.show(); } });
	}

	// --- Knoten ---
	static std::string nodeState(const json::value& n) { return yes(n, "unclean") ? "Unklarer Zustand" : !yes(n, "online") ? "Ausgefallen" : yes(n, "maintenance") ? "Wartung" : yes(n, "standby") ? "Angehalten" : "In Betrieb"; }
	void nodeList() {
		w.table("Knoten", { { "Name", 220 }, { "Status", 130 }, { "Dienste", 220 } });
		for (auto& n : arr(c(), "nodes")) {
			const std::string s = nodeState(n);
			w.row({ str(n, "name"), s, onNode(str(n, "name")) }, s == "In Betrieb" ? resico_m3_server_ok : s == "Angehalten" ? resico_m3_server_stop : s == "Wartung" ? resico_m3_server_wait : resico_m3_server_error);
		}
		w.rowName = [this](int r) { return str(arr(c(), "nodes")[r], "name"); };
		w.rowFacts = [this](int r) { const json::value& n = arr(c(), "nodes")[r]; return mmc3::Facts{ { "Status:", nodeState(n) }, { "Erreichbar:", str(n, "online") }, { "Dienste auf diesem Knoten:", onNode(str(n, "name")) } }; };
		w.rowActs = [this](int r) -> mmc3::Acts {
			const json::value& n = arr(c(), "nodes")[r];
			const std::string name = str(n, "name");
			const bool stopped = yes(n, "standby");
			return { { "An&halten...", [this, name] { node("standby", name, "Möchten Sie den Knoten \"" + name + "\" anhalten?\n\nSeine Dienste wechseln auf andere Knoten und sind dabei kurz nicht erreichbar."); }, yes(n, "online") && !stopped },
			         { "&Fortsetzen...", [this, name] { node("unstandby", name, "Möchten Sie den Knoten \"" + name + "\" fortsetzen?\n\nDienste können dabei auf ihn zurückwechseln."); }, stopped } };
		};
	}
	std::string onNode(const std::string& n) const { std::string o; for (auto& r : arr(c(), "resources")) for (auto& x : words(str(r, "nodes"))) if (x == n && yes(r, "active")) o += (o.empty() ? "" : ", ") + str(r, "id"); return o; }
	void node(const char* action, const std::string& name, const std::string& q) {
		mmc3::Values v;
		if (mmc3::form(&w, TITLE, q, { confirm("fence", FENCE) }, v, checked)) act("Der Knoten wird umgeschaltet...", action, obj({ { "node", json::value(name) }, { "fencing_tested", true } }));
	}

	// --- Dienste und Anwendungen ---
	bool isFence(const std::string& id) const { for (auto& f : arr(c(), "fence_devices")) if (str(f) == id) return true; return false; }
	std::vector<const json::value*> workloads() const { std::vector<const json::value*> v; for (auto& r : arr(c(), "resources")) if (!isFence(str(r, "id"))) v.push_back(&r); return v; }
	std::string kind(const json::value& r) const { const std::string s = str(get(c(), "simple"), str(r, "id").c_str()); return s == "vip" ? "Clusteradresse" : s == "service" ? "Dienst" : "Andere Ressource"; }
	static std::string state(const json::value& r) { return yes(r, "failed") ? "Fehler" : yes(r, "pending") ? "Ausstehend" : yes(r, "active") ? "Online" : "Offline"; }
	mmc3::Acts serviceActs() {
		return { { "&Dienst oder Anwendung konfigurieren...", [this] { newService(); } }, { "&Abhängigkeit hinzufügen...", [this] { depend(); }, workloads().size() > 1 } };
	}
	void serviceList() {
		w.table("Dienste und Anwendungen", { { "Name", 160 }, { "Status", 80 }, { "Typ", 110 }, { "Aktueller Besitzer", 150 }, { "Agent", 160 } });
		for (auto* r : workloads()) { const std::string s = state(*r); w.row({ str(*r, "id"), s, kind(*r), str(*r, "nodes"), str(*r, "agent") }, s == "Online" ? resico_m3_server_ok : s == "Fehler" ? resico_m3_server_error : s == "Ausstehend" ? resico_m3_server_wait : resico_m3_server_down); }
		w.rowName = [this](int r) { return str(*workloads()[r], "id"); };
		w.rowFacts = [this](int r) {
			const json::value& x = *workloads()[r];
			const std::string id = str(x, "id");
			std::string dep;
			for (auto& k : arr(c(), "constraints")) if (str(k, "resource") == id || str(k, "target") == id) dep += (dep.empty() ? "" : "\n") + (str(k, "type") == "rsc_order" ? "Reihenfolge: zuerst " + str(k, "resource") + ", dann " + str(k, "target") : str(k, "type") == "rsc_colocation" ? "Gemeinsam auf einem Knoten: " + str(k, "resource") + " und " + str(k, "target") : str(k, "type") + ": " + str(k, "resource") + " " + str(k, "target"));
			return mmc3::Facts{ { "Status:", state(x) }, { "Typ:", kind(x) }, { "Aktueller Besitzer:", str(x, "nodes") }, { "Vom Cluster verwaltet:", str(x, "managed") }, { "Abhängigkeiten:", dep.empty() ? "Keine" : dep } };
		};
		w.rowActs = [this](int r) -> mmc3::Acts {
			const json::value& x = *workloads()[r];
			const std::string id = str(x, "id");
			const bool simple = !str(get(c(), "simple"), id.c_str()).empty(), on = yes(x, "active");
			return { { "&Online schalten...", [this, id] { power("enable", id); }, simple && !on }, { "O&ffline schalten...", [this, id] { power("disable", id); }, simple && on } };
		};
	}
	void power(const char* action, const std::string& id) {
		const bool on = !strcmp(action, "enable");
		mmc3::Values v;
		if (mmc3::form(&w, TITLE, "Möchten Sie \"" + id + "\" " + (on ? "online" : "offline") + " schalten?", { confirm("dep", "Abhängigkeiten sind geprüft, und außerhalb des Clusters verwaltet niemand diesen Dienst."), confirm("fence", FENCE) }, v, checked))
			act(on ? "Der Dienst wird online geschaltet..." : "Der Dienst wird offline geschaltet...", action, obj({ { "id", json::value(id) }, { "dependencies_verified", true }, { "fencing_tested", true } }));
	}
	// "Assistent für hohe Verfügbarkeit"
	void newService() {
		Wizard08 z(&w, "Assistent für hohe Verfügbarkeit", mmc3::pngIcon(resico_cl_32), 700, 400);
		z.onlyAtEnd = true;
		mmc3::Fields what, access, svc, ok;
		FXVerticalFrame* p = z.page("Vorbemerkungen");
		text(p, mmc3::wrap("Mit diesem Assistenten richten Sie eine Adresse oder einen Dienst so ein, dass beim Ausfall eines Knotens ein anderer übernimmt.\n\nGeeignet sind Dienste ohne eigene Daten. Der Dienst muss auf allen Knoten installiert und gleich eingerichtet sein. Für Active Directory, DNS und DHCP nehmen Sie deren eigene Replikation.\n\nNeue Einträge sind zunächst offline.", 450));
		p = z.page("Dienst auswählen");
		what.build(p, { { "kind", "&Typ:", "vip", Field::CHOICE, { { "vip", "Clusteradresse (gemeinsame IP-Adresse)" }, { "service", "Allgemeiner Dienst" } } }, { "id", "&Name:", "" } });
		z.leave([&] { return z.fail(what.get("id").empty() ? "Geben Sie einen Namen ein." : ""); }, what.widget("id"));
		p = z.page("Einstellungen");
		FXVerticalFrame *a = new FXVerticalFrame(p, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0), *b = new FXVerticalFrame(p, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
		access.build(a, { { "ip", "&IP-Adresse:", "" }, { "prefix", "&Präfixlänge:", "24" } });
		svc.build(b, { { "service", "&Dienst:", "apache2", Field::CHOICE, SERVICES } });
		z.entering([&] { const bool v = what.get("kind") == "vip"; if (v) { a->show(); b->hide(); } else { a->hide(); b->show(); } p->recalc(); });
		z.leave([&] { return z.fail(what.get("kind") == "vip" && access.get("ip").empty() ? "Geben Sie eine IP-Adresse ein." : ""); }, access.widget("ip"));
		p = z.page("Bestätigung");
		ok.build(p, { confirm("free", "Adresse: Sie ist im Netz und auf allen Knoten frei. Dienst: Sein eigener Autostart ist auf allen Knoten abgeschaltet."), confirm("fence", FENCE) });
		z.finishing([&] {
			if (!z.fail(checked(ok.read()))) return false;
			if (what.get("kind") == "vip") return act("Die Clusteradresse wird angelegt...", "vip", obj({ { "id", json::value(what.get("id")) }, { "ip", json::value(access.get("ip")) }, { "prefix", json::value(access.get("prefix")) }, { "address_verified", true }, { "fencing_tested", true } }));
			return act("Der Dienst wird angelegt...", "service-resource", obj({ { "id", json::value(what.get("id")) }, { "service", json::value(svc.get("service")) }, { "standalone_disabled", true }, { "fencing_tested", true } }));
		});
		if (z.execute(PLACEMENT_OWNER)) { w.choose(services); w.show(); }
	}
	void depend() {
		std::vector<std::pair<std::string, std::string> > ids;
		for (auto* r : workloads()) if (!str(get(c(), "simple"), str(*r, "id").c_str()).empty()) ids.push_back({ str(*r, "id"), str(*r, "id") + " (" + kind(*r) + ")" });
		if (ids.size() < 2) { mmc3::tell(&w, TITLE, "Dafür sind zwei Clusteradressen oder einfache Dienste nötig."); return; }
		mmc3::Values v;
		if (!mmc3::form(&w, "Abhängigkeit hinzufügen", "", { { "kind", "&Art:", "order", Field::CHOICE, { { "order", "Reihenfolge: der zweite startet nach dem ersten" }, { "colocation", "Beide immer auf demselben Knoten" } } }, { "first", "&Erster:", ids[0].first, Field::CHOICE, ids }, { "second", "&Zweiter:", ids[1].first, Field::CHOICE, ids }, confirm("fence", FENCE) }, v,
		                [](const mmc3::Values& x) { return x.at("first") == x.at("second") ? std::string("Wählen Sie zwei verschiedene Einträge.") : checked(x); })) return;
		act("Die Abhängigkeit wird angelegt...", "constraint", with({ { "kind", v["kind"] }, { "first", v["first"] }, { "second", v["second"] } }, { "fencing_tested" }));
	}

	// --- Quorum ---
	std::string majority() const { const json::value& q = get(c(), "witness"); return yes(q, "configured") ? "Knoten- und Zeugenmehrheit (" + str(q, "summary") + ")" : arr(c(), "nodes").size() > 2 ? "Knotenmehrheit" : "Knotenmehrheit, kein Zeuge"; }
	mmc3::Acts quorumActs() { return { { "Clusterquorumeinstellungen &konfigurieren...", [this] { attach(); } } }; }
	void quorumPage() {
		const json::value& q = get(c(), "witness");
		w.page("Quorum", "Das Quorum legt fest, wie viele Stimmen der Cluster zum Weiterlaufen braucht.", resico_cl_32);
		FXVerticalFrame* s = w.section("Quorumkonfiguration", quorumActs());
		const size_t n = arr(c(), "nodes").size();
		w.lines(s, { { "Quorum:", yes(c(), "quorate") ? "Vorhanden" : "Fehlt" }, { "Knoten:", std::to_string(n) }, { "Konfiguration:", majority() }, { "Ohne Quorum:", yes(c(), "quorum_policy_safe") ? "Dienste werden beendet" : "Dienste laufen weiter (unsicher)" } });
		if (n == 2 && !yes(q, "connected")) w.note(s, "Mit zwei Knoten und ohne verbundenen Zeugen bleiben Dienste gesperrt.", true);
	}
	void attach() {
		if (arr(c(), "nodes").size() != 2) { mmc3::tell(&w, TITLE, "Ein Zeuge ist nur bei zwei Knoten nötig. Dieser Cluster entscheidet mit der Mehrheit seiner Knoten."); return; }
		mmc3::Values v;
		if (!mmc3::form(&w, "Clusterquorumeinstellungen konfigurieren", "Verbindet den Cluster mit einem Zeugen. Richten Sie ihn vorher auf einem dritten Server ein (Startseite dieses Programms: \"Diesen Server als Zeugen einrichten\"). Im Cluster dürfen noch keine Dienste laufen.",
		                { { "host", "&Zeuge (DNS-Name):" }, { "password", "K&ennwort von \"hacluster\" dort:", "", Field::SECRET }, confirm("alone", "Der Zeuge ist unabhängig von den beiden Knoten.") }, v, checked)) return;
		act("Der Zeuge wird verbunden...", "witness-attach", with({ { "host", v["host"] }, { "password", v["password"] } }, { "independent" }));
	}

	// --- Fencing ---
	mmc3::Acts fenceActs() {
		return { { "IPMI-&Kennwort hinterlegen...", [this] { fenceSecret(); } }, { "Fencing-&Gerät hinzufügen...", [this] { addFence(); } }, { "Fencing &testen...", [this] { testFence(); }, !arr(c(), "fence_devices").empty() } };
	}
	std::vector<const json::value*> devices() const { std::vector<const json::value*> v; for (auto& r : arr(c(), "resources")) if (isFence(str(r, "id"))) v.push_back(&r); return v; }
	void fenceList() {
		w.table("Fencing", { { "Gerät", 180 }, { "Status", 100 }, { "Überwacht von", 160 }, { "Agent", 180 } }, "Fencing schaltet einen hängenden Knoten über seine Fernwartung (IPMI) ab, bevor ein anderer seine Dienste übernimmt.");
		for (auto* r : devices()) { const std::string s = state(*r); w.row({ str(*r, "id"), s, str(*r, "nodes"), str(*r, "agent") }, s == "Online" ? resico_m3_server_ok : s == "Fehler" ? resico_m3_server_error : resico_m3_server_down); }
		w.rowName = [this](int r) { return str(*devices()[r], "id"); };
	}
	void fenceSecret() {
		if (!optional("ipmi", "Fencing über IPMI")) return;
		mmc3::Values v;
		if (!mmc3::form(&w, "IPMI-Kennwort hinterlegen", "Das Kennwort steht danach in einer Datei, die nur root lesen kann. Hinterlegen Sie es unter demselben Gerätenamen auf JEDEM Knoten.", { { "id", "&Gerätename:", "fence-" }, { "password", "&Kennwort des BMC:", "", Field::SECRET } }, v)) return;
		if (act("Das Kennwort wird hinterlegt...", "fence-secret", worker::object(v))) mmc3::tell(&w, TITLE, "Das Kennwort ist auf diesem Knoten hinterlegt. Wiederholen Sie das auf den übrigen Knoten.");
	}
	void addFence() {
		std::vector<std::pair<std::string, std::string> > n;
		for (auto& x : arr(c(), "nodes")) n.push_back({ str(x, "name"), str(x, "name") });
		mmc3::Values v;
		if (!mmc3::form(&w, "Fencing-Gerät hinzufügen", "Jeder Knoten braucht ein eigenes Gerät. Im Cluster dürfen noch keine Dienste laufen.", { { "id", "&Gerätename:", "fence-" }, { "node", "Schaltet diesen &Knoten:", n.empty() ? "" : n[0].first, Field::CHOICE, n }, { "ip", "&IP-Adresse des BMC:" }, { "user", "&Benutzer des BMC:" }, confirm("map", "Der BMC gehört wirklich zu diesem Knoten und unterstützt IPMI 2.0 (LAN+, Cipher 17)."), confirm("all", "Das Kennwort ist auf allen Knoten hinterlegt.") }, v, checked)) return;
		act("Das Fencing-Gerät wird angelegt...", "fence-add", with({ { "id", v["id"] }, { "node", v["node"] }, { "ip", v["ip"] }, { "user", v["user"] } }, { "all_secrets_staged" }));
	}
	void testFence() {
		std::vector<std::pair<std::string, std::string> > n;
		for (auto& x : arr(c(), "nodes")) n.push_back({ str(x, "name"), str(x, "name") });
		mmc3::Values v;
		if (!mmc3::form(&w, "Fencing testen", "Der Test startet den gewählten Knoten hart neu. Wählen Sie einen ANDEREN Knoten als diesen, und beenden Sie vorher alle Dienste.", { { "node", "&Knoten:", n.empty() ? "" : n.back().first, Field::CHOICE, n } }, v)) return;
		if (!mmc3::typed(&w, "Fencing testen", "\"" + v["node"] + "\" wird jetzt sofort und ohne Herunterfahren neu gestartet.", v["node"])) return;
		act("Der Knoten wird neu gestartet...", "fence-test", obj({ { "node", json::value(v["node"]) }, { "confirm", json::value(v["node"]) } }));
	}

	// --- Clusterfähiges Aktualisieren ---
	json::object step() const { return obj({ { "node", json::value(rolling("node")) }, { "fencing_tested", true }, { "workloads_verified", true } }); }
	const json::value& self() const { static const json::value none; for (auto& n : arr(c(), "nodes")) if (str(n, "name") == rolling("node")) return n; return none; }
	bool ready() { mmc3::Values v; return mmc3::form(&w, "Clusterfähiges Aktualisieren", "", { confirm("backup", "Sicherung und Kapazität der übrigen Knoten sind geprüft."), confirm("other", "Dienste mit eigener Replikation (DHCP, DRBD, Datenbanken) sind in Ordnung."), confirm("one", "Kein anderer Knoten wird gerade gewartet."), confirm("fence", FENCE) }, v, checked); }
	mmc3::Acts updateActs() {
		const bool known = !rolling("node").empty(), held = yes(self(), "standby");
		return { { "1. Diesen Knoten &leeren...", [this] { if (ready()) act("Die Dienste wechseln auf andere Knoten...", "rolling-drain", step()); }, known && !held },
		         { "2. &Updates suchen...", [this] { if (act("Die Paketlisten werden aktualisiert...", "rolling-refresh", step())) preview(); }, held },
		         { "3. Knoten &neu starten...", [this] { if (mmc3::typed(&w, "Knoten neu starten", "Dieser Server startet neu. Die Verbindung zu ihm bricht dabei ab.", rolling("node"))) { json::object o = step(); o["confirm"] = rolling("node"); act("Der Neustart wird eingeleitet...", "rolling-reboot", o); } }, held },
		         { "4. Knoten wieder &aufnehmen...", [this] { rejoin(); }, held } };
	}
	void updatePage() {
		if (!detailed) { detailed = true; load(true); }
		const std::string n = rolling("node");
		w.page("Clusterfähiges Aktualisieren", "Aktualisiert die Knoten nacheinander, ohne dass die Dienste ausfallen.", resico_cl_32);
		FXVerticalFrame* s = w.section("Dieser Knoten");
		w.lines(s, { { "Name:", n }, { "Status:", nodeState(self()) }, { "Neustart nötig:", str(get(data, "rolling"), "reboot_required") } });
		s = w.section("Schritte");
		w.note(s, "Führen Sie die Schritte auf jedem Knoten einzeln aus. Beginnen Sie mit dem nächsten erst, wenn dieser wieder aufgenommen ist. Geht etwas schief, bleibt der Knoten angehalten; automatisch läuft nichts weiter.");
		for (auto& a : updateActs()) w.link(s, a);
	}
	void preview() {
		worker::Reply r = worker::call(&w, "Die Updates werden geprüft...", W, "rolling-plan", step(), TITLE);
		if (!r.ok) return;
		const json::value& p = get(r.v, "rolling");
		if (str(p, "plan").find("\nInst ") == std::string::npos) { mmc3::tell(&w, TITLE, "Für diesen Knoten gibt es keine Updates."); return; }
		if (!mmc3::report(&w, "Updates für " + rolling("node"), "Diese Pakete werden aktualisiert. Vorhandene Konfigurationsdateien bleiben erhalten.", str(p, "plan"), "&Installieren...")) return;
		if (!mmc3::typed(&w, "Updates installieren", "Bis alle Knoten aktualisiert sind, laufen verschiedene Paketversionen im Cluster. Probieren Sie das vorher in einem Testcluster.", rolling("node"))) return;
		json::object o = step();
		o["hash"] = str(p, "hash");
		o["confirm"] = rolling("node");
		o["compatibility_verified"] = true;
		act("Die Updates werden installiert. Unterbrechen Sie den Vorgang nicht...", "rolling-upgrade", o);
	}
	void rejoin() {
		mmc3::Values v;
		if (!mmc3::form(&w, "Knoten wieder aufnehmen", "", { confirm("health", "Dienste, Speicher und Replikation auf diesem Knoten arbeiten nach dem Update fehlerfrei.") }, v, checked)) return;
		json::object o = step();
		o["confirm"] = rolling("node");
		o["health_verified"] = true;
		act("Der Knoten wird wieder aufgenommen...", "rolling-rejoin", o);
	}

	// --- Clusterereignisse ---
	std::vector<std::vector<std::string> > log;
	void eventList() {
		w.table("Clusterereignisse", { { "Datum und Uhrzeit", 140 }, { "Quelle", 120 }, { "Meldung", 460 } }, "Warnungen und Fehler der Clusterdienste aus den letzten 24 Stunden.");
		std::string out, err;
		mmc3::work(&w, "Die Ereignisse werden gelesen...", [&] { remote::run({ "i2ksudo", "journalctl", "--no-pager", "-q", "-o", "short-iso", "--since", "-24h", "-p", "warning", "-n", "500", "-u", "pacemaker", "-u", "corosync", "-u", "pcsd", "-u", "corosync-qdevice" }, out, &err); });
		log.clear();
		std::istringstream in(out);
		for (std::string l; std::getline(in, l); ) {
			// 2026-12-30T12:00:00+01:00 rechner dienst[123]: Meldung
			std::istringstream p(l);
			std::string when, host, src, msg;
			if (!(p >> when >> host >> src)) continue;
			std::getline(p, msg);
			if (when.size() >= 19 && when[10] == 'T') when = when.substr(8, 2) + "." + when.substr(5, 2) + "." + when.substr(0, 4) + " " + when.substr(11, 8);
			log.insert(log.begin(), { when, src.substr(0, src.find_first_of("[:")), msg.empty() ? "" : msg.substr(1) });
		}
		for (auto& l : log) w.row(l, resico_m3_doc);
		w.rowName = [this](int r) { return log[r][1]; };
		w.rowFacts = [this](int r) { return mmc3::Facts{ { "Zeit:", log[r][0] }, { "Quelle:", log[r][1] }, { "Meldung:", log[r][2] } }; };
	}

	// ---------------------------------------------------------------
	// Netzwerklastenausgleich (Zusatz): Keepalived, unabhängig vom Cluster
	// ---------------------------------------------------------------
	mmc3::Acts balanceActs() {
		const bool have = yes(data, "vrrp_managed"), on = str(get(data, "services"), "keepalived") == "active";
		return { { "&Gemeinsame Adresse einrichten...", [this] { vrrp(); }, !have }, { "&Starten...", [this] { vrrpSwitch("start"); }, have && !on }, { "&Beenden...", [this] { vrrpSwitch("stop"); }, have && on } };
	}
	void balancePage() {
		w.page("Gemeinsame Adresse ohne Cluster (Zusatz)", "Zwei unabhängige Web- oder Proxyserver teilen sich mit Keepalived eine IP-Adresse. Ein Cluster ist dafür nicht nötig.", resico_cl_32);
		FXVerticalFrame* s = w.section("Keepalived auf diesem Server", balanceActs());
		w.lines(s, { { "Eingerichtet:", yes(data, "vrrp_managed") ? "Ja" : "Nein" }, { "Dienst:", serviceState(str(get(data, "services"), "keepalived")) } });
		w.note(s, "Nur für Dienste ohne eigene Daten. Dieselbe Adresse darf nie zugleich eine Clusteradresse sein.");
	}
	void vrrp() {
		if (!optional("vrrp", "Die gemeinsame Adresse")) return;
		mmc3::Values v;
		if (!mmc3::form(&w, "Gemeinsame Adresse einrichten", "Führen Sie das auf beiden Servern aus, mit vertauschten Adressen und verschiedener Priorität. Der Dienst startet noch nicht.",
		                { { "interface", "&Netzwerkschnittstelle:", "eth0" }, { "source", "&Eigene IP-Adresse:" }, { "peer", "IP-Adresse des &Partners:" }, { "vip", "&Gemeinsame Adresse mit Präfix (z.B. 192.168.1.50/24):" }, { "vrid", "G&ruppe (1-255, auf beiden gleich):", "51" }, { "priority", "&Priorität (1-254, höher gewinnt):", "100" }, { "service", "Überwachter &Dienst:", "haproxy", Field::CHOICE, SERVICES }, confirm("free", "Die Adresse ist frei, und der Dienst speichert keine eigenen Daten.") }, v, checked)) return;
		v.erase("ok_free");
		act("Keepalived wird eingerichtet...", "vrrp-create", with(v, { "stateless", "ip_verified" }));
	}
	void vrrpSwitch(const std::string& a) { if (mmc3::ask(&w, TITLE, a == "start" ? "Möchten Sie Keepalived starten? Dieser Server kann danach die gemeinsame Adresse übernehmen." : "Möchten Sie Keepalived beenden? Die gemeinsame Adresse wechselt dann zum Partner, falls er läuft.")) act("Der Dienst wird umgeschaltet...", "vrrp-" + a, obj({ { "confirm", true } })); }

public:
	explicit Cluster(mmc3::Window& win) : w(win) {
		root = w.add(0, TITLE, resico_cl_16, [this] { start(); }, [this] { return rootActs(); });
		balance = w.add(0, "Gemeinsame Adresse (Zusatz)", resico_m3_net, [this] { balancePage(); }, [this] { return balanceActs(); });
		w.mmc()->canConnect = true;
		w.reload = [this] { load(true); tree(); };
	}
};

int main(int argc, char* argv[]) {
	remote::start(argc, argv);
	FXApp app("CluAdmin", "Ice2KProj");
	ice2kui::Session ice2kSession(app);
	app.init(argc, argv);
	dialogTitle() = TITLE;
	mmc3::Window* w = new mmc3::Window(&app, TITLE, resico_cl_32, resico_cl_16, 1020, 660);
	w->about = "Failovercluster-Manager für ice2k\n\nVerwaltet Pacemaker und Corosync über PCS. Aufbau und Symbole nach dem Failovercluster-Manager aus Windows Server 2008 R2.";
	Cluster c(*w);
	app.create();
	return app.run();
}
