// shadowcore.cpp -- siehe shadowcore.h
#include "shadowcore.h"
#include "shadowscript.h"
#include "versionscript.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace shadow {

static const char* const DAY_EN[] = { "Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun" };
static const char* const DAY_DE[] = { "Mo", "Di", "Mi", "Do", "Fr", "Sa", "So" };
static const char* const SMB_CONF = "/etc/samba/smb.conf";

static std::string trim(const std::string& s) {
	const size_t a = s.find_first_not_of(" \t\r\n");
	return a == std::string::npos ? "" : s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}
static std::string lower(std::string s) { for (char& c : s) if (c >= 'A' && c <= 'Z') c += 32; return s; }
static std::vector<std::string> split(const std::string& s, const char* sep) {
	std::vector<std::string> v;
	std::string cur;
	for (char c : s) if (strchr(sep, c)) { v.push_back(cur); cur.clear(); } else cur += c;
	v.push_back(cur);
	return v;
}
static std::vector<std::string> lines(const std::string& s) {
	std::vector<std::string> v;
	std::istringstream in(s);
	for (std::string l; std::getline(in, l); ) v.push_back(l);
	return v;
}

// ---------------------------------------------------------------------
// Zeitplan
// ---------------------------------------------------------------------
std::string Schedule::calendar() const {
	std::string d;
	for (int i = 0; i < 7; i++) if (days >> i & 1) d += (d.empty() ? "" : ",") + std::string(DAY_EN[i]);
	char t[48];
	snprintf(t, sizeof t, " *-*-* %02d:%02d:00", hour, minute);
	return d + t;
}

std::string Schedule::text() const {
	std::string d;
	if ((days & 0x7f) == 0x7f) d = "Täglich";
	else for (int i = 0; i < 7; i++) {
		if (!(days >> i & 1)) continue;
		int e = i;
		while (e + 1 < 7 && days >> (e + 1) & 1) e++;
		d += (d.empty() ? "" : ", ") + std::string(DAY_DE[i]);
		if (e >= i + 2) { d += std::string("-") + DAY_DE[e]; i = e; }
	}
	char t[32];
	snprintf(t, sizeof t, " %02d:%02d", hour, minute);
	return d + t;
}

bool Schedule::parse(const std::string& c, Schedule& out) {
	char d[64];
	int h, m;
	if (sscanf(c.c_str(), "%63s *-*-* %d:%d", d, &h, &m) != 3 || h < 0 || h > 23 || m < 0 || m > 59) return false;
	Schedule s;
	s.days = 0; s.hour = h; s.minute = m;
	for (auto& w : split(d, ",")) {
		int i = 0;
		while (i < 7 && w != DAY_EN[i]) i++;
		if (i == 7) return false;
		s.days |= 1 << i;
	}
	out = s;
	return true;
}

std::vector<Schedule> defaultSchedule() {
	Schedule a, b;
	b.hour = 12;
	return { a, b };
}

time_t nextRun(const std::vector<Schedule>& list, time_t now) {
	time_t best = 0;
	for (auto& s : list) for (int i = 0; i <= 7; i++) {
		struct tm t;
		localtime_r(&now, &t);
		t.tm_mday += i; t.tm_hour = s.hour; t.tm_min = s.minute; t.tm_sec = 0; t.tm_isdst = -1;
		const time_t c = mktime(&t);
		if (c <= now || !(s.days >> ((t.tm_wday + 6) % 7) & 1)) continue;
		if (!best || c < best) best = c;
		break;
	}
	return best;
}

// ---------------------------------------------------------------------
// Volumes
// ---------------------------------------------------------------------
std::string Volume::reason() const {
	if (possible()) return "";
	if (why == "btrfs-progs") return "Auf dem Server fehlt das Paket btrfs-progs.";
	if (why == "thick") return "Der LVM-Datenträger liegt nicht in einem Thin-Pool. Gewöhnliche LVM-Snapshots\nbremsen jeden Schreibzugriff und werden ungültig, sobald ihr Platz voll ist.";
	return "Das Dateisystem " + fstype + " kennt keine Schattenkopien. \"Daten umziehen...\" bringt Ihre\nOrdner auf eine leere Festplatte mit btrfs.";
}

