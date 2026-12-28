// shadowcore.cpp -- siehe shadowcore.h
#include "shadowcore.h"
#include "shadowscript.h"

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
	return "Das Dateisystem " + fstype + " kennt hier keine Schattenkopien. Möglich sind sie auf\nbtrfs und auf Datenträgern in einem LVM-Thin-Pool.";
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
	std::string out;
	// Zuerst die Freigaben, sonst zeigen sie auf einen Ordner, den es nicht gibt
	return syncShares(run, error, v.mount) && script(run, { "disable", v.mount }, out, error);
}

bool create(const Runner& run, const Volume& v, std::string& error) { std::string o; return script(run, { "create", v.mount }, o, error); }
bool remove(const Runner& run, const Volume& v, const std::string& c, std::string& error) { std::string o; return script(run, { "delete", v.mount, c }, o, error); }

} // namespace shadow
