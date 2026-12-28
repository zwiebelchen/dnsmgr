// fsrmcore.h -- Ressourcen-Manager für Dateiserver: Einstellungen und Zustand
//
// Ohne FOX. Die Arbeit auf dem Server macht ice2k-fsrm.py; es steckt über
// agent.h (Makefile) im Programm und wird beim Speichern dort abgelegt.
//
// /etc/ice2k/fsrm.conf, eine Zeile je Eintrag, Felder durch Tabulator getrennt:
//   O  Option (mail, from, server)  Wert
//   G  Dateigruppe  Muster/Muster
//   T  Kontingentvorlage  Bytes  hart(0|1)  Schwellen "85:log+mail,100:log"
//   Q  Ordner  Bytes  hart  Schwellen  Vorlage
//   A  Ordner  Vorlage                       (automatisch für Unterordner)
//   S  Dateiprüfungsvorlage  aktiv(0|1)  Gruppe/Gruppe  Meldung
//   F  Ordner  aktiv  Gruppe/Gruppe  Meldung  Vorlage
//   R  Auftrag  Ordner|Ordner  Berichte  Tage(Bit 0 = Montag)  Std  Min
//      GroßAbMB  AltTage  NeuTage  Gruppe/Gruppe  E-Mail(0|1)
#pragma once

#include <cstdint>
#include <ctime>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace fsrm {

struct Notify {
	bool log = true, mail = false;
	std::string str() const;                            // "log+mail"
	static Notify parse(const std::string& s);
	bool operator==(const Notify& o) const { return log == o.log && mail == o.mail; }
};
struct Mark { int percent = 85; Notify how; bool operator==(const Mark& o) const { return percent == o.percent && how == o.how; } };

struct Limit {                                          // was Vorlage und Kontingent teilen
	uint64_t bytes = 100ull << 20;
	bool hard = true;
	std::vector<Mark> marks;
	bool operator==(const Limit& o) const { return bytes == o.bytes && hard == o.hard && marks == o.marks; }
};
struct QuotaTemplate { std::string name; Limit limit; };
struct Quota { std::string path; Limit limit; std::string from; };
struct AutoQuota { std::string path, from; };

struct Group { std::string name; std::vector<std::string> patterns; };
struct Rule {                                           // Dateiprüfung
	bool active = true;
	std::vector<std::string> groups;
	Notify how;
	bool operator==(const Rule& o) const { return active == o.active && groups == o.groups && how == o.how; }
};
struct ScreenTemplate { std::string name; Rule rule; };
struct Screen { std::string path; Rule rule; std::string from; };

struct Report {
	std::string name;
	std::vector<std::string> paths, kinds;
	int days = 0, hour = 3, minute = 0;                 // days 0: nur von Hand
	int bigMb = 100, oldDays = 365, recentDays = 7;
	std::vector<std::string> groups;                    // leer = alle
	bool mail = false;
	std::string schedule() const;
};
struct ReportKind { const char* key; const char* name; };
extern const ReportKind REPORT_KINDS[8];

struct Config {
	std::map<std::string, std::string> options;
	std::vector<Group> groups;
	std::vector<QuotaTemplate> quotaTemplates;
	std::vector<Quota> quotas;
	std::vector<AutoQuota> autos;
	std::vector<ScreenTemplate> screenTemplates;
	std::vector<Screen> screens;
	std::vector<Report> reports;

	static Config defaults();                           // Vorlagen und Gruppen wie im Original
	std::string format() const;
	std::string check() const;                          // Fehlertext oder leer
	std::vector<std::string> patterns(const std::vector<std::string>& groups) const;
};

struct Usage { std::string path; uint64_t limit = 0; int64_t used = -1; bool hard = false; uint64_t peak = 0; time_t peakTime = 0; std::string autoBase, note; };
struct Share { std::string name, path; };
struct LastReport { std::string name; time_t time = 0; std::string file; };
struct State {
	bool configured = false;
	Config conf;
	std::vector<Usage> usage;
	std::vector<Share> shares;
	std::vector<LastReport> reports;
};
State parseState(const std::string& out);

std::string sizeText(uint64_t bytes);                   // "1,50 GB"
std::string badText(const std::string& s, const char* forbidden = "/|");   // Name prüfen
std::string badPath(const std::string& s);
bool below(const std::string& path, const std::string& top);

// ---- Server ----
typedef std::vector<std::string> Args;
typedef std::function<int(const Args&, const std::string& input, std::string& out, std::string& err)> Runner;
bool agent(const Runner& run, const Args& args, const std::string& input, std::string& out, std::string& error);

} // namespace fsrm