std::vector<Volume> parseProbe(const std::string& out) {
	std::vector<Volume> v;
	for (auto& l : lines(out)) {
		const std::vector<std::string> f = split(l, "\t");
		if (f[0] == "V" && f.size() >= 9) {
			Volume x;
			x.mount = f[1]; x.fstype = f[2];
			if (f[3] != "-") x.kind = f[3];
			if (f[4] != "-") x.why = f[4];
			x.enabled = f[5] == "1";
			x.dir = f[6];
			x.size = strtoull(f[7].c_str(), NULL, 10);
			x.avail = strtoull(f[8].c_str(), NULL, 10);
			v.push_back(x);
		} else if (v.empty() || f.size() < 2) continue;
		else if (f[0] == "C") { if (copyTime(f[1])) v.back().copies.insert(v.back().copies.begin(), f[1]); }
		else if (f[0] == "S") {
			const size_t e = f[1].find('=');
			const std::string k = f[1].substr(0, e), val = e == std::string::npos ? "" : f[1].substr(e + 1);
			Schedule s;
			if (k == "MAX") v.back().maxCopies = atoi(val.c_str());
			else if (k == "MINFREE") v.back().minFree = atoi(val.c_str());
			else if (k == "SCHEDULE" && Schedule::parse(val, s)) v.back().schedule.push_back(s);
		}
	}
	for (auto& x : v) if (!x.enabled) x.schedule = defaultSchedule();
	return v;
}

time_t copyTime(const std::string& n) {
	struct tm t = {};
	int len = 0;
	if (sscanf(n.c_str(), "@GMT-%4d.%2d.%2d-%2d.%2d.%2d%n", &t.tm_year, &t.tm_mon, &t.tm_mday, &t.tm_hour, &t.tm_min, &t.tm_sec, &len) != 6 || len != 24 || n.size() != 24) return 0;
	t.tm_year -= 1900; t.tm_mon--;
	return timegm(&t);
}

// ---------------------------------------------------------------------
// smb.conf
// ---------------------------------------------------------------------
// Samba unterscheidet bei Namen weder Groß- und Kleinschreibung noch Leerraum
static std::string normKey(const std::string& s) { std::string r; for (char c : lower(s)) if (c != ' ' && c != '\t') r += c; return r; }

struct Line { std::string key, value; bool section = false; };
static Line parseLine(const std::string& raw) {
	Line l;
	const std::string s = trim(raw);
	if (s.empty() || s[0] == '#' || s[0] == ';') return l;
	if (s[0] == '[') { l.section = true; l.value = trim(s.substr(1, s.find(']') - 1)); return l; }
	const size_t e = s.find('=');
	if (e == std::string::npos) return l;
	l.key = normKey(s.substr(0, e));
	l.value = trim(s.substr(e + 1));
	if (l.value.size() > 1 && l.value[0] == '"' && l.value.back() == '"') l.value = l.value.substr(1, l.value.size() - 2);
	return l;
}
static bool truthy(const std::string& v) { const std::string s = lower(v); return s == "yes" || s == "true" || s == "1" || s == "on"; }

std::vector<Share> sharesOf(const std::string& conf) {
	std::vector<Share> out;
	Share cur;
	bool skip = true;
	auto flush = [&] { if (!skip && !cur.path.empty() && cur.path[0] == '/' && cur.path.find('%') == std::string::npos) out.push_back(cur); };
	for (auto& raw : lines(conf)) {
		const Line l = parseLine(raw);
		if (l.section) {
			flush();
			cur = Share(); cur.name = l.value;
			const std::string n = lower(l.value);
			skip = n == "global" || n == "homes" || n == "printers" || n == "print$" || n == "sysvol" || n == "netlogon";
		}
		else if (l.key == "path" || l.key == "directory") cur.path = l.value;
		else if ((l.key == "printable" || l.key == "printok" || l.key == "msdfsroot") && truthy(l.value)) skip = true;
	}
	flush();
	return out;
}

bool ownDir(const std::string& d) {
	const std::string end = "/.shadowcopy", lvm = "/var/lib/ice2k/shadowcopy/";
	return (d.size() >= end.size() && d.compare(d.size() - end.size(), end.size(), end) == 0) || d.compare(0, lvm.size(), lvm) == 0;
}

static std::vector<std::string> modules(const std::string& v) {
	std::vector<std::string> o;
	for (auto& m : split(v, " ,\t")) if (!m.empty()) o.push_back(m);
	return o;
}
static std::string joined(const std::vector<std::string>& v) { std::string o; for (auto& s : v) o += (o.empty() ? "" : " ") + s; return o; }

static bool ownKey(const std::string& k) { return k == "shadow:snapdir" || k == "shadow:mountpoint" || k == "shadow:basedir"; }

