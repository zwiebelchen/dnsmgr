// backupcore.h -- Sicherung: Medien, Aufträge, Auswahl und Zustand
//
// Ohne FOX. Die Arbeit auf dem Server macht ice2k-backup.py; es steckt über
// agent.h (Makefile) im Programm und legt sich beim ersten Auftrag dort ab.
// Das Format der Einstellungen steht dort bei "Einstellungen".
#pragma once

#include <cstdint>
#include <ctime>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace backup {

typedef std::vector<std::string> Args;

struct Medium {
	std::string id, type, location, user, name;
	bool net = false;
	std::string typeText() const;
};

struct Job {
	std::string id, name, medium;
	std::vector<std::string> items;                     // Pfade, "@system", "@mail", "-/ausnahme"
	int days = 0, hour = 21, minute = 0;                // days: Bit 0 = Montag, 0 = nur von Hand
	int daily = 7, weekly = 4, monthly = 6;             // alle 0: alles aufbewahren
	bool shadow = true, verify = false;
	std::string asr;                                    // Ordner für das Startabbild; leer: kein ASR
	std::string line() const;
	std::string schedule() const;                       // "Mo, Di 21:00"
	std::string keepText() const;
	bool on(int weekday) const { return days >> weekday & 1; }     // 0 = Montag
	time_t next(time_t now) const;                      // 0 = nie
};
std::string itemsText(const std::vector<std::string>& items);
std::string newId();

struct Result {                                         // letzter Lauf eines Auftrags
	time_t start = 0, end = 0, good = 0;
	std::string result, report, error;                  // ok, warn, fail, stop
	uint64_t files = 0, bytes = 0, added = 0;
	std::string text() const;
};

struct State {
	std::map<std::string, std::string> options;
	std::vector<Medium> media;
	std::vector<Job> jobs;
	std::map<std::string, Result> last;                 // je Auftrag, "einmalig" für Sofortsicherungen
	std::vector<std::string> reports;
	bool restic = false, rear = false, dc = false, mail = false, busy = false, overwrite = false;
	std::string host;
	const Medium* medium(const std::string& id) const;
	std::string format() const;                         // für "apply"
};
State parseState(const std::string& out);

struct Entry { bool dir = false; std::string name; uint64_t size = 0; time_t time = 0; };
std::vector<Entry> parseEntries(const std::string& out);

struct Snapshot { std::string id, host, name; time_t time = 0; bool asr = false; int64_t size = -1; std::vector<std::string> paths; };
std::vector<Snapshot> parseSnapshots(const std::string& out);

struct Status {
	std::string what, name, phase, current, result, report;
	int percent = 0, errors = 0;
	uint64_t files = 0, totalFiles = 0, bytes = 0, totalBytes = 0;
	time_t started = 0, finished = 0;
};
Status parseStatus(const std::string& out);

// Auswahl mit Kontrollkästchen: Ein Haken gilt für alles darunter, bis ein
// Eintrag tiefer etwas anderes sagt.
class Selection {
	std::map<std::string, bool> marks;
	bool inherited(const std::string& path) const;
public:
	enum Check { OFF, ON, PARTIAL };
	Check state(const std::string& path) const;
	void set(const std::string& path, bool on);
	void toggle(const std::string& path) { set(path, state(path) != ON); }
	void clear() { marks.clear(); }
	bool empty() const;
	std::vector<std::string> items() const;             // wie in Job::items
	std::vector<std::string> included() const;          // nur die gewählten Pfade
	bool hasExceptions() const;
	void load(const std::vector<std::string>& items);
};
std::string joinPath(const std::string& dir, const std::string& name);

std::string sizeText(uint64_t bytes);
std::string badName(const std::string& s);              // Fehlertext oder leer

typedef std::function<int(const Args&, const std::string& input, std::string& out, std::string& err)> Runner;
bool agent(const Runner& run, const Args& args, const std::string& input, std::string& out, std::string& error);

} // namespace backup
