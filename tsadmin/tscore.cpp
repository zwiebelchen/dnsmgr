// tscore.cpp -- siehe tscore.h
#include "tscore.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <set>
#include <sstream>

namespace ts {

const char* typeName(Kind k) {
	switch (k) {
	case CONSOLE: return "Console";
	case RAIL: return "RemoteApp (RAIL)";
	case SSH: return "SSH";
	default: return "Microsoft RDP";
	}
}

const char* stateName(State s) {
	switch (s) {
	case ACTIVE: return "Aktiv";
	case DISCONNECTED: return "Getrennt";
	case CONNECTED: return "Verbunden";
	default: return "Abhören";
	}
}

// ps liefert die cgroup nur mit eigener Spalte; der Name des Programms kann
// Leerzeichen enthalten, deshalb stehen "comm" und "args" zuletzt.
const char* const COLLECT_SCRIPT =
	"export LC_ALL=C\n"
	"echo @@ps; ps -eo pid=,ppid=,uid=,user:64=,etimes=,tty=,cgroup:512=,args=\n"
	"echo @@names; ps -eo pid=,comm=\n"
	"echo @@unix; ss -xpnH 2>/dev/null\n"
	"echo @@tcp; ss -tinpHO state established 2>/dev/null\n"
	"echo @@listen; ss -tlnpH 2>/dev/null\n"
	"echo @@logind; for i in $(loginctl list-sessions --no-legend 2>/dev/null | awk '{print $1}'); do"
	" loginctl show-session \"$i\" -p Id -p Name -p Timestamp -p TTY -p Remote -p RemoteHost -p Service -p Leader -p Type -p Class -p State -p Seat -p Display; echo; done\n"
	"echo @@rail; command -v weston-rail-sessions >/dev/null && weston-rail-sessions --json 2>/dev/null\n"
	"echo @@end\n";

static std::vector<std::string> lines(const std::string& t) {
	std::vector<std::string> v;
	std::istringstream in(t);
	for (std::string l; std::getline(in, l); ) v.push_back(l);
	return v;
}

static std::vector<std::string> words(const std::string& l) {
	std::vector<std::string> v;
	std::istringstream in(l);
	for (std::string w; in >> w; ) v.push_back(w);
	return v;
}

static std::string base(const std::string& path) {
	size_t p = path.rfind('/');
	return p == std::string::npos ? path : path.substr(p + 1);
}

std::vector<Process> parseProcesses(const std::string& text, long now) {
	std::vector<Process> v;
	for (auto& l : lines(text)) {
		std::istringstream in(l);
		Process p;
		long age;
		std::string cgroup;
		if (!(in >> p.pid >> p.ppid >> p.uid >> p.user >> age >> p.tty >> cgroup)) continue;
		std::getline(in, p.args);
		size_t a = p.args.find_first_not_of(' ');
		p.args = a == std::string::npos ? "" : p.args.substr(a);
		if (p.args.find("<defunct>") != std::string::npos) continue;   // beendet, nur noch nicht abgeholt
		if (p.tty == "?") p.tty.clear();
		p.started = now - age;
		// ".../session-c3.scope"
		size_t s = cgroup.rfind("session-"), e = cgroup.find(".scope", s == std::string::npos ? 0 : s);
		if (s != std::string::npos && e != std::string::npos) p.scope = cgroup.substr(s + 8, e - s - 8);
		p.name = base(p.args.substr(0, p.args.find(' ')));
		v.push_back(p);
	}
	return v;
}

static int pidIn(const std::string& users) {
	size_t p = users.find("pid=");
	return p == std::string::npos ? 0 : atoi(users.c_str() + p + 4);
}

static unsigned long long counter(const std::string& line, const std::string& name) {
	size_t p = line.find(" " + name + ":");
	return p == std::string::npos ? 0 : strtoull(line.c_str() + p + name.size() + 2, NULL, 10);
}

// "[::ffff:10.0.0.5]:51234" -> "10.0.0.5"
static std::string host(std::string a) {
	a = a.substr(0, a.rfind(':'));
	if (!a.empty() && a[0] == '[') a = a.substr(1, a.size() - 2);
	if (a.compare(0, 7, "::ffff:") == 0) a = a.substr(7);
	return a;
}

// Wert aus einem JSON-Objekt ohne Verschachtelung.
static std::string jsonValue(const std::string& o, const std::string& key) {
	size_t p = o.find("\"" + key + "\"");
	if (p == std::string::npos || (p = o.find(':', p)) == std::string::npos) return "";
	p = o.find_first_not_of(" \t", p + 1);
	if (p == std::string::npos) return "";
	if (o[p] == '"') return o.substr(p + 1, o.find('"', p + 1) - p - 1);
	return o.substr(p, o.find_first_of(",}", p) - p);
}

static long parseTimestamp(const std::string& t) {   // "Sun 2026-12-27 21:18:42 CET"
	size_t p = t.find(' ');
	tm b;
	memset(&b, 0, sizeof(b));
	if (p == std::string::npos || !strptime(t.c_str() + p + 1, "%Y-%m-%d %H:%M:%S", &b)) return 0;
	b.tm_isdst = -1;
	return (long)mktime(&b);
}

Snapshot build(const std::string& collected, long now) {
	std::map<std::string, std::string> part;
	std::string current;
	for (auto& l : lines(collected)) {
		if (l.compare(0, 2, "@@") == 0) { current = l.substr(2); part[current]; continue; }
		part[current] += l + "\n";
	}
	Snapshot snap;
	snap.processes = parseProcesses(part["ps"], now);
	std::map<int, size_t> byPid;
	for (size_t i = 0; i < snap.processes.size(); i++) byPid[snap.processes[i].pid] = i;
	for (auto& l : lines(part["names"])) {
		std::istringstream in(l);
		int pid;
		std::string name;
		if (!(in >> pid) || !std::getline(in >> std::ws, name)) continue;
		auto it = byPid.find(pid);
		if (it != byPid.end()) snap.processes[it->second].name = name;
	}
	auto proc = [&](int pid) -> Process* { auto it = byPid.find(pid); return it == byPid.end() ? NULL : &snap.processes[it->second]; };
	auto sesman = [](const Process& p) { return p.name == "xrdp-sesman" || p.name == "xrdp-sesexec"; };

	// Wer hält den Bildschirm-Socket von Anzeige N? Der Server nennt den
	// Pfad, der Client nur die Inode der Gegenseite.
	std::map<std::string, int> pidByInode;
	std::map<int, std::string> peerOfDisplay;
	for (auto& l : lines(part["unix"])) {
		auto w = words(l);
		if (w.size() < 9 || w[1] != "ESTAB") continue;
		pidByInode[w[5]] = pidIn(w[8]);
		const std::string f = base(w[4]);
		if (f.compare(0, 13, "xrdp_display_") == 0) peerOfDisplay[atoi(f.c_str() + 13)] = w[7];
	}
	std::map<int, std::vector<std::string> > tcpByPid;
	for (auto& l : lines(part["tcp"])) {
		auto w = words(l);
		// "0 0 lokal entfernt users:(...)"; ältere Ausgaben nennen den Zustand
		const size_t o = !w.empty() && w[0] == "ESTAB" ? 1 : 0;
		if (w.size() < o + 5) continue;
		const int pid = pidIn(l);
		if (pid) tcpByPid[pid].push_back(w[o + 3] + " " + l);
	}
	auto fillTcp = [&](Session& s, int pid) {
		auto it = tcpByPid.find(pid);
		if (it == tcpByPid.end()) return;
		// Hat ein Prozess mehrere, zählt die mit dem meisten Verkehr.
		const std::string* best = NULL;
		for (auto& l : it->second) if (!best || counter(l, "bytes_sent") > counter(*best, "bytes_sent")) best = &l;
		s.client = host(best->substr(0, best->find(' ')));
		s.sent = counter(*best, "bytes_sent");
		s.received = counter(*best, "bytes_received");
		s.packetsOut = counter(*best, "segs_out");
		s.packetsIn = counter(*best, "segs_in");
		size_t r = best->find(" rtt:");
		if (r != std::string::npos) s.rtt = atof(best->c_str() + r + 5);
		// Zuletzt vom Client empfangen = letzte Eingabe.
		if (best->find(" lastrcv:") != std::string::npos) s.idle = (long)(counter(*best, "lastrcv") / 1000);
		else s.idle = 0;
	};

	// ---- xrdp ----
	std::set<int> rdpLeaders;
	std::set<std::string> scopes;
	for (size_t i = 0; i < snap.processes.size(); i++) {
		const Process x = snap.processes[i];
		if (x.name != "Xorg" && x.name != "Xvnc" && x.name != "Xtigervnc" && x.name != "X11rdp") continue;
		int leader = 0;
		for (Process* p = proc(x.ppid); p && !leader; p = proc(p->ppid)) if (sesman(*p)) leader = p->pid;
		size_t c = x.args.find(" :");
		if (!leader || c == std::string::npos) continue;
		Session s;
		s.kind = RDP;
		s.id = atoi(x.args.c_str() + c + 2);
		s.user = x.user;
		s.leader = leader;
		s.logon = x.started;
		s.scope = !x.scope.empty() ? x.scope : proc(leader)->scope;
		for (auto& p : snap.processes)
			if (p.ppid == leader && p.pid != x.pid && p.name.compare(0, 4, "xrdp") != 0 && (!s.program || p.pid < s.program)) s.program = p.pid;
		auto peer = peerOfDisplay.find(s.id);
		if (peer != peerOfDisplay.end()) s.connection = pidByInode.count(peer->second) ? pidByInode[peer->second] : 0;
		s.state = peer != peerOfDisplay.end() || x.name != "Xorg" ? ACTIVE : DISCONNECTED;
		if (s.connection) fillTcp(s, s.connection);
		if (s.state == ACTIVE) s.name = "RDP-Tcp#" + std::to_string(s.id);
		if (!s.scope.empty()) scopes.insert(s.scope);
		rdpLeaders.insert(leader);
		snap.sessions.push_back(s);
	}

	// ---- RemoteApp ----
	const std::string& rail = part["rail"];
	int railId = 200;
	for (size_t p = rail.find('{'); p != std::string::npos; p = rail.find('{', p + 1)) {
		const std::string o = rail.substr(p, rail.find('}', p) - p + 1);
		Session s;
		s.kind = RAIL;
		s.id = railId++;
		s.user = jsonValue(o, "user");
		s.leader = atoi(jsonValue(o, "pid").c_str());
		s.logon = atol(jsonValue(o, "started").c_str());
		s.state = jsonValue(o, "connected") == "false" ? DISCONNECTED : ACTIVE;
		s.apps = atoi(jsonValue(o, "apps").c_str());
		if (s.apps >= 0) s.comment = std::to_string(s.apps) + (s.apps == 1 ? " Programm" : " Programme");
		if (s.state == ACTIVE) s.name = "RAIL#" + std::to_string(s.id);
		if (Process* l = proc(s.leader)) s.scope = l->scope;
		if (!s.scope.empty()) scopes.insert(s.scope);
		snap.sessions.push_back(s);
	}

	// ---- logind ----
	Session console;
	console.kind = CONSOLE;
	console.name = "Console";
	console.state = CONNECTED;
	int other = 300;
	std::map<std::string, std::string> kv;
	auto finish = [&]() {
		if (kv.empty()) return;
		const std::string cls = kv["Class"];
		const bool remote = kv["Remote"] == "yes", seat = !kv["Seat"].empty();
		if (cls.compare(0, 4, "user") == 0 && !scopes.count(kv["Id"]) && kv["State"] != "closing" && !rdpLeaders.count(atoi(kv["Leader"].c_str())) &&
		    kv["Service"] != "xrdp-sesman" && kv["Service"] != "weston-rail" && (remote || seat)) {
			Session s = seat && !remote ? console : Session();
			if (remote) {
				s.kind = SSH;
				s.id = other++;
				s.name = "SSH#" + kv["Id"];
				s.client = kv["RemoteHost"];
			} else if (!console.user.empty()) {   // weitere Textkonsole
				s = Session();
				s.kind = CONSOLE;
				s.id = other++;
				s.name = kv["TTY"];
			}
			s.state = ACTIVE;
			s.user = kv["Name"];
			s.logind = s.scope = kv["Id"];
			s.leader = atoi(kv["Leader"].c_str());
			s.logon = parseTimestamp(kv["Timestamp"]);
			s.tty = kv["TTY"];
			if (s.kind == CONSOLE && s.id == 0) console = s; else snap.sessions.push_back(s);
		}
		kv.clear();
	};
	for (auto& l : lines(part["logind"])) {
		size_t e = l.find('=');
		if (e == std::string::npos) finish(); else kv[l.substr(0, e)] = l.substr(e + 1);
	}
	finish();
	snap.sessions.insert(snap.sessions.begin(), console);

	// ---- Listener ----
	for (auto& l : lines(part["listen"])) {
		if (l.find("\"xrdp\"") == std::string::npos && l.find("\"weston-rail-bro") == std::string::npos) continue;
		Session s;
		s.kind = LISTENER;
		s.state = LISTENING;
		s.id = 65536;
		for (auto& o : snap.sessions) if (o.kind == LISTENER) s.id++;
		s.name = l.find("\"xrdp\"") != std::string::npos ? "RDP-Tcp" : "RAIL-Tcp";
		auto w = words(l);
		if (w.size() > 3) s.comment = "Port " + w[3].substr(w[3].rfind(':') + 1);
		snap.sessions.push_back(s);
	}

	// ---- Prozesse zuordnen ----
	std::map<int, int> byLeader;
	std::map<std::string, int> byScope;
	std::map<std::string, std::vector<int> > byUser;
	for (size_t i = 0; i < snap.sessions.size(); i++) {
		const Session& s = snap.sessions[i];
		if (s.leader) byLeader[s.leader] = (int)i;
		if (!s.scope.empty()) byScope[s.scope] = (int)i;
		if (!s.user.empty()) byUser[s.user].push_back((int)i);
	}
	for (auto& p : snap.processes) {
		if (!p.scope.empty() && byScope.count(p.scope)) { p.session = byScope[p.scope]; continue; }
		int hops = 0;
		for (Process* q = &p; q && hops < 64; q = proc(q->ppid), hops++)
			if (byLeader.count(q->pid)) { p.session = byLeader[q->pid]; break; }
		// Vom Benutzer abgekoppelte Programme und seine Dienste (user@.service)
		if (p.session < 0 && p.uid >= 1000 && byUser.count(p.user) && byUser[p.user].size() == 1) p.session = byUser[p.user][0];
	}
	// Die Verbindung hält Weston selbst, ein Kind des gemeldeten Prozesses.
	for (size_t i = 0; i < snap.sessions.size(); i++) if (snap.sessions[i].kind == RAIL && snap.sessions[i].state == ACTIVE)
		for (auto& p : snap.processes) if (p.session == (int)i && p.name == "weston") fillTcp(snap.sessions[i], p.pid);
	for (auto& s : snap.sessions) if (s.kind == SSH && s.tty.empty())
		for (auto& p : snap.processes) if (p.session == &s - &snap.sessions[0] && !p.tty.empty()) { s.tty = p.tty; break; }
	snap.complete = part.count("end") > 0;
	return snap;
}

std::vector<int> sessionPids(const Snapshot& s, int session) {
	std::vector<int> v;
	for (auto& p : s.processes) if (p.session == session) v.push_back(p.pid);
	return v;
}

// Nur die Verbindung: xrdp hat dafür je Client einen eigenen Prozess, der
// X-Server läuft weiter.
Args disconnectCommand(const Session& s) {
	if (!s.canDisconnect()) return Args();
	return { "kill", "-TERM", std::to_string(s.connection) };
}

Args logoffCommand(const Session& s) {
	if (!s.canEnd()) return Args();
	if (s.kind == RAIL) return { "weston-rail-sessions", "--logoff", s.user };
	if (s.kind == RDP) return s.program ? Args{ "kill", "-TERM", std::to_string(s.program) } : Args();
	return s.logind.empty() ? Args() : Args{ "loginctl", "terminate-session", s.logind };
}

// Zurücksetzen fragt niemanden mehr. Der sesman-Prozess selbst bleibt
// stehen, er räumt die Sitzung danach ab.
Args resetCommand(const Snapshot& snap, int n) {
	const Session& s = snap.sessions[n];
	if (!s.canEnd()) return Args();
	if (s.kind == RDP) {
		Args a = { "kill", "-KILL" };
		for (int pid : sessionPids(snap, n)) if (pid != s.leader) a.push_back(std::to_string(pid));
		return a.size() > 2 ? a : Args();
	}
	if (s.kind == RAIL) return logoffCommand(s);
	return s.logind.empty() ? Args() : Args{ "loginctl", "kill-session", "--signal=KILL", s.logind };
}

// Erst höflich, nach zwei Sekunden bestimmt.
Args killCommand(int pid) {
	return { "sh", "-c", "kill -TERM \"$1\" || exit 1; for i in 1 2 3 4 5 6 7 8 9 10; do sleep 0.2; [ -d /proc/$1 ] || exit 0; grep -q '^State:.Z' /proc/$1/status 2>/dev/null && exit 0; done; kill -KILL \"$1\"", "sh", std::to_string(pid) };
}

// In grafischen Sitzungen zeigt dieses Programm selbst die Meldung an --
// unter dem Konto des Benutzers und mit Anzeige und Schlüssel aus einem
// seiner Prozesse. In Textsitzungen steht sie auf dem Terminal.
Args messageCommand(const Snapshot& snap, int n, const std::string& self, const std::string& title, const std::string& text) {
	const Session& s = snap.sessions[n];
	if (!s.canMessage()) return Args();
	auto plain = [](const std::string& t) { std::string r; for (unsigned char c : t) if (c >= 32 || c == '\n') r += c; return r; };
	if (s.kind == SSH || (s.kind == CONSOLE && s.tty.compare(0, 3, "tty") == 0 && s.id != 0)) {
		if (s.tty.empty()) return Args();
		return { "sh", "-c", "printf '\\r\\n%s\\r\\n%s\\r\\n' \"$1\" \"$2\" > \"/dev/$3\"", "sh", plain(title), plain(text), s.tty };
	}
	Args a = { "sh", "-c",
		"u=$1; self=$2; title=$3; text=$4; shift 4\n"
		"for p in \"$@\"; do\n"
		"  e=$(tr '\\0' '\\n' < /proc/$p/environ 2>/dev/null) || continue\n"
		"  d=$(printf '%s\\n' \"$e\" | sed -n 's/^DISPLAY=//p' | head -1); [ -n \"$d\" ] || continue\n"
		"  h=$(printf '%s\\n' \"$e\" | sed -n 's/^HOME=//p' | head -1)\n"
		"  x=$(printf '%s\\n' \"$e\" | sed -n 's/^XAUTHORITY=//p' | head -1); [ -n \"$x\" ] || x=$h/.Xauthority\n"
		"  setsid runuser -u \"$u\" -- env DISPLAY=\"$d\" XAUTHORITY=\"$x\" HOME=\"$h\" \"$self\" --message \"$title\" \"$text\" </dev/null >/dev/null 2>&1 &\n"
		"  p=$!; sleep 0.5; kill -0 $p 2>/dev/null; exit $?\n"
		"done\n"
		"exit 1", "sh", s.user, self, plain(title), plain(text) };
	for (auto& p : snap.processes) if (p.session == n && p.user == s.user) a.push_back(std::to_string(p.pid));
	return a;
}

std::string idleText(long s) {
	if (s < 0) return "";
	if (s < 60) return ".";
	char b[32];
	const long m = s / 60;
	if (m < 60) snprintf(b, sizeof(b), "%ld", m);
	else if (m < 1440) snprintf(b, sizeof(b), "%ld:%02ld", m / 60, m % 60);
	else snprintf(b, sizeof(b), "%ld+%02ld:%02ld", m / 1440, m / 60 % 24, m % 60);
	return b;
}

std::string dateText(long t) {
	if (t <= 0) return "";
	time_t x = t;
	tm b;
	char s[32];
	localtime_r(&x, &b);
	strftime(s, sizeof(s), "%d.%m.%Y %H:%M", &b);
	return s;
}

} // namespace ts
