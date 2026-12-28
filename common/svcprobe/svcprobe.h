// ---------------------------------------------------------------------
// Gemeinsame Pruefung "laeuft der Dienst, den dieses Programm verwaltet?"
//
// Alle ice2k-Programme arbeiten ueber Dateien und Kommandozeilenwerkzeuge.
// Faellt der zugehoerige Dienst aus, liefern viele dieser Werkzeuge
// trotzdem Daten (aus den Dateien auf der Platte) -- die Oberflaeche sieht
// dann gefuellt aus, zeigt aber einen Zustand, den der Dienst gar nicht
// kennt. Deshalb pruefen die Programme den Dienst aktiv und sagen es,
// statt stillschweigend Unvollstaendiges anzuzeigen.
//
// Header-only, damit jedes Programm seinen eigenen root-Aufruf
// (i2ksudo-Wrapper) mitgeben kann.
// ---------------------------------------------------------------------
#pragma once
#include "../remote/remote.h"
#include <string>
#include <vector>
#include <functional>
#include <algorithm>
#include <cctype>
#include <unistd.h>
#include <sys/wait.h>

namespace svcprobe {

// runner: fuehrt das Kommando als root aus und liefert Ausgabe + Rueckgabewert.
typedef std::function<int(const std::vector<std::string>&, std::string&)> Runner;

struct Result {
	bool ok = true;
	std::string detail;    // Ausgabe des fehlgeschlagenen Befehls
};

inline std::string trimmed(const std::string& s) {
	size_t a = s.find_first_not_of(" \t\r\n");
	if (a == std::string::npos) return "";
	size_t b = s.find_last_not_of(" \t\r\n");
	return s.substr(a, b - a + 1);
}

// Erfolg, wenn der Befehl 0 liefert und (falls angegeben) "needle" in der
// Ausgabe steht -- Gross-/Kleinschreibung egal.
inline Result probe(const Runner& run, const std::vector<std::string>& args, const std::string& needle = "") {
	Result r;
	std::string out;
	int rc = run(args, out);
	std::string lower = out;
	std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return std::tolower(c); });
	std::string needleLower = needle;
	std::transform(needleLower.begin(), needleLower.end(), needleLower.begin(), [](unsigned char c) { return std::tolower(c); });
	r.ok = (rc == 0) && (needle.empty() || lower.find(needleLower) != std::string::npos);
	if (!r.ok) r.detail = trimmed(out);
	return r;
}

// Läuft die systemd-Unit? (Ohne systemd gilt der Dienst als erreichbar --
// dann sagt die fachliche Probe, was Sache ist.)
inline Result unitActive(const Runner& run, const std::string& unit) {
	return probe(run, { "systemctl", "is-active", unit });
}

