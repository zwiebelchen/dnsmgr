// tscore.h -- Sitzungen und Prozesse dieses Servers, ohne Oberfläche.
//
// Sitzungen kommen aus drei Quellen:
//   xrdp        X-Server unterhalb von xrdp-sesman; verbunden ist, wessen
//               Bildschirm-Socket ein xrdp-Prozess offen hält
//   weston-rail RemoteApp-Sitzungen (weston-rail-sessions --json)
//   logind      Konsole und SSH
// Alles hier arbeitet auf Text (test_tscore.cpp); gesammelt wird mit einem
// einzigen Aufruf als root, siehe COLLECT_SCRIPT.
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace ts {

struct Process {
	int pid = 0, ppid = 0;
	unsigned uid = 0;
	std::string user, name, args;
	std::string scope;       // logind-Sitzung aus der cgroup, z.B. "c3"
	std::string tty;         // "pts/0"
	long started = 0;        // Unixzeit
	int session = -1;        // Index in Snapshot::sessions, -1 = Systemprozess
};

enum Kind { CONSOLE, RDP, RAIL, SSH, LISTENER };
enum State { ACTIVE, DISCONNECTED, CONNECTED, LISTENING };

struct Session {
	Kind kind = RDP;
	State state = ACTIVE;
	int id = 0;
	std::string name, user, client, comment;
	long logon = 0;          // Unixzeit, 0 = unbekannt
	long idle = -1;          // Sekunden, -1 = unbekannt
	int leader = 0;          // Wurzel des Prozessbaums
	int program = 0;         // Startprogramm; endet es, ist der Benutzer abgemeldet
	int connection = 0;      // xrdp-Prozess der Verbindung
	int apps = -1;           // RAIL: offene Programme
	std::string logind, scope, tty;
	unsigned long long received = 0, sent = 0, packetsIn = 0, packetsOut = 0;
	double rtt = -1;         // Millisekunden

	std::string key() const { return std::to_string(kind) + ":" + std::to_string(leader ? leader : id); }
	bool real() const { return kind != LISTENER; }
	bool canDisconnect() const { return kind == RDP && connection > 0; }
	bool canMessage() const { return real() && !user.empty(); }
	bool canEnd() const { return real() && !user.empty(); }
};

const char* typeName(Kind k);
const char* stateName(State s);

struct Snapshot {
	std::vector<Session> sessions;
	std::vector<Process> processes;
	bool complete = false;   // false: ohne root, Verbindungen unbekannt
};

// Abschnitte, getrennt durch "@@name"
extern const char* const COLLECT_SCRIPT;

std::vector<Process> parseProcesses(const std::string& psText, long now);
Snapshot build(const std::string& collected, long now);

// Prozesse einer Sitzung (Nummer im Snapshot).
std::vector<int> sessionPids(const Snapshot& s, int session);

// Befehle, jeweils für einen Aufruf als root. Leer = nicht möglich.
typedef std::vector<std::string> Args;
Args disconnectCommand(const Session& s);
Args logoffCommand(const Session& s);
Args resetCommand(const Snapshot& snap, int session);
Args killCommand(int pid);
Args messageCommand(const Snapshot& snap, int session, const std::string& self, const std::string& title, const std::string& text);

std::string idleText(long seconds);   // "." wie bei quser, "5", "1:07", "2+03:15"
std::string dateText(long t);

} // namespace ts
