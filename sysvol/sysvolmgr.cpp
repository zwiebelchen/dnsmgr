// sysvolmgr.cpp -- "SYSVOL-Replikation" für ice2k
//
// In Windows repliziert FRS oder die DFS-Replikation den Ordner SYSVOL; zu sehen
// ist das in der DFS-Verwaltung unter "Domain System Volume". Hier holt jeder
// Domänencontroller SYSVOL über SSH vom PDC-Emulator (ctl.py).

#include <fx.h>
#include "../common/ui/german.h"
#include "res/foxres.h"
#include "../common/mmc3/worker.h"
#include "../common/remote/connect.h"
#include "../common/ui/wizard08.h"

using namespace ice2kui;
using mmc3::Field;
using worker::str;
using worker::arr;
using worker::get;
using worker::yes;
namespace json = boost::json;

static const char TITLE[] = "SYSVOL-Replikation";
static const worker::Where W = { "sysvol", "worker.py", "ice2k-sysvol", true, "-I", "result" };

class Sysvol {
	mmc3::Window& w;
	json::value data, plan;               // Status; zuletzt gefundene Änderungen
	int members, pending;

	worker::Reply ask(const std::string& busy, const std::string& action, const json::object& d = {}) { return worker::call(&w, busy, W, action, d, TITLE); }
	void read() {
		worker::Reply r = ask("Der Status wird gelesen...", "status");
		data = r.v;
		w.status(!r.ok ? "Status unbekannt" : str(get(data, "dc"), "local") + (isPdc() ? ", PDC-Emulator" : ", PDC-Emulator ist " + str(get(data, "dc"), "pdc")));
	}
	bool act(const std::string& busy, const std::string& action, const json::object& d = {}) {
		worker::Reply r = ask(busy, action, d);
		if (action != "preview") plan = nullptr;
		read();
		w.show();
		return r.ok;
	}
	bool isPdc() const { const json::value& d = get(data, "dc"); return d.is_object() && str(d, "local") == str(d, "pdc"); }
	bool known() const { return get(data, "dc").is_object(); }
	bool source() const { return yes(data, "source_enabled"); }
	bool receives() const { return get(data, "config").is_object(); }
	static std::string when(const std::string& t) {
		// 2026-12-30T14:27:05+00:00 in Ortszeit
		struct tm b = {};
		if (!strptime(t.c_str(), "%Y-%m-%dT%H:%M:%S", &b)) return t;
		const time_t u = timegm(&b);
		char o[32];
		strftime(o, sizeof o, "%d.%m.%Y %H:%M", localtime(&u));
		return o;
	}

