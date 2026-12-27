// iiscore.cpp -- siehe iiscore.h
#include "iiscore.h"

#include <algorithm>
#include <arpa/inet.h>
#include <cstdlib>
#include <cstring>
#include <set>
#include <sstream>

namespace iis {

static const char* const DESC = "# ice2k-beschreibung:";
static const char* const PORT = "# ice2k-inetmgr";
static const char* const TWIN = "# ice2k-ssl: Kopie der Site darüber, wird bei jeder Änderung neu geschrieben";

static std::string trim(const std::string& s) {
	size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
	return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

static std::string lower(std::string s) {
	for (char& c : s) if (c >= 'A' && c <= 'Z') c += 32;
	return s;
}

static bool same(const std::string& a, const char* b) { return lower(a) == lower(b); }

static Strings tokens(const std::string& s) {
	Strings out;
	size_t i = 0;
	while (i < s.size()) {
		while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) i++;
		if (i >= s.size()) break;
		std::string t;
		if (s[i] == '"' || s[i] == '\'') {
			const char q = s[i++];
			while (i < s.size() && s[i] != q) {
				if (s[i] == '\\' && i + 1 < s.size() && (s[i + 1] == q || s[i + 1] == '\\')) i++;
				t += s[i++];
			}
			i++;
		} else while (i < s.size() && s[i] != ' ' && s[i] != '\t') t += s[i++];
		out.push_back(t);
	}
	return out;
}

static std::string quote(const std::string& s) {
	std::string o = "\"";
	for (char c : s) { if (c == '\n' || c == '\r') continue; if (c == '"' || c == '\\') o += '\\'; o += c; }
	return o + "\"";
}

static std::string bare(const std::string& s) { return s.empty() || s.find_first_of(" \t\"'\\#") != std::string::npos ? quote(s) : s; }

std::string normalPath(const std::string& p) {
	std::string o;
	for (char c : p) if (!(c == '/' && !o.empty() && o.back() == '/')) o += c;
	while (o.size() > 1 && o.back() == '/') o.pop_back();
	return o;
}

// ---------------------------------------------------------------------
// Datei: Zeilen, daraus Anweisungen. Eine Anweisung kann mit "\" über
// mehrere Zeilen gehen; ein Abschnitt reicht von <X> bis </X>.
// ---------------------------------------------------------------------
struct Stmt {
	int first, last;           // Zeilen; bei Abschnitten samt Ende
	int inner = -1;            // erste Zeile im Abschnitt, sonst -1
	std::string name;          // klein; Abschnitte ohne "<"
	Strings args;
	bool section() const { return inner >= 0; }
};

struct Range { int a, b; };    // Zeilen [a, b)

struct Conf {
	Strings lines;

	explicit Conf(const std::string& text) {
		std::istringstream in(text);
		for (std::string l; std::getline(in, l); ) lines.push_back(l);
	}
	std::string text() const {
		std::string o;
		for (auto& l : lines) o += l + "\n";
		return o;
	}
	Range all() const { return { 0, (int)lines.size() }; }

	std::string logical(int& i, int end) const {     // i: danach die letzte Zeile
		std::string s = trim(lines[i]);
		while (!s.empty() && s.back() == '\\' && i + 1 < end) { s.pop_back(); s += " " + trim(lines[++i]); }
		return s;
	}

	std::vector<Stmt> stmts(Range r) const {
		std::vector<Stmt> out;
		for (int i = r.a; i < r.b; i++) {
			Stmt s;
			s.first = i;
			std::string t = logical(i, r.b);
			s.last = i;
			if (t.empty() || t[0] == '#') continue;
			if (t[0] == '<') {
				if (t.size() > 1 && t[1] == '/') continue;
				const size_t e = t.rfind('>');
				t = t.substr(1, e == std::string::npos ? std::string::npos : e - 1);
				Strings k = tokens(t);
				if (k.empty()) continue;
				s.name = lower(k[0]);
				s.args.assign(k.begin() + 1, k.end());
				s.inner = i + 1;
				int depth = 1, j = i + 1;
				for (; j < r.b; j++) {
					const std::string l = lower(trim(lines[j]));
					if (l.rfind("</" + s.name, 0) == 0) { if (--depth == 0) break; }
					else if (l.rfind("<" + s.name, 0) == 0 && (l.size() == s.name.size() + 1 || strchr(" \t>", l[s.name.size() + 1]))) depth++;
				}
				s.last = i = std::min(j, r.b - 1);
			} else {
				Strings k = tokens(t);
				s.name = lower(k[0]);
				s.args.assign(k.begin() + 1, k.end());
			}
			out.push_back(s);
		}
		return out;
	}
	Range inside(const Stmt& s) const { return { s.inner, s.last }; }

	void collectHosts(Range r, std::vector<Stmt>& out) const {
		for (auto& s : stmts(r)) if (s.section()) {
			if (s.name == "virtualhost") out.push_back(s);
			else if (s.name.rfind("if", 0) == 0) collectHosts(inside(s), out);
		}
	}
	bool twin(const Stmt& v) const {
		for (int i = v.inner; i < v.last; i++) if (trim(lines[i]).rfind("# ice2k-ssl", 0) == 0) return true;
		return false;
	}
	// Die Sites der Datei; twinOf: ihre SSL-Kopien (inner = -1: keine).
	std::vector<Stmt> hosts(std::vector<Stmt>* twins = NULL) const {
		std::vector<Stmt> all, out;
		collectHosts(this->all(), all);
		for (auto& v : all) {
			if (twin(v) && !out.empty()) { if (twins) twins->back() = v; continue; }
			out.push_back(v);
			if (twins) { Stmt none; none.first = none.last = -1; twins->push_back(none); }
		}
		return out;
	}

