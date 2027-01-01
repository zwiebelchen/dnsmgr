// remote.h -- dieselben Befehle und Dateien, wahlweise auf einem anderen Server
//
// Jedes Programm verwaltet zu einer Zeit EINEN Server (wie die MMC mit
// "Verbindung mit anderem Computer herstellen..."). Welcher das ist, steht
// hier an einer Stelle; die Programme rufen statt der Systemfunktionen
//
//   remote::execvp      im Kindprozess; "i2ksudo" vorn heißt "als root"
//   remote::readFile, remote::ifstream, remote::exists, remote::isDir,
//   remote::list, remote::mtime
//
// Ohne Verbindung verhalten sie sich genau wie bisher.
//
// Übertragen wird mit SSH: eine Verbindung je Server, die alle Programme
// mitbenutzen (ControlMaster). Auf dem anderen Server muss dafür nichts von
// ice2k installiert sein. Root wird man dort mit sudo; verlangt es ein
// Kennwort, liegt das nur im Speicher dieses Programms (memfd) und geht über
// die Standardeingabe an sudo -- es steht nie in einer Befehlszeile, einer
// Umgebungsvariablen oder einer Datei.
//
// Header-only und ohne FOX; der Dialog dazu steht in connect.h.
#pragma once

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace remote {

typedef std::vector<std::string> Args;
enum Root { IS_ROOT, SUDO, SUDO_PASSWORD, NO_ROOT };

struct State {
	std::string target;        // "", oder [benutzer@]rechner[:anschluss]
	std::string host;          // Name für die Anzeige
	std::string system;        // z.B. "Debian GNU/Linux 13 (trixie)"
	Root root = NO_ROOT;
	int password = -1;         // memfd: Kennwort und Zeilenende
	dev_t inDev = 0;           // Standardeingabe des Programms selbst
	ino_t inIno = 0;
};
// Ein Programm mit mehreren Servern (Hyper-V-Manager) setzt hier je Thread den
// Server ein, dem die nächsten Befehle gelten; NULL: der des Programms.
inline State*& stateHere() { static thread_local State* p = NULL; return p; }
inline State& state() { static State s; State* p = stateHere(); return p ? *p : s; }

inline bool active() { return !state().target.empty(); }
// Name des verwalteten Servers in Großbuchstaben, lokal leer
inline std::string name() { std::string n = state().host; for (char& c : n) c = (char)toupper((unsigned char)c); return n; }
inline std::string label(const std::string& what) { return what + " (" + (active() ? name() : "Lokal") + ")"; }

inline std::string quote(const std::string& s) {
	std::string r = "'";
	for (char c : s) if (c == '\'') r += "'\\''"; else r += c;
	return r + "'";
}

// ---------------------------------------------------------------------
// Ziel prüfen und zerlegen
// ---------------------------------------------------------------------
struct Target { std::string user, host; int port = 0; };

inline bool parse(const std::string& text, Target& t, std::string& error) {
	std::string h = text;
	t = Target();
	const size_t at = h.rfind('@');
	if (at != std::string::npos) {
		t.user = h.substr(0, at);
		h = h.substr(at + 1);
		if (t.user.empty() || t.user[0] == '-') { error = "Der Benutzername ist ungültig."; return false; }
		for (unsigned char c : t.user) if (c <= ' ' || c == 127 || strchr("'\"`$;&|<>()", c)) { error = "Der Benutzername ist ungültig."; return false; }
	}
	// "rechner:22", aber nicht jede IPv6-Adresse hinten abschneiden
	const size_t colon = h.rfind(':');
	if (!h.empty() && h[0] == '[') {
		const size_t e = h.find(']');
		if (e == std::string::npos) { error = "Der Computername ist ungültig."; return false; }
		if (e + 1 < h.size()) { if (h[e + 1] != ':') { error = "Der Computername ist ungültig."; return false; } t.port = atoi(h.c_str() + e + 2); if (t.port < 1 || t.port > 65535) { error = "Der Anschluss ist ungültig."; return false; } }
		h = h.substr(1, e - 1);
	} else if (colon != std::string::npos && h.find(':') == colon) {
		const std::string p = h.substr(colon + 1);
		t.port = atoi(p.c_str());
		if (p.empty() || p.find_first_not_of("0123456789") != std::string::npos || t.port < 1 || t.port > 65535) { error = "Der Anschluss ist ungültig."; return false; }
		h = h.substr(0, colon);
	}
	if (h.empty() || h[0] == '-') { error = "Geben Sie den Namen oder die IP-Adresse eines Computers ein."; return false; }
	for (unsigned char c : h) if (!isalnum(c) && !strchr(".-_:%", c)) { error = "Der Computername enthält ein ungültiges Zeichen."; return false; }
	t.host = h;
	return true;
}

// Ordner für die Verbindungen, nur für diesen Benutzer
inline std::string socketDir() {
	const char* x = getenv("XDG_RUNTIME_DIR");
	std::string d = x && *x && ::access(x, W_OK) == 0 ? std::string(x) + "/ice2k-ssh" : "/tmp/ice2k-ssh-" + std::to_string(getuid());
	mkdir(d.c_str(), 0700);
	struct stat st;
	if (lstat(d.c_str(), &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != getuid() || (st.st_mode & 077)) return "";
	return d;
}

inline Args sshArgs(const Target& t) {
	Args a = { "ssh", "-o", "ControlPath=" + socketDir() + "/%C" };
	if (t.port) { a.push_back("-p"); a.push_back(std::to_string(t.port)); }
	if (!t.user.empty()) { a.push_back("-l"); a.push_back(t.user); }
	return a;
}

// ---------------------------------------------------------------------
// Befehl für den anderen Server aufbereiten
// ---------------------------------------------------------------------
// Ausgaben werden ausgewertet, deshalb immer dieselbe Sprache; /usr/sbin fehlt
// normalen Benutzern sonst im Suchpfad.
inline std::string remoteCommand(const Args& args, Root how, bool root) {
	std::string c = "env LC_ALL=C.UTF-8 PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin";
	for (auto& a : args) c += " " + quote(a);
	if (!root || how == IS_ROOT) return c;
	// -k: vorhandene Anmeldung nicht verwenden. Sonst fragt sudo mal nach dem
	// Kennwort und mal nicht, und das Kennwort landete in der Eingabe des Befehls.
	return std::string(how == SUDO_PASSWORD ? "sudo -k -S -p '' " : "sudo -n ") + c;
}

inline Args wrap(const Args& args, bool root) {
	Target t;
	std::string e;
	parse(state().target, t, e);
	Args a = sshArgs(t);
	for (const char* o : { "-T", "-o", "BatchMode=yes", "-o", "ControlMaster=no" }) a.push_back(o);
	a.push_back("--");
	a.push_back(t.host);
	a.push_back(remoteCommand(args, state().root, root));
	return a;
}

// Ersatz für execvp() im Kindprozess
inline int execvp(const char* file, char* const argv[]) {
	if (!active()) return ::execvp(file, argv);
	Args args;
	for (char* const* p = argv; *p; p++) args.push_back(*p);
	const bool root = !args.empty() && args[0] == "i2ksudo";
	if (root) args.erase(args.begin());
	if (root && state().root == NO_ROOT) {
		fprintf(stderr, "Auf %s fehlen Root-Rechte (sudo).\n", state().host.c_str());
		_exit(126);
	}
	// Hat der Aufrufer nichts angeschlossen, soll ssh nicht am Terminal lesen
	struct stat st;
	const bool own = fstat(0, &st) != 0 || (st.st_dev == state().inDev && st.st_ino == state().inIno);
	if (own) { const int n = open("/dev/null", O_RDONLY); if (n >= 0) { dup2(n, 0); if (n > 0) close(n); } }
	Args a = wrap(args, root);
	if (root && state().root == SUDO_PASSWORD) {
		const std::string fd = "/proc/self/fd/" + std::to_string(state().password);
		a.insert(a.begin(), { "bash", "-c", "exec 9<&0; exec \"$@\" < <(cat " + fd + "; exec cat <&9)", "bash" });
	}
	std::vector<char*> v;
	for (auto& x : a) v.push_back(&x[0]);
	v.push_back(NULL);
	return ::execvp(v[0], v.data());
}

// ---------------------------------------------------------------------
// Befehle und Dateien
// ---------------------------------------------------------------------
// Ausgabe und Fehlerausgabe getrennt; für alles, was dieser Baustein braucht.
inline int runOnce(const Args& args, std::string& out, std::string* err, bool direct, const std::string* input) {
	int o[2], e[2], in[2] = { -1, -1 };
	if (pipe(o) != 0) return -1;
	if (pipe(e) != 0) { close(o[0]); close(o[1]); return -1; }
	if (input && pipe(in) != 0) return -1;
	std::vector<char*> v;
	for (auto& a : args) v.push_back(const_cast<char*>(a.c_str()));
	v.push_back(NULL);
	const pid_t pid = fork();
	if (pid == 0) {
		if (input) { dup2(in[0], 0); close(in[0]); close(in[1]); }
		dup2(o[1], 1); dup2(e[1], 2);
		close(o[0]); close(o[1]); close(e[0]); close(e[1]);
		direct ? ::execvp(v[0], v.data()) : remote::execvp(v[0], v.data());
		_exit(127);
	}
	close(o[1]); close(e[1]);
	if (input) close(in[0]);
	if (pid < 0) { close(o[0]); close(e[0]); if (input) close(in[1]); return -1; }
	// Eingabe schreiben und beide Ausgaben lesen, ohne dass sich etwas staut
	if (input) fcntl(in[1], F_SETFL, O_NONBLOCK);
	size_t sent = 0;
	bool oo = true, eo = true, io = input != NULL;
	void (*old)(int) = signal(SIGPIPE, SIG_IGN);
	if (io && input->empty()) { close(in[1]); io = false; }
	while (oo || eo || io) {
		fd_set r, w;
		FD_ZERO(&r); FD_ZERO(&w);
		int m = -1;
		if (oo) { FD_SET(o[0], &r); m = std::max(m, o[0]); }
		if (eo) { FD_SET(e[0], &r); m = std::max(m, e[0]); }
		if (io) { FD_SET(in[1], &w); m = std::max(m, in[1]); }
		if (select(m + 1, &r, &w, NULL, NULL) < 0) { if (errno == EINTR) continue; break; }
		char b[16384];
		if (oo && FD_ISSET(o[0], &r)) { const ssize_t n = read(o[0], b, sizeof b); if (n > 0) out.append(b, n); else oo = false; }
		if (eo && FD_ISSET(e[0], &r)) { const ssize_t n = read(e[0], b, sizeof b); if (n > 0) { if (err) err->append(b, n); } else eo = false; }
		if (io && FD_ISSET(in[1], &w)) {
			const ssize_t n = write(in[1], input->data() + sent, input->size() - sent);
			if (n > 0) sent += n;
			if ((n < 0 && errno != EAGAIN) || sent == input->size()) { close(in[1]); io = false; }
		}
	}
	signal(SIGPIPE, old);
	close(o[0]); close(e[0]);
	int st = 0;
	waitpid(pid, &st, 0);
	return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

// Steht die gemeinsame SSH-Verbindung noch?
inline bool connected() {
	Target t;
	std::string e, o;
	if (!active()) return true;
	if (!parse(state().target, t, e)) return false;
	Args a = sshArgs(t);
	a.insert(a.end(), { "-O", "check", "--", t.host });
	return runOnce(a, o, NULL, true, NULL) == 0;
}

// Nimmt die gemeinsame Verbindung nichts mehr an, öffnet ssh ohne Rückfrage
// eine eigene, und die scheitert mangels Kennwort ("Permission denied"). Der
// Befehl lief dann noch nicht und darf wiederholt werden. Meist sind nur gerade
// alle Sitzungen belegt: sshd erlaubt 10 je Verbindung (MaxSessions).
// lost(): die Verbindung ist wirklich weg.
inline const char* lostText() { return "Die Verbindung mit dem Server ist abgebrochen."; }
inline bool lost(const std::string& error) { return error.find(lostText()) != std::string::npos; }
inline int run(const Args& args, std::string& out, std::string* err = NULL, bool direct = false, const std::string* input = NULL) {
	if (direct || !active()) return runOnce(args, out, err, direct, input);
	for (int i = 0; ; i++) {
		std::string o, e;
		const int rc = runOnce(args, o, &e, false, input);
		auto has = [&](const char* s) { return e.find(s) != std::string::npos; };
		const bool never = rc == 255 && o.empty() && (has("Permission denied (") || has("ession open refused") || has("mux_client_") || has("Host key verification failed") || has("Connection refused") || has("Connection timed out") || has("No route to host") || has("Could not resolve") || has("Connection closed by") || has("Connection reset by"));
		if (never && i < 12 && connected()) { usleep(250000 + 100000 * i); continue; }
		out += o;
		if (err) *err += never && !connected() ? std::string(lostText()) : e;
		return rc;
	}
}

inline bool readFile(const std::string& path, std::string& out) {
	out.clear();
	if (active()) return run({ "cat", "--", path }, out) == 0;
	std::ifstream in(path, std::ios::binary);
	struct stat st;
	if (!in || (stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode))) return false;
	std::ostringstream s;
	s << in.rdbuf();
	out = s.str();
	return true;
}

// Zum Lesen wie std::ifstream
class ifstream : public std::istringstream {
	bool ok = false;
public:
	ifstream() {}
	explicit ifstream(const std::string& path, std::ios::openmode = std::ios::in) { open(path); }
	void open(const std::string& path, std::ios::openmode = std::ios::in) {
		std::string t;
		ok = readFile(path, t);
		clear();
		str(t);
		if (!ok) setstate(std::ios::failbit);
	}
	bool is_open() const { return ok; }
	void close() {}
};

inline bool test(const char* what, const std::string& path) { std::string o; return run({ "test", what, path }, o) == 0; }
inline bool exists(const std::string& path) { return active() ? test("-e", path) : ::access(path.c_str(), F_OK) == 0; }
inline bool isDir(const std::string& path) { struct stat st; return active() ? test("-d", path) : stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode); }
inline int access(const char* path, int mode) {
	if (!active()) return ::access(path, mode);
	const bool ok = mode == F_OK ? test("-e", path) : (!(mode & R_OK) || test("-r", path)) && (!(mode & W_OK) || test("-w", path)) && (!(mode & X_OK) || test("-x", path));
	if (!ok) errno = ENOENT;
	return ok ? 0 : -1;
}
inline time_t mtime(const std::string& path) {
	struct stat st;
	if (!active()) return stat(path.c_str(), &st) == 0 ? st.st_mtime : 0;
	std::string o;
	return run({ "stat", "-L", "-c", "%Y", "--", path }, o) == 0 ? (time_t)atoll(o.c_str()) : 0;
}

struct Entry { std::string name; bool dir = false; };
// Inhalt eines Ordners ohne "." und "..", unsortiert; Verweise zählen als ihr Ziel
inline bool list(const std::string& path, std::vector<Entry>& out) {
	out.clear();
	if (active()) {
		std::string o;
		if (run({ "find", "-H", path, "-mindepth", "1", "-maxdepth", "1", "-printf", "%Y%f\\0" }, o) != 0 && o.empty()) return false;
		for (size_t p = 0; p < o.size(); ) {
			const size_t e = o.find('\0', p);
			if (e == std::string::npos) break;
			if (e > p + 1) { Entry x; x.name = o.substr(p + 1, e - p - 1); x.dir = o[p] == 'd'; out.push_back(x); }
			p = e + 1;
		}
		return true;
	}
	DIR* d = opendir(path.c_str());
	if (!d) return false;
	while (dirent* e = readdir(d)) {
		Entry x;
		x.name = e->d_name;
		if (x.name == "." || x.name == "..") continue;
		x.dir = remote::isDir(path + "/" + x.name);
		out.push_back(x);
	}
	closedir(d);
	return true;
}

inline std::string hostname() {
	char h[256] = "";
	if (active()) return state().host;
	gethostname(h, sizeof h - 1);
	return h;
}

// Einen hier angelegten Ordner (mkdtemp) unter demselben Namen drüben ablegen,
// damit ein Skript ihn dort findet. Ohne Verbindung geschieht nichts.
inline bool push(const std::string& dir, std::string& error) {
	if (!active()) return true;
	std::string tar, out;
	if (run({ "tar", "-C", "/", "-cf", "-", dir.substr(1) }, tar, &error, true) != 0) return false;
	// mkdir ohne -p: Gibt es den Ordner schon, gehört er womöglich jemand anderem
	return run({ "sh", "-c", "umask 077; mkdir \"$1\" && tar -C / -xf - --no-same-owner", "sh", dir }, out, &error, false, &tar) == 0;
}

inline void drop(const std::string& dir) {
	std::string o;
	run({ "rm", "-rf", "--", dir }, o, NULL, true);
	if (active()) run({ "rm", "-rf", "--", dir }, o);
}

// Datei als root schreiben. Der Inhalt geht über die Eingabe, es entsteht
// keine Zwischendatei. Rechte einer vorhandenen Datei bleiben.
inline bool writeFile(const std::string& path, const std::string& content, std::string& error) {
	std::string out;
	return run({ "i2ksudo", "sh", "-c", "cat >\"$1\"", "sh", path }, out, &error, false, &content) == 0;
}

// IPv4-Adressen des Servers, 127.0.0.1 eingeschlossen
inline std::vector<std::string> addresses() {
	std::vector<std::string> v;
	std::string o;
	run({ "ip", "-o", "-4", "addr", "show" }, o);
	std::istringstream in(o);
	for (std::string l; std::getline(in, l); ) {
		std::istringstream w(l);
		std::string a;
		while (w >> a) if (a == "inet" && w >> a) { a = a.substr(0, a.find('/')); if (std::find(v.begin(), v.end(), a) == v.end()) v.push_back(a); break; }
	}
	return v;
}

// Kennung eines Benutzers oder einer Gruppe, -1 wenn es sie nicht gibt
inline long accountId(bool user, const std::string& name) {
	std::string o;
	if (run({ "getent", user ? "passwd" : "group", name }, o) != 0) return -1;
	const size_t a = o.find(':', o.find(':') + 1);
	return a == std::string::npos ? -1 : atol(o.c_str() + a + 1);
}

// ---------------------------------------------------------------------
// Verbinden
// ---------------------------------------------------------------------
inline void forget() {
	State& s = state();
	if (s.password >= 0) close(s.password);
	s = State();
}

inline bool setPassword(const std::string& pw) {
	State& s = state();
	if (s.password >= 0) close(s.password);
	// Bewusst vererbbar, und mit hoher Nummer: Die Shell in execvp() braucht
	// selbst einen Deskriptor.
	const int m = memfd_create("ice2k", 0);
	s.password = m < 0 ? -1 : fcntl(m, F_DUPFD, 100);
	if (m >= 0) close(m);
	const std::string line = pw + "\n";
	return s.password >= 0 && write(s.password, line.data(), line.size()) == (ssize_t)line.size();
}

inline bool sudoWorks() { std::string o; return run({ "i2ksudo", "true" }, o) == 0; }

// Baut die SSH-Verbindung auf und stellt fest, wie man drüben root wird.
// askpass: Programm, das Kennwörter und Rückfragen von ssh anzeigt.
// tick: wird aufgerufen, solange ssh wartet; false bricht ab.
// Danach gilt der neue Server; bei einem Fehler bleibt der bisherige.
inline bool connect(const std::string& target, const std::string& askpass, std::function<bool()> tick, std::string& error) {
	Target t;
	if (!parse(target, t, error)) return false;
	if (socketDir().empty()) { error = "Der Ordner für die SSH-Verbindungen ist nicht sicher angelegt."; return false; }
	std::string out;
	Args check = sshArgs(t);
	check.insert(check.end(), { "-O", "check", "--", t.host });
	if (run(check, out, NULL, true) != 0) {
		Args a = sshArgs(t);
		a.insert(a.end(), { "-M", "-N", "-f", "-o", "ControlPersist=30m", "-o", "ConnectTimeout=10", "-o", "ServerAliveInterval=15", "-o", "ServerAliveCountMax=3", "--", t.host });
		// Fehlertext über eine Datei: Die Verbindung läuft im Hintergrund
		// weiter und hielte eine Pipe offen.
		const int log = memfd_create("ice2k-ssh", MFD_CLOEXEC);
		std::vector<char*> v;
		for (auto& x : a) v.push_back(&x[0]);
		v.push_back(NULL);
		const pid_t pid = fork();
		if (pid == 0) {
			const int n = open("/dev/null", O_RDWR);
			dup2(n, 0); dup2(n, 1); dup2(log, 2);
			setenv("SSH_ASKPASS", askpass.c_str(), 1);
			setenv("SSH_ASKPASS_REQUIRE", "force", 1);
			setenv("ICE2K_ASKPASS", t.host.c_str(), 1);
			setsid();
			::execvp(v[0], v.data());
			_exit(127);
		}
		int st = 0;
		bool stopped = false;
		while (pid > 0) {
			const pid_t w = waitpid(pid, &st, WNOHANG);
			if (w == pid || w < 0) break;
			if (tick && !tick()) { kill(-pid, SIGTERM); waitpid(pid, &st, 0); stopped = true; break; }
			usleep(30000);
		}
		char b[4096];
		const ssize_t n = pread(log, b, sizeof b, 0);
		if (n > 0) error.assign(b, n);
		close(log);
		if (stopped) { error.clear(); return false; }
		if (pid < 0 || !WIFEXITED(st) || WEXITSTATUS(st) != 0) {
			if (WIFEXITED(st) && WEXITSTATUS(st) == 127) error = "Das Programm ssh fehlt (Paket openssh-client).";
			if (error.empty()) error = "ssh wurde unerwartet beendet.";
			return false;
		}
		error.clear();
	}
	const State old = state();
	State s;
	s.target = target;
	s.host = t.host;
	struct stat in;
	if (fstat(0, &in) == 0) { s.inDev = in.st_dev; s.inIno = in.st_ino; }
	state() = s;
	out.clear();
	std::string err;
	if (run({ "sh", "-c", "id -u; if [ \"$(id -u)\" = 0 ]; then echo root; elif sudo -n true 2>/dev/null; then echo sudo; elif command -v sudo >/dev/null; then echo password; else echo none; fi; hostname; . /etc/os-release 2>/dev/null; echo \"$PRETTY_NAME\"" }, out, &err) != 0) {
		state() = old;
		error = err.empty() ? "Der Server antwortet nicht wie erwartet." : err;
		return false;
	}
	std::istringstream l(out);
	std::string uid, how, host, os;
	std::getline(l, uid); std::getline(l, how); std::getline(l, host); std::getline(l, os);
	state().root = how == "root" ? IS_ROOT : how == "sudo" ? SUDO : how == "password" ? SUDO_PASSWORD : NO_ROOT;
	if (!host.empty()) state().host = host.substr(0, host.find('.'));
	state().system = os;
	if (old.password >= 0) close(old.password);
	return true;
}

} // namespace remote
