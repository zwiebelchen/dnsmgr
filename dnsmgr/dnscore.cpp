// dnscore.cpp -- siehe dnscore.h
#include "dnscore.h"
#include "legacydns.h"
#include "../common/remote/remote.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <sstream>

#include <arpa/inet.h>
#include <unistd.h>

namespace dns {

static std::string lower(std::string s) { for (auto& c : s) c = (char)tolower((unsigned char)c); return s; }
static std::string upper(std::string s) { for (auto& c : s) c = (char)toupper((unsigned char)c); return s; }
static std::string trim(const std::string& s) {
	size_t a = s.find_first_not_of(" \t\r\n");
	if (a == std::string::npos) return "";
	return s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}
static bool endsWith(const std::string& s, const std::string& e) {
	return s.size() >= e.size() && s.compare(s.size() - e.size(), e.size(), e) == 0;
}
static std::string noDot(std::string s) { if (s.size() > 1 && s.back() == '.') s.pop_back(); return lower(s); }

static const char* SAME_AS_PARENT = "(identisch mit übergeordnetem Ordnerobjekt)";

std::string displayType(const std::string& kw) {
	if (kw == "SOA") return "Autoritätsursprung";
	if (kw == "A") return "Host";
	if (kw == "AAAA") return "IPv6-Host";
	if (kw == "CNAME") return "Alias";
	if (kw == "MX") return "Mailaustausch";
	if (kw == "PTR") return "Zeiger";
	if (kw == "NS") return "Namenserver";
	if (kw == "TXT") return "Text";
	if (kw == "SRV") return "Dienst";
	return kw;
}

bool validLabel(const std::string& s) {
	if (s.empty() || s.size() > 63 || s.front() == '-' || s.back() == '-') return false;
	if (s == "*") return true;
	for (unsigned char c : s) if (!isalnum(c) && c != '-' && c != '_') return false;
	return true;
}

bool validZoneName(const std::string& s) {
	if (s.empty() || s.size() > 253 || s.front() == '.' || s.find("..") != std::string::npos) return false;
	for (unsigned char c : s)
		if (!isalnum(c) && c != '-' && c != '_' && c != '.' && c != '/') return false;
	return true;
}

bool validAddress(const std::string& s) {
	unsigned char b[16];
	return inet_pton(AF_INET, s.c_str(), b) == 1 || inet_pton(AF_INET6, s.c_str(), b) == 1;
}

std::string reverseZoneFor(const std::string& ip, std::string& last) {
	unsigned char b[4];
	if (inet_pton(AF_INET, ip.c_str(), b) != 1) return "";
	last = std::to_string(b[3]);
	return std::to_string(b[2]) + "." + std::to_string(b[1]) + "." + std::to_string(b[0]) + ".in-addr.arpa";
}

// ---------------------------------------------------------------------
// named.conf: Anweisungen mit Klammern, Kommentaren und Zeichenketten
// ---------------------------------------------------------------------
struct Token { std::string text; size_t begin, end; bool quoted; };

static std::vector<Token> tokenize(const std::string& s) {
	std::vector<Token> t;
	size_t i = 0, n = s.size();
	while (i < n) {
		char c = s[i];
		if (isspace((unsigned char)c)) { i++; continue; }
		if (c == '#' || (c == '/' && i + 1 < n && s[i + 1] == '/')) {
			while (i < n && s[i] != '\n') i++;
			continue;
		}
		if (c == '/' && i + 1 < n && s[i + 1] == '*') {
			size_t e = s.find("*/", i + 2);
			i = e == std::string::npos ? n : e + 2;
			continue;
		}
		if (c == '"') {
			size_t b = i++;
			std::string v;
			while (i < n && s[i] != '"') { if (s[i] == '\\' && i + 1 < n) i++; v += s[i++]; }
			if (i < n) i++;
			t.push_back({ v, b, i, true });
			continue;
		}
		if (c == '{' || c == '}' || c == ';') { t.push_back({ std::string(1, c), i, i + 1, false }); i++; continue; }
		size_t b = i;
		while (i < n && !isspace((unsigned char)s[i]) && !strchr("{};\"", s[i]) &&
		       !(s[i] == '/' && i + 1 < n && (s[i + 1] == '/' || s[i + 1] == '*'))) i++;
		if (i == b) i++;
		t.push_back({ s.substr(b, i - b), b, i, false });
	}
	return t;
}

static bool is(const Token& t, const char* s) { return !t.quoted && t.text == s; }

// Eine Anweisung: Tokens [first, last], last ist das abschließende ';'.
struct Stmt { size_t first, last; };

// Zerlegt tokens[from, to) in Anweisungen.
static std::vector<Stmt> statements(const std::vector<Token>& t, size_t from, size_t to) {
	std::vector<Stmt> out;
	int depth = 0;
	size_t start = from;
	for (size_t i = from; i < to; i++) {
		if (is(t[i], "{")) depth++;
		else if (is(t[i], "}")) depth--;
		else if (is(t[i], ";") && depth == 0) {
			if (i > start) out.push_back({ start, i });
			start = i + 1;
		}
	}
	return out;
}

// Erster { ... }-Block einer Anweisung: Tokenbereich dazwischen.
static bool block(const std::vector<Token>& t, const Stmt& s, size_t& open, size_t& close) {
	int depth = 0;
	for (size_t i = s.first; i <= s.last; i++) {
		if (is(t[i], "{")) { if (depth++ == 0) open = i; }
		else if (is(t[i], "}")) { if (--depth == 0) { close = i; return true; } }
	}
	return false;
}

// Alle zone-Anweisungen, auch innerhalb von view.
static void findZones(const std::vector<Token>& t, size_t from, size_t to, std::vector<Stmt>& out) {
	for (auto& s : statements(t, from, to)) {
		const std::string kw = lower(t[s.first].text);
		size_t o, c;
		if (kw == "zone") out.push_back(s);
		else if (kw == "view" && block(t, s, o, c)) findZones(t, o + 1, c, out);
	}
}

// Adressliste "{ 1.2.3.4; 5.6.7.8 port 5353; }" -> Einträge
static std::vector<std::string> listItems(const std::vector<Token>& t, const Stmt& s) {
	std::vector<std::string> v;
	size_t o, c;
	if (!block(t, s, o, c)) return v;
	for (auto& e : statements(t, o + 1, c)) {
		std::string x;
		for (size_t i = e.first; i < e.last; i++) x += (x.empty() ? "" : " ") + t[i].text;
		v.push_back(x);
	}
	return v;
}

std::vector<Zone> parseZones(const std::string& conf, const Paths& p) {
	std::vector<Zone> zones;
	auto t = tokenize(conf);
	std::vector<Stmt> st;
	findZones(t, 0, t.size(), st);
	for (auto& s : st) {
		if (s.first + 1 > s.last) continue;
		Zone z;
		z.name = t[s.first + 1].text;
		if (z.name.size() > 1 && z.name.back() == '.') z.name.pop_back();
		z.type = ZoneType::Other;
		size_t o, c;
		if (!block(t, s, o, c)) continue;
		for (auto& e : statements(t, o + 1, c)) {
			const std::string kw = lower(t[e.first].text);
			const std::string val = e.first + 1 < e.last ? t[e.first + 1].text : "";
			if (kw == "type") {
				const std::string v = lower(val);
				if (v == "master" || v == "primary") z.type = ZoneType::Primary;
				else if (v == "slave" || v == "secondary") z.type = ZoneType::Secondary;
				else if (v == "stub") z.type = ZoneType::Stub;
				else if (v == "forward") z.type = ZoneType::Forward;
			} else if (kw == "file") z.file = !val.empty() && val[0] != '/' ? p.cacheDir + "/" + val : val;
			else if (kw == "masters" || kw == "primaries" || kw == "forwarders") z.masters = listItems(t, e);
			else if (kw == "forward") z.forwardOnly = lower(val) == "only";
		}
		const std::string ln = lower(z.name);
		z.isReverse = endsWith(ln, "in-addr.arpa") || endsWith(ln, "ip6.arpa");
		zones.push_back(z);
	}
	return zones;
}

// Zeichenbereich einer Zone samt führender Einrückung und Zeilenende.
static bool zoneRange(const std::string& conf, const std::string& name, size_t& b, size_t& e) {
	auto t = tokenize(conf);
	std::vector<Stmt> st;
	findZones(t, 0, t.size(), st);
	for (auto& s : st) {
		if (s.first + 1 > s.last || noDot(t[s.first + 1].text) != noDot(name)) continue;
		b = t[s.first].begin;
		e = t[s.last].end;
		while (b > 0 && (conf[b - 1] == ' ' || conf[b - 1] == '\t')) b--;
		if (e < conf.size() && conf[e] == '\n') e++;
		return true;
	}
	return false;
}

std::string removeZone(const std::string& conf, const std::string& name) {
	size_t b, e;
	if (!zoneRange(conf, name, b, e)) return conf;
	// Leerzeile davor mitnehmen, die appendZone gesetzt hat
	if (b >= 2 && conf[b - 1] == '\n' && conf[b - 2] == '\n') b--;
	return conf.substr(0, b) + conf.substr(e);
}

static std::string addressList(const std::vector<std::string>& v) {
	std::string s = "{ ";
	for (auto& a : v) s += a + "; ";
	return s + "}";
}

static std::string zoneText(const Zone& z, const Paths& p) {
	std::string s = "zone \"" + z.name + "\" {\n";
	switch (z.type) {
	case ZoneType::Secondary:
	case ZoneType::Stub:
		// Textformat, damit der DNS-Manager die übertragenen Einträge lesen
		// kann (BIND legt Kopien sonst binär ab).
		s += z.type == ZoneType::Stub ? "\ttype stub;\n" : "\ttype secondary;\n";
		s += "\tprimaries " + addressList(z.masters) + ";\n";
		s += "\tfile \"" + z.file + "\";\n\tmasterfile-format text;\n";
		break;
	case ZoneType::Forward:
		s += "\ttype forward;\n";
		s += std::string("\tforward ") + (z.forwardOnly ? "only" : "first") + ";\n";
		s += "\tforwarders " + addressList(z.masters) + ";\n";
		break;
	default:
		s += "\ttype master;\n\tfile \"" + z.file + "\";\n";
	}
	(void)p;
	return s + "};\n";
}

std::string appendZone(const std::string& conf, const Zone& z, const Paths& p) {
	std::string c = conf;
	if (!c.empty() && c.back() != '\n') c += "\n";
	return c + "\n" + zoneText(z, p);
}

std::string replaceZone(const std::string& conf, const Zone& z, const Paths& p) {
	size_t b, e;
	if (!zoneRange(conf, z.name, b, e)) return appendZone(conf, z, p);
	return conf.substr(0, b) + zoneText(z, p) + conf.substr(e);
}

static bool findOptions(const std::vector<Token>& t, size_t& o, size_t& c) {
	for (auto& s : statements(t, 0, t.size()))
		if (lower(t[s.first].text) == "options" && block(t, s, o, c)) return true;
	return false;
}

// Tokens der Anweisung ohne Schlüsselwort und Semikolon; bei einer Liste
// die Einträge.
std::vector<std::string> optionTokens(const std::string& conf, const std::string& key) {
	auto t = tokenize(conf);
	size_t o, c;
	std::vector<std::string> v;
	if (!findOptions(t, o, c)) return v;
	for (auto& s : statements(t, o + 1, c)) {
		if (lower(t[s.first].text) != key) continue;
		size_t bo, bc;
		if (block(t, s, bo, bc)) return listItems(t, s);
		for (size_t i = s.first + 1; i < s.last; i++) v.push_back(t[i].text);
		return v;
	}
	return v;
}

std::string setOption(const std::string& conf, const std::string& key, const std::string& value) {
	auto t = tokenize(conf);
	size_t o, c;
	if (!findOptions(t, o, c)) {
		if (value.empty()) return conf;
		return conf + (conf.empty() || conf.back() == '\n' ? "" : "\n") + "options {\n\t" + key + " " + value + ";\n};\n";
	}
	for (auto& s : statements(t, o + 1, c)) {
		if (lower(t[s.first].text) != key) continue;
		size_t b = t[s.first].begin, e = t[s.last].end;
		if (!value.empty()) return conf.substr(0, b) + key + " " + value + ";" + conf.substr(e);
		// Zeile ganz entfernen, wenn sonst nichts darauf steht
		size_t lb = b;
		while (lb > 0 && (conf[lb - 1] == ' ' || conf[lb - 1] == '\t')) lb--;
		size_t le = e;
		while (le < conf.size() && (conf[le] == ' ' || conf[le] == '\t')) le++;
		if ((lb == 0 || conf[lb - 1] == '\n') && le < conf.size() && conf[le] == '\n') { b = lb; e = le + 1; }
		return conf.substr(0, b) + conf.substr(e);
	}
	if (value.empty()) return conf;
	size_t at = t[c].begin;
	while (at > 0 && (conf[at - 1] == ' ' || conf[at - 1] == '\t')) at--;
	std::string pre = at > 0 && conf[at - 1] != '\n' ? "\n" : "";
	return conf.substr(0, at) + pre + "\t" + key + " " + value + ";\n" + conf.substr(at);
}

// ---------------------------------------------------------------------
// Zonendateien (RFC 1035): $ORIGIN, Klammern, geerbte Namen, TTL
// ---------------------------------------------------------------------
struct Entry {
	size_t first = 0, last = 0;          // Zeilen (0-basiert, einschließlich)
	bool inherited = false;              // Name aus dem vorigen Eintrag
	std::string owner;                   // absolut, ohne Schlusspunkt
	std::string origin;                  // geltendes $ORIGIN, ohne Schlusspunkt
	std::string type;
	std::vector<std::string> rdata;
};

static std::vector<std::string> splitLines(const std::string& s) {
	std::vector<std::string> v;
	std::istringstream in(s);
	std::string l;
	while (std::getline(in, l)) v.push_back(l);
	return v;
}
static std::string joinLines(const std::vector<std::string>& v) {
	std::string s;
	for (auto& l : v) s += l + "\n";
	return s;
}

// Tokens einer Zeile; Kommentare fallen weg, Klammern zählen depth.
// quoted-Tokens behalten ihre Anführungszeichen.
static void lineTokens(const std::string& l, int& depth, std::vector<std::string>& out, std::vector<size_t>* pos = NULL) {
	size_t i = 0, n = l.size();
	while (i < n) {
		char c = l[i];
		if (isspace((unsigned char)c)) { i++; continue; }
		if (c == ';') return;
		if (c == '(') { depth++; i++; continue; }
		if (c == ')') { depth--; i++; continue; }
		size_t b = i;
		if (c == '"') {
			i++;
			while (i < n && l[i] != '"') { if (l[i] == '\\' && i + 1 < n) i++; i++; }
			if (i < n) i++;
		} else {
			while (i < n && !isspace((unsigned char)l[i]) && !strchr(";()\"", l[i])) { if (l[i] == '\\' && i + 1 < n) i++; i++; }
		}
		if (i > n) i = n;
		out.push_back(l.substr(b, i - b));
		if (pos) pos->push_back(b);
	}
}

static bool isTtl(const std::string& s) {
	if (s.empty() || !isdigit((unsigned char)s[0])) return false;
	for (unsigned char c : s) if (!isdigit(c) && !strchr("smhdwSMHDW", c)) return false;
	return true;
}

static std::string absolute(const std::string& n, const std::string& origin) {
	if (n == "@") return origin;
	if (!n.empty() && n.back() == '.') return n.size() > 1 ? n.substr(0, n.size() - 1) : "";
	return origin.empty() ? n : n + "." + origin;
}

// Name relativ zur Zone; außerhalb der Zone absolut mit Schlusspunkt.
static std::string relative(const std::string& abs, const std::string& zone) {
	const std::string a = lower(abs), z = noDot(zone);
	if (a == z) return "@";
	if (endsWith(a, "." + z)) return abs.substr(0, abs.size() - z.size() - 1);
	return abs + ".";
}

static std::vector<Entry> entries(const std::vector<std::string>& lines, const std::string& zone, std::string* endOrigin = NULL) {
	std::vector<Entry> v;
	std::string origin = zone;
	if (!origin.empty() && origin.back() == '.') origin.pop_back();
	std::string owner = origin;
	for (size_t i = 0; i < lines.size(); i++) {
		int depth = 0;
		std::vector<std::string> tok;
		size_t first = i;
		lineTokens(lines[i], depth, tok);
		while (depth > 0 && i + 1 < lines.size()) lineTokens(lines[++i], depth, tok);
		if (tok.empty()) continue;
		if (tok[0][0] == '$') {
			if (upper(tok[0]) == "$ORIGIN" && tok.size() > 1) origin = absolute(tok[1], origin);
			continue;
		}
		Entry e;
		e.first = first; e.last = i; e.origin = origin;
		size_t k = 0;
		e.inherited = isspace((unsigned char)lines[first][0]);
		if (!e.inherited) owner = absolute(tok[k++], origin);
		e.owner = owner;
		while (k < tok.size() && (isTtl(tok[k]) || upper(tok[k]) == "IN" || upper(tok[k]) == "CH" || upper(tok[k]) == "HS")) k++;
		if (k >= tok.size()) continue;
		e.type = upper(tok[k++]);
		e.rdata.assign(tok.begin() + k, tok.end());
		v.push_back(e);
	}
	if (endOrigin) *endOrigin = origin;
	return v;
}

static std::string unquote(const std::string& s) {
	return s.size() >= 2 && s.front() == '"' && s.back() == '"' ? s.substr(1, s.size() - 2) : s;
}

static Record toRecord(const Entry& e, const std::string& zone) {
	Record r;
	r.rawName = relative(e.owner, zone);
	r.rawType = e.type;
	r.type = displayType(e.type);
	r.name = r.rawName == "@" ? (e.type == "A" || e.type == "AAAA" ? zone : std::string(SAME_AS_PARENT)) : r.rawName;
	auto d = e.rdata;
	// Zielnamen unter einem fremden $ORIGIN ausschreiben
	auto target = [&](size_t i) {
		if (i < d.size() && lower(e.origin) != noDot(zone) && !d[i].empty() && d[i].back() != '.') d[i] = absolute(d[i], e.origin) + ".";
	};
	if (e.type == "NS" || e.type == "CNAME" || e.type == "PTR") target(0);
	if (e.type == "MX") target(1);
	if (e.type == "SRV") target(3);
	for (size_t i = 0; i < d.size(); i++) r.rawData += (i ? " " : "") + d[i];
	r.data = r.rawData;
	if (e.type == "SOA" && d.size() >= 3) r.data = "[" + d[2] + "], " + d[0] + ", " + d[1];
	else if (e.type == "MX" && d.size() >= 2) r.data = "[" + d[0] + "] " + d[1];
	else if (e.type == "SRV" && d.size() >= 4) r.data = "[" + d[0] + "][" + d[1] + "][" + d[2] + "] " + d[3];
	else if (e.type == "TXT") {
		r.data.clear();
		for (auto& x : d) r.data += unquote(x);
	}
	return r;
}

std::vector<Record> parseZoneText(const std::string& text, const std::string& zone) {
	std::vector<Record> v;
	for (auto& e : entries(splitLines(text), zone)) v.push_back(toRecord(e, zone));
	return v;
}

static bool below(const std::string& name, const std::string& path) {
	return lower(name) == lower(path) || endsWith(lower(name), "." + lower(path));
}

std::vector<Record> level(const std::vector<Record>& all, const std::string& path) {
	std::vector<Record> direct, folders;
	std::vector<std::string> branches;       // Knoten eine Ebene tiefer, die selbst etwas enthalten
	auto isBranch = [&](const std::string& n) { return std::find(branches.begin(), branches.end(), lower(n)) != branches.end(); };
	auto rel = [&](const Record& r, std::string& out) {
		if (path.empty()) { out = r.rawName == "@" ? "" : r.rawName; return true; }
		if (r.rawName == "@" || !below(r.rawName, path)) return false;
		out = r.rawName.size() == path.size() ? "" : r.rawName.substr(0, r.rawName.size() - path.size() - 1);
		return true;
	};
	std::string n;
	for (auto& r : all) {
		if (r.isFolder || !rel(r, n) || n.empty()) continue;
		const size_t dot = n.rfind('.');
		const bool delegation = dot == std::string::npos && r.rawType == "NS";
		if (dot == std::string::npos && !delegation) continue;
		const std::string child = dot == std::string::npos ? n : n.substr(dot + 1);
		if (!isBranch(child)) {
			branches.push_back(lower(child));
			Record f;
			f.name = child;
			f.rawName = path.empty() ? child : child + "." + path;
			f.type = "(Unterdomäne)";
			f.isFolder = true;
			folders.push_back(f);
		}
		if (delegation)
			for (auto& f : folders) if (lower(f.name) == lower(child)) {
				f.type = "(Delegierung)";
				f.data += (f.data.empty() ? "" : ", ") + r.data;
			}
	}
	for (auto& r : all) {
		if (r.isFolder || !rel(r, n) || n.find('.') != std::string::npos) continue;
		if (!n.empty() && isBranch(n)) continue;   // steht im Ordner
		Record d = r;
		if (!n.empty()) d.name = n;
		else if (!path.empty()) d.name = SAME_AS_PARENT;
		direct.push_back(d);
	}
	direct.insert(direct.end(), folders.begin(), folders.end());
	return direct;
}

std::string lineInPath(const std::string& line, const std::string& path) {
	if (path.empty()) return line;
	const size_t e = line.find_first_of(" \t");
	const std::string n = line.substr(0, e), rest = e == std::string::npos ? "" : line.substr(e);
	if (!n.empty() && n.back() == '.') return line;   // vollständiger Name
	return (n == "@" || n.empty() ? path : n + "." + path) + rest;
}

static long seconds(const std::string& s) {
	long total = 0, cur = 0;
	bool unit = false;
	for (char c : s) {
		if (isdigit((unsigned char)c)) { cur = cur * 10 + (c - '0'); unit = false; continue; }
		switch (tolower((unsigned char)c)) {
		case 'm': cur *= 60; break;
		case 'h': cur *= 3600; break;
		case 'd': cur *= 86400; break;
		case 'w': cur *= 604800; break;
		default: break;
		}
		total += cur; cur = 0; unit = true;
	}
	return unit ? total : total + cur;
}

bool parseSoa(const std::string& text, const std::string& zone, Soa& s) {
	for (auto& e : entries(splitLines(text), zone)) {
		if (e.type != "SOA" || e.rdata.size() < 7) continue;
		s.mname = e.rdata[0]; s.rname = e.rdata[1];
		s.serial = atol(e.rdata[2].c_str());
		s.refresh = seconds(e.rdata[3]); s.retry = seconds(e.rdata[4]);
		s.expire = seconds(e.rdata[5]); s.minimum = seconds(e.rdata[6]);
		return true;
	}
	return false;
}

// Erhöht die Seriennummer: das dritte Feld nach "SOA", egal wie die Zeilen
// umbrochen oder kommentiert sind.
std::string bumpSerial(const std::string& text) {
	auto lines = splitLines(text);
	int depth = 0, after = -1;
	for (auto& l : lines) {
		std::vector<std::string> tok;
		std::vector<size_t> pos;
		lineTokens(l, depth, tok, &pos);
		for (size_t i = 0; i < tok.size(); i++) {
			if (after < 0) { if (upper(tok[i]) == "SOA") after = 0; continue; }
			if (++after < 3) continue;
			unsigned long v = strtoul(tok[i].c_str(), NULL, 10);
			l.replace(pos[i], tok[i].size(), std::to_string((v + 1) & 0xffffffffUL));
			return joinLines(lines);
		}
	}
	return text;
}

std::string addLine(const std::string& text, const std::string& zone, const std::string& line) {
	auto lines = splitLines(text);
	std::string origin;
	entries(lines, zone, &origin);
	// Der Name in "line" ist relativ zur Zone -- gilt am Dateiende ein
	// anderes $ORIGIN, erst zurückstellen.
	if (lower(origin) != noDot(zone)) lines.push_back("$ORIGIN " + noDot(zone) + ".");
	lines.push_back(line);
	return bumpSerial(joinLines(lines));
}

bool replaceRecord(std::string& text, const std::string& zone, const Record& rec, const std::string& newLine) {
	auto lines = splitLines(text);
	auto es = entries(lines, zone);
	for (size_t i = 0; i < es.size(); i++) {
		Record r = toRecord(es[i], zone);
		if (lower(r.rawName) != lower(rec.rawName) || r.rawType != rec.rawType || r.rawData != rec.rawData) continue;
		// Erbt der nächste Eintrag den Namen von diesem, ihn dort ausschreiben.
		if (i + 1 < es.size() && es[i + 1].inherited) {
			std::string& l = lines[es[i + 1].first];
			l = (es[i + 1].owner.empty() ? "." : es[i + 1].owner + ".") + l;
		}
		std::vector<std::string> repl;
		if (!newLine.empty()) {
			const bool foreign = lower(es[i].origin) != noDot(zone);
			if (foreign) repl.push_back("$ORIGIN " + noDot(zone) + ".");
			repl.push_back(newLine);
			if (foreign) repl.push_back("$ORIGIN " + es[i].origin + ".");
		}
		lines.erase(lines.begin() + es[i].first, lines.begin() + es[i].last + 1);
		lines.insert(lines.begin() + es[i].first, repl.begin(), repl.end());
		text = bumpSerial(joinLines(lines));
		return true;
	}
	return false;
}

// ---------------------------------------------------------------------
// samba-tool dns
// ---------------------------------------------------------------------

// "query SERVER ZONE NAME ALL":
//   Name=vm, Records=1, Children=0
//     A: 192.0.2.2 (flags=f0, serial=1, ttl=900)
// samba-tool nennt die Namen relativ zum abgefragten Knoten; rawName ist
// immer relativ zur Zone, damit Anlegen, Ändern und Löschen stimmen.
std::vector<Record> parseSambaQuery(const std::string& raw, const std::string& path) {
	std::vector<Record> recs;
	auto full = [&](const std::string& rel) {
		if (rel.empty()) return path.empty() ? std::string("@") : path;
		return path.empty() ? rel : rel + "." + path;
	};
	std::string cur;
	for (auto& line : splitLines(raw)) {
		size_t np = line.find("Name=");
		if (np != std::string::npos && line.find("Records=") != std::string::npos) {
			cur = line.substr(np + 5, line.find(',', np) - np - 5);
			size_t cp = line.find("Children=");
			if (cp != std::string::npos && atoi(line.c_str() + cp + 9) > 0 && !cur.empty()) {
				Record f;
				f.name = cur; f.rawName = full(cur);
				f.type = "(Unterdomäne)"; f.isFolder = true;
				recs.push_back(f);
			}
			continue;
		}
		size_t colon = line.find(':');
		if (colon == std::string::npos) continue;
		std::string kw = trim(line.substr(0, colon));
		if (kw.empty() || kw.find(' ') != std::string::npos) continue;
		std::string data = trim(line.substr(colon + 1));
		size_t fl = data.find(" (flags=");
		if (fl != std::string::npos) data = data.substr(0, fl);

		Record r;
		r.rawName = full(cur);
		r.name = cur.empty() ? "(identisch mit übergeordnetem...)" : cur;
		r.type = displayType(kw);
		r.rawType = kw;
		r.rawData = r.data = data;
		size_t lp = data.rfind(" ("), rp = data.rfind(')');
		const bool paren = lp != std::string::npos && rp != std::string::npos && rp > lp;
		if (kw == "SOA") {
			auto field = [&](const std::string& k) {
				size_t p = data.find(k + "=");
				if (p == std::string::npos) return std::string();
				p += k.size() + 1;
				return data.substr(p, data.find(',', p) - p);
			};
			r.data = "[" + field("serial") + "], " + field("ns") + ", " + field("email");
		} else if (kw == "MX" && paren) {
			// "mail.example.org. (10)" -> "[10] mail.example.org."
			const std::string t = data.substr(0, lp), prio = data.substr(lp + 2, rp - lp - 2);
			r.data = "[" + prio + "] " + t;
			r.rawData = t + " " + prio;
		} else if (kw == "SRV" && paren) {
			// "vm.example.org. (389, 0, 100)" = Port, Priorität, Gewichtung
			const std::string t = data.substr(0, lp);
			std::istringstream nums(data.substr(lp + 2, rp - lp - 2));
			std::string port, prio, weight;
			std::getline(nums, port, ','); std::getline(nums, prio, ','); std::getline(nums, weight, ',');
			port = trim(port); prio = trim(prio); weight = trim(weight);
			r.data = "[" + prio + "][" + weight + "][" + port + "] " + t;
			r.rawData = t + " " + port + " " + prio + " " + weight;
		} else if (kw == "TXT") {
			// "\"a b\",\"c\"" -> Anzeige "a bc", zum Löschen "\"a b\" \"c\""
			r.data.clear(); r.rawData.clear();
			size_t i = 0;
			while (i < data.size()) {
				size_t q1 = data.find('"', i), q2 = q1 == std::string::npos ? q1 : data.find('"', q1 + 1);
				if (q2 == std::string::npos) break;
				r.data += data.substr(q1 + 1, q2 - q1 - 1);
				r.rawData += (r.rawData.empty() ? "" : " ") + data.substr(q1, q2 - q1 + 1);
				i = q2 + 1;
			}
			if (r.rawData.empty()) r.rawData = r.data = data;
		}
		recs.push_back(r);
	}
	return recs;
}

std::vector<Zone> parseSambaZones(const std::string& raw) {
	std::vector<Zone> v;
	Zone z;
	auto flush = [&]() {
		// Die Wurzelhinweis-Zone ".." und RootDNSServers zeigt das Original nicht.
		if (!z.name.empty() && z.name != ".." && z.name != "." && z.name != "RootDNSServers") v.push_back(z);
		z = Zone();
	};
	for (auto& line : splitLines(raw)) {
		size_t c = line.find(':');
		if (c == std::string::npos) continue;
		const std::string k = trim(line.substr(0, c)), val = trim(line.substr(c + 1));
		if (k == "pszZoneName") {
			flush();
			z.name = val;
			z.adIntegrated = true;
			const std::string ln = lower(val);
			z.isReverse = endsWith(ln, "in-addr.arpa") || endsWith(ln, "ip6.arpa");
		} else if (k == "pszDpFqdn") {
			z.partition = val;
			const std::string p = lower(val);
			z.scope = p.compare(0, 15, "forestdnszones.") == 0 ? Scope::Forest
			        : p.compare(0, 15, "domaindnszones.") == 0 ? Scope::Domain
			        : p.empty() || p == "none" ? Scope::None : Scope::Custom;
		} else if (k == "dwDpFlags" && val.find("LEGACY") != std::string::npos) z.scope = Scope::Legacy;
	}
	flush();
	return v;
}

bool lineToSamba(const std::string& line, std::string& name, std::string& type, std::string& data, std::string& err) {
	int depth = 0;
	std::vector<std::string> tok;
	lineTokens(line, depth, tok);
	size_t i = 1;
	if (i < tok.size() && upper(tok[i]) == "IN") i++;
	if (tok.size() < 3 || i >= tok.size()) { err = "Ungültiger Datensatz."; return false; }
	name = tok[0];
	type = upper(tok[i]);
	std::vector<std::string> rest(tok.begin() + i + 1, tok.end());
	data.clear();
	if (type == "MX" && rest.size() >= 2) data = rest[1] + " " + rest[0];
	else if (type == "SRV" && rest.size() >= 4) data = rest[3] + " " + rest[2] + " " + rest[0] + " " + rest[1];
	// Bei TXT bleiben die Anführungszeichen stehen: samba-tool zerlegt den
	// Wert sonst an den Leerzeichen in mehrere Zeichenketten ("v=spf1 -all").
	else for (size_t k = 0; k < rest.size(); k++) data += (k ? " " : "") + rest[k];
	return true;
}

// Letzte aussagekräftige Zeile einer Fehlermeldung.
static std::string lastLine(const std::string& out) {
	std::string last;
	for (auto& l : splitLines(out)) if (!trim(l).empty()) last = trim(l);
	return last;
}

// ---------------------------------------------------------------------
// Server
// ---------------------------------------------------------------------
std::string Server::readFile(const std::string& path) {
	remote::ifstream in(path);
	if (in.is_open()) return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	if (remote::access(path.c_str(), F_OK) != 0 && errno == ENOENT) return "";
	std::string out;   // vorhanden, aber nicht lesbar: als root
	return run({ "cat", path }, out) == 0 ? out : "";
}

bool Server::writeFile(const std::string& path, const std::string& content) {
	if (remote::active()) {
		std::string err;
		if (!remote::writeFile(path, content, err)) return false;
		exec({ "chmod", "644", path });
		return true;
	}
	char tmp[] = "/tmp/dnsmgr_XXXXXX";
	int fd = mkstemp(tmp);
	if (fd < 0) return false;
	FILE* f = fdopen(fd, "w");
	bool ok = f && fwrite(content.data(), 1, content.size(), f) == content.size();
	if (f) ok = fclose(f) == 0 && ok; else close(fd);
	ok = ok && exec({ "cp", tmp, path }) == 0;
	unlink(tmp);
	if (ok) exec({ "chmod", "644", path });
	return ok;
}

bool Server::isDc() {
	bool dc = false;
	std::string r;
	for (auto& line : splitLines(readFile(paths.smbConf))) {
		size_t eq = line.find('=');
		if (eq == std::string::npos) continue;
		const std::string k = lower(trim(line.substr(0, eq))), v = lower(trim(line.substr(eq + 1)));
		if (k == "server role" && v.find("domain controller") != std::string::npos) dc = true;
		if (k == "realm") r = v;
	}
	adRealm = dc ? r : "";
	if (!dc) oldStore = -1;
	return dc;
}

bool Server::usesDlz() { return readFile(paths.confLocal).find("bind-dns/named.conf") != std::string::npos; }

int Server::samba(std::vector<std::string> args, std::string& out) {
	if (oldStore != 1) {
		std::vector<std::string> full = { "timeout", "30", "samba-tool", "dns" };
		full.insert(full.end(), args.begin(), args.end());
		full.push_back("-P");
		std::string o;
		const int rc = run(full, o);
		if (rc == 0) oldStore = 0;
		if (rc == 0 || oldStore == 0 || o.find("DS_UNAVAILABLE") == std::string::npos) { out += o; return rc; }
		oldStore = 1;
	}
	// Mit dem Python, für das Samba gebaut ist
	std::vector<std::string> full = { "timeout", "60", "sh", "-c", "p=$(sed -n '1s/^#! *//p' \"$(command -v samba-tool)\"); exec ${p:-/usr/bin/python3} -c \"$@\"", "sh", LEGACY_DNS };
	full.insert(full.end(), args.begin(), args.end());
	return run(full, out);
}

void Server::bind(const std::vector<std::string>& args) {
	std::string out;
	if (run(args, out) != 0) notice = "Die Änderung ist gespeichert, der laufende DNS-Dienst (BIND) hat sie aber nicht übernommen:\n\n" + (lastLine(out).empty() ? std::string("rndc antwortet nicht.") : lastLine(out)) + "\n\nStarten Sie den Dienst neu: systemctl restart named";
}

std::string Server::shadowedBy(const std::string& name) {
	if (!isDc() || usesDlz()) return "";
	std::string e, n = lower(noDot(name)), hit;
	for (auto& z : adZones(e)) { const std::string a = lower(noDot(z.name)); if ((n == a || endsWith(n, "." + a)) && a.size() > hit.size()) hit = a; }
	return hit;
}

std::vector<Zone> Server::fileZones() { return parseZones(readFile(paths.confLocal), paths); }

std::vector<Zone> Server::adZones(std::string& err) {
	std::string out;
	if (samba({ "zonelist", "localhost" }, out) != 0) { err = lastLine(out); return {}; }
	return parseSambaZones(out);
}

std::vector<Record> Server::records(const Zone& z, const std::string& path) {
	if (z.adIntegrated) {
		std::string out;
		if (samba({ "query", "localhost", z.name, path.empty() ? "@" : path, "ALL" }, out) != 0) return {};
		return parseSambaQuery(out, path);
	}
	return z.file.empty() ? std::vector<Record>() : level(parseZoneText(readFile(z.file), z.name), path);
}

bool Server::soa(const Zone& z, Soa& s) {
	if (!z.adIntegrated) return !z.file.empty() && parseSoa(readFile(z.file), z.name, s);
	for (auto& r : records(z)) {
		if (r.rawType != "SOA") continue;
		auto field = [&](const std::string& k) {
			size_t p = r.rawData.find(k + "=");
			if (p == std::string::npos) return std::string();
			p += k.size() + 1;
			return r.rawData.substr(p, r.rawData.find(',', p) - p);
		};
		s.serial = atol(field("serial").c_str()); s.refresh = atol(field("refresh").c_str());
		s.retry = atol(field("retry").c_str()); s.expire = atol(field("expire").c_str());
		s.minimum = atol(field("minttl").c_str()); s.mname = field("ns"); s.rname = field("email");
		return true;
	}
	return false;
}

// "validate-except": Weiterleitungen und Stubzonen zeigen meist auf interne
// Namen, die es im öffentlichen DNS nicht gibt. Mit "dnssec-validation
// auto" (Vorgabe) beweist die signierte Wurzel ihr Nichtvorhandensein, und
// BIND verwirft die Antwort als SERVFAIL. Eigene Einträge bleiben stehen.
std::string Server::exceptList(const std::string& options, const std::string& oldLocal, const std::string& newLocal) {
	auto managed = [&](const std::string& conf) {
		std::vector<std::string> v;
		for (auto& z : parseZones(conf, paths))
			if (z.type == ZoneType::Forward || z.type == ZoneType::Stub) v.push_back(noDot(z.name));
		return v;
	};
	auto has = [](const std::vector<std::string>& v, const std::string& s) { return std::find(v.begin(), v.end(), s) != v.end(); };
	const auto before = managed(oldLocal), after = managed(newLocal);
	std::vector<std::string> list;
	for (auto& e : optionTokens(options, "validate-except"))
		if ((!has(before, noDot(e)) || has(after, noDot(e))) && !has(list, noDot(e))) list.push_back(noDot(e));
	for (auto& a : after) if (!has(list, a)) list.push_back(a);
	if (list.empty()) return setOption(options, "validate-except", "");
	std::string v = "{ ";
	for (auto& e : list) v += "\"" + e + "\"; ";
	return setOption(options, "validate-except", v + "}");
}

bool Server::commitConf(const std::string& local, const std::string* options, std::string& err) {
	const std::string oldLocal = readFile(paths.confLocal), oldOptions = readFile(paths.confOptions);
	std::string newOptions = options ? *options : oldOptions;
	if (!newOptions.empty()) newOptions = exceptList(newOptions, oldLocal, local);
	if (newOptions != oldOptions && !writeFile(paths.confOptions, newOptions)) {
		err = "Konnte " + paths.confOptions + " nicht schreiben.";
		return false;
	}
	if (local != oldLocal && !writeFile(paths.confLocal, local)) {
		writeFile(paths.confOptions, oldOptions);
		err = "Konnte " + paths.confLocal + " nicht schreiben.";
		return false;
	}
	std::string out;
	int rc = run({ "named-checkconf", paths.confMain }, out);
	// sudo meldet ein fehlendes Programm mit 1 statt 127
	const bool missing = rc == 127 || out.find("command not found") != std::string::npos;
	if (rc != 0 && !missing) {
		if (newOptions != oldOptions) writeFile(paths.confOptions, oldOptions);
		if (local != oldLocal) writeFile(paths.confLocal, oldLocal);
		err = "BIND lehnt die Konfiguration ab, der alte Stand wurde wiederhergestellt:\n\n" + trim(out);
		return false;
	}
	bind({ "rndc", "reconfig" });
	return true;
}

bool Server::nameFree(const std::string& name, std::string& err) {
	if (!validZoneName(name)) { err = "\"" + name + "\" ist kein gültiger Zonenname."; return false; }
	for (auto& z : fileZones()) {
		if (noDot(z.name) != noDot(name)) continue;
		err = z.type == ZoneType::Forward ? "Für \"" + name + "\" besteht bereits eine bedingte Weiterleitung."
		                                  : "Die Zone \"" + name + "\" ist schon vorhanden.";
		return false;
	}
	return true;
}

// Dateizonen fragt auf einem Domänencontroller im Windows-2000-Modus Samba,
// und nur, wenn es den Namen nicht selbst verwaltet
static bool reachable(Server& s, const std::string& name, std::string& err) {
	const std::string z = s.shadowedBy(name);
	if (z.empty()) return true;
	err = "Eine Dateizone \"" + name + "\" würde nie gefragt: Dieser Server ist Domänencontroller,\nund Samba beantwortet alles unter \"" + z + "\" selbst.\n\n"
	      + (lower(noDot(name)) == z ? "Legen Sie die Einträge direkt in der Zone \"" + z + "\" an." : "Speichern Sie die neue Zone im Active Directory, oder legen Sie die Einträge\nin \"" + z + "\" an.");
	return false;
}

bool Server::createPrimary(const std::string& name, const std::string& host, std::string& err) {
	if (!nameFree(name, err) || !reachable(*this, name, err)) return false;
	Zone z;
	z.name = name;
	std::string fn = name;
	std::replace(fn.begin(), fn.end(), '/', '_');
	z.file = paths.zoneDir + "/db." + fn;
	const std::string content =
		"$TTL\t604800\n@\tIN\tSOA\t" + host + ". admin." + name + ". (\n"
		"\t\t\t      1\t\t; Serial\n\t\t\t 604800\t\t; Refresh\n\t\t\t  86400\t\t; Retry\n"
		"\t\t\t2419200\t\t; Expire\n\t\t\t 604800 )\t; Negative Cache TTL\n@\tIN\tNS\t" + host + ".\n";
	if (!writeFile(z.file, content)) { err = "Konnte die Zonendatei nicht schreiben."; return false; }
	if (!commitConf(appendZone(readFile(paths.confLocal), z, paths), NULL, err)) { exec({ "rm", "-f", z.file }); return false; }
	return true;
}

static bool checkAddresses(const std::vector<std::string>& v, const char* what, std::string& err) {
	if (v.empty()) { err = std::string("Geben Sie mindestens eine IP-Adresse an (") + what + ")."; return false; }
	for (auto& a : v) {
		// "10.0.0.1" oder "10.0.0.1 port 5353", wie BIND es schreibt
		std::istringstream is(a);
		std::string ip, kw, port, more;
		is >> ip >> kw >> port >> more;
		bool ok = validAddress(ip) && more.empty() && (kw.empty() || (kw == "port" && !port.empty() &&
			port.find_first_not_of("0123456789") == std::string::npos && atoi(port.c_str()) > 0 && atoi(port.c_str()) < 65536));
		if (!ok) { err = "\"" + a + "\" ist keine gültige IP-Adresse."; return false; }
	}
	return true;
}

bool Server::createCopy(ZoneType t, const std::string& name, const std::vector<std::string>& masters, std::string& err) {
	if (!nameFree(name, err) || !checkAddresses(masters, "Masterserver", err) || !reachable(*this, name, err)) return false;
	Zone z;
	z.name = name; z.type = t; z.masters = masters;
	std::string fn = name;
	std::replace(fn.begin(), fn.end(), '/', '_');
	z.file = paths.cacheDir + (t == ZoneType::Stub ? "/stub." : "/db.") + fn;
	return commitConf(appendZone(readFile(paths.confLocal), z, paths), NULL, err);
}
bool Server::createSecondary(const std::string& n, const std::vector<std::string>& m, std::string& e) { return createCopy(ZoneType::Secondary, n, m, e); }
bool Server::createStub(const std::string& n, const std::vector<std::string>& m, std::string& e) { return createCopy(ZoneType::Stub, n, m, e); }

bool Server::createAd(const std::string& name, Scope scope, std::string& err) {
	if (!nameFree(name, err)) return false;
	std::vector<std::string> a = { "zonecreate", "localhost", name };
	if (scope == Scope::Forest) a.push_back("--dns-directory-partition=forest");
	std::string out;
	if (samba(a, out) == 0) return true;
	err = out.find("no such option") != std::string::npos
		? "Diese Samba-Version kann Zonen nur in der Domäne ablegen, nicht in der Gesamtstruktur." : lastLine(out);
	return false;
}

bool Server::deleteZone(const Zone& z, std::string& err) {
	if (z.adIntegrated) {
		std::string out;
		if (samba({ "zonedelete", "localhost", z.name }, out) == 0) return true;
		err = lastLine(out);
		return false;
	}
	const std::string conf = readFile(paths.confLocal), rest = removeZone(conf, z.name);
	if (rest == conf) { err = "Die Zone wurde in " + paths.confLocal + " nicht gefunden."; return false; }
	if (!commitConf(rest, NULL, err)) return false;
	if (!z.file.empty()) exec({ "rm", "-f", z.file, z.file + ".jnl" });
	return true;
}

bool Server::setMasters(const Zone& z, const std::vector<std::string>& masters, std::string& err) {
	if (!checkAddresses(masters, "Masterserver", err)) return false;
	// Nur die Liste tauschen: weitere Anweisungen in der Zone bleiben.
	const std::string conf = readFile(paths.confLocal);
	auto t = tokenize(conf);
	std::vector<Stmt> st;
	findZones(t, 0, t.size(), st);
	for (auto& s : st) {
		size_t o, c;
		if (noDot(t[s.first + 1].text) != noDot(z.name) || !block(t, s, o, c)) continue;
		for (auto& e : statements(t, o + 1, c)) {
			const std::string kw = lower(t[e.first].text);
			if (kw != "masters" && kw != "primaries") continue;
			if (!commitConf(conf.substr(0, t[e.first].begin) + kw + " " + addressList(masters) + ";" + conf.substr(t[e.last].end), NULL, err)) return false;
			return true;
		}
	}
	err = "Die Zone wurde in " + paths.confLocal + " nicht gefunden.";
	return false;
}

bool Server::retransfer(const Zone& z, std::string& err) {
	std::string out;
	// Stubzonen kennt "retransfer" nicht, dort stößt "refresh" die Abfrage an.
	if (run({ "rndc", z.type == ZoneType::Stub ? "refresh" : "retransfer", z.name }, out) == 0) return true;
	err = lastLine(out);
	return false;
}

bool Server::flushCache(std::string& err) {
	std::string out;
	if (run({ "rndc", "flush" }, out) == 0) return true;
	err = lastLine(out);
	return false;
}

bool Server::addRecord(const Zone& z, const std::string& path, const std::string& line, std::string& err) {
	if (z.adIntegrated) {
		std::string n, t, d, out;
		if (!lineToSamba(line, n, t, d, err)) return false;
		if (!path.empty()) n = n == "@" ? path : n + "." + path;
		if (samba({ "add", "localhost", z.name, n, t, d }, out) == 0) return true;
		err = lastLine(out);
		return false;
	}
	if (!z.editable()) { err = "Diese Zone lässt sich hier nicht bearbeiten."; return false; }
	const std::string old = readFile(z.file);
	if (old.empty()) { err = "Die Zonendatei " + z.file + " konnte nicht gelesen werden."; return false; }
	if (!writeFile(z.file, addLine(old, z.name, lineInPath(line, path)))) { err = "Fehler beim Schreiben der Zonendatei."; return false; }
	bind({ "rndc", "reload", z.name });
	return true;
}

bool Server::modifyRecord(const Zone& z, const Record& old, const std::string& line, std::string& err) {
	if (z.adIntegrated) {
		std::string n, t, d, out;
		if (!lineToSamba(line, n, t, d, err)) return false;
		if (samba({ "update", "localhost", z.name, old.rawName, old.rawType, old.rawData, d }, out) == 0) return true;
		err = lastLine(out);
		return false;
	}
	if (!z.editable()) { err = "Diese Zone lässt sich hier nicht bearbeiten."; return false; }
	std::string text = readFile(z.file);
	if (!replaceRecord(text, z.name, old, line)) { err = "Konnte den Eintrag nicht in der Zonendatei finden."; return false; }
	if (!writeFile(z.file, text)) { err = "Fehler beim Schreiben der Zonendatei."; return false; }
	bind({ "rndc", "reload", z.name });
	return true;
}

bool Server::deleteRecord(const Zone& z, const Record& rec, std::string& err) {
	if (!z.adIntegrated) return modifyRecord(z, rec, "", err);
	std::string out;
	if (samba({ "delete", "localhost", z.name, rec.rawName, rec.rawType, rec.rawData }, out) == 0) return true;
	err = lastLine(out);
	return false;
}

bool Server::deleteDomain(const Zone& z, const std::string& path, std::string& err) {
	if (path.empty() || path == "@") { err = "Das ist die Zone selbst."; return false; }
	if (z.adIntegrated) {
		for (auto& r : records(z, path)) {
			if (r.isFolder ? !deleteDomain(z, r.rawName, err) : !deleteRecord(z, r, err)) return false;
		}
		return true;
	}
	if (!z.editable()) { err = "Diese Zone lässt sich hier nicht bearbeiten."; return false; }
	// Erst alles im Speicher, dann einmal schreiben: ganz oder gar nicht.
	std::string text = readFile(z.file);
	bool any = false;
	for (bool again = true; again; ) {
		again = false;
		for (auto& r : parseZoneText(text, z.name)) {
			if (!below(r.rawName, path)) continue;
			if (!replaceRecord(text, z.name, r, "")) { err = "Der Eintrag \"" + r.rawName + "\" konnte nicht entfernt werden."; return false; }
			again = any = true;
			break;
		}
	}
	if (!any) return true;   // leere Domäne
	if (!writeFile(z.file, text)) { err = "Fehler beim Schreiben der Zonendatei."; return false; }
	bind({ "rndc", "reload", z.name });
	return true;
}

bool Server::createDelegation(const Zone& z, const std::string& path, const std::string& name,
                              const std::vector<NameServer>& servers, std::string& err) {
	if (!validLabel(name)) { err = "\"" + name + "\" ist kein gültiger Domänenname."; return false; }
	if (servers.empty()) { err = "Geben Sie mindestens einen Namenserver an."; return false; }
	const std::string sub = path.empty() ? name : name + "." + path, fqdn = sub + "." + noDot(z.name);
	std::vector<std::string> lines;
	for (auto& s : servers) {
		const std::string host = noDot(s.name);
		if (!validZoneName(host)) { err = "\"" + s.name + "\" ist kein gültiger Servername."; return false; }
		if (!s.address.empty() && !validAddress(s.address)) { err = "\"" + s.address + "\" ist keine gültige IP-Adresse."; return false; }
		lines.push_back(sub + "\tIN\tNS\t" + host + ".");
		if (!below(host, fqdn)) continue;
		// Der Server liegt in der delegierten Domäne: Ohne seine Adresse hier
		// wäre er nicht auffindbar (Glue).
		if (s.address.empty()) { err = "Für \"" + host + "\" wird die IP-Adresse benötigt, weil der Server\nselbst in der delegierten Domäne liegt."; return false; }
		const std::string rel = host.size() == fqdn.size() ? sub : host.substr(0, host.size() - noDot(z.name).size() - 1);
		lines.push_back(rel + "\tIN\t" + (s.address.find(':') == std::string::npos ? "A" : "AAAA") + "\t" + s.address);
	}
	for (auto& l : lines) if (!addRecord(z, "", l, err)) return false;
	return true;
}

bool Server::reloadZone(const Zone& z, std::string& err) {
	std::string out;
	if (run({ "rndc", "reload", z.name }, out) == 0) return true;
	err = lastLine(out);
	return false;
}

bool Server::writeDataFiles(const Zone* z, std::string& err) {
	std::vector<std::string> a = { "rndc", "sync" };
	if (z) a.push_back(z->name);
	std::string out;
	if (run(a, out) == 0) return true;
	err = lastLine(out);
	return false;
}

bool Server::aging(const Zone& z, Aging& a, std::string& err) {
	std::string out;
	if (samba({ "zoneinfo", "localhost", z.name }, out) != 0) { err = lastLine(out); return false; }
	for (auto& line : splitLines(out)) {
		const size_t c = line.find(':');
		if (c == std::string::npos) continue;
		const std::string k = trim(line.substr(0, c)), v = trim(line.substr(c + 1));
		if (k == "fAging") a.on = v == "TRUE";
		else if (k == "dwNoRefreshInterval") a.noRefresh = atol(v.c_str());
		else if (k == "dwRefreshInterval") a.refresh = atol(v.c_str());
	}
	return true;
}

bool Server::setAging(const Zone& z, const Aging& a, std::string& err) {
	std::string out;
	if (samba({ "zoneoptions", "localhost", z.name, std::string("--aging=") + (a.on ? "1" : "0"),
	            "--norefreshinterval=" + std::to_string(a.noRefresh), "--refreshinterval=" + std::to_string(a.refresh) }, out) == 0) return true;
	err = lastLine(out);
	return false;
}

static bool smbKey(const std::string& line, const std::string& key, std::string& value) {
	const std::string t = trim(line);
	const size_t eq = t.find('=');
	if (eq == std::string::npos || t[0] == '#' || t[0] == ';' || lower(trim(t.substr(0, eq))) != key) return false;
	value = lower(trim(t.substr(eq + 1)));
	return true;
}

bool Server::scavenging() {
	std::string v;
	for (auto& l : splitLines(readFile(paths.smbConf)))
		if (smbKey(l, "dns zone scavenging", v)) return v == "yes" || v == "true" || v == "1";
	return false;
}

bool Server::setScavenging(bool on, std::string& err) {
	auto lines = splitLines(readFile(paths.smbConf));
	const std::string want = std::string("\tdns zone scavenging = ") + (on ? "yes" : "no");
	std::string v;
	bool done = false;
	for (auto& l : lines) if (smbKey(l, "dns zone scavenging", v)) { l = want; done = true; }
	for (size_t i = 0; !done && i < lines.size(); i++)
		if (lower(trim(lines[i])) == "[global]") { lines.insert(lines.begin() + i + 1, want); done = true; }
	if (!done || !writeFile(paths.smbConf, joinLines(lines))) { err = "Konnte " + paths.smbConf + " nicht ändern."; return false; }
	exec({ "smbcontrol", "all", "reload-config" });
	return true;
}

Forwarders Server::forwarders() {
	const std::string o = readFile(paths.confOptions);
	Forwarders f;
	f.servers = optionTokens(o, "forwarders");
	auto m = optionTokens(o, "forward");
	f.only = !m.empty() && lower(m[0]) == "only";
	return f;
}

bool Server::setForwarders(const Forwarders& f, std::string& err) {
	if (!f.servers.empty() && !checkAddresses(f.servers, "Weiterleitung", err)) return false;
	std::string o = readFile(paths.confOptions);
	if (o.empty()) { err = paths.confOptions + " konnte nicht gelesen werden."; return false; }
	o = setOption(o, "forwarders", f.servers.empty() ? "" : addressList(f.servers));
	// Ohne Weiterleitungen wäre "forward only" sinnlos, aber harmlos; die
	// Anweisung verschwindet mit, damit nichts Verwirrendes stehen bleibt.
	o = setOption(o, "forward", f.servers.empty() ? "" : f.only ? "only" : "first");
	return commitConf(readFile(paths.confLocal), &o, err);
}

std::vector<Zone> Server::conditionalForwarders() {
	std::vector<Zone> v;
	for (auto& z : fileZones()) if (z.type == ZoneType::Forward) v.push_back(z);
	return v;
}

bool Server::setConditionalForwarders(const std::vector<Zone>& list, std::string& err) {
	std::string conf = readFile(paths.confLocal);
	const std::string before = conf;
	for (auto& z : list) {
		if (!validZoneName(z.name)) { err = "\"" + z.name + "\" ist kein gültiger Domänenname."; return false; }
		if (!checkAddresses(z.masters, z.name.c_str(), err)) return false;
		for (auto& o : parseZones(before, paths))
			if (o.type != ZoneType::Forward && noDot(o.name) == noDot(z.name)) {
				err = "\"" + z.name + "\" ist als Zone auf diesem Server vorhanden und kann nicht weitergeleitet werden.";
				return false;
			}
	}
	for (auto& old : parseZones(before, paths)) {
		if (old.type != ZoneType::Forward) continue;
		bool keep = false;
		for (auto& z : list) if (noDot(z.name) == noDot(old.name)) keep = true;
		if (!keep) conf = removeZone(conf, old.name);
	}
	for (auto z : list) {
		z.type = ZoneType::Forward;
		// Unveränderte Einträge nicht anfassen
		bool same = false;
		for (auto& old : parseZones(before, paths))
			if (old.type == ZoneType::Forward && noDot(old.name) == noDot(z.name)) same = old.masters == z.masters && old.forwardOnly == z.forwardOnly;
		if (!same) conf = replaceZone(conf, z, paths);
	}
	return conf == before ? true : commitConf(conf, NULL, err);
}

} // namespace dns