// Einen Abschnitt umschreiben; t == NULL: austragen
static void rewrite(std::vector<std::string>& s, const Target* t, const std::string& defaultVfs) {
	bool has = false, foreign = false, own = false;
	std::vector<std::string> mods = modules(defaultVfs);
	for (auto& raw : s) {
		const Line l = parseLine(raw);
		if (l.key == "vfsobjects" || l.key == "vfsobject") { mods = modules(l.value); has = true; }
		if (l.key == "shadow:snapdir") (ownDir(l.value) ? own : foreign) = true;
	}
	// FSRVP shares have their own snapshot provider; never overwrite it
	// when the older volume-based Previous Versions configuration changes.
	if (std::find(mods.begin(), mods.end(), "snapper") != mods.end() ||
	    std::find(mods.begin(), mods.end(), "shell_snap") != mods.end()) return;
	const bool loaded = has && std::find(mods.begin(), mods.end(), "shadow_copy2") != mods.end();
	// Von Hand eingerichtet (auch ohne snapdir, dann gilt die Vorgabe .snapshots)
	if (foreign || (loaded && !own)) return;
	if (!t && !own) return;
	mods.erase(std::remove(mods.begin(), mods.end(), "shadow_copy2"), mods.end());
	const bool same = mods == modules(defaultVfs);
	std::vector<std::string> out;
	for (auto& raw : s) {
		const Line l = parseLine(raw);
		if (ownKey(l.key) || l.key == "vfsobjects" || l.key == "vfsobject") continue;
		out.push_back(raw);
	}
	// Neue Zeilen vor die Leerzeilen und Kommentare am Ende, die zum nächsten
	// Abschnitt gehören
	size_t at = out.size();
	while (at > 1 && (trim(out[at - 1]).empty() || strchr("#;", trim(out[at - 1])[0]))) at--;
	std::vector<std::string> add;
	if (t) {
		mods.push_back("shadow_copy2");
		add = { "\tvfs objects = " + joined(mods), "\tshadow:snapdir = " + t->dir, "\tshadow:mountpoint = " + t->mount, "\tshadow:basedir = " + t->mount };
	} else if (!same) add = { "\tvfs objects = " + joined(mods) };
	out.insert(out.begin() + at, add.begin(), add.end());
	s = out;
}

std::string applyShares(const std::string& conf, const std::vector<Target>& targets, const std::string& defaultVfs) {
	std::vector<std::vector<std::string> > sections(1);
	std::vector<std::string> names(1);
	for (auto& raw : lines(conf)) {
		const Line l = parseLine(raw);
		if (l.section) { sections.emplace_back(); names.push_back(l.value); }
		sections.back().push_back(raw);
	}
	std::string out;
	for (size_t i = 0; i < sections.size(); i++) {
		const Target* t = NULL;
		for (auto& x : targets) if (lower(x.share) == lower(names[i])) t = &x;
		if (i && lower(names[i]) != "global") rewrite(sections[i], t, defaultVfs);
		for (auto& l : sections[i]) out += l + "\n";
	}
	return out;
}

// ---------------------------------------------------------------------
// Aktionen
// ---------------------------------------------------------------------
static bool script(const Runner& run, const Args& args, std::string& out, std::string& error, bool feed = false) {
	Args a = { "sh", "-c", SHADOW_SCRIPT, "ice2k-shadowcopy" };
	a.insert(a.end(), args.begin(), args.end());
	std::string err;
	const int rc = run(a, feed ? SHADOW_SCRIPT : "", out, err);
	if (rc == 0) return true;
	error = trim(err).empty() ? "Der Vorgang wurde mit dem Code " + std::to_string(rc) + " beendet." : trim(err);
	return false;
}

// Wirksames "vfs objects" ohne eigene Angabe der Freigabe
static std::string defaultVfs(const Runner& run) {
	std::string out, err, role;
	run({ "testparm", "-s", "--parameter-name=vfs objects" }, "", out, err);
	const std::string v = joined(modules(trim(out)));
	if (!v.empty()) return v;
	run({ "testparm", "-s", "--parameter-name=server role" }, "", role, err);
	return lower(role).find("active directory") != std::string::npos ? "dfs_samba4 acl_xattr" : "";
}

static bool readConf(const Runner& run, std::string& conf) { std::string e; conf.clear(); return run({ "cat", SMB_CONF }, "", conf, e) == 0; }

static bool locate(const Runner& run, const std::vector<Share>& shares, std::vector<std::string>& mounts, std::string& error) {
	mounts.clear();
	if (shares.empty()) return true;
	Args a = { "where" };
	for (auto& s : shares) a.push_back(s.path);
	std::string out;
	if (!script(run, a, out, error)) return false;
	mounts = lines(out);
	mounts.resize(shares.size(), "-");
	return true;
}

