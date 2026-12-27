// perflogd.cpp -- führt ein Leistungsprotokoll oder eine Warnung aus.
//
//     perflogd KENNUNG      (Einstellungen: /etc/ice2k/perflogs/KENNUNG.conf)
//
// Läuft als systemd-Instanz ice2k-perflog@KENNUNG.service, von perfmon
// gestartet. Ist der Zeitplan abgelaufen, schaltet sich die Instanz selbst
// ab, damit sie beim nächsten Systemstart nicht wieder losläuft.

#include "pdcore.h"

#include <cerrno>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <sstream>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static const std::string CONF = "/etc/ice2k/perflogs/", STATE = "/var/lib/ice2k/perflogs/";
static volatile sig_atomic_t g_stop = 0;
static void onSignal(int) { g_stop = 1; }

// Ohne Shell; wait=false für Programme, die beliebig lange laufen dürfen.
static int run(const std::vector<std::string>& args, bool wait) {
	std::vector<char*> argv;
	for (auto& a : args) argv.push_back((char*)a.c_str());
	argv.push_back(NULL);
	pid_t pid = fork();
	if (pid == 0) {
		if (!wait) { setsid(); if (fork() != 0) _exit(0); }
		execvp(argv[0], argv.data());
		_exit(127);
	}
	int status = 0;
	if (pid > 0) while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
	return pid > 0 && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static void event(const char* priority, const std::string& text) {
	fprintf(stderr, "%s\n", text.c_str());
	run({ "logger", "-t", "SysmonLog", "-p", std::string("user.") + priority, "--", text }, true);
}

static void makeDirs(const std::string& path) {
	for (size_t p = 1; (p = path.find('/', p)) != std::string::npos; p++) mkdir(path.substr(0, p).c_str(), 0755);
	mkdir(path.c_str(), 0755);
}

static std::string stamp(double t) {
	time_t x = (time_t)t;
	tm b;
	char s[32];
	localtime_r(&x, &b);
	strftime(s, sizeof(s), "%d.%m.%Y %H:%M:%S", &b);
	return s;
}

static std::string number(double v) {
	char b[64];
	snprintf(b, sizeof(b), "%.6g", v);
	return b;
}

int main(int argc, char* argv[]) {
	if (argc != 2 || strchr(argv[1], '/')) { fprintf(stderr, "Aufruf: perflogd KENNUNG\n"); return 2; }
	pd::Config c;
	c.id = argv[1];
	std::ifstream in(CONF + c.id + ".conf");
	std::stringstream text;
	text << in.rdbuf();
	if (!in || !pd::parseConfig(text.str(), c) || c.counters.empty()) { fprintf(stderr, "Einstellungen \"%s\" nicht lesbar.\n", argv[1]); return 1; }
	struct sigaction sa;
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = onSignal;
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);

	const std::string unit = "ice2k-perflog@" + c.id + ".service";
	auto finished = [&]() { if (!g_stop) run({ "systemctl", "disable", unit }, true); return 0; };
	if (c.stop == pd::Config::STOP_AT && c.stopAt <= time(NULL)) return finished();
	while (!g_stop && c.start == pd::Config::START_AT && time(NULL) < c.startAt) sleep((unsigned)std::min(60L, c.startAt - (long)time(NULL)));
	if (g_stop) return 0;

	std::set<std::string> objects;
	std::vector<std::string> keys, titles;
	for (auto& k : c.counters) {
		pd::Path p;
		pd::Path::parse(k.path, p);
		objects.insert(p.object);
		keys.push_back(p.key());
		p.computer = pd::computerName();
		titles.push_back(p.text());
	}

	long serial = c.serial;
	std::ifstream(STATE + c.id + ".serial") >> serial;
	if (serial < c.serial) serial = c.serial;
	const char sep = c.tsv ? '\t' : ',';
	FILE* f = NULL;
	std::string file;
	auto open = [&]() {
		makeDirs(c.folder);
		file = pd::fileName(c, serial, pd::wallClock());
		f = fopen(file.c_str(), "w");
		if (!f) { event("err", "Das Leistungsprotokoll \"" + c.name + "\" kann die Datei " + file + " nicht anlegen: " + strerror(errno)); return false; }
		makeDirs(STATE.substr(0, STATE.size() - 1));
		std::ofstream(STATE + c.id + ".serial") << serial + 1 << "\n";
		std::ofstream(STATE + c.id + ".file") << file << "\n";
		serial++;
		fputs(pd::logHeader(titles, sep).c_str(), f);
		fflush(f);
		return true;
	};
	auto close = [&]() {
		if (!f) return;
		fclose(f);
		f = NULL;
		if (!c.stopCommand.empty()) run({ c.stopCommand, file }, false);
	};
	if (!c.alert && !open()) return 1;

	double begun = pd::wallClock();
	timespec next;
	clock_gettime(CLOCK_MONOTONIC, &next);
	pd::Snapshot before = pd::sample(objects);
	while (!g_stop) {
		next.tv_sec += c.interval;
		while (!g_stop && clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL) == EINTR) {}
		if (g_stop) break;
		pd::Snapshot now = pd::sample(objects);
		const double when = pd::wallClock();
		std::vector<double> values;
		for (auto& k : keys) { double v; values.push_back(pd::compute(before, now, k, v) ? v : NAN); }
		before = now;
		bool full = false;
		if (!c.alert) {
			const std::string row = pd::logRow(when, values, sep);
			if (c.maxKB > 0 && ftell(f) + (long)row.size() > c.maxKB * 1024) full = true;
			else if (fputs(row.c_str(), f) == EOF || fflush(f) != 0) {
				event("err", "Das Leistungsprotokoll \"" + c.name + "\" wurde beendet: " + strerror(errno));
				return 1;
			}
		} else for (size_t i = 0; i < keys.size(); i++) {
			if (!pd::alertFires(c.counters[i], values[i])) continue;
			const std::string limit = std::string(c.counters[i].over ? "über " : "unter ") + number(c.counters[i].limit);
			if (c.toEventLog) event("notice", "Warnung \"" + c.name + "\": Der Leistungsindikator " + titles[i] + " hat die Warnung ausgelöst: " + number(values[i]) + " ist " + limit + ".");
			if (c.startLog) run({ "systemctl", "start", "ice2k-perflog@" + c.startLogId + ".service" }, true);
			if (c.runProgram) {
				std::vector<std::string> a = { c.program, c.name, stamp(when), titles[i], number(values[i]), limit };
				if (!c.userText.empty()) a.push_back(c.userText);
				run(a, false);
			}
		}
		const bool over = (c.stop == pd::Config::STOP_AFTER && when - begun >= c.stopAfter - 0.5) || (c.stop == pd::Config::STOP_AT && when >= c.stopAt);
		if (!over && !full) continue;
		close();
		// Voll ohne "wenn voll": weiter in der nächsten Datei.
		const bool again = c.restart || (full && c.stop != pd::Config::STOP_FULL && c.suffix);
		if (!again || c.stop == pd::Config::STOP_AT) return finished();
		begun = when;
		if (!c.alert && !open()) return 1;
	}
	close();
	return 0;
}
