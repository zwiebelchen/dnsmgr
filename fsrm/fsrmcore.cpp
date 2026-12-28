// fsrmcore.cpp -- siehe fsrmcore.h
#include "fsrmcore.h"
#include "agent.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <sstream>

namespace fsrm {

const ReportKind REPORT_KINDS[8] = {
	{ "screen", "Dateiprüfungsüberwachung" }, { "group", "Dateien nach Dateigruppe" }, { "owner", "Dateien nach Besitzer" },
	{ "dup", "Doppelte Dateien" }, { "big", "Große Dateien" }, { "quota", "Kontingentverwendung" },
	{ "old", "Lange nicht verwendete Dateien" }, { "recent", "Zuletzt verwendete Dateien" } };

static std::vector<std::string> split(const std::string& s, char sep, bool keepEmpty = false) {
	std::vector<std::string> v;
	std::string cur;
	for (char c : s + sep) if (c == sep) { if (keepEmpty || !cur.empty()) v.push_back(cur); cur.clear(); } else cur += c;
	return v;
}
static std::string join(const std::vector<std::string>& v, const char* sep) { std::string o; for (auto& s : v) o += (o.empty() ? "" : sep) + s; return o; }

std::string Notify::str() const { return std::string(log ? "log" : "") + (log && mail ? "+" : "") + (mail ? "mail" : ""); }
Notify Notify::parse(const std::string& s) { Notify n; n.log = s.find("log") != std::string::npos; n.mail = s.find("mail") != std::string::npos; return n; }

static std::string marks(const std::vector<Mark>& m) { std::string o; for (auto& x : m) o += (o.empty() ? "" : ",") + std::to_string(x.percent) + ":" + x.how.str(); return o; }
static std::vector<Mark> marks(const std::string& s) {
	std::vector<Mark> v;
	for (auto& x : split(s, ',')) { Mark m; m.percent = atoi(x.c_str()); const size_t c = x.find(':'); m.how = Notify::parse(c == std::string::npos ? "" : x.substr(c + 1)); v.push_back(m); }
	return v;
}

std::string Report::schedule() const {
	if (!(days & 0x7f)) return "Nur von Hand";
	static const char* const D[] = { "Mo", "Di", "Mi", "Do", "Fr", "Sa", "So" };
	std::string d;
	if ((days & 0x7f) == 0x7f) d = "Täglich";
	else for (int i = 0; i < 7; i++) if (days >> i & 1) d += (d.empty() ? "" : ", ") + std::string(D[i]);
	char t[32];
	snprintf(t, sizeof t, " %02d:%02d", hour, minute);
	return d + t;
}

std::string Config::format() const {
	std::ostringstream o;
	o << "# Von ice2k (fsrm) geschrieben\n";
	for (auto& x : options) o << "O\t" << x.first << '\t' << x.second << '\n';
	for (auto& g : groups) o << "G\t" << g.name << '\t' << join(g.patterns, "/") << '\n';
	for (auto& t : quotaTemplates) o << "T\t" << t.name << '\t' << t.limit.bytes << '\t' << t.limit.hard << '\t' << marks(t.limit.marks) << '\n';
	for (auto& q : quotas) o << "Q\t" << q.path << '\t' << q.limit.bytes << '\t' << q.limit.hard << '\t' << marks(q.limit.marks) << '\t' << q.from << '\n';
	for (auto& a : autos) o << "A\t" << a.path << '\t' << a.from << '\n';
	for (auto& t : screenTemplates) o << "S\t" << t.name << '\t' << t.rule.active << '\t' << join(t.rule.groups, "/") << '\t' << t.rule.how.str() << '\n';
	for (auto& s : screens) o << "F\t" << s.path << '\t' << s.rule.active << '\t' << join(s.rule.groups, "/") << '\t' << s.rule.how.str() << '\t' << s.from << '\n';
	for (auto& r : reports) o << "R\t" << r.name << '\t' << join(r.paths, "|") << '\t' << join(r.kinds, ",") << '\t' << r.days << '\t' << r.hour << '\t' << r.minute
		<< '\t' << r.bigMb << '\t' << r.oldDays << '\t' << r.recentDays << '\t' << join(r.groups, "/") << '\t' << r.mail << '\n';
	return o.str();
}

State parseState(const std::string& out) {
	State s;
	s.configured = true;
	std::istringstream in(out);
	for (std::string l; std::getline(in, l); ) {
		std::vector<std::string> f = split(l, '\t', true);
		const std::string k = f[0];
		if (k == "N") { s.configured = false; s.conf = Config::defaults(); continue; }
		f.resize(12);
		Config& c = s.conf;
		if (k == "O") c.options[f[1]] = f[2];
		else if (k == "G") c.groups.push_back({ f[1], split(f[2], '/') });
		else if (k == "T") c.quotaTemplates.push_back({ f[1], { strtoull(f[2].c_str(), NULL, 10), f[3] == "1", marks(f[4]) } });
		else if (k == "Q") c.quotas.push_back({ f[1], { strtoull(f[2].c_str(), NULL, 10), f[3] == "1", marks(f[4]) }, f[5] });
		else if (k == "A") c.autos.push_back({ f[1], f[2] });
		else if (k == "S") c.screenTemplates.push_back({ f[1], { f[2] == "1", split(f[3], '/'), Notify::parse(f[4]) } });
		else if (k == "F") c.screens.push_back({ f[1], { f[2] == "1", split(f[3], '/'), Notify::parse(f[4]) }, f[5] });
		else if (k == "R") {
			Report r;
			r.name = f[1]; r.paths = split(f[2], '|'); r.kinds = split(f[3], ',');
			r.days = atoi(f[4].c_str()); r.hour = atoi(f[5].c_str()); r.minute = atoi(f[6].c_str());
			r.bigMb = atoi(f[7].c_str()); r.oldDays = atoi(f[8].c_str()); r.recentDays = atoi(f[9].c_str());
			r.groups = split(f[10], '/'); r.mail = f[11] == "1";
			c.reports.push_back(r);
		}
		else if (k == "U") {
			Usage u;
			u.path = f[1]; u.limit = strtoull(f[2].c_str(), NULL, 10); u.used = atoll(f[3].c_str()); u.hard = f[4] == "hard";
			u.peak = strtoull(f[5].c_str(), NULL, 10); u.peakTime = (time_t)atoll(f[6].c_str()); u.autoBase = f[7]; u.note = f[8];
			s.usage.push_back(u);
		}
		else if (k == "H") s.shares.push_back({ f[1], f[2] });
		else if (k == "L") s.reports.push_back({ f[1], (time_t)atoll(f[2].c_str()), f[3] });
	}
	return s;
}

Config Config::defaults() {
	Config c;
	auto group = [&](const char* n, const char* p) { c.groups.push_back({ n, split(p, ' ') }); };
	group("Audio- und Videodateien", "*.aac *.aif *.aiff *.asf *.avi *.flac *.m3u *.m4a *.m4v *.mkv *.mov *.mp3 *.mp4 *.mpeg *.mpg *.ogg *.opus *.wav *.webm *.wma *.wmv");
	group("Ausführbare Dateien", "*.bat *.cmd *.com *.exe *.hta *.jar *.js *.jse *.msi *.msp *.ps1 *.scr *.vbe *.vbs *.wsf");
	group("Bilddateien", "*.bmp *.dib *.eps *.gif *.heic *.ico *.jpe *.jpeg *.jpg *.png *.psd *.raw *.svg *.tif *.tiff *.webp");
	group("E-Mail-Dateien", "*.eml *.idx *.mbox *.mbx *.msg *.ost *.pst");
	group("Komprimierte Dateien", "*.7z *.arj *.bz2 *.cab *.gz *.iso *.lzh *.rar *.tar *.tgz *.xz *.zip *.zst");
	group("Office-Dateien", "*.accdb *.doc *.docm *.docx *.dot *.dotx *.mdb *.odg *.odp *.ods *.odt *.pdf *.pot *.pps *.ppsx *.ppt *.pptx *.pub *.rtf *.vsd *.vsdx *.xls *.xlsm *.xlsx *.xlt");
	group("Sicherungsdateien", "*.bak *.bck *.bkf *.old");
	group("Systemdateien", "*.acm *.dll *.ocx *.sys *.vxd");
	group("Temporäre Dateien", "*.temp *.tmp ~*");
	group("Textdateien", "*.asc *.log *.md *.text *.txt");
	group("Webseitendateien", "*.asp *.aspx *.css *.htm *.html *.mht *.php *.shtml *.url *.xml");
	auto limit = [&](const char* n, uint64_t mb, bool hard, const char* m) { c.quotaTemplates.push_back({ n, { mb << 20, hard, marks(m) } }); };
	limit("100-MB-Grenze", 100, true, "85:log,95:log,100:log");
	limit("200-MB-Grenze", 200, true, "85:log,95:log,100:log");
	limit("Basisordner mit 5 GB", 5 << 10, true, "85:log,95:log,100:log+mail");
	limit("Freigabe mit 200 GB überwachen", 200 << 10, false, "80:log,100:log+mail");
	limit("Freigabe mit 1 TB überwachen", 1 << 20, false, "80:log,100:log+mail");
	auto rule = [&](const char* n, bool active, const char* g) { c.screenTemplates.push_back({ n, { active, split(g, '/'), Notify() } }); };
	rule("Audio- und Videodateien blockieren", true, "Audio- und Videodateien");
	rule("Ausführbare Dateien blockieren", true, "Ausführbare Dateien");
	rule("Bilddateien blockieren", true, "Bilddateien");
	rule("E-Mail-Dateien blockieren", true, "E-Mail-Dateien");
	rule("Ausführbare Dateien und Systemdateien überwachen", false, "Ausführbare Dateien/Systemdateien");
	return c;
}

std::vector<std::string> Config::patterns(const std::vector<std::string>& names) const {
	std::vector<std::string> v;
	std::set<std::string> seen;
	for (auto& n : names) for (auto& g : groups) if (g.name == n) for (auto& p : g.patterns) if (seen.insert(p).second) v.push_back(p);
	return v;
}

std::string badText(const std::string& s, const char* forbidden) {
	if (s.empty()) return "Geben Sie einen Namen ein.";
	for (unsigned char c : s) if (c < 32 || strchr(forbidden, c)) return "Der Name darf keines dieser Zeichen enthalten: " + std::string(forbidden);
	return "";
}
std::string badPath(const std::string& s) {
	if (s.empty() || s[0] != '/') return "Geben Sie den vollständigen Pfad eines Ordners ein, zum Beispiel /srv/daten.";
	for (unsigned char c : s) if (c < 32 || c == '|') return "Der Pfad enthält ein Zeichen, das hier nicht möglich ist.";
	return "";
}
bool below(const std::string& p, const std::string& top) { return p == top || top == "/" || p.compare(0, top.size() + 1, top + "/") == 0; }

std::string Config::check() const {
	std::set<std::string> names, seen;
	std::string e;
	auto unique = [&](std::set<std::string>& s, const std::string& n, const char* what) { if (!s.insert(n).second) e = std::string(what) + " \"" + n + "\" gibt es bereits."; return e.empty(); };
	for (auto& g : groups) {
		if (!(e = badText(g.name)).empty() || !unique(names, g.name, "Die Dateigruppe")) return e;
		if (g.patterns.empty()) return "Die Dateigruppe \"" + g.name + "\" enthält kein Dateimuster.";
		for (auto& p : g.patterns) if (p == "*" || !badText(p, "/").empty()) return "Das Dateimuster \"" + p + "\" ist nicht möglich.";
	}
	std::set<std::string> qt, st, rn, qp, sp;
	auto lim = [&](const Limit& l) {
		if (l.bytes < 1 << 20) e = "Die Grenze muss mindestens 1 MB betragen.";
		for (auto& m : l.marks) if (m.percent < 1 || m.percent > 200) e = "Ein Schwellenwert liegt zwischen 1 und 200 Prozent.";
		return e.empty();
	};
	auto rul = [&](const Rule& r) {
		if (r.groups.empty()) e = "Wählen Sie mindestens eine Dateigruppe aus.";
		for (auto& g : r.groups) if (!names.count(g)) e = "Die Dateigruppe \"" + g + "\" gibt es nicht mehr.";
		return e.empty();
	};
	for (auto& t : quotaTemplates) if (!(e = badText(t.name)).empty() || !unique(qt, t.name, "Die Vorlage") || !lim(t.limit)) return e;
	for (auto& q : quotas) if (!(e = badPath(q.path)).empty() || !unique(qp, q.path, "Ein Kontingent für") || !lim(q.limit)) return e;
	for (auto& a : autos) {
		if (!(e = badPath(a.path)).empty() || !unique(seen, a.path, "Ein automatisches Kontingent für")) return e;
		if (!qt.count(a.from)) return "Die Vorlage \"" + a.from + "\" gibt es nicht.";
	}
	for (auto& t : screenTemplates) if (!(e = badText(t.name)).empty() || !unique(st, t.name, "Die Vorlage") || !rul(t.rule)) return e;
	for (auto& s : screens) if (!(e = badPath(s.path)).empty() || !unique(sp, s.path, "Eine Dateiprüfung für") || !rul(s.rule)) return e;
	for (auto& r : reports) {
		if (!(e = badText(r.name)).empty() || !unique(rn, r.name, "Den Auftrag")) return e;
		if (r.paths.empty()) return "Fügen Sie mindestens einen Ordner hinzu.";
		for (auto& p : r.paths) if (!(e = badPath(p)).empty()) return e;
		if (r.kinds.empty()) return "Wählen Sie mindestens einen Bericht aus.";
	}
	for (auto& o : options) for (unsigned char c : o.second) if (c < 32) return "Die Optionen enthalten ein ungültiges Zeichen.";
	return "";
}

std::string sizeText(uint64_t b) {
	static const char* const U[] = { "KB", "MB", "GB", "TB" };
	double v = b / 1024.0;
	int i = 0;
	while (v >= 1024 && i < 3) { v /= 1024; i++; }
	char t[40];
	snprintf(t, sizeof t, v == (uint64_t)v ? "%.0f %s" : "%.2f %s", v, U[i]);
	std::string s = t;
	const size_t d = s.find('.');
	if (d != std::string::npos) s[d] = ',';
	return s;
}

bool agent(const Runner& run, const Args& args, const std::string& input, std::string& out, std::string& error) {
	Args a = { "python3", "-c", AGENT };
	a.insert(a.end(), args.begin(), args.end());
	std::string err;
	const int rc = run(a, input, out, err);
	if (rc == 0) return true;
	while (!err.empty() && (err.back() == '\n' || err.back() == ' ')) err.pop_back();
	if (err.size() > 1500) err = "..." + err.substr(err.size() - 1500);
	error = err.empty() ? "Der Vorgang wurde mit dem Code " + std::to_string(rc) + " beendet." : err;
	return false;
}

} // namespace fsrm