static bool versionScript(const Runner& run, const Args& args, std::string& out, std::string& error, bool feed = false) {
	Args a = { "python3", "-c", VERSION_SCRIPT };
	a.insert(a.end(), args.begin(), args.end());
	std::string err;
	const int rc = run(a, feed ? VERSION_SCRIPT : "", out, err);
	if (rc == 0) return true;
	error = trim(err).empty() ? "Der Vorgang wurde mit dem Code " + std::to_string(rc) + " beendet." : trim(err);
	return false;
}

Versions parseVersions(const std::string& status) {
	Versions v;
	for (auto& l : lines(status)) {
		const size_t t = l.find('\t');
		if (t == std::string::npos) continue;
		const std::string k = l.substr(0, t), x = l.substr(t + 1);
		const long long n = atoll(x.c_str());
		if (k == "ON") v.on = n; else if (k == "ACTIVE") v.active = n;
		else if (k == "DAYS") v.days = (int)n; else if (k == "COPIES") v.copies = (int)n; else if (k == "GB") v.gb = (int)n;
		else if (k == "MODE") v.all = x == "und"; else if (k == "MAXMB") v.maxMb = (int)n; else if (k == "SKIP") v.skip = x;
		else if (k == "FILES") v.files = n; else if (k == "VERSIONS") v.count = n; else if (k == "BYTES") v.bytes = n;
	}
	return v;
}

bool loadVersions(const Runner& run, const Volume& v, Versions& out, std::string& error) {
	std::string s;
	if (!versionScript(run, { "status", v.mount }, s, error)) return false;
	out = parseVersions(s);
	return true;
}

bool updateVersions(const Runner& run, const std::string& mount, std::string& error) { std::string out; return versionScript(run, { "update", mount }, out, error, true); }

bool setVersions(const Runner& run, const Volume& v, const Versions& s, std::string& error) {
	std::string out;
	if (!s.on) return versionScript(run, { "disable", v.mount }, out, error);
	return versionScript(run, { "enable", v.mount, std::to_string(s.days), std::to_string(s.copies), std::to_string(s.gb), s.all ? "und" : "oder", std::to_string(s.maxMb), s.skip }, out, error, true);
}

// Zeile mit Tabulatoren; %XX wie in emit() des Skripts
static std::vector<std::string> decoded(const std::string& line) {
	std::vector<std::string> f(1);
	for (size_t i = 0; i < line.size(); i++) {
		if (line[i] == '\t') f.emplace_back();
		else if (line[i] == '%' && i + 2 < line.size()) { f.back() += (char)strtol(line.substr(i + 1, 2).c_str(), nullptr, 16); i += 2; }
		else f.back() += line[i];
	}
	return f;
}
std::vector<VersionedFile> parseFiles(const std::string& out) {
	std::vector<VersionedFile> v;
	for (auto& l : lines(out)) {
		const auto f = decoded(l);
		if (f.size() != 7) continue;
		VersionedFile x;
		x.path = f[0]; x.count = atoi(f[1].c_str()); x.last = (time_t)atoll(f[2].c_str()); x.owner = f[3]; x.exists = f[4] == "1"; x.bytes = atoll(f[5].c_str());
		std::istringstream in(f[6]);
		for (std::string n; std::getline(in, n, '|');) if (!n.empty()) x.savers.push_back(n);
		v.push_back(x);
	}
	return v;
}
std::vector<FileVersion> parseFileVersions(const std::string& out) {
	std::vector<FileVersion> v;
	for (auto& l : lines(out)) {
		const auto f = decoded(l);
		if (f.size() != 7) continue;
		FileVersion x;
		x.snapshot = f[0] == "S"; x.label = f[1]; x.bytes = atoll(f[2].c_str()); x.saved = (time_t)atoll(f[3].c_str()); x.owner = f[4]; x.saver = f[5]; x.current = f[6] == "1";
		v.push_back(x);
	}
	return v;
}
bool listFiles(const Runner& run, const std::string& mount, const std::string& folder, std::vector<VersionedFile>& out, std::string& error) {
	std::string s;
	if (!versionScript(run, { "files", mount, folder }, s, error)) return false;
	out = parseFiles(s);
	return true;
}
bool listVersions(const Runner& run, const std::string& mount, const std::string& file, std::vector<FileVersion>& out, std::string& error) {
	std::string s;
	if (!versionScript(run, { "versions", mount, file }, s, error)) return false;
	out = parseFileVersions(s);
	return true;
}
bool restoreVersion(const Runner& run, const std::string& mount, const std::string& label, const std::string& file, bool force, std::string& openBy, std::string& error) {
	std::string out;
	Args a = { "restore", mount, label, file };
	if (force) a.push_back("trotzdem");
	openBy.clear();
	if (versionScript(run, a, out, error)) return true;
	if (error.compare(0, 6, "OFFEN ") == 0) { openBy = error.substr(6); error.clear(); }
	return false;
}
bool deleteVersions(const Runner& run, const std::string& mount, const std::vector<std::pair<std::string, std::string> >& what, std::string& error) {
	std::string in, out, err;
	for (auto& w : what) in += w.first + "\t" + w.second + "\n";
	const int rc = run({ "python3", "-c", VERSION_SCRIPT, "delete", mount }, in, out, err);
	if (rc == 0) return true;
	error = trim(err).empty() ? "Die Versionen ließen sich nicht löschen." : trim(err);
	return false;
}