	// ---------------------------------------------------------------
	void overview() {
		w.page(TITLE, "Hält Gruppenrichtlinien und Anmeldeskripts auf allen Domänencontrollern gleich. Quelle ist immer der PDC-Emulator; ändern Sie Gruppenrichtlinien nur dort.", resico_sy_32);
		if (!known()) {
			w.note(w.section("Dieser Server"), str(data, "dc_error").empty() ? "Der Status ist nicht bekannt." : str(data, "dc_error"), true);
			return;
		}
		const json::value &d = get(data, "dc"), &last = get(data, "last"), &cfg = get(data, "config");
		FXVerticalFrame* s = w.section("Dieser Server", acts());
		const std::string st = str(last, "state");
		if (isPdc()) w.lines(s, { { "Domänencontroller:", str(d, "local") }, { "Aufgabe:", "Quelle (PDC-Emulator)" }, { "Status:", source() ? "Freigegeben" : "Nicht freigegeben" }, { "Mitglieder:", std::to_string(arr(data, "partners").size()) } });
		else w.lines(s, { { "Domänencontroller:", str(d, "local") }, { "Aufgabe:", "Empfänger" }, { "Quelle:", receives() ? str(cfg, "host") : "Nicht eingerichtet" }, { "Zeitplan:", !yes(data, "timer") ? "Ausgeschaltet" : yes(data, "timer_running") ? "Alle 5 Minuten" : "Eingeschaltet, läuft aber nicht" },
		                  { "Letzter Abgleich:", last.is_object() ? when(str(last, "time")) + (st == "ok" ? "" : " (nicht erfolgreich)") : "Noch keiner" } });
		if (!get(data, "pending").is_null()) w.note(s, "Eine Übernahme wurde unterbrochen. Wählen Sie \"Unterbrochene Übernahme wiederherstellen\".", true);
		if (!isPdc() && source()) w.note(s, "Dieser Server ist noch als Quelle freigegeben, aber nicht mehr PDC-Emulator. Sperren Sie die Quelle.", true);
		if (last.is_object() && !isPdc()) w.note(s, str(last, "message"), st == "blocked" || st == "error");
		s = w.section("Einrichtung");
		w.note(s, isPdc() ? "1. Hier: Quelle freigeben\n2. Auf dem anderen Domänencontroller: Quelle angeben, dessen Schlüssel kopieren\n3. Hier: Mitglied mit diesem Schlüssel hinzufügen\n4. Dort: Änderungen suchen und übernehmen, dann den Zeitplan einschalten"
		                  : "1. Auf dem PDC-Emulator: Quelle freigeben\n2. Hier: Quelle angeben, danach den Schlüssel dieses Servers kopieren\n3. Auf dem PDC-Emulator: Mitglied mit diesem Schlüssel hinzufügen\n4. Hier: Änderungen suchen und übernehmen, dann den Zeitplan einschalten");
	}
	mmc3::Acts acts() {
		mmc3::Acts a;
		if (!known()) return a;
		const bool broken = !get(data, "pending").is_null();
		if (isPdc() || source()) {
			a.push_back({ "Quelle &freigeben...", [this] { if (mmc3::ask(&w, TITLE, "Möchten Sie SYSVOL dieses Servers freigeben? Nur Mitglieder mit eingetragenem Schlüssel können es lesen.")) act("Die Quelle wird freigegeben...", "source-enable"); }, isPdc() && !source() });
			a.push_back({ "Quelle &sperren...", [this] { if (mmc3::ask(&w, TITLE, "Möchten Sie die Quelle sperren? Die Mitglieder bleiben eingetragen, erhalten aber keine Änderungen mehr.")) act("Die Quelle wird gesperrt...", "source-disable"); }, source() });
			a.push_back({ "&Hostschlüssel dieses Servers...", [this] { key("host_key", "Hostschlüssel", "Diesen Schlüssel geben Sie auf dem Empfänger bei \"Quelle angeben\" ein. Übertragen Sie ihn auf einem vertrauenswürdigen Weg."); }, true });
		}
		if (!isPdc()) {
			a.push_back({ "&Quelle angeben...", [this] { configure(); } });
			a.push_back({ "Schlüssel &dieses Servers...", [this] { key("public_key", "Schlüssel dieses Servers", "Diesen Schlüssel tragen Sie auf dem PDC-Emulator bei \"Mitglied hinzufügen\" ein."); }, receives() });
			a.push_back({ "Nach &Änderungen suchen...", [this] { preview(); }, receives() && !broken });
			a.push_back({ "&Zeitplan einschalten...", [this] { if (mmc3::ask(&w, TITLE, "Möchten Sie den Zeitplan einschalten? Dieser Server holt dann alle fünf Minuten neue und geänderte Dateien. Löschungen müssen Sie weiterhin selbst bestätigen.")) act("Der Zeitplan wird eingeschaltet...", "enable"); }, receives() && !yes(data, "timer") && get(data, "baseline").is_object() });
			a.push_back({ "Zeitplan a&usschalten", [this] { act("Der Zeitplan wird ausgeschaltet...", "disable"); }, yes(data, "timer") });
		}
		if (broken) a.push_back({ "&Unterbrochene Übernahme wiederherstellen...", [this] { if (mmc3::ask(&w, TITLE, "Möchten Sie den Stand vor der Unterbrechung wiederherstellen? Der Zeitplan wird ausgeschaltet. Wurde inzwischen etwas geändert, passiert nichts.")) act("Der alte Stand wird wiederhergestellt...", "recover"); } });
		return a;
	}
	void key(const char* k, const std::string& title, const std::string& intro) {
		if (str(data, k).empty()) { mmc3::fail(&w, TITLE, "Dieser Server hat noch keinen passenden Schlüssel (/etc/ssh/ssh_host_ed25519_key)."); return; }
		mmc3::report(&w, title, intro, str(data, k));
	}
	void configure() {
		mmc3::Values v;
		const json::value& c = get(data, "config");
		if (!mmc3::form(&w, "Quelle angeben", "Prüfen Sie den Hostschlüssel, bevor Sie ihn eintragen: Er muss vom PDC-Emulator selbst stammen, nicht aus dem Netz. Eine Änderung schaltet den Zeitplan aus.",
		                { { "host", "&PDC-Emulator:", str(c, "host").empty() ? str(get(data, "dc"), "pdc") : str(c, "host") }, { "key", "&Hostschlüssel (ssh-ed25519 ...):", str(c, "key") } }, v)) return;
		if (act("Die Quelle wird gespeichert...", "configure", worker::object(v))) key("public_key", "Schlüssel dieses Servers", "Die Quelle ist eingetragen. Fügen Sie diesen Server jetzt auf dem PDC-Emulator als Mitglied hinzu, mit diesem Schlüssel:");
	}

