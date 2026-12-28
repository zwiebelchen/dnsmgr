// backupcore.cpp -- siehe backupcore.h
#include "backupcore.h"
#include "agent.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <sstream>

namespace backup {

static std::vector<std::string> split(const std::string& s, char sep, bool keepEmpty = false) {
	std::vector<std::string> v;
	std::string cur;
	for (char c : s + sep) if (c == sep) { if (keepEmpty || !cur.empty()) v.push_back(cur); cur.clear(); } else cur += c;
	return v;
}
static std::string join(const std::vector<std::string>& v, const char* sep) { std::string o; for (auto& s : v) o += (o.empty() ? "" : sep) + s; return o; }
static uint64_t num(const std::string& s) { return strtoull(s.c_str(), NULL, 10); }
static bool below(const std::string& p, const std::string& top) { return p == top || (top == "/" ? p[0] == '/' : p.compare(0, top.size() + 1, top + "/") == 0); }

std::string Medium::typeText() const { return type == "folder" ? net ? "Ordner (Netzwerk)" : "Ordner" : type == "smb" ? "Windows-Freigabe" : type == "sftp" ? "SFTP-Server" : "S3-Speicher"; }

std::string Job::line() const {
	std::ostringstream o;
	o << "J\t" << id << '\t' << name << '\t' << medium << '\t' << join(items, "|") << '\t' << days << '\t' << hour << '\t' << minute
	  << '\t' << daily << '\t' << weekly << '\t' << monthly << '\t' << shadow << '\t' << verify << '\t' << asr << '\n';
	return o.str();
}
std::string Job::schedule() const {
	if (!(days & 127)) return "Nur von Hand";
	static const char* const D[] = { "Mo", "Di", "Mi", "Do", "Fr", "Sa", "So" };
	std::string d;
	if ((days & 127) == 127) d = "Täglich";
	else if ((days & 127) == 31) d = "Mo-Fr";
	else for (int i = 0; i < 7; i++) if (on(i)) d += (d.empty() ? "" : ", ") + std::string(D[i]);
	char t[16];
	snprintf(t, sizeof t, " %02d:%02d", hour, minute);
	return d + t;
}
std::string Job::keepText() const {
	if (!daily && !weekly && !monthly) return "Alle";
	std::string s;
	auto add = [&](int n, const char* one, const char* more) { if (n) s += (s.empty() ? "" : ", ") + std::to_string(n) + (n == 1 ? one : more); };
	add(daily, " Tag", " Tage"); add(weekly, " Woche", " Wochen"); add(monthly, " Monat", " Monate");
	return s;
}
time_t Job::next(time_t now) const {
	struct tm t;
	localtime_r(&now, &t);
	for (int i = 0; i < 8; i++) {
		struct tm x = t;
		x.tm_mday += i; x.tm_hour = hour; x.tm_min = minute; x.tm_sec = 0; x.tm_isdst = -1;
		const time_t c = mktime(&x);
		if (c > now && on((x.tm_wday + 6) % 7)) return c;
	}
	return 0;
}
std::string itemsText(const std::vector<std::string>& items) {
	std::string s, e;
	for (auto& i : items) {
		if (i[0] == '-') e += (e.empty() ? "" : ", ") + i.substr(1);
		else s += (s.empty() ? "" : ", ") + (i == "@system" ? "Systemstatus" : i == "@mail" ? "Exchange-Postfächer" : i == "/" ? "Alles auf diesem Computer" : i);
	}
	return s + (e.empty() ? "" : " (ohne " + e + ")");
}
std::string newId() {
	std::random_device r;
	char b[16];
	snprintf(b, sizeof b, "a%08x", (unsigned)r());
	return b;
}

std::string Result::text() const { return result == "ok" ? "Erfolgreich" : result == "warn" ? "Mit Fehlern abgeschlossen" : result == "stop" ? "Abgebrochen" : result.empty() ? "Noch nicht ausgeführt" : "Fehlgeschlagen"; }

const Medium* State::medium(const std::string& id) const { for (auto& m : media) if (m.id == id) return &m; return NULL; }
std::string State::format() const {
	std::string s;
	for (auto& o : options) s += "O\t" + o.first + "\t" + o.second + "\n";
	for (auto& j : jobs) s += j.line();
	return s;
}

State parseState(const std::string& out) {
	State s;
	std::istringstream in(out);
	for (std::string l; std::getline(in, l); ) {
		std::vector<std::string> f = split(l, '\t', true);
		const std::string k = f[0];
		f.resize(14);
		if (k == "O") s.options[f[1]] = f[2];
		else if (k == "M") s.media.push_back({ f[1], f[2], f[3], f[4], f[5], f[6] == "1" });
		else if (k == "J") {
			Job j;
			j.id = f[1]; j.name = f[2]; j.medium = f[3]; j.items = split(f[4], '|');
			j.days = atoi(f[5].c_str()); j.hour = atoi(f[6].c_str()); j.minute = atoi(f[7].c_str());
			j.daily = atoi(f[8].c_str()); j.weekly = atoi(f[9].c_str()); j.monthly = atoi(f[10].c_str());
			j.shadow = f[11] == "1"; j.verify = f[12] == "1"; j.asr = f[13];
			s.jobs.push_back(j);
		}
		else if (k == "H") {
			Result r;
			r.start = (time_t)num(f[2]); r.end = (time_t)num(f[3]); r.result = f[4]; r.files = num(f[5]); r.bytes = num(f[6]); r.added = num(f[7]);
			r.report = f[8]; r.error = f[9]; r.good = (time_t)num(f[10]);
			s.last[f[1]] = r;
		}
		else if (k == "L") s.reports.push_back(f[1]);
		else if (k == "P") {
			const bool on = f[2] == "1";
			if (f[1] == "restic") s.restic = on; else if (f[1] == "rear") s.rear = on; else if (f[1] == "dc") s.dc = on; else if (f[1] == "mail") s.mail = on;
			else if (f[1] == "busy") s.busy = on; else if (f[1] == "overwrite") s.overwrite = on; else if (f[1] == "host") s.host = f[2];
		}
	}
	return s;
}

std::vector<Entry> parseEntries(const std::string& out) {
	std::vector<Entry> v;
	std::istringstream in(out);
	for (std::string l; std::getline(in, l); ) {
		std::vector<std::string> f = split(l, '\t', true);
		if (f.size() >= 4) v.push_back({ f[0] == "D", f[1], num(f[2]), (time_t)num(f[3]) });
	}
	return v;
}
std::vector<Snapshot> parseSnapshots(const std::string& out) {
	std::vector<Snapshot> v;
	std::istringstream in(out);
	for (std::string l; std::getline(in, l); ) {
		std::vector<std::string> f = split(l, '\t', true);
		if (f.size() < 8 || f[0] != "S") continue;
		Snapshot s;
		s.id = f[1]; s.time = (time_t)num(f[2]); s.host = f[3]; s.name = f[4]; s.asr = f[5] == "1"; s.size = atoll(f[6].c_str()); s.paths = split(f[7], '|');
		v.push_back(s);
	}
	return v;
}
Status parseStatus(const std::string& out) {
	Status s;
	std::istringstream in(out);
	for (std::string l; std::getline(in, l); ) {
		const size_t t = l.find('\t');
		if (t == std::string::npos) continue;
		const std::string k = l.substr(0, t), v = l.substr(t + 1);
		if (k == "what") s.what = v; else if (k == "name") s.name = v; else if (k == "phase") s.phase = v; else if (k == "current") s.current = v;
		else if (k == "result") s.result = v; else if (k == "report") s.report = v; else if (k == "percent") s.percent = atoi(v.c_str()); else if (k == "errors") s.errors = atoi(v.c_str());
		else if (k == "files") s.files = num(v); else if (k == "total_files") s.totalFiles = num(v); else if (k == "bytes") s.bytes = num(v); else if (k == "total_bytes") s.totalBytes = num(v);
		else if (k == "started") s.started = (time_t)num(v); else if (k == "finished") s.finished = (time_t)num(v);
	}
	return s;
}

// ---------------------------------------------------------------------
bool Selection::inherited(const std::string& path) const {
	size_t best = 0;
	bool on = false;
	for (auto& m : marks) if (below(path, m.first) && m.first.size() >= best) { best = m.first.size(); on = m.second; }
	return on;
}
Selection::Check Selection::state(const std::string& path) const {
	const bool on = inherited(path);
	for (auto& m : marks) if (m.first != path && below(m.first, path) && m.second != on) return PARTIAL;
	return on ? ON : OFF;
}
void Selection::set(const std::string& path, bool on) {
	for (auto i = marks.begin(); i != marks.end(); ) if (below(i->first, path)) i = marks.erase(i); else ++i;
	if (inherited(path) != on) marks[path] = on;
}
bool Selection::empty() const { for (auto& m : marks) if (m.second) return false; return true; }
bool Selection::hasExceptions() const { for (auto& m : marks) if (!m.second) return true; return false; }
std::vector<std::string> Selection::included() const { std::vector<std::string> v; for (auto& m : marks) if (m.second) v.push_back(m.first); return v; }
std::vector<std::string> Selection::items() const {
	std::vector<std::string> v = included();
	for (auto& m : marks) if (!m.second) v.push_back("-" + m.first);
	return v;
}
void Selection::load(const std::vector<std::string>& items) {
	marks.clear();
	for (auto& i : items) if (i[0] == '-') marks[i.substr(1)] = false; else marks[i] = true;
}
std::string joinPath(const std::string& dir, const std::string& name) { return dir == "/" ? "/" + name : dir + "/" + name; }

std::string sizeText(uint64_t b) {
	static const char* const U[] = { "KB", "MB", "GB", "TB" };
	if (b < 1024) return std::to_string(b) + " Byte";
	double v = b / 1024.0;
	int i = 0;
	while (v >= 1024 && i < 3) { v /= 1024; i++; }
	char t[40];
	snprintf(t, sizeof t, "%.1f %s", v, U[i]);
	if (char* d = strchr(t, '.')) *d = ',';
	return t;
}
std::string badName(const std::string& s) {
	if (s.empty()) return "Geben Sie einen Namen ein.";
	for (unsigned char c : s) if (c < 32 || c == '|') return "Der Name enthält ein Zeichen, das hier nicht möglich ist.";
	return "";
}

bool agent(const Runner& run, const Args& args, const std::string& input, std::string& out, std::string& error) {
	Args a = { "/usr/bin/python3", "-c", AGENT };
	a.insert(a.end(), args.begin(), args.end());
	std::string err;
	const int rc = run(a, input, out, err);
	if (rc == 0) return true;
	while (!err.empty() && (err.back() == '\n' || err.back() == ' ')) err.pop_back();
	if (err.size() > 1500) err = "..." + err.substr(err.size() - 1500);
	error = err.empty() ? "Der Vorgang wurde mit dem Code " + std::to_string(rc) + " beendet." : err;
	return false;
}

} // namespace backup