bool load(const Runner& run, std::vector<Volume>& v, std::string& error) {
	std::string out, conf;
	if (!script(run, { "probe" }, out, error)) return false;
	v = parseProbe(out);
	if (!readConf(run, conf)) return true;              // ohne Samba keine Freigaben
	const std::vector<Share> shares = sharesOf(conf);
	std::vector<std::string> mounts;
	if (!locate(run, shares, mounts, error)) return false;
	for (size_t i = 0; i < mounts.size(); i++) for (auto& x : v) if (x.mount == mounts[i]) x.shares.push_back(shares[i].name);
	return true;
}

bool syncShares(const Runner& run, std::string& error, const std::string& except) {
	std::string out, conf, err;
	if (!readConf(run, conf)) return true;
	if (!script(run, { "probe" }, out, error)) return false;
	const std::vector<Share> shares = sharesOf(conf);
	std::vector<std::string> mounts;
	if (!locate(run, shares, mounts, error)) return false;
	std::vector<Target> t;
	const std::vector<Volume> vols = parseProbe(out);
	for (size_t i = 0; i < mounts.size(); i++) for (auto& v : vols)
		if (v.enabled && v.possible() && v.mount == mounts[i] && v.mount != except) t.push_back({ shares[i].name, v.mount, v.dir });
	const std::string neu = applyShares(conf, t, defaultVfs(run));
	if (neu == conf || neu == conf + "\n") return true;
	// Erst prüfen, dann ersetzen: Eine fehlerhafte smb.conf legt alle
	// Freigaben still. "cat >" erhält Rechte und Verweise der Datei; der
	// vorige Stand bleibt daneben liegen.
	if (run({ "sh", "-c", "t=\"$1.ice2k-neu\"; umask 077; cat >\"$t\" && { ! command -v testparm >/dev/null || testparm -s \"$t\" >/dev/null 2>&1; } "
	                      "&& cp -p \"$1\" \"$1.ice2k-shadowcopy\" && cat \"$t\" >\"$1\"; r=$?; rm -f /etc/samba/smb.conf.ice2k-neu; exit $r", "sh", SMB_CONF }, neu, out, err) != 0) {
		error = "Die Datei " + std::string(SMB_CONF) + " konnte nicht geändert werden.\n" + trim(err);
		return false;
	}
	run({ "smbcontrol", "all", "reload-config" }, "", out, err);
	return true;
}

bool enable(const Runner& run, const Volume& v, std::string& error) {
	Args a = { "enable", v.mount, std::to_string(v.maxCopies), std::to_string(v.minFree) };
	for (auto& s : v.schedule) a.push_back(s.calendar());
	std::string out;
	return script(run, a, out, error, true) && syncShares(run, error);
}

bool disable(const Runner& run, const Volume& v, std::string& error) {
	std::string out, ignore;
	// Dateiversionen brauchen die Schattenkopien und gehen mit ihnen
	Versions x;
	if (v.kind == "btrfs" && loadVersions(run, v, x, ignore) && x.on) { x.on = false; if (!setVersions(run, v, x, error)) return false; }
	// Zuerst die Freigaben, sonst zeigen sie auf einen Ordner, den es nicht gibt
	return syncShares(run, error, v.mount) && script(run, { "disable", v.mount }, out, error);
}

bool create(const Runner& run, const Volume& v, std::string& error) { std::string o; return script(run, { "create", v.mount }, o, error); }
bool remove(const Runner& run, const Volume& v, const std::string& c, std::string& error) { std::string o; return script(run, { "delete", v.mount, c }, o, error); }

