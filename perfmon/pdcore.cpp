// pdcore.cpp -- siehe pdcore.h
#include "pdcore.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fstream>
#include <sstream>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <unistd.h>

namespace pd {

// ---------------------------------------------------------------------
// Katalog
// ---------------------------------------------------------------------
const std::vector<CounterDef>& catalog() {
	static const std::vector<CounterDef> c = {
		{ "Prozessor", "Prozessorzeit (%)", 1, "Anteil der Zeit, in der der Prozessor nicht im Leerlauf ist. Das wichtigste Maß für die Auslastung des Prozessors." },
		{ "Prozessor", "Benutzerzeit (%)", 1, "Anteil der Zeit, in der der Prozessor Programme im Benutzermodus ausführt." },
		{ "Prozessor", "Privilegierte Zeit (%)", 1, "Anteil der Zeit, in der der Prozessor im Kern arbeitet (ohne Interrupts)." },
		{ "Prozessor", "Interruptzeit (%)", 1, "Anteil der Zeit für die Behandlung von Hardware-Interrupts." },
		{ "Prozessor", "DPC-Zeit (%)", 1, "Anteil der Zeit für aufgeschobene Interruptbehandlung. Unter Linux sind das die Softirqs." },
		{ "Prozessor", "Leerlaufzeit (%)", 1, "Anteil der Zeit, in der der Prozessor nichts zu tun hat." },
		{ "Prozessor", "Wartezeit auf E/A (%)", 1, "Anteil der Leerlaufzeit, in der mindestens ein Programm auf den Datenträger wartet. Diesen Indikator gibt es nur unter Linux." },
		{ "System", "Kontextwechsel/s", 0.01, "Wechsel von einem Thread zum nächsten je Sekunde, über alle Prozessoren." },
		{ "System", "Interrupts/s", 0.01, "Hardware-Interrupts je Sekunde, über alle Prozessoren." },
		{ "System", "Prozessor-Warteschlangenlänge", 10, "Threads, die bereit sind, aber auf einen freien Prozessor warten." },
		{ "System", "Prozesse", 0.1, "Anzahl der Prozesse." },
		{ "System", "Threads", 0.1, "Anzahl der Threads aller Prozesse." },
		{ "System", "Systembetriebszeit", 0.00001, "Sekunden seit dem Start des Systems." },
		{ "System", "Mittlere Auslastung (1 Minute)", 10, "Load Average: laufende und auf den Datenträger wartende Threads, gemittelt über eine Minute. Nur unter Linux." },
		{ "Speicher", "Seiten/s", 1, "Speicherseiten, die je Sekunde vom Datenträger gelesen oder darauf geschrieben werden." },
		{ "Speicher", "Verfügbare Bytes", 0.00000001, "Speicher, der Programmen ohne Auslagern zur Verfügung steht." },
		{ "Speicher", "Verfügbare MB", 0.01, "Speicher, der Programmen ohne Auslagern zur Verfügung steht, in Megabyte." },
		{ "Speicher", "Zugesicherte Bytes", 0.00000001, "Speicher, den das System den Programmen zugesagt hat." },
		{ "Speicher", "Zusagegrenze", 0.00000001, "So viel Speicher kann das System bei strenger Zählung zusagen." },
		{ "Speicher", "Zugesicherte verwendete Bytes (%)", 1, "Verhältnis der zugesicherten Bytes zur Zusagegrenze." },
		{ "Speicher", "Cachebytes", 0.00000001, "Speicher, der gerade Dateiinhalte zwischenspeichert." },
		{ "Speicher", "Seitenfehler/s", 0.01, "Zugriffe auf Seiten, die dem Prozess gerade nicht zugeordnet sind. Die meisten kommen ohne Datenträger aus." },
		{ "Speicher", "Seiteneingabe/s", 1, "Seiten, die je Sekunde aus dem Auslagerungsbereich gelesen werden." },
		{ "Speicher", "Seitenausgabe/s", 1, "Seiten, die je Sekunde in den Auslagerungsbereich geschrieben werden." },
		{ "Auslagerungsdatei", "Belegung (%)", 1, "Belegter Anteil des Auslagerungsbereichs (Swap)." },
		{ "Physikalischer Datenträger", "Zeit (%)", 1, "Anteil der Zeit, in der der Datenträger mit Anforderungen beschäftigt ist." },
		{ "Physikalischer Datenträger", "Durchschnittl. Warteschlangenlänge des Datenträgers", 100, "Mittlere Anzahl der Lese- und Schreibanforderungen, die gleichzeitig anstehen." },
		{ "Physikalischer Datenträger", "Übertragungen/s", 1, "Lese- und Schreibvorgänge je Sekunde." },
		{ "Physikalischer Datenträger", "Lesevorgänge/s", 1, "Lesevorgänge je Sekunde." },
		{ "Physikalischer Datenträger", "Schreibvorgänge/s", 1, "Schreibvorgänge je Sekunde." },
		{ "Physikalischer Datenträger", "Bytes gelesen/s", 0.0001, "Gelesene Bytes je Sekunde." },
		{ "Physikalischer Datenträger", "Bytes geschrieben/s", 0.0001, "Geschriebene Bytes je Sekunde." },
		{ "Physikalischer Datenträger", "Mittlere Sek./Übertragung", 1000, "Mittlere Dauer eines Lese- oder Schreibvorgangs in Sekunden." },
		{ "Logischer Datenträger", "Freier Speicherplatz (%)", 1, "Freier Anteil des Dateisystems." },
		{ "Logischer Datenträger", "MB frei", 0.001, "Freier Speicherplatz des Dateisystems in Megabyte." },
		{ "Netzwerkschnittstelle", "Gesamtanzahl Bytes/s", 0.0001, "Empfangene und gesendete Bytes je Sekunde." },
		{ "Netzwerkschnittstelle", "Empfangene Bytes/s", 0.0001, "Empfangene Bytes je Sekunde." },
		{ "Netzwerkschnittstelle", "Gesendete Bytes/s", 0.0001, "Gesendete Bytes je Sekunde." },
		{ "Netzwerkschnittstelle", "Empfangene Pakete/s", 0.1, "Empfangene Pakete je Sekunde." },
		{ "Netzwerkschnittstelle", "Gesendete Pakete/s", 0.1, "Gesendete Pakete je Sekunde." },
		{ "Netzwerkschnittstelle", "Empfangene Pakete, Fehler", 1, "Fehlerhaft empfangene Pakete seit dem Start." },
		{ "Netzwerkschnittstelle", "Ausgehende Pakete, Fehler", 1, "Pakete, die wegen eines Fehlers nicht gesendet wurden, seit dem Start." },
		{ "TCP", "Hergestellte Verbindungen", 0.1, "Anzahl der TCP-Verbindungen, die gerade bestehen." },
		{ "TCP", "Aktive Verbindungen", 0.01, "Von diesem Computer aufgebaute Verbindungen seit dem Start." },
		{ "TCP", "Passive Verbindungen", 0.01, "Von anderen aufgebaute Verbindungen seit dem Start." },
		{ "TCP", "Segmente/s", 0.1, "Empfangene und gesendete TCP-Segmente je Sekunde." },
		{ "TCP", "Erneut übertragene Segmente/s", 1, "Segmente, die je Sekunde wiederholt werden mussten." },
		{ "Prozess", "Prozessorzeit (%)", 1, "Prozessorzeit des Prozesses. Mit mehreren Threads sind mehr als 100 % möglich." },
		{ "Prozess", "Arbeitsseiten", 0.0000001, "Speicher in Bytes, den der Prozess gerade im RAM belegt." },
		{ "Prozess", "Virtuelle Größe", 0.00000001, "Größe des Adressraums in Bytes." },
		{ "Prozess", "Threadanzahl", 1, "Anzahl der Threads des Prozesses." },
		{ "Prozess", "Verstrichene Zeit", 0.0001, "Laufzeit des Prozesses in Sekunden." },
		{ "Prozess", "Prozesskennung", 0.001, "Die Prozesskennung (PID). Sie wird nach dem Ende eines Prozesses neu vergeben." },
	};
	return c;
}

std::vector<std::string> objects() {
	std::vector<std::string> v;
	for (auto& d : catalog()) if (std::find(v.begin(), v.end(), d.object) == v.end()) v.push_back(d.object);
	std::sort(v.begin(), v.end());
	return v;
}

const CounterDef* find(const std::string& object, const std::string& name) {
	for (auto& d : catalog()) if (object == d.object && name == d.name) return &d;
	return NULL;
}

const char* defaultCounter(const std::string& object) {
	for (auto& d : catalog()) if (object == d.object) return d.name;
	return "";
}

bool Path::parse(const std::string& t, Path& p) {
	p = Path();
	std::string s = t;
	if (s.compare(0, 2, "\\\\") == 0) {
		size_t e = s.find('\\', 2);
		if (e == std::string::npos) return false;
		p.computer = s.substr(2, e - 2);
		s = s.substr(e);
	}
	size_t last = s.rfind('\\');
	if (s.empty() || s[0] != '\\' || last == 0 || last == std::string::npos) return false;
	p.counter = s.substr(last + 1);
	p.object = s.substr(1, last - 1);
	size_t a = p.object.find('(');
	if (a != std::string::npos && p.object.back() == ')') {
		p.instance = p.object.substr(a + 1, p.object.size() - a - 2);
		p.object = p.object.substr(0, a);
	}
	return !p.object.empty() && !p.counter.empty();
}

// ---------------------------------------------------------------------
// Messen
// ---------------------------------------------------------------------
static std::string slurp(const std::string& path) {
	std::ifstream in(path);
	std::stringstream s;
	s << in.rdbuf();
	return s.str();
}

static std::vector<std::string> lines(const std::string& t) {
	std::vector<std::string> v;
	std::istringstream in(t);
	for (std::string l; std::getline(in, l); ) v.push_back(l);
	return v;
}

static std::map<std::string, double> table(const std::string& text) {   // "Name: Wert" oder "Name Wert"
	std::map<std::string, double> m;
	for (auto& l : lines(text)) {
		std::istringstream in(l);
		std::string k;
		double v;
		if (!(in >> k >> v)) continue;
		if (!k.empty() && k.back() == ':') k.pop_back();
		m[k] = v;
	}
	return m;
}

static double monotonic() {
	timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

double wallClock() {
	timeval t;
	gettimeofday(&t, NULL);
	return t.tv_sec + t.tv_usec / 1e6;
}

std::string computerName() {
	char h[256] = "";
	gethostname(h, sizeof(h) - 1);
	std::string s = h;
	s = s.substr(0, s.find('.'));
	for (char& c : s) c = toupper(c);
	return s;
}

namespace {
struct Writer {
	Snapshot& s;
	std::string object, instance;
	double now;
	void put(const char* counter, Type t, double n, double d = 0) {
		Raw r;
		r.type = t;
		r.n = n;
		r.d = t == RATE ? now : d;
		s["\\" + object + (instance.empty() ? "" : "(" + instance + ")") + "\\" + counter] = r;
	}
};
bool isDir(const std::string& p) { struct stat st; return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode); }

void readCpu(Writer& w, const std::string& root) {
	for (auto& l : lines(slurp(root + "/proc/stat"))) {
		if (l.compare(0, 3, "cpu") != 0) break;
		std::istringstream in(l);
		std::string name;
		double v[8] = { 0 };   // user nice system idle iowait irq softirq steal
		in >> name;
		for (double& x : v) in >> x;
		double all = 0;
		for (double x : v) all += x;
		w.instance = name == "cpu" ? "_Total" : name.substr(3);
		w.put("Prozessorzeit (%)", PERCENT, all - v[3] - v[4], all);
		w.put("Benutzerzeit (%)", PERCENT, v[0] + v[1], all);
		w.put("Privilegierte Zeit (%)", PERCENT, v[2], all);
		w.put("Interruptzeit (%)", PERCENT, v[5], all);
		w.put("DPC-Zeit (%)", PERCENT, v[6], all);
		w.put("Leerlaufzeit (%)", PERCENT, v[3] + v[4], all);
		w.put("Wartezeit auf E/A (%)", PERCENT, v[4], all);
	}
}

void readSystem(Writer& w, const std::string& root) {
	auto t = table(slurp(root + "/proc/stat"));
	w.put("Kontextwechsel/s", RATE, t["ctxt"]);
	w.put("Interrupts/s", RATE, t["intr"]);
	const std::string load = slurp(root + "/proc/loadavg");
	double l1 = 0, l5, l15;
	int running = 0, threads = 0;
	sscanf(load.c_str(), "%lf %lf %lf %d/%d", &l1, &l5, &l15, &running, &threads);
	int cpus = 0;
	for (auto& l : lines(slurp(root + "/proc/stat"))) if (l.compare(0, 3, "cpu") == 0 && isdigit((unsigned char)l[3])) cpus++;
	w.put("Prozessor-Warteschlangenlänge", GAUGE, std::max(0, running - std::max(1, cpus)));
	w.put("Threads", GAUGE, threads);
	w.put("Mittlere Auslastung (1 Minute)", GAUGE, l1);
	w.put("Systembetriebszeit", GAUGE, atof(slurp(root + "/proc/uptime").c_str()));
	int n = 0;
	if (DIR* d = opendir((root + "/proc").c_str())) {
		while (dirent* e = readdir(d)) if (isdigit((unsigned char)e->d_name[0])) n++;
		closedir(d);
	}
	w.put("Prozesse", GAUGE, n);
}

void readMemory(Writer& w, const std::string& root, bool swapOnly) {
	auto m = table(slurp(root + "/proc/meminfo"));
	if (swapOnly) {
		const double total = m["SwapTotal"], used = total - m["SwapFree"];
		for (const char* i : { "_Total" }) { w.instance = i; w.put("Belegung (%)", GAUGE, total > 0 ? used * 100 / total : 0); }
		return;
	}
	auto v = table(slurp(root + "/proc/vmstat"));
	w.put("Seiten/s", RATE, (v["pgpgin"] + v["pgpgout"]) / 4);   // KB -> Seiten
	w.put("Seitenfehler/s", RATE, v["pgfault"]);
	w.put("Seiteneingabe/s", RATE, v["pswpin"]);
	w.put("Seitenausgabe/s", RATE, v["pswpout"]);
	w.put("Verfügbare Bytes", GAUGE, m["MemAvailable"] * 1024);
	w.put("Verfügbare MB", GAUGE, floor(m["MemAvailable"] / 1024));
	w.put("Zugesicherte Bytes", GAUGE, m["Committed_AS"] * 1024);
	w.put("Zusagegrenze", GAUGE, m["CommitLimit"] * 1024);
	w.put("Zugesicherte verwendete Bytes (%)", GAUGE, m["CommitLimit"] > 0 ? m["Committed_AS"] * 100 / m["CommitLimit"] : 0);
	w.put("Cachebytes", GAUGE, (m["Cached"] + m["Buffers"]) * 1024);
}

void readDisks(Writer& w, const std::string& root) {
	double sum[11] = { 0 };
	int count = 0;
	auto put = [&](const std::string& name, const double* f, int disks) {
		w.instance = name;
		const double ios = f[0] + f[4];
		w.put("Zeit (%)", PERCENT, f[9] / 1000 / disks, w.now);
		w.put("Durchschnittl. Warteschlangenlänge des Datenträgers", RATE, f[10] / 1000);
		w.put("Übertragungen/s", RATE, ios);
		w.put("Lesevorgänge/s", RATE, f[0]);
		w.put("Schreibvorgänge/s", RATE, f[4]);
		w.put("Bytes gelesen/s", RATE, f[2] * 512);
		w.put("Bytes geschrieben/s", RATE, f[6] * 512);
		w.put("Mittlere Sek./Übertragung", RATIO, (f[3] + f[7]) / 1000, ios);
	};
	for (auto& l : lines(slurp(root + "/proc/diskstats"))) {
		std::istringstream in(l);
		int major, minor;
		std::string name;
		double f[11] = { 0 };
		if (!(in >> major >> minor >> name)) continue;
		for (double& x : f) in >> x;
		// Nur ganze, echte Datenträger; LVM und RAID liegen auf ihnen.
		if (name.compare(0, 4, "loop") == 0 || name.compare(0, 3, "ram") == 0 || name.compare(0, 4, "zram") == 0 ||
		    name.compare(0, 3, "dm-") == 0 || name.compare(0, 2, "md") == 0 || !isDir(root + "/sys/block/" + name)) continue;
		put(name, f, 1);
		for (int i = 0; i < 11; i++) sum[i] += f[i];
		count++;
	}
	put("_Total", sum, std::max(1, count));
}

void readVolumes(Writer& w, const std::string& root) {
	std::set<std::string> seen;
	double freeAll = 0, sizeAll = 0;
	auto put = [&](const std::string& name, double avail, double size) {
		w.instance = name;
		w.put("Freier Speicherplatz (%)", GAUGE, size > 0 ? avail * 100 / size : 0);
		w.put("MB frei", GAUGE, floor(avail / 1048576));
	};
	for (auto& l : lines(slurp(root + "/proc/mounts"))) {
		std::istringstream in(l);
		std::string dev, dir, type;
		in >> dev >> dir >> type;
		if (dev.compare(0, 5, "/dev/") != 0 || type == "squashfs" || !seen.insert(dev).second) continue;
		size_t p;
		while ((p = dir.find("\\040")) != std::string::npos) dir.replace(p, 4, " ");
		struct statvfs v;
		if (statvfs(dir.c_str(), &v) != 0 || v.f_blocks == 0) continue;
		const double avail = (double)v.f_bavail * v.f_frsize, size = (double)(v.f_blocks - v.f_bfree + v.f_bavail) * v.f_frsize;
		put(dir, avail, size);
		freeAll += avail;
		sizeAll += size;
	}
	put("_Total", freeAll, sizeAll);
}

void readNet(Writer& w, const std::string& root) {
	for (auto& l : lines(slurp(root + "/proc/net/dev"))) {
		size_t c = l.find(':');
		if (c == std::string::npos) continue;
		const size_t a = l.find_first_not_of(' ');
		w.instance = l.substr(a, c - a);
		std::istringstream in(l.substr(c + 1));
		double f[16] = { 0 };
		for (double& x : f) in >> x;
		w.put("Gesamtanzahl Bytes/s", RATE, f[0] + f[8]);
		w.put("Empfangene Bytes/s", RATE, f[0]);
		w.put("Gesendete Bytes/s", RATE, f[8]);
		w.put("Empfangene Pakete/s", RATE, f[1]);
		w.put("Gesendete Pakete/s", RATE, f[9]);
		w.put("Empfangene Pakete, Fehler", GAUGE, f[2]);
		w.put("Ausgehende Pakete, Fehler", GAUGE, f[10]);
	}
}

void readTcp(Writer& w, const std::string& root) {
	std::map<std::string, double> t;
	std::vector<std::string> names;
	for (auto& l : lines(slurp(root + "/proc/net/snmp"))) {
		if (l.compare(0, 4, "Tcp:") != 0) continue;
		std::istringstream in(l.substr(4));
		std::vector<std::string> v;
		for (std::string x; in >> x; ) v.push_back(x);
		if (names.empty()) names = v;
		else for (size_t i = 0; i < v.size() && i < names.size(); i++) t[names[i]] = atof(v[i].c_str());
	}
	w.put("Hergestellte Verbindungen", GAUGE, t["CurrEstab"]);
	w.put("Aktive Verbindungen", GAUGE, t["ActiveOpens"]);
	w.put("Passive Verbindungen", GAUGE, t["PassiveOpens"]);
	w.put("Segmente/s", RATE, t["InSegs"] + t["OutSegs"]);
	w.put("Erneut übertragene Segmente/s", RATE, t["RetransSegs"]);
}

void readProcesses(Writer& w, const std::string& root) {
	const double hz = sysconf(_SC_CLK_TCK), page = sysconf(_SC_PAGESIZE), up = atof(slurp(root + "/proc/uptime").c_str());
	std::vector<int> pids;
	if (DIR* d = opendir((root + "/proc").c_str())) {
		while (dirent* e = readdir(d)) if (isdigit((unsigned char)e->d_name[0])) pids.push_back(atoi(e->d_name));
		closedir(d);
	}
	std::sort(pids.begin(), pids.end());
	std::map<std::string, int> used;
	double cpu = 0, rss = 0, vsz = 0, threads = 0;
	for (int pid : pids) {
		const std::string s = slurp(root + "/proc/" + std::to_string(pid) + "/stat");
		const size_t a = s.find('('), b = s.rfind(')');
		if (a == std::string::npos || b == std::string::npos) continue;
		std::istringstream in(s.substr(b + 2));
		std::vector<double> f;
		std::string state;
		in >> state;                                   // Feld 3
		for (double x; in >> x; ) f.push_back(x);      // ab Feld 4
		if (f.size() < 21) continue;
		std::string name = s.substr(a + 1, b - a - 1);
		// Schrägstriche und Klammern (kworker/0:1) stören den Pfad nicht,
		// der umgekehrte Schrägstrich schon.
		std::replace(name.begin(), name.end(), '\\', '/');
		const int n = used[name]++;
		w.instance = n ? name + "#" + std::to_string(n) : name;
		const double t = (f[10] + f[11]) / hz;
		w.put("Prozessorzeit (%)", PERCENT, t, w.now);
		w.put("Arbeitsseiten", GAUGE, f[20] * page);
		w.put("Virtuelle Größe", GAUGE, f[19]);
		w.put("Threadanzahl", GAUGE, f[16]);
		w.put("Verstrichene Zeit", GAUGE, std::max(0.0, up - f[18] / hz));
		w.put("Prozesskennung", GAUGE, pid);
		cpu += t; rss += f[20] * page; vsz += f[19]; threads += f[16];
	}
	w.instance = "_Total";
	w.put("Prozessorzeit (%)", PERCENT, cpu, w.now);
	w.put("Arbeitsseiten", GAUGE, rss);
	w.put("Virtuelle Größe", GAUGE, vsz);
	w.put("Threadanzahl", GAUGE, threads);
}
} // namespace

Snapshot sample(const std::set<std::string>& objects, const std::string& root) {
	Snapshot s;
	for (auto& o : objects) {
		Writer w = { s, o, "", monotonic() };
		if (o == "Prozessor") readCpu(w, root);
		else if (o == "System") readSystem(w, root);
		else if (o == "Speicher") readMemory(w, root, false);
		else if (o == "Auslagerungsdatei") readMemory(w, root, true);
		else if (o == "Physikalischer Datenträger") readDisks(w, root);
		else if (o == "Logischer Datenträger") readVolumes(w, root);
		else if (o == "Netzwerkschnittstelle") readNet(w, root);
		else if (o == "TCP") readTcp(w, root);
		else if (o == "Prozess") readProcesses(w, root);
	}
	return s;
}

std::vector<std::string> instances(const std::string& object) {
	std::vector<std::string> v;
	const std::string counter = defaultCounter(object);
	for (auto& e : sample({ object })) {
		Path p;
		if (Path::parse(e.first, p) && p.counter == counter && !p.instance.empty()) v.push_back(p.instance);
	}
	std::sort(v.begin(), v.end(), [](const std::string& a, const std::string& b) { return strcasecmp(a.c_str(), b.c_str()) < 0; });
	auto t = std::find(v.begin(), v.end(), "_Total");
	if (t != v.end()) std::rotate(v.begin(), t, t + 1);
	return v;
}

bool compute(const Snapshot& before, const Snapshot& now, const std::string& key, double& value) {
	auto n = now.find(key);
	if (n == now.end()) return false;
	if (n->second.type == GAUGE) { value = n->second.n; return true; }
	auto b = before.find(key);
	if (b == before.end()) return false;
	const double dn = n->second.n - b->second.n, dd = n->second.d - b->second.d;
	// Zähler rückwärts: neu gestartet oder ein anderer Prozess gleichen Namens.
	if (dn < 0 || dd <= 0) { value = 0; return n->second.type == RATIO || dn >= 0; }
	value = dn / dd * (n->second.type == PERCENT ? 100 : 1);
	// io_ticks und Uhr laufen nicht genau gleich.
	if (n->second.type == PERCENT && key.compare(0, 9, "\\Prozess(") != 0) value = std::min(value, 100.0);
	return true;
}

// ---------------------------------------------------------------------
// Protokolldateien im Textformat von PDH
// ---------------------------------------------------------------------
static std::string quoted(const std::string& t) {
	std::string q = "\"";
	for (char c : t) { if (c == '"') q += '"'; q += c; }
	return q + "\"";
}

std::string logHeader(const std::vector<std::string>& paths, char sep) {
	time_t t = time(NULL);
	tm b;
	localtime_r(&t, &b);
	std::string s = quoted(std::string(sep == '\t' ? "(PDH-TSV 4.0) (" : "(PDH-CSV 4.0) (") + b.tm_zone + ")(" + std::to_string(-b.tm_gmtoff / 60) + ")");
	for (auto& p : paths) s += sep + quoted(p);
	return s + "\r\n";
}

std::string logRow(double when, const std::vector<double>& values, char sep) {
	time_t t = (time_t)when;
	tm b;
	char d[64], ms[16];
	localtime_r(&t, &b);
	strftime(d, sizeof(d), "%m/%d/%Y %H:%M:%S", &b);
	snprintf(ms, sizeof(ms), ".%03d", (int)((when - (double)t) * 1000));
	std::string s = quoted(std::string(d) + ms);
	for (double v : values) {
		char n[64];
		if (std::isnan(v)) strcpy(n, " "); else snprintf(n, sizeof(n), "%.12g", v);
		s += sep + quoted(n);
	}
	return s + "\r\n";
}

static std::vector<std::string> fields(const std::string& l, char sep) {
	std::vector<std::string> v(1);
	bool q = false;
	for (size_t i = 0; i < l.size(); i++) {
		const char c = l[i];
		if (q) { if (c == '"' && i + 1 < l.size() && l[i + 1] == '"') { v.back() += '"'; i++; } else if (c == '"') q = false; else v.back() += c; }
		else if (c == '"') q = true;
		else if (c == sep) v.emplace_back();
		else if (c != '\r') v.back() += c;
	}
	return v;
}

bool parseLog(const std::string& text, LogData& out, std::string& err) {
	out = LogData();
	auto all = lines(text);
	if (all.empty()) { err = "Die Datei ist leer."; return false; }
	const char sep = all[0].find("PDH-TSV") != std::string::npos ? '\t' : ',';
	auto head = fields(all[0], sep);
	if (all[0].find("(PDH-") == std::string::npos || head.size() < 2) { err = "Die Datei ist kein Leistungsprotokoll im Textformat (CSV, TSV)."; return false; }
	out.paths.assign(head.begin() + 1, head.end());
	for (size_t i = 1; i < all.size(); i++) {
		auto f = fields(all[i], sep);
		tm b;
		memset(&b, 0, sizeof(b));
		const char* rest = f[0].empty() ? NULL : strptime(f[0].c_str(), "%m/%d/%Y %H:%M:%S", &b);
		if (!rest) continue;
		b.tm_isdst = -1;
		out.times.push_back((double)mktime(&b) + atof(rest));
		std::vector<double> row;
		for (size_t c = 0; c < out.paths.size(); c++) {
			char* end = NULL;
			const char* s = c + 1 < f.size() ? f[c + 1].c_str() : "";
			const double v = strtod(s, &end);
			row.push_back(end == s ? NAN : v);
		}
		out.rows.push_back(row);
	}
	if (out.rows.size() < 2) { err = "Die Protokolldatei enthält weniger als zwei Datensätze."; return false; }
	return true;
}

// ---------------------------------------------------------------------
// Einstellungen
// ---------------------------------------------------------------------
static std::string esc(const std::string& t) { std::string r; for (char c : t) { if (c == '\\') r += "\\\\"; else if (c == '\n') r += "\\n"; else if (c != '\r') r += c; } return r; }
static std::string unesc(const std::string& t) {
	std::string r;
	for (size_t i = 0; i < t.size(); i++) {
		if (t[i] == '\\' && i + 1 < t.size() && (t[i + 1] == 'n' || t[i + 1] == '\\')) { i++; r += t[i] == 'n' ? '\n' : t[i]; } else r += t[i];
	}
	return r;
}

std::string serialize(const Config& c) {
	std::ostringstream o;
	o.imbue(std::locale::classic());
	o.precision(12);
	o << "# Leistungsprotokolle und Warnungen (ice2k), geschrieben von perfmon\n"
	  << "name=" << esc(c.name) << "\ncomment=" << esc(c.comment) << "\nalert=" << c.alert << "\ninterval=" << c.interval
	  << "\nfolder=" << esc(c.folder) << "\nbase=" << esc(c.base) << "\nsuffix=" << c.suffix << "\nsuffixformat=" << c.suffixFormat
	  << "\nserial=" << c.serial << "\ntsv=" << c.tsv << "\nmaxkb=" << c.maxKB
	  << "\nstart=" << (int)c.start << "\nstartat=" << c.startAt << "\nstop=" << (int)c.stop << "\nstopat=" << c.stopAt
	  << "\nstopafter=" << c.stopAfter << "\nrestart=" << c.restart << "\nstopcommand=" << esc(c.stopCommand)
	  << "\neventlog=" << c.toEventLog << "\nstartlog=" << c.startLog << "\nstartlogid=" << esc(c.startLogId)
	  << "\nrun=" << c.runProgram << "\nprogram=" << esc(c.program) << "\nusertext=" << esc(c.userText) << "\n";
	for (auto& k : c.counters) o << "counter=" << (k.over ? ">" : "<") << k.limit << " " << esc(k.path) << "\n";
	return o.str();
}

bool parseConfig(const std::string& text, Config& c) {
	const std::string id = c.id;
	c = Config();
	c.id = id;
	for (auto& l : lines(text)) {
		size_t e = l.find('=');
		if (l.empty() || l[0] == '#' || e == std::string::npos) continue;
		const std::string k = l.substr(0, e), v = unesc(l.substr(e + 1));
		const long n = atol(v.c_str());
		if (k == "name") c.name = v;
		else if (k == "comment") c.comment = v;
		else if (k == "alert") c.alert = n;
		else if (k == "interval") c.interval = std::max(1L, n);
		else if (k == "folder") c.folder = v;
		else if (k == "base") c.base = v;
		else if (k == "suffix") c.suffix = n;
		else if (k == "suffixformat") c.suffixFormat = v;
		else if (k == "serial") c.serial = n;
		else if (k == "tsv") c.tsv = n;
		else if (k == "maxkb") c.maxKB = n;
		else if (k == "start") c.start = n ? Config::START_AT : Config::START_MANUAL;
		else if (k == "startat") c.startAt = n;
		else if (k == "stop") c.stop = n >= 0 && n <= 3 ? (Config::Stop)n : Config::STOP_MANUAL;
		else if (k == "stopat") c.stopAt = n;
		else if (k == "stopafter") c.stopAfter = n;
		else if (k == "restart") c.restart = n;
		else if (k == "stopcommand") c.stopCommand = v;
		else if (k == "eventlog") c.toEventLog = n;
		else if (k == "startlog") c.startLog = n;
		else if (k == "startlogid") c.startLogId = v;
		else if (k == "run") c.runProgram = n;
		else if (k == "program") c.program = v;
		else if (k == "usertext") c.userText = v;
		else if (k == "counter" && v.size() > 2 && v.find(' ') != std::string::npos) {
			LogCounter x;
			x.over = v[0] != '<';
			std::istringstream in(v.substr(1, v.find(' ') - 1));
			in.imbue(std::locale::classic());
			in >> x.limit;
			x.path = v.substr(v.find(' ') + 1);
			c.counters.push_back(x);
		}
	}
	return !c.name.empty();
}

std::string makeId(const std::string& name) {
	std::string r;
	for (unsigned char c : name) {
		if (isalnum(c) && c < 128) r += c;
		else { char b[8]; snprintf(b, sizeof(b), "_x%02x", c); r += c == ' ' ? "_" : b; }
	}
	return r;
}

std::string fileName(const Config& c, long serial, double when) {
	std::string f = c.folder + "/" + (c.base.empty() ? c.name : c.base);
	if (c.suffix) {
		time_t t = (time_t)when;
		tm b;
		char s[32];
		localtime_r(&t, &b);
		const std::string& x = c.suffixFormat;
		if (x == "nnnnnn") snprintf(s, sizeof(s), "%06ld", serial);
		else strftime(s, sizeof(s), x == "mmddhh" ? "%m%d%H" : x == "yyyyddd" ? "%Y%j" : x == "yyyymm" ? "%Y%m" : x == "yyyymmdd" ? "%Y%m%d" : x == "yyyymmddhh" ? "%Y%m%d%H" : "%m%d%H%M", &b);
		f += std::string("_") + s;
	}
	return f + (c.tsv ? ".tsv" : ".csv");
}

std::string validate(const Config& c, long now) {
	if (c.counters.empty()) return c.alert ? "Sie müssen mindestens einen Leistungsindikator für die Überwachung hinzufügen." : "Fügen Sie mindestens einen Leistungsindikator zum Protokollieren hinzu.";
	if (c.interval > 45L * 86400) return "Das Datenabtastintervall darf nicht größer als 45 Tage sein.";
	if (!c.alert && (c.folder.empty() || c.folder[0] != '/')) return "Geben Sie einen Ordnerpfad für die Protokolldateien ein.";
	if (!c.alert && (c.base.empty() || c.base.find('/') != std::string::npos)) return "Geben Sie einen Protokolldateinamen ein.";
	if (c.stop == Config::STOP_AT && c.stopAt <= now) return "Geben Sie eine Stoppzeit später als die aktuelle Zeit ein.";
	if (c.stop == Config::STOP_AT && c.start == Config::START_AT && c.stopAt <= c.startAt) return "Geben Sie eine Stoppzeit später als die Startzeit ein.";
	if (c.stop == Config::STOP_AFTER && c.stopAfter < c.interval) return "Das Abtastintervall muss kleiner oder gleich der Überwachungssitzung sein.\n\nÄndern Sie das Abtastintervall oder die Zeitplaneigenschaften.";
	if (c.stop == Config::STOP_FULL && c.maxKB <= 0) return "\"Wenn die Protokolldatei voll ist\" verlangt eine beschränkte Dateigröße im Register \"Protokolldateien\".";
	if (c.alert && !c.toEventLog && !c.startLog && !c.runProgram) return "Wählen Sie einen Vorgang.";
	if (c.alert && c.startLog && c.startLogId.empty()) return "Wählen Sie ein Leistungsdatenprotokoll zum Starten.";
	if (c.alert && c.runProgram && c.program.empty()) return "Geben Sie den Namen einer ausführbaren Datei oder einer Befehlsdatei ein.";
	return "";
}

bool alertFires(const LogCounter& c, double v) { return !std::isnan(v) && (c.over ? v > c.limit : v < c.limit); }

} // namespace pd
