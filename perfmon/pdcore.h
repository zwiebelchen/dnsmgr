// pdcore.h -- Leistungsdaten ohne Oberfläche: Indikatoren aus /proc und
// /sys, Protokolldateien (PDH-CSV/TSV) und die Einstellungen der
// Protokolle und Warnungen. Benutzt von perfmon und vom Dienst perflogd.
//
// Ein Indikator heißt wie im Original "\\COMPUTER\Objekt(Instanz)\Name";
// die Namen sind die des deutschen Windows 2000.
#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>

namespace pd {

// ---- Messwerte ----------------------------------------------------------
// Aus zwei Aufnahmen wird ein Wert: GAUGE = n, sonst die Differenz von n
// geteilt durch die Differenz von d (RATE: d sind Sekunden).
enum Type { GAUGE, RATE, PERCENT, RATIO };
struct Raw { Type type = GAUGE; double n = 0, d = 0; };
typedef std::map<std::string, Raw> Snapshot;          // Schlüssel: Pfad ohne Computer

struct Path {
	std::string computer, object, instance, counter;
	std::string key() const { return "\\" + object + (instance.empty() ? "" : "(" + instance + ")") + "\\" + counter; }
	std::string text() const { return (computer.empty() ? "" : "\\\\" + computer) + key(); }
	static bool parse(const std::string& text, Path& p);
};

struct CounterDef {
	const char* object;
	const char* name;
	double scale;             // Vorgabe für "Faktor"
	const char* help;         // "Erklärung"
};
const std::vector<CounterDef>& catalog();
std::vector<std::string> objects();
const CounterDef* find(const std::string& object, const std::string& name);
const char* defaultCounter(const std::string& object);

// Liest nur die genannten Objekte ("Prozess" ist teuer). root: für Tests.
Snapshot sample(const std::set<std::string>& objects, const std::string& root = "");
std::vector<std::string> instances(const std::string& object);   // leer = Objekt ohne Instanzen
bool compute(const Snapshot& before, const Snapshot& now, const std::string& key, double& value);

std::string computerName();
double wallClock();                                   // Unixzeit mit Bruchteilen

// ---- Protokolldateien -----------------------------------------------------
std::string logHeader(const std::vector<std::string>& paths, char sep);
std::string logRow(double when, const std::vector<double>& values, char sep);   // NaN = kein Wert
struct LogData {
	std::vector<std::string> paths;
	std::vector<double> times;
	std::vector<std::vector<double> > rows;            // je Zeile alle Indikatoren
};
bool parseLog(const std::string& text, LogData& out, std::string& err);

// ---- Einstellungen der Protokolle und Warnungen ---------------------------
struct LogCounter { std::string path; bool over = true; double limit = 0; };
struct Config {
	enum Start { START_MANUAL, START_AT };
	enum Stop { STOP_MANUAL, STOP_AFTER, STOP_AT, STOP_FULL };
	std::string id;                    // Dateiname, zugleich Name der systemd-Instanz
	std::string name, comment;
	bool alert = false;
	std::vector<LogCounter> counters;
	long interval = 15;                // Sekunden
	// Datei
	std::string folder = "/var/log/PerfLogs", base;
	bool suffix = true;
	std::string suffixFormat = "nnnnnn";
	long serial = 1;
	bool tsv = false;
	long maxKB = 0;                    // 0 = unbegrenzt
	// Zeitplan
	Start start = START_AT;
	long startAt = 0;
	Stop stop = STOP_MANUAL;
	long stopAt = 0, stopAfter = 86400;
	bool restart = false;
	std::string stopCommand;
	// Vorgang (Warnungen)
	bool toEventLog = true, startLog = false, runProgram = false;
	std::string startLogId, program, userText;
};
std::string serialize(const Config& c);
bool parseConfig(const std::string& text, Config& c);
std::string makeId(const std::string& name);          // "Meine Übersicht" -> "Meine_xc3_x9cbersicht"
std::string fileName(const Config& c, long serial, double when);   // voller Pfad
// "" oder die Meldung des Originals
std::string validate(const Config& c, long now);
bool alertFires(const LogCounter& c, double value);

} // namespace pd