// ---------------------------------------------------------------------
// FSRVP: exact Snapper config per share, never mix snapshot providers.
// ---------------------------------------------------------------------
static constexpr const char* VSS_MARKER = "# ice2k-fsrvp: managed";
static bool hasModule(const std::vector<std::string>& mods, const std::string& name) {
	return std::find(mods.begin(),mods.end(),name)!=mods.end();
}
static bool otherSnapshot(const std::vector<std::string>& mods) {
	return hasModule(mods,"shadow_copy") || hasModule(mods,"shadow_copy2") ||
	       hasModule(mods,"shell_snap") || hasModule(mods,"btrfs") || hasModule(mods,"zfs_fsrvp");
}
static bool safeConfigName(const std::string& s) {
	return !s.empty() && s.size()<=64 && s[0]!='-' && s.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-")==std::string::npos;
}
std::vector<std::pair<std::string,std::string>> parseSnapperConfigs(const std::string& csv) {
	std::vector<std::pair<std::string,std::string>> out;
	for (const auto& line : lines(csv)) {
		std::vector<std::string> fields; std::string value; bool quoted=false;
		for (size_t i=0;i<line.size();++i) {
			char c=line[i];
			if (c=='"') {
				if (quoted && i+1<line.size() && line[i+1]=='"') { value+='"'; ++i; }
				else quoted=!quoted;
			} else if (c==','&&!quoted) { fields.push_back(value); value.clear(); }
			else value+=c;
		}
		fields.push_back(value);
		if (!quoted && fields.size()==2 && safeConfigName(fields[0]) &&
		    !fields[1].empty() && fields[1][0]=='/' && fields[1].find_first_of("\r\n\t")==std::string::npos)
			out.emplace_back(fields[0],fields[1]);
	}
	return out;
}

struct VssSection {
	std::vector<std::string> raw;
	std::string name;
};
static std::vector<VssSection> vssSections(const std::string& conf) {
	std::vector<VssSection> sections(1);
	for (const auto& raw : lines(conf)) {
		auto l=parseLine(raw);
		if (l.section) { sections.emplace_back(); sections.back().name=lower(l.value); }
		sections.back().raw.push_back(raw);
	}
	return sections;
}
static std::vector<std::string> sectionMods(const VssSection& s, const std::string& def) {
	auto mods=modules(def);
	for (const auto& raw:s.raw) {
		auto l=parseLine(raw);
		if (l.key=="vfsobjects" || l.key=="vfsobject") mods=modules(l.value);
	}
	return mods;
}
static bool managedVss(const VssSection& s) {
	return std::any_of(s.raw.begin(),s.raw.end(),[](const std::string& l){return trim(l)==VSS_MARKER;});
}
static bool registrySettings(const std::vector<VssSection>& sections, bool& active, std::string& error) {
	int globals=0, registry=0, include=0;
	for (const auto& s:sections) {
		if (s.name=="global") ++globals;
		for (const auto& raw:s.raw) {
			auto l=parseLine(raw);
			if (l.key=="include") {
				if (s.name!="global" || lower(l.value)!="registry") {
					error="Externe smb.conf-Includes bitte manuell konfigurieren; keine automatische Änderung."; return false;
				}
				++include;
			}
			if (s.name=="global" && l.key=="registryshares") {
				if (!truthy(l.value)) { error="registry shares ist explizit deaktiviert."; return false; }
				++registry;
			}
			if (l.key=="configbackend") { error="Explizites config backend wird nicht automatisch geändert."; return false; }
		}
	}
	if (globals!=1 || registry>1 || include>1 || registry!=include) {
		error="Genau ein [global]-Abschnitt und entweder beide oder keine Registry-Einstellungen erforderlich."; return false;
	}
	active=registry==1; return true;
}
bool planVss(const std::string& conf, const std::string& share, const std::string& defaultVfs,
             bool enable, std::string& result, std::string& error) {
	auto sections=vssSections(conf);
	auto eligible=sharesOf(conf);
	if (std::count_if(eligible.begin(),eligible.end(),[&](const Share& s){return lower(s.name)==lower(share);})!=1) {
		error="Keine eindeutige normale Dateifreigabe."; return false;
	}
	bool registry=false;
	if (enable && !registrySettings(sections,registry,error)) return false;
	int found=0;
	for (auto& s:sections) {
		if (s.name=="global" && enable&&!registry) {
			s.raw.push_back("\tregistry shares = yes");
			s.raw.push_back("\tinclude = registry");
		}
		if (s.name!=lower(share)) continue;
		++found;
		auto mods=sectionMods(s,defaultVfs);
		const bool has=hasModule(mods,"snapper"), managed=managedVss(s);
		if (enable) {
			if (otherSnapshot(mods) || has || managed) { error="Andere Snapshot-VFS oder bereits vorhandene Snapper-Konfiguration; nicht überschreiben."; return false; }
			mods.push_back("snapper");
		} else {
			if (!managed || !has) { error="Nur von ice2k aktivierte FSRVP-Freigaben werden geändert."; return false; }
			mods.erase(std::remove(mods.begin(),mods.end(),"snapper"),mods.end());
		}
		std::vector<std::string> renamed;
		for (const auto& raw:s.raw) {
			auto l=parseLine(raw);
			if (l.key=="vfsobjects" || l.key=="vfsobject" || trim(raw)==VSS_MARKER) continue;
			renamed.push_back(raw);
		}
		if (enable || mods!=modules(defaultVfs)) renamed.push_back("\tvfs objects = "+joined(mods));
		if (enable) renamed.push_back(VSS_MARKER);
		s.raw=std::move(renamed);
	}
	if (found!=1) { error="Freigabe nicht eindeutig."; return false; }
	result.clear();
	for (const auto& s:sections) for (const auto& raw:s.raw) result+=raw+"\n";
	return true;
}