	// ---------------------------------------------------------------
	void memberList() {
		w.table("Mitgliedschaften", { { "Domänencontroller", 300 }, { "Aufgabe", 160 } }, isPdc() ? "Diese Domänencontroller dürfen SYSVOL von hier holen." : "Mitglieder verwalten Sie auf dem PDC-Emulator.");
		if (isPdc()) for (auto& p : arr(data, "partners")) w.row({ str(p), "Empfänger" }, resico_m3_server);
		w.rowName = [this](int r) { return str(arr(data, "partners")[r]); };
		w.rowActs = [this](int r) -> mmc3::Acts {
			const std::string p = str(arr(data, "partners")[r]);
			return { { "&Löschen", [this, p] { if (mmc3::ask(&w, TITLE, "Möchten Sie \"" + p + "\" entfernen? Der Server kann SYSVOL dann nicht mehr von hier holen; seine vorhandenen Dateien bleiben.")) act("Das Mitglied wird entfernt...", "revoke", { { "label", p } }); } } };
		};
	}
	mmc3::Acts memberActs() {
		return { { "&Mitglied hinzufügen...", [this] {
			mmc3::Values v;
			if (mmc3::form(&w, "Mitglied hinzufügen", "Den Schlüssel zeigt die SYSVOL-Replikation auf dem anderen Domänencontroller unter \"Schlüssel dieses Servers\". Er erlaubt nur das Lesen von SYSVOL.", { { "label", "&Name, z.B. dc2:" }, { "key", "&Schlüssel (ssh-ed25519 ...):" } }, v))
				act("Das Mitglied wird hinzugefügt...", "authorize", worker::object(v));
		}, isPdc() && source() } };
	}

	// ---------------------------------------------------------------
	void preview() {
		worker::Reply r = ask("SYSVOL wird mit der Quelle verglichen...", "preview");
		plan = r.v;
		read();
		if (r.ok) w.choose(pending);
		w.show();
	}
	void changes() {
		const json::value& c = get(plan, "changes");
		size_t n = 0;
		for (const char* k : { "added", "modified", "deleted" }) n += arr(c, k).size();
		w.table("Ausstehende Änderungen", { { "Änderung", 80 }, { "Datei", 470 } },
		        plan.is_null() ? "Noch nicht gesucht." : !n ? "SYSVOL ist auf dem Stand der Quelle." : yes(plan, "initial") ? "Erste Übernahme von " + str(plan, "source") + ": SYSVOL dieses Servers wird vollständig ersetzt. Der bisherige Stand bleibt als Sicherung erhalten." : "Änderungen auf " + str(plan, "source") + " seit der letzten Übernahme.");
		for (auto& k : std::vector<std::pair<const char*, const char*> >{ { "added", "Neu" }, { "modified", "Geändert" }, { "deleted", "Gelöscht" } })
			for (auto& x : arr(c, k.first)) w.row({ k.second, str(x) }, strcmp(k.first, "deleted") ? resico_m3_doc : resico_m3_uncheck);
	}
	mmc3::Acts changeActs() {
		const bool can = known() && !isPdc() && receives() && get(data, "pending").is_null();
		return { { "Nach &Änderungen suchen...", [this] { preview(); }, can }, { "Änderungen ü&bernehmen...", [this] {
			if (mmc3::ask(&w, TITLE, "Möchten Sie die angezeigten Änderungen übernehmen?\n\nDer bisherige Stand bleibt als Sicherung erhalten. Bestehende Verbindungen zu SYSVOL müssen sich danach neu verbinden.") && act("Die Änderungen werden übernommen...", "apply", { { "approval", get(plan, "approval") } }))
				mmc3::tell(&w, TITLE, "SYSVOL ist jetzt auf dem Stand der Quelle.");
		}, can && !plan.is_null() } };
	}

public:
	explicit Sysvol(mmc3::Window& win) : w(win) {
		const int root = w.add(0, TITLE, resico_sy_16, [this] { overview(); }, [this] { return acts(); });
		members = w.add(root, "Mitgliedschaften", resico_m3_folder_server, [this] { memberList(); }, [this] { return memberActs(); });
		pending = w.add(root, "Ausstehende Änderungen", resico_m3_folder_list, [this] { changes(); }, [this] { return changeActs(); });
		w.mmc()->canConnect = true;
		w.reload = [this] { read(); };
	}
};

int main(int argc, char* argv[]) {
	remote::start(argc, argv);
	FXApp app("Sysvolmgr", "Ice2KProj");
	ice2kui::Session ice2kSession(app);
	app.init(argc, argv);
	dialogTitle() = TITLE;
	mmc3::Window* w = new mmc3::Window(&app, TITLE, resico_sy_32, resico_sy_16, 1040, 600);
	w->about = "SYSVOL-Replikation für ice2k\n\nGleicht SYSVOL vom PDC-Emulator auf weitere Domänencontroller ab.";
	Sysvol s(*w);
	app.create();
	return app.run();
}