	std::string indent(Range r) const {
		for (int i = r.a; i < r.b; i++) if (!trim(lines[i]).empty()) return lines[i].substr(0, lines[i].find_first_not_of(" \t"));
		if (r.a > 0) { const std::string& l = lines[r.a - 1]; return l.substr(0, l.find_first_not_of(" \t")) + "\t"; }
		return "";
	}
	void erase(int a, int b) { lines.erase(lines.begin() + a, lines.begin() + b); }

	// Alle passenden Anweisungen durch neue ersetzen: an der Stelle der
	// ersten, sonst am Ende des Bereichs. Rückgabe: der neue Bereich.
	template <class Match> Range replace(Range r, Match match, const Strings& neu) {
		std::vector<Stmt> hit;
		for (auto& s : stmts(r)) if (match(s)) hit.push_back(s);
		int at = hit.empty() ? r.b : hit[0].first;
		const std::string in = indent(r);
		if (hit.empty()) while (at > r.a && trim(lines[at - 1]).empty()) at--;
		for (size_t i = hit.size(); i-- > 0; ) { erase(hit[i].first, hit[i].last + 1); r.b -= hit[i].last + 1 - hit[i].first; }
		Strings put;
		for (auto& n : neu) put.push_back(in + n);
		lines.insert(lines.begin() + at, put.begin(), put.end());
		r.b += (int)put.size();
		return r;
	}
	Range set(Range r, const std::string& name, const Strings& neu) {
		const std::string n = lower(name);
		return replace(r, [&](const Stmt& s) { return s.name == n; }, neu);
	}
	const Stmt* find(const std::vector<Stmt>& v, const char* name) const {
		for (size_t i = v.size(); i-- > 0; ) if (v[i].name == name) return &v[i];   // die letzte gilt
		return NULL;
	}
};

static bool onOff(const Stmt* s, bool def) { return s && !s->args.empty() ? same(s->args[0], "on") : def; }

static Binding binding(const std::string& a) {
	Binding b;
	size_t c = a.rfind(':');
	if (c != std::string::npos && a.find(']', c) == std::string::npos) { b.ip = a.substr(0, c); b.port = atoi(a.c_str() + c + 1); }
	else b.ip = a;
	if (same(b.ip, "_default_")) b.ip = "*";
	return b;
}

static std::string show(const Binding& b) { return b.ip + ":" + std::to_string(b.port); }

static std::string urlPath(std::string u) {
	if (u.empty() || u[0] != '/') u = "/" + u;
	return normalPath(u);
}

std::vector<Site> readSites(const std::string& file, const std::string& text, bool enabled) {
	std::vector<Site> out;
	Conf c(text);
	std::vector<Stmt> twins;
	const std::vector<Stmt> hosts = c.hosts(&twins);
	for (size_t i = 0; i < hosts.size(); i++) {
		Site s;
		s.file = file;
		s.index = (int)i;
		s.enabled = enabled;
		for (auto& a : hosts[i].args) s.bindings.push_back(binding(a));
		for (int l = hosts[i].inner; l < hosts[i].last; l++) {
			const std::string t = trim(c.lines[l]);
			if (t.rfind(DESC, 0) == 0) s.description = trim(t.substr(strlen(DESC)));
		}
		const std::vector<Stmt> st = c.stmts(c.inside(hosts[i]));
		std::string name;
		Strings aliases;
		for (auto& d : st) {
			if (d.name == "servername" && !d.args.empty()) {
				name = d.args[0];
				size_t p = name.rfind("://");
				if (p != std::string::npos) name = name.substr(p + 3);
				name = name.substr(0, name.find(':'));
			}
			else if (d.name == "serveralias") aliases.insert(aliases.end(), d.args.begin(), d.args.end());
			else if (d.name == "documentroot" && !d.args.empty()) s.root = normalPath(d.args[0]);
			else if (d.name == "alias" && d.args.size() == 2) s.vdirs.push_back({ urlPath(d.args[0]), normalPath(d.args[1]) });
			else if (d.name == "customlog" && !d.args.empty()) {
				s.log = true;
				s.logFile = d.args[0];
				s.logFormat = d.args.size() > 1 ? d.args[1] : "";
			}
			else if (d.name == "setenv" && d.args.size() == 2 && d.args[0] == "rate-limit") s.rateLimit = atoi(d.args[1].c_str());
		}
		if (!name.empty()) s.hosts.push_back(name);
		s.hosts.insert(s.hosts.end(), aliases.begin(), aliases.end());
		s.keepAlive = onOff(c.find(st, "keepalive"), true);
		if (const Stmt* t = c.find(st, "keepalivetimeout")) if (!t->args.empty()) s.keepAliveTimeout = atoi(t->args[0].c_str());
		auto certs = [&](const std::vector<Stmt>& v) {
			if (const Stmt* t = c.find(v, "sslcertificatefile")) if (!t->args.empty()) s.cert = t->args[0];
			if (const Stmt* t = c.find(v, "sslcertificatekeyfile")) if (!t->args.empty()) s.key = t->args[0];
		};
		if (twins[i].first >= 0) {
			if (!twins[i].args.empty()) s.sslPort = binding(twins[i].args[0]).port;
			certs(c.stmts(c.inside(twins[i])));
		} else if (onOff(c.find(st, "sslengine"), false)) {
			// Fremde Site, die nur SSL spricht
			if (!s.bindings.empty()) s.sslPort = s.bindings[0].port;
			certs(st);
		}
		if (s.description.empty()) {
			std::string base = file.substr(0, file.rfind(".conf"));
			s.description = file == "000-default.conf" ? "Standardwebsite" : name.empty() ? base : name;
		}
		out.push_back(s);
	}
	return out;
}

// ---------------------------------------------------------------------
// Ordner
// ---------------------------------------------------------------------
static bool accessStmt(const Stmt& s) {
	static const std::set<std::string> names = { "require", "requireall", "requireany", "requirenone", "authtype", "authname",
		"authbasicprovider", "authexternal", "order", "allow", "deny", "satisfy" };
	return names.count(s.name) > 0;
}

static void readRequire(const Conf& c, const std::vector<Stmt>& st, Dir& d, bool top) {
	for (auto& s : st) {
		if (s.name == "require") {
			Strings a = s.args;
			const std::string k = a.empty() ? "" : lower(a[0]);
			if (k == "all" && a.size() == 2 && same(a[1], "granted")) { }
			else if (k == "all" && a.size() == 2 && same(a[1], "denied")) d.read = false;
			else if (k == "valid-user") d.anonymous = false;
			else if (k == "ip" && d.ips.empty()) { d.grantByDefault = false; d.ips.assign(a.begin() + 1, a.end()); }
			else if (k == "not" && a.size() > 2 && same(a[1], "ip") && d.grantByDefault && !top) d.ips.insert(d.ips.end(), a.begin() + 2, a.end());
			else d.foreignAccess = true;
		}
		else if (s.name == "requireall" && top) readRequire(c, c.stmts(c.inside(s)), d, false);
		else if (s.name == "requireany" || s.name == "requirenone" || s.name == "requireall" ||
		         s.name == "order" || s.name == "allow" || s.name == "deny" || s.name == "satisfy") d.foreignAccess = true;
	}
	if (!top) return;
	int plain = 0;
	for (auto& s : st) if (s.name == "require" || s.name == "requireall") plain++;
	if (plain > 1) d.foreignAccess = true;      // mehrere nebeneinander heißt "eine genügt"
}

static void readInto(const Conf& c, Range r, Dir& d) {
	const std::vector<Stmt> st = c.stmts(r);
	bool access = false;
	for (auto& s : st) {
		if (s.name == "options") {
			bool absolute = false;
			for (auto& a : s.args) if (a[0] != '+' && a[0] != '-') absolute = true;
			if (absolute) d.browse = d.cgi = false;
			for (auto& a : s.args) {
				const bool on = a[0] != '-';
				const std::string o = lower(a[0] == '+' || a[0] == '-' ? a.substr(1) : a);
				if (o == "indexes") d.browse = on;
				else if (o == "execcgi") d.cgi = on;
				else if (o == "all") d.browse = d.cgi = on;
			}
		}
		else if (s.name == "directoryindex") {
			d.docsEnabled = !(s.args.size() == 1 && same(s.args[0], "disabled"));
			if (d.docsEnabled) d.docs = s.args;
		}
		else if (s.name == "errordocument" && s.args.size() >= 2) {
			const int code = atoi(s.args[0].c_str());
			if (same(s.args[1], "default")) d.errors.erase(code);
			else d.errors[code] = s.args[1];
		}
		else if (s.name == "header" && !s.args.empty()) {
			size_t i = same(s.args[0], "always") || same(s.args[0], "onsuccess") ? 1 : 0;
			if (i + 1 >= s.args.size()) continue;
			const std::string n = s.args[i + 1];
			auto it = std::find_if(d.headers.begin(), d.headers.end(), [&](const std::pair<std::string, std::string>& h) { return lower(h.first) == lower(n); });
			if (same(s.args[i], "set") && s.args.size() == i + 3) { if (it != d.headers.end()) it->second = s.args[i + 2]; else d.headers.push_back({ n, s.args[i + 2] }); }
			else if (same(s.args[i], "unset") && it != d.headers.end()) d.headers.erase(it);
		}
		else if (s.name == "expiresactive" && !s.args.empty() && !same(s.args[0], "on")) d.expires.clear();
		else if (s.name == "expiresdefault" && !s.args.empty()) d.expires = s.args[0];
		else if (s.name == "authname" && !s.args.empty()) d.realm = s.args[0];
		else if (s.name == "authtype" && !s.args.empty()) { d.basic = same(s.args[0], "basic"); if (!d.basic && !same(s.args[0], "none")) d.foreignAccess = true; }
		else if (s.name == "authbasicprovider" && !s.args.empty() && !same(s.args[0], "external")) d.foreignAccess = true;
		if (s.name.rfind("require", 0) == 0 || s.name == "order" || s.name == "allow" || s.name == "deny") access = true;
	}
	if (access) {
		// Zugriffsregeln werden nicht vererbt, sondern ersetzt.
		const bool foreign = d.foreignAccess;
		d.read = d.anonymous = d.grantByDefault = true;
		d.ips.clear();
		d.foreignAccess = false;
		readRequire(c, st, d, true);
		for (auto& s : st) if ((s.name == "authtype" || s.name == "authbasicprovider") && foreign) d.foreignAccess = true;
		if (!d.read) d.anonymous = true;
	}
}

static bool covers(const std::string& dir, const std::string& path) {
	return dir == "/" || path == dir || (path.size() > dir.size() && path.compare(0, dir.size(), dir) == 0 && path[dir.size()] == '/');
}

Dir readDir(const std::string& serverConf, const std::string& text, int index, const std::string& path) {
	Dir d;
	d.docs = { "index.html" };
	const std::string p = normalPath(path);
	const Conf server(serverConf), site(text);
	readInto(server, server.all(), d);
	const std::vector<Stmt> hosts = site.hosts();
	const bool have = index < (int)hosts.size();
	if (have) readInto(site, site.inside(hosts[index]), d);
	struct Part { const Conf* c; Stmt s; size_t len; };
	std::vector<Part> parts;
	auto collect = [&](const Conf& c, Range r) {
		for (auto& s : c.stmts(r)) if (s.name == "directory" && s.args.size() == 1) {
			const std::string dir = normalPath(s.args[0]);
			if (covers(dir, p)) parts.push_back({ &c, s, dir.size() });
		}
	};
	collect(server, server.all());
	if (have) collect(site, site.inside(hosts[index]));
	std::stable_sort(parts.begin(), parts.end(), [](const Part& a, const Part& b) { return a.len < b.len; });
	for (auto& x : parts) readInto(*x.c, x.c->inside(x.s), d);
	return d;
}

// ---------------------------------------------------------------------
// Ändern
// ---------------------------------------------------------------------

// Die SSL-Kopie einer Site neu schreiben (oder entfernen).
static void writeTwin(Conf& c, int index, int port, const std::string& cert, const std::string& key) {
	std::vector<Stmt> twins;
	std::vector<Stmt> hosts = c.hosts(&twins);
	if (index >= (int)hosts.size()) return;
	if (twins[index].first >= 0) {
		int a = twins[index].first;
		if (a > 0 && trim(c.lines[a - 1]).empty()) a--;
		c.erase(a, twins[index].last + 1);
	}
	hosts = c.hosts();
	const Stmt v = hosts[index];
	if (port <= 0) return;
	const std::string outer = c.lines[v.first].substr(0, c.lines[v.first].find('<')), in = c.indent(c.inside(v));
	std::string args;
	std::set<std::string> seen;
	for (auto& a : v.args) { Binding b = binding(a); b.port = port; if (seen.insert(show(b)).second) args += " " + show(b); }
	Strings t = { "", outer + "<VirtualHost" + args + ">", in + TWIN, in + "SSLEngine on", in + "SSLCertificateFile " + bare(cert) };
	if (!key.empty()) t.push_back(in + "SSLCertificateKeyFile " + bare(key));
	for (int i = v.inner; i < v.last; i++) if (trim(c.lines[i]).rfind(DESC, 0) != 0) t.push_back(c.lines[i]);
	t.push_back(outer + "</VirtualHost>");
	c.lines.insert(c.lines.begin() + v.last + 1, t.begin(), t.end());
}

static void refreshTwin(Conf& c, int index) {
	std::vector<Stmt> twins;
	c.hosts(&twins);
	if (index >= (int)twins.size() || twins[index].first < 0) return;
	const std::vector<Site> s = readSites("", c.text(), false);
	writeTwin(c, index, s[index].sslPort, s[index].cert, s[index].key);
}

static Range hostRange(const Conf& c, int index) {
	const std::vector<Stmt> h = c.hosts();
	return index < (int)h.size() ? c.inside(h[index]) : Range{ 0, 0 };
}

static std::string bindingArgs(const Site& s) {
	std::string o;
	for (auto& b : s.bindings) o += " " + show(b);
	return o;
}

std::string newSite(const Site& s) {
	std::string t = "# Angelegt vom Internetdienste-Manager (ice2k)\n<VirtualHost" + bindingArgs(s) + ">\n";
	t += std::string("\t") + DESC + " " + s.description + "\n";
	if (!s.hosts.empty()) t += "\tServerName " + s.hosts[0] + "\n";
	if (s.hosts.size() > 1) { t += "\tServerAlias"; for (size_t i = 1; i < s.hosts.size(); i++) t += " " + s.hosts[i]; t += "\n"; }
	t += "\tDocumentRoot " + quote(s.root) + "\n";
	if (s.log) t += "\tCustomLog " + quote(s.logFile) + " " + (s.logFormat.empty() ? "combined" : s.logFormat) + "\n";
	t += "</VirtualHost>\n";
	if (s.sslPort) { Conf c(t); writeTwin(c, 0, s.sslPort, s.cert, s.key); t = c.text(); }
	return t;
}

std::string changeSite(const std::string& text, const Site& old, const Site& neu) {
	Conf c(text);
	const int n = old.index;
	std::vector<Stmt> twins;
	const std::vector<Stmt> hosts = c.hosts(&twins);
	if (n >= (int)hosts.size()) return text;
	const bool twin = twins[n].first >= 0, sslOnly = !twin && old.sslPort > 0;
	Range r = c.inside(hosts[n]);
	if (!(old.bindings == neu.bindings)) {
		std::string& l = c.lines[hosts[n].first];
		l = l.substr(0, l.find('<')) + "<VirtualHost" + bindingArgs(neu) + ">";
	}
	if (old.description != neu.description) {
		bool done = false;
		for (int i = r.a; i < r.b && !done; i++) if (trim(c.lines[i]).rfind(DESC, 0) == 0) { c.lines[i] = c.indent(r) + DESC + " " + neu.description; done = true; }
		if (!done) { c.lines.insert(c.lines.begin() + r.a, c.indent(r) + DESC + " " + neu.description); r.b++; }
	}
	if (old.hosts != neu.hosts) {
		std::string al;
		for (size_t i = 1; i < neu.hosts.size(); i++) al += " " + neu.hosts[i];
		r = c.set(r, "ServerName", neu.hosts.empty() ? Strings() : Strings{ "ServerName " + neu.hosts[0] });
		r = c.set(r, "ServerAlias", al.empty() ? Strings() : Strings{ "ServerAlias" + al });
	}
	if (old.root != neu.root) r = c.set(r, "DocumentRoot", { "DocumentRoot " + quote(neu.root) });
	if (old.log != neu.log || old.logFile != neu.logFile || old.logFormat != neu.logFormat)
		r = c.set(r, "CustomLog", neu.log ? Strings{ "CustomLog " + bare(neu.logFile) + " " + (neu.logFormat.empty() ? "combined" : neu.logFormat) } : Strings());
	if (old.keepAlive != neu.keepAlive) r = c.set(r, "KeepAlive", { neu.keepAlive ? "KeepAlive On" : "KeepAlive Off" });
	if (old.keepAliveTimeout != neu.keepAliveTimeout)
		r = c.set(r, "KeepAliveTimeout", neu.keepAliveTimeout ? Strings{ "KeepAliveTimeout " + std::to_string(neu.keepAliveTimeout) } : Strings());
	if (old.rateLimit != neu.rateLimit) {
		r = c.replace(r, [](const Stmt& s) { return (s.name == "setenv" && !s.args.empty() && s.args[0] == "rate-limit") ||
			(s.name == "setoutputfilter" && s.args.size() == 1 && same(s.args[0], "RATE_LIMIT")); },
			neu.rateLimit ? Strings{ "SetOutputFilter RATE_LIMIT", "SetEnv rate-limit " + std::to_string(neu.rateLimit) } : Strings());
	}
	if (sslOnly) {
		if (old.cert != neu.cert) r = c.set(r, "SSLCertificateFile", { "SSLCertificateFile " + bare(neu.cert) });
		if (old.key != neu.key) r = c.set(r, "SSLCertificateKeyFile", neu.key.empty() ? Strings() : Strings{ "SSLCertificateKeyFile " + bare(neu.key) });
	} else writeTwin(c, n, neu.sslPort, neu.cert, neu.key);
	return c.text();
}

static Strings accessLines(const Dir& d, const std::string& path) {
	Strings o;
	if (d.basic) {
		o.push_back("AuthType Basic");
		o.push_back("AuthName " + quote(d.realm.empty() ? path : d.realm));
		o.push_back("AuthBasicProvider external");
		o.push_back("AuthExternal pwauth");
	}
	if (!d.read) { o.push_back("Require all denied"); return o; }
	const std::string who = d.anonymous ? "Require all granted" : "Require valid-user";
	if (d.ips.empty()) { o.push_back(d.grantByDefault ? who : "Require all denied"); return o; }
	o.push_back("<RequireAll>");
	o.push_back("\t" + who);
	std::string l;
	for (auto& i : d.ips) if (d.grantByDefault) o.push_back("\tRequire not ip " + i); else l += " " + i;
	if (!l.empty()) o.push_back("\tRequire ip" + l);
	o.push_back("</RequireAll>");
	return o;
}

std::string changeDir(const std::string& text, int index, const std::string& path, const Dir& old, const Dir& neu) {
	Conf c(text);
	const std::string p = normalPath(path);
	auto section = [&](Range r) -> Range {
		for (auto& s : c.stmts(r)) if (s.name == "directory" && s.args.size() == 1 && normalPath(s.args[0]) == p) return c.inside(s);
		return { -1, -1 };
	};
	const bool options = old.browse != neu.browse || old.cgi != neu.cgi;
	const bool docs = old.docsEnabled != neu.docsEnabled || old.docs != neu.docs;
	const bool access = old.read != neu.read || old.anonymous != neu.anonymous || old.basic != neu.basic || old.realm != neu.realm ||
		old.grantByDefault != neu.grantByDefault || old.ips != neu.ips;
	if (!options && !docs && !access && old.errors == neu.errors && old.headers == neu.headers && old.expires == neu.expires) return text;
	Range h = hostRange(c, index);
	if (h.b == 0) return text;
	if (access && neu.basic) h = c.set(h, "DefineExternalAuth", { "DefineExternalAuth pwauth pipe /usr/sbin/pwauth" });
	Range r = section(h);
	if (r.a < 0) {
		const std::string in = c.indent(h);
		int at = h.b;
		while (at > h.a && trim(c.lines[at - 1]).empty()) at--;
		c.lines.insert(c.lines.begin() + at, { in + "<Directory " + quote(p) + ">", in + "</Directory>" });
		r = { at + 1, at + 1 };
	}
	if (options) {
		// Eine vorhandene Zeile behalten: "Options A B" zählt vollständig
		// auf, "+A -B" ändert nur.
		Strings o;
		for (auto& s : c.stmts(r)) if (s.name == "options") o = s.args;
		bool absolute = false;
		for (auto& a : o) if (a[0] != '+' && a[0] != '-') absolute = true;
		auto put = [&](const char* name, bool on) {
			o.erase(std::remove_if(o.begin(), o.end(), [&](const std::string& a) { return same(a[0] == '+' || a[0] == '-' ? a.substr(1) : a, name); }), o.end());
			if (absolute) { if (on) o.push_back(name); }
			else o.push_back(std::string(on ? "+" : "-") + name);
		};
		if (old.browse != neu.browse) put("Indexes", neu.browse);
		if (old.cgi != neu.cgi) put("ExecCGI", neu.cgi);
		if (o.empty()) o.push_back("None");
		std::string l = "Options";
		for (auto& a : o) l += " " + a;
		r = c.set(r, "Options", { l });
		if (old.cgi != neu.cgi) r = c.replace(r, [](const Stmt& s) { return s.name == "addhandler" && !s.args.empty() && same(s.args[0], "cgi-script"); },
			neu.cgi ? Strings{ "AddHandler cgi-script .cgi .pl" } : Strings());
	}
	if (docs) {
		std::string l = "DirectoryIndex";
		if (!neu.docsEnabled || neu.docs.empty()) l += " disabled";
		else for (auto& a : neu.docs) l += " " + bare(a);
		r = c.set(r, "DirectoryIndex", { l });
	}
	if (old.errors != neu.errors) {
		std::map<int, std::string> todo;
		for (auto& e : neu.errors) { auto it = old.errors.find(e.first); if (it == old.errors.end() || it->second != e.second) todo[e.first] = quote(e.second); }
		for (auto& e : old.errors) if (!neu.errors.count(e.first)) todo[e.first] = "default";
		for (auto& e : todo) r = c.replace(r, [&](const Stmt& s) { return s.name == "errordocument" && !s.args.empty() && atoi(s.args[0].c_str()) == e.first; },
			{ "ErrorDocument " + std::to_string(e.first) + " " + e.second });
	}
	if (old.headers != neu.headers) {
		auto has = [](const Dir& d, const std::pair<std::string, std::string>& x, bool value) {
			for (auto& e : d.headers) if (lower(e.first) == lower(x.first) && (!value || e.second == x.second)) return true;
			return false;
		};
		auto put = [&](const std::string& name, const Strings& l) {
			r = c.replace(r, [&](const Stmt& s) {
				if (s.name != "header" || s.args.size() < 2) return false;
				const size_t i = same(s.args[0], "always") || same(s.args[0], "onsuccess") ? 2 : 1;
				return i < s.args.size() && lower(s.args[i]) == lower(name) && (same(s.args[i - 1], "set") || same(s.args[i - 1], "unset"));
			}, l);
		};
		for (auto& x : old.headers) if (!has(neu, x, false)) put(x.first, { "Header always unset " + bare(x.first) });
		for (auto& x : neu.headers) if (!has(old, x, true)) put(x.first, { "Header always set " + bare(x.first) + " " + quote(x.second) });
	}
	if (old.expires != neu.expires) {
		r = c.set(r, "ExpiresDefault", neu.expires.empty() ? Strings() : Strings{ "ExpiresDefault " + quote(neu.expires) });
		r = c.set(r, "ExpiresActive", { neu.expires.empty() ? "ExpiresActive Off" : "ExpiresActive On" });
	}
	if (access) r = c.replace(r, accessStmt, accessLines(neu, p));
	refreshTwin(c, index);
	return c.text();
}

static std::string regexQuote(const std::string& s) {
	std::string o;
	for (char c : s) { if (strchr("\\^$.|?*+()[]{}", c)) o += '\\'; o += c; }
	return o;
}

static std::string exactPattern(const std::string& url) { return url == "/" ? "^/.*$" : "^" + regexQuote(url) + "(/.*)?$"; }

static bool isRedirect(const Stmt& s, const std::string& url, Redirect* r) {
	if (s.name != "redirect" && s.name != "redirectmatch") return false;
	size_t i = 0;
	bool perm = false;
	if (s.args.size() == 3) {
		const std::string k = lower(s.args[0]);
		if (k != "permanent" && k != "temp" && k != "301" && k != "302") return false;
		perm = k == "permanent" || k == "301";
		i = 1;
	} else if (s.args.size() != 2) return false;
	const bool exact = s.name == "redirectmatch";
	if (exact ? s.args[i] != exactPattern(url) : urlPath(s.args[i]) != url) return false;
	if (r) {
		r->url = s.args[i + 1];
		r->exact = exact;
		r->permanent = perm;
	}
	return true;
}

Redirect readRedirect(const std::string& text, int index, const std::string& url) {
	Redirect r;
	const Conf c(text);
	for (auto& s : c.stmts(hostRange(c, index))) if (isRedirect(s, urlPath(url), &r)) break;   // die erste gilt
	return r;
}

std::string changeRedirect(const std::string& text, int index, const std::string& url, const Redirect& r) {
	if (r == readRedirect(text, index, url)) return text;
	Conf c(text);
	const std::string u = urlPath(url), code = r.permanent ? "301 " : "302 ";
	Strings l;
	if (!r.url.empty()) {
		std::string to = r.url;
		// Redirect hängt den Rest des Pfads unmittelbar an.
		if (!r.exact && u == "/" && to.back() != '/') to += "/";
		l.push_back(r.exact ? "RedirectMatch " + code + quote(exactPattern(u)) + " " + quote(to) : "Redirect " + code + quote(u) + " " + quote(to));
	}
	c.replace(hostRange(c, index), [&](const Stmt& s) { return isRedirect(s, u, NULL); }, l);
	refreshTwin(c, index);
	return c.text();
}

std::string addVdir(const std::string& text, int index, const std::string& alias, const std::string& path) {
	Conf c(text);
	const std::string a = urlPath(alias);
	Range r = hostRange(c, index);
	// Apache nimmt den ersten passenden Alias: längere gehören nach vorn.
	int at = r.b;
	while (at > r.a && trim(c.lines[at - 1]).empty()) at--;
	for (auto& s : c.stmts(r)) if (s.name == "alias" && s.args.size() == 2 && covers(urlPath(s.args[0]), a)) { at = s.first; break; }
	c.lines.insert(c.lines.begin() + at, c.indent(r) + "Alias " + quote(a) + " " + quote(normalPath(path)));
	refreshTwin(c, index);
	return c.text();
}

std::string removeVdir(const std::string& text, int index, const std::string& alias) {
	Conf c(text);
	const std::string a = urlPath(alias);
	std::string path;
	int users = 0;
	Range r = hostRange(c, index);
	const std::vector<Stmt> st = c.stmts(r);
	for (auto& s : st) if (s.name == "alias" && s.args.size() == 2 && urlPath(s.args[0]) == a) path = normalPath(s.args[1]);
	for (auto& s : st) if ((s.name == "alias" && s.args.size() == 2 && normalPath(s.args[1]) == path) ||
	                       (s.name == "documentroot" && !s.args.empty() && normalPath(s.args[0]) == path)) users++;
	r = c.replace(r, [&](const Stmt& s) { return s.name == "alias" && s.args.size() == 2 && urlPath(s.args[0]) == a; }, {});
	r = c.replace(r, [&](const Stmt& s) { return isRedirect(s, a, NULL); }, {});
	// Den Abschnitt des Ordners nur, wenn ihn sonst niemand braucht
	if (users <= 1) c.replace(r, [&](const Stmt& s) { return s.name == "directory" && s.args.size() == 1 && normalPath(s.args[0]) == path; }, {});
	refreshTwin(c, index);
	return c.text();
}

std::string removeSite(const std::string& text, int index) {
	Conf c(text);
	std::vector<Stmt> twins;
	const std::vector<Stmt> h = c.hosts(&twins);
	if (index >= (int)h.size()) return text;
	if (twins[index].first >= 0) c.erase(twins[index].first, twins[index].last + 1);
	c.erase(h[index].first, h[index].last + 1);
	return c.text();
}

bool isEmpty(const std::string& text) {
	const Conf c(text);
	std::vector<Stmt> st = c.stmts(c.all());
	for (auto& s : st) if (!(s.section() && s.name.rfind("if", 0) == 0 && c.stmts(c.inside(s)).empty())) return false;
	return true;
}

// ---------------------------------------------------------------------
// Anschlüsse, Module, Prüfungen
// ---------------------------------------------------------------------
static void collectListen(const Conf& c, Range r, std::vector<int>& out) {
	for (auto& s : c.stmts(r)) {
		if (s.section() && s.name.rfind("if", 0) == 0) collectListen(c, c.inside(s), out);
		else if (s.name == "listen" && !s.args.empty()) {
			const std::string& a = s.args[0];
			const size_t p = a.rfind(':');
			const int port = atoi(a.c_str() + (p == std::string::npos ? 0 : p + 1));
			if (std::find(out.begin(), out.end(), port) == out.end()) out.push_back(port);
		}
	}
}

std::vector<int> listenPorts(const std::string& portsConf) {
	std::vector<int> out;
	const Conf c(portsConf);
	collectListen(c, c.all(), out);
	return out;
}

std::string withPorts(const std::string& portsConf, const Site& site) {
	std::string t = portsConf;
	std::vector<int> have = listenPorts(t);
	auto need = [&](int port, bool ssl) {
		if (port <= 0 || std::find(have.begin(), have.end(), port) != have.end()) return;
		if (!t.empty() && t.back() != '\n') t += "\n";
		t += std::string(PORT) + "\nListen " + std::to_string(port) + (ssl && port != 443 ? " https" : "") + "\n";
		have.push_back(port);
	};
	for (auto& b : site.bindings) need(b.port, b.port == site.sslPort);
	need(site.sslPort, true);
	return t;
}

std::string dropPorts(const std::string& portsConf, const std::vector<int>& used) {
	Conf c(portsConf);
	for (int i = (int)c.lines.size() - 2; i >= 0; i--) {
		if (trim(c.lines[i]) != PORT) continue;
		const Strings t = tokens(trim(c.lines[i + 1]));
		if (t.size() >= 2 && same(t[0], "listen") && std::find(used.begin(), used.end(), atoi(t[1].c_str())) == used.end()) c.erase(i, i + 2);
	}
	return c.text();
}

static void collectModules(const Conf& c, Range r, std::set<std::string>& out) {
	for (auto& s : c.stmts(r)) {
		if (s.name == "header") out.insert("headers");
		else if (s.name.rfind("expires", 0) == 0) out.insert("expires");
		else if (s.name == "sslengine") out.insert("ssl");
		else if (s.name == "setoutputfilter" && !s.args.empty() && same(s.args[0], "RATE_LIMIT")) out.insert("ratelimit");
		else if (s.name == "addhandler" && !s.args.empty() && same(s.args[0], "cgi-script")) out.insert("cgi");
		else if (s.name == "defineexternalauth") out.insert("authnz_external");
		if (s.section() && s.name != "ifmodule") collectModules(c, c.inside(s), out);
	}
}

Strings neededModules(const std::string& text) {
	std::set<std::string> out;
	const Conf c(text);
	collectModules(c, c.all(), out);
	return Strings(out.begin(), out.end());
}

static bool cleanText(const std::string& s) {
	for (unsigned char c : s) if (c < 32 || c == 127) return false;
	return true;
}

std::string checkSite(const Site& s) {
	if (trim(s.description).empty()) return "Geben Sie eine Beschreibung für die Site ein.";
	if (!cleanText(s.description)) return "Die Beschreibung enthält unzulässige Zeichen.";
	if (s.bindings.empty()) return "Geben Sie mindestens einen TCP-Anschluss an.";
	for (auto& b : s.bindings) {
		if (b.port < 1 || b.port > 65535) return "Der TCP-Anschluss muss zwischen 1 und 65535 liegen.";
		if (b.port == s.sslPort && s.bindings.size() == 1 && s.cert.empty()) return "Der SSL-Anschluss muss sich vom TCP-Anschluss unterscheiden.";
		if (b.ip != "*" && !checkIp(b.ip[0] == '[' ? b.ip.substr(1, b.ip.size() - 2) : b.ip).empty()) return "Ungültige IP-Adresse: " + b.ip;
	}
	for (auto& h : s.hosts) for (char c : h)
		if (!isalnum((unsigned char)c) && !strchr("-._*", c)) return "Der Hostheadername \"" + h + "\" enthält unzulässige Zeichen.";
	if (s.root.empty() || s.root[0] != '/' || !cleanText(s.root)) return "Geben Sie einen vollständigen Pfad für das Basisverzeichnis an.";
	if (s.sslPort < 0 || s.sslPort > 65535) return "Der SSL-Anschluss muss zwischen 1 und 65535 liegen.";
	if (s.sslPort && s.cert.empty()) return "Für den SSL-Anschluss wird ein Serverzertifikat benötigt\n(Register \"Verzeichnissicherheit\").";
	return "";
}

std::string checkAlias(const std::string& alias) {
	const std::string a = urlPath(trim(alias));
	if (a == "/") return "Geben Sie einen Alias für das virtuelle Verzeichnis ein.";
	for (unsigned char c : a) if (c < 33 || strchr("\\?*\"<>|#%", c)) return "Ein Alias darf weder Leerzeichen noch eines der folgenden Zeichen enthalten:\n\\ ? * \" < > | # %";
	return "";
}

std::string checkIp(const std::string& ip) {
	std::string a = ip;
	int bits = -1;
	const size_t p = a.find('/');
	if (p != std::string::npos) {
		const std::string n = a.substr(p + 1);
		if (n.empty() || n.size() > 3 || n.find_first_not_of("0123456789") != std::string::npos) return "Ungültige Subnetzmaske: " + ip;
		bits = atoi(n.c_str());
		a = a.substr(0, p);
	}
	unsigned char buf[16];
	if (inet_pton(AF_INET, a.c_str(), buf) == 1) return bits <= 32 ? "" : "Ungültige Subnetzmaske: " + ip;
	if (inet_pton(AF_INET6, a.c_str(), buf) == 1) return bits <= 128 ? "" : "Ungültige Subnetzmaske: " + ip;
	return "Ungültige IP-Adresse: " + ip;
}

bool clash(const Site& a, const Site& b) {
	bool port = false;
	for (auto& x : a.bindings) for (auto& y : b.bindings) if (x == y) port = true;
	if (!port) return false;
	if (a.hosts.empty() && b.hosts.empty()) return true;
	for (auto& x : a.hosts) for (auto& y : b.hosts) if (lower(x) == lower(y)) return true;
	return false;
}

std::string fileNameFor(const Site& s, const Strings& taken) {
	std::string base;
	for (char c : lower(s.hosts.empty() ? s.description : s.hosts[0]))
		if (isalnum((unsigned char)c) && (unsigned char)c < 128) base += c;
		else if (!base.empty() && base.back() != '-') base += c == '.' ? '.' : '-';
	while (!base.empty() && (base.back() == '-' || base.back() == '.')) base.pop_back();
	if (base.empty()) base = "site";
	// Ohne Hostheader ist die Site die Auffangsite ihres Anschlusses. Apache
	// nimmt dafür die erste in alphabetischer Reihenfolge.
	if (s.hosts.empty()) base = "000-" + base;
	std::string n = base + ".conf";
	for (int i = 2; std::find(taken.begin(), taken.end(), n) != taken.end(); i++) n = base + "-" + std::to_string(i) + ".conf";
	return n;
}

} // namespace iis