static bool snapperConfigs(const Runner& run, std::vector<std::pair<std::string,std::string>>& configs,std::string& error) {
	std::string out,err;
	if (run({"env","LC_ALL=C","snapper","--csvout","--no-headers","list-configs","--columns","config,subvolume"},"",out,err)!=0) {
		error="Snapper nicht verfügbar: Paket snapper installieren und D-Bus prüfen.\n"+trim(err); return false;
	}
	configs=parseSnapperConfigs(out); return true;
}
static std::string vssBackend(const Runner& run,const std::string& path) {
	std::string out,err;
	// Only exact Btrfs subvolumes or roots of ext4/XFS thin LVs. No
	// global root filesystem, path symlinks, bind mounts or nested shares.
	if (path=="/" || path.find_first_of("\r\n\t")!=std::string::npos) return {};
	if (run({"realpath","-e","--",path},"",out,err)!=0 || trim(out)!=path) return {};
	if (run({"findmnt","-n","-o","FSTYPE","-T",path},"",out,err)!=0) return {};
	const std::string fs=trim(out);
	if (fs=="btrfs") {
		if (run({"stat","-c","%i","--",path},"",out,err)==0 && trim(out)=="256" &&
		    run({"btrfs","subvolume","show",path},"",out,err)==0) return "btrfs";
		return {};
	}
	if (fs!="ext4" && fs!="xfs") return {};
	if (!script(run,{"probe"},out,err)) return {};
	for (const auto& v:parseProbe(out)) if (v.mount==path && v.kind=="thin" && v.fstype==fs) return "lvm("+fs+")";
	return {};
}

bool loadVss(const Runner& run, std::vector<VssShare>& shares, std::string& error) {
	std::string conf, out,err;
	if (!readConf(run,conf)) { error="smb.conf konnte nicht gelesen werden."; return false; }
	std::vector<std::pair<std::string,std::string>> configs;
	if (!snapperConfigs(run,configs,error)) return false;
	auto sections=vssSections(conf);
	auto def=defaultVfs(run);
	shares.clear();
	for (const auto& sh:sharesOf(conf)) {
		VssShare x; x.name=sh.name; x.path=sh.path;
		for (const auto& s:sections) if (s.name==lower(sh.name)) {
			auto mods=sectionMods(s,def);
			x.active=hasModule(mods,"snapper"); x.managed=managedVss(s);
			x.available=!otherSnapshot(mods) && !x.active && !x.managed;
		}
		for (const auto& p:configs) if (p.second==x.path) x.config=p.first;
		x.backend=vssBackend(run,x.path);
		if (x.active) x.status=x.managed?"Aktiv (ice2k)":"Aktiv (extern)";
		else if (!x.available) x.status="Andere Snapshot-VFS";
		else if (x.backend.empty()) x.status="Kein geeignetes Volume";
		else if (x.config.empty()) x.status="Snapper-Konfiguration fehlt";
		else x.status="Bereit";
		shares.push_back(std::move(x));
	}
	return true;
}