// Fuehrt ein Kommando OHNE root aus (fork/exec, Ausgabe + Rueckgabewert).
// Fuer reine Abfragen wie "systemctl show" oder "dpkg-query", die keine
// Rechte brauchen -- so klappt die Pruefung auch ohne i2ksudo.
inline int runLocal(const std::vector<std::string>& args, std::string& out) {
	if (args.empty()) return -1;
	std::vector<char*> argv;
	for (auto& a : args) argv.push_back((char*)a.c_str());
	argv.push_back(nullptr);
	int fd[2];
	if (pipe(fd) != 0) return -1;
	pid_t pid = fork();
	if (pid == 0) {
		dup2(fd[1], STDOUT_FILENO);
		dup2(fd[1], STDERR_FILENO);
		close(fd[0]); close(fd[1]);
		remote::execvp(argv[0], argv.data());
		_exit(127);
	}
	close(fd[1]);
	if (pid < 0) { close(fd[0]); return -1; }
	char buf[4096];
	ssize_t n;
	while ((n = read(fd[0], buf, sizeof(buf))) > 0) out.append(buf, n);
	close(fd[0]);
	int status = 0;
	waitpid(pid, &status, 0);
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

inline Runner localRunner() { return runLocal; }

// Zustand einer systemd-Unit, wie "systemctl show" ihn liefert.
struct UnitState {
	bool known = false;      // konnte systemctl befragt werden?
	std::string load;        // loaded, not-found, masked, bad-setting ...
	std::string active;      // active, inactive, failed, activating ...
	std::string fileState;   // enabled, disabled, masked, static ...

	bool installed() const { return known && !load.empty() && load != "not-found"; }
	bool masked() const { return load == "masked" || fileState.compare(0, 6, "masked") == 0; }
	bool running() const { return active == "active" || active == "reloading"; }
	bool failed() const { return active == "failed"; }
};

inline UnitState unitState(const Runner& run, const std::string& unit) {
	UnitState st;
	std::string out;
	int rc = run({ "systemctl", "show", unit, "--property=LoadState,ActiveState,UnitFileState" }, out);
	if (rc != 0) return st;
	size_t pos = 0;
	while (pos < out.size()) {
		size_t nl = out.find('\n', pos);
		if (nl == std::string::npos) nl = out.size();
		std::string line = trimmed(out.substr(pos, nl - pos));
		pos = nl + 1;
		size_t eq = line.find('=');
		if (eq == std::string::npos) continue;
		std::string k = line.substr(0, eq), v = line.substr(eq + 1);
		if (k == "LoadState") st.load = v;
		else if (k == "ActiveState") st.active = v;
		else if (k == "UnitFileState") st.fileState = v;
	}
	st.known = !st.load.empty();
	return st;
}

// Ist das Debian-Paket installiert?
inline bool packageInstalled(const Runner& run, const std::string& pkg) {
	std::string out;
	int rc = run({ "dpkg-query", "-W", "-f=${Status}", pkg }, out);
	return rc == 0 && out.find("install ok installed") != std::string::npos;
}

// Installiert Pakete nicht-interaktiv. "--force-confold": eine schon
// vorhandene Konfigurationsdatei (z. B. die, die das Programm vorher selbst
// geschrieben hat) bleibt stehen, statt dass dpkg haengend nachfragt.
// Schlaegt die Installation fehl, wird einmal "apt-get update" ausgefuehrt
// und es erneut versucht (frisches System ohne Paketlisten).
inline bool installPackages(const Runner& root, const std::vector<std::string>& pkgs, std::string& log) {
	std::vector<std::string> args = {
		"env", "DEBIAN_FRONTEND=noninteractive",
		"apt-get", "install", "-y",
		"-o", "Dpkg::Options::=--force-confdef",
		"-o", "Dpkg::Options::=--force-confold",
	};
	args.insert(args.end(), pkgs.begin(), pkgs.end());
	std::string out;
	if (root(args, out) == 0) { log += out; return true; }
	out.clear();
	root({ "apt-get", "update" }, out);
	out.clear();
	int rc = root(args, out);
	log += out;
	return rc == 0;
}

// Startet die Unit (Freigabe bei "masked", Autostart wie unter Windows
// "Automatisch") und wartet kurz, ob sie auch laufen bleibt -- Kea z. B.
// beendet sich bei einem Konfigurationsfehler sofort wieder, obwohl
// "systemctl start" Erfolg meldet. Bei Fehlschlag steht in "log" der
// Anfang des Journals der Unit.
inline bool startUnit(const Runner& root, const std::string& unit, std::string& log) {
	std::string out;
	UnitState st = unitState(localRunner(), unit);
	if (st.masked()) root({ "systemctl", "unmask", unit }, out);
	out.clear();
	int rc = root({ "systemctl", "enable", "--now", unit }, out);
	if (rc != 0) {
		out.clear();
		rc = root({ "systemctl", "start", unit }, out);
	}
	bool ok = false;
	if (rc == 0) {
		// bis zu 3 s: "activating" abwarten, dann muss sie stehen
		for (int i = 0; i < 6; i++) {
			usleep(500000);
			st = unitState(localRunner(), unit);
			if (st.active != "activating") break;
		}
		ok = st.running();
	}
	if (!ok) {
		log = trimmed(out);
		std::string j;
		root({ "journalctl", "-u", unit, "-n", "12", "--no-pager", "-o", "cat" }, j);
		j = trimmed(j);
		if (!j.empty()) log += (log.empty() ? "" : "\n\n") + j;
	}
	return ok;
}

// Meldungstext im einheitlichen Wortlaut.
inline std::string message(const std::string& what, const std::string& unit, const std::string& detail) {
	std::string m = what + " ist nicht erreichbar. Die angezeigten Daten stammen aus den\n"
	                "Konfigurationsdateien und geben nicht wieder, was der Dienst tatsächlich verwendet.\n\n"
	                "Prüfen Sie, ob der Dienst läuft:\n    systemctl status " + unit + "\n";
	if (!detail.empty()) m += "\n" + detail;
	return m;
}

} // namespace svcprobe