static bool standaloneVss(const Runner& run,std::string& error) {
	std::string out,err;
	if (run({"testparm","-s","--parameter-name=server role"},"",out,err)!=0 ||
	    (lower(trim(out))!="standalone server" && lower(trim(out))!="member server")) {
		error="FSRVP wird hier nur auf Samba-Dateiservern (Standalone/Mitglied), nicht auf AD-DCs eingerichtet."; return false;
	}
	if (run({"sh","-c","find /usr/lib /usr/lib64 -path '*/samba/vfs/snapper.so' -print -quit 2>/dev/null | grep -q ."},"",out,err)!=0) {
		error="Samba-Modul snapper.so fehlt (samba-vfs-modules)."; return false;
	}
	return true;
}

bool prepareVss(const Runner& run,const VssShare& share,const std::string& config,std::string& error) {
	std::vector<VssShare> current;
	if (!standaloneVss(run,error) || !loadVss(run,current,error)) return false;
	for (const auto& x:current) if (x.name==share.name && x.path==share.path && x.available && x.config.empty() && !x.backend.empty()) {
		if (!safeConfigName(config)) { error="Konfigurationsname: Buchstaben, Ziffern, _ und - (max. 64)."; return false; }
		std::string out,err;
		if (run({"snapper","-c",config,"create-config","-f",x.backend,x.path},"",out,err)!=0) { error="Snapper-Konfiguration fehlgeschlagen: "+trim(err); return false; }
		if (run({"snapper","-c",config,"set-config","TIMELINE_CREATE=no","TIMELINE_CLEANUP=no","NUMBER_CLEANUP=no","EMPTY_PRE_POST_CLEANUP=no"},"",out,err)!=0) {
			error="Konfiguration angelegt, aber automatische Snapper-Zeitpläne konnten nicht deaktiviert werden. Bitte manuell prüfen: "+trim(err); return false;
		}
		return true;
	}
	error="Freigabe nicht geeignet oder Snapper-Konfiguration existiert bereits."; return false;
}

bool setVss(const Runner& run,const VssShare& share,bool enable,std::string& error) {
	std::string conf,out,err,hash,neu;
	if (enable && !standaloneVss(run,error)) return false;
	if (enable) {
		std::vector<VssShare> current;
		if (!loadVss(run,current,error)) return false;
		if (std::none_of(current.begin(),current.end(),[&](const VssShare& x){
			return x.name==share.name && x.path==share.path && x.available && !x.config.empty() && !x.backend.empty();
		})) { error="Keine passende vorbereitete Snapper-Konfiguration."; return false; }
	}
	if (run({"sha256sum",SMB_CONF},"",hash,err)!=0 || !readConf(run,conf)) { error="smb.conf nicht lesbar."; return false; }
	if (enable) {
		bool registry=false;
		if (!registrySettings(vssSections(conf),registry,error)) return false;
		if (!registry && (run({"net","conf","list"},"",out,err)!=0 || !trim(out).empty())) {
			error="Registry enthält bereits Einstellungen oder ist nicht lesbar. Bitte Registry-Shares manuell prüfen/aktivieren."; return false;
		}
	}
	if (!planVss(conf,share.name,defaultVfs(run),enable,neu,error)) return false;
	// Atomic replacement, validated with Samba; fail if anyone edited the
	// file in the meantime, refuse symlink configurations.
	const std::string digest=hash.substr(0,hash.find(' '));
	if (run({"sh","-c",
		"set -eu; f=$1; [ -f \"$f\" ] && [ ! -L \"$f\" ]; "
		"exec 9>/run/lock/ice2k-fsrvp.lock; flock -x 9; "
		"t=$(mktemp /etc/samba/.ice2k-fsrvp.XXXXXX); trap 'rm -f -- \"$t\"' EXIT; "
		"cat >\"$t\"; testparm -s \"$t\" >/dev/null; "
		"[ \"$(sha256sum \"$f\" | cut -d' ' -f1)\" = \"$2\" ]; "
		"cp -p -- \"$f\" \"$f.ice2k-fsrvp\"; chmod --reference=\"$f\" \"$t\"; chown --reference=\"$f\" \"$t\"; mv -fT -- \"$t\" \"$f\"",
		"sh",SMB_CONF,digest},neu,out,err)!=0) {
		error="smb.conf nicht geändert (Validierung, gleichzeitige Änderung oder Rechte): "+trim(err); return false;
	}
	if (run({"smbcontrol","all","reload-config"},"",out,err)!=0) {
		error="Konfiguration gespeichert; Samba-Reload fehlgeschlagen. Dienst im Wartungsfenster prüfen."; return false;
	}
	return true;
}

} // namespace shadow
