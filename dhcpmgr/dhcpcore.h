// dhcpcore.h -- Kern des DHCP-Managers ohne Oberfläche: Leases, Statistik,
// Bereiche aktivieren/deaktivieren und Optionen in der Kea-Konfiguration.
// Arbeitet nur auf Text und JSON (test_dhcpcore.cpp).
#pragma once

#include <boost/json.hpp>
#include <arpa/inet.h>
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace dhcp {

namespace json = boost::json;

// ---- Leases ------------------------------------------------------------
// Memfile von Kea: address,hwaddr,client_id,valid_lifetime,expire,subnet_id,
// fqdn_fwd,fqdn_rev,hostname,state,user_context[,pool_id]
// Die Datei ist ein Protokoll: Jede Erneuerung hängt eine Zeile an, es gilt
// die letzte je Adresse; valid_lifetime 0 heißt gelöscht.
struct Lease {
	std::string ip, mac, hostname, raw;
	long lifetime = 0, expire = 0;
	int subnetId = 0, state = 0;
	bool declined() const { return state == 1; }   // Adresskonflikt gemeldet
};

inline uint32_t toUint(const std::string& ip) {
	in_addr a;
	return inet_pton(AF_INET, ip.c_str(), &a) == 1 ? ntohl(a.s_addr) : 0;
}

inline std::vector<std::string> csv(const std::string& line) {
	std::vector<std::string> v(1);
	for (char c : line) { if (c == ',') v.emplace_back(); else if (c != '\r') v.back() += c; }
	return v;
}

// files: Dateiinhalte vom ältesten zum neuesten.
inline std::vector<Lease> parseLeases(const std::vector<std::string>& files, long now) {
	std::map<uint32_t, Lease> byIp;
	for (auto& text : files) {
		std::istringstream in(text);
		std::string line;
		while (std::getline(in, line)) {
			auto c = csv(line);
			if (c.size() < 9) continue;
			const uint32_t ip = toUint(c[0]);
			if (!ip) continue;   // Kopfzeile
			Lease l;
			l.ip = c[0]; l.mac = c[1]; l.raw = line;
			l.lifetime = atol(c[3].c_str()); l.expire = atol(c[4].c_str());
			l.subnetId = atoi(c[5].c_str());
			l.hostname = c[8];
			if (!l.hostname.empty() && l.hostname.back() == '.') l.hostname.pop_back();
			if (c.size() > 9) l.state = atoi(c[9].c_str());
			if (l.lifetime == 0 || l.state == 2) byIp.erase(ip); else byIp[ip] = l;
		}
	}
	std::vector<Lease> v;
	for (auto& p : byIp) if (p.second.expire > now) v.push_back(p.second);
	return v;
}

// Zeile, die den Lease löscht (angehängt, während Kea steht).
inline std::string deletionLine(const Lease& l) {
	auto c = csv(l.raw);
	if (c.size() < 9) return "";
	c[3] = "0";
	std::string s;
	for (size_t i = 0; i < c.size(); i++) s += (i ? "," : "") + c[i];
	return s;
}

inline std::string dateText(long t) {
	time_t x = t;
	tm b;
	char s[32];
	localtime_r(&x, &b);
	strftime(s, sizeof(s), "%d.%m.%Y %H:%M:%S", &b);
	return s;
}

// ---- Konfiguration -------------------------------------------------------
inline std::string str(const json::object& o, const char* key) {
	auto* v = o.if_contains(key);
	return v && v->is_string() ? std::string(v->as_string()) : "";
}

// Kea liest mehr als strenges JSON: Kommentare mit //, # und /* */ sowie ein
// überzähliges Komma vor } oder ]. Beides steht in der Beispieldatei, die das
// Debian-Paket nach /etc/kea legt. In Zeichenketten bleibt alles, wie es ist.
inline std::string strictJson(const std::string& in) {
	std::string out;
	size_t comma = std::string::npos;   // letztes Komma, dem nur Leerraum folgt
	for (size_t i = 0; i < in.size(); ) {
		const char c = in[i], n = i + 1 < in.size() ? in[i + 1] : 0;
		if (c == '#' || (c == '/' && n == '/')) { while (i < in.size() && in[i] != '\n') i++; continue; }
		if (c == '/' && n == '*') { const size_t e = in.find("*/", i + 2); i = e == std::string::npos ? in.size() : e + 2; out += ' '; continue; }
		if (c == '"') {
			const size_t a = i++;
			while (i < in.size() && in[i] != '"') i += in[i] == '\\' ? 2 : 1;
			i = std::min(i + 1, in.size());
			out.append(in, a, i - a);
			comma = std::string::npos;
			continue;
		}
		if ((c == '}' || c == ']') && comma != std::string::npos) out[comma] = ' ';
		if (c == ',') comma = out.size();
		else if (!isspace((unsigned char)c)) comma = std::string::npos;
		out += c;
		i++;
	}
	return out;
}

// Die unveränderte Beispieldatei des Pakets: Sie bedient keine Netzwerkkarte
// und kennt nur das für Anleitungen reservierte Netz 192.0.2.0/24. Ihre
// erfundenen Optionen und Reservierungen dürfen nie bei Clients ankommen;
// die Programme fangen deshalb statt mit ihr mit einer leeren Vorlage an.
inline bool isExample(const json::value& conf) {
	if (!conf.is_object()) return false;
	auto* d = conf.as_object().if_contains("Dhcp4");
	if (!d || !d->is_object()) return false;
	auto* ic = d->as_object().if_contains("interfaces-config");
	auto* ifs = ic && ic->is_object() ? ic->as_object().if_contains("interfaces") : NULL;
	auto* s = d->as_object().if_contains("subnet4");
	return ifs && ifs->is_array() && ifs->as_array().empty() && s && s->is_array() && s->as_array().size() == 1 &&
		s->as_array()[0].is_object() && str(s->as_array()[0].as_object(), "subnet") == "192.0.2.0/24";
}

inline json::value skeleton() {
	return json::object{ { "Dhcp4", json::object{
		{ "interfaces-config", json::object{ { "interfaces", json::array{ "*" } } } },
		{ "control-socket", json::object{ { "socket-type", "unix" }, { "socket-name", "/run/kea/kea4-ctrl-socket" } } },
		{ "lease-database", json::object{ { "type", "memfile" }, { "lfc-interval", 3600 } } },
		{ "valid-lifetime", 86400 }, { "renew-timer", 43200 }, { "rebind-timer", 75600 },
		{ "subnet4", json::array{} } } } };
}

// Ohne Netzwerkkarte verteilt Kea nichts, auch nicht mit einem Bereich.
inline void ensureInterfaces(json::value& conf) {
	auto& d = conf.as_object().at("Dhcp4").as_object();
	auto* ic = d.if_contains("interfaces-config");
	if (!ic || !ic->is_object()) { d["interfaces-config"] = json::object{ { "interfaces", json::array{ "*" } } }; return; }
	auto* ifs = ic->as_object().if_contains("interfaces");
	if (!ifs || (ifs->is_array() && ifs->as_array().empty())) ic->as_object()["interfaces"] = json::array{ "*" };
}

inline json::object* subnet(json::value& conf, const std::string& cidr) {
	if (!conf.is_object()) return NULL;
	auto* d = conf.as_object().if_contains("Dhcp4");
	if (!d || !d->is_object()) return NULL;
	auto* s = d->as_object().if_contains("subnet4");
	if (!s || !s->is_array()) return NULL;
	for (auto& v : s->as_array()) if (v.is_object() && str(v.as_object(), "subnet") == cidr) return &v.as_object();
	return NULL;
}

// Kea kennt kein "Bereich deaktivieren". Ein Bereich, der eine nie vergebene
// Clientklasse verlangt, wird für keinen Client gewählt -- auch nicht für
// Reservierungen und Erneuerungen, wie im Original.
static const char* const OFF_CLASS = "ice2k-deaktiviert";

inline bool scopeActive(const json::object& s) {
	if (str(s, "client-class") == OFF_CLASS) return false;
	if (auto* l = s.if_contains("client-classes")) if (l->is_array())
		for (auto& c : l->as_array()) if (c.is_string() && c.as_string() == OFF_CLASS) return false;
	return true;
}

// listSyntax: ab Kea 2.7.5 heißt die Angabe "client-classes" und ist eine Liste.
inline void setScopeActive(json::object& s, bool active, bool listSyntax) {
	if (scopeActive(s) == active) return;
	const char* keys[] = { "client-class", "client-classes" };
	if (!s.if_contains("user-context") || !s.at("user-context").is_object()) s["user-context"] = json::object();
	auto& uc = s.at("user-context").as_object();
	if (!active) {
		// Eine vorhandene Einschränkung für später aufheben.
		json::object keep;
		for (auto* k : keys) if (auto* v = s.if_contains(k)) keep[k] = *v;
		if (!keep.empty()) uc["ice2k-client-class"] = keep;
		for (auto* k : keys) s.erase(k);
		if (listSyntax) s["client-classes"] = json::array{ OFF_CLASS };
		else s["client-class"] = OFF_CLASS;
		return;
	}
	for (auto* k : keys) s.erase(k);
	if (auto* keep = uc.if_contains("ice2k-client-class")) {
		if (keep->is_object()) for (auto& e : keep->as_object()) s[e.key()] = e.value();
		uc.erase("ice2k-client-class");
	}
}

// "2.7.5" oder neuer?
inline bool wantsClassList(const std::string& version) {
	int a = 0, b = 0, c = 0;
	sscanf(version.c_str(), "%d.%d.%d", &a, &b, &c);
	return a > 2 || (a == 2 && (b > 7 || (b == 7 && c >= 5)));
}

// Setzt die genannten Optionen (leer = entfernen); alle anderen bleiben.
inline void setOptions(json::object& holder, const std::vector<std::pair<std::string, std::string> >& values) {
	json::array out;
	if (auto* old = holder.if_contains("option-data")) if (old->is_array())
		for (auto& o : old->as_array()) {
			bool ours = false;
			if (o.is_object()) for (auto& v : values) if (str(o.as_object(), "name") == v.first) ours = true;
			if (!ours) out.push_back(o);
		}
	for (auto& v : values) if (!v.second.empty()) out.push_back(json::object{ { "name", v.first }, { "data", v.second } });
	if (out.empty()) holder.erase("option-data"); else holder["option-data"] = out;
}

// ---- Statistik -------------------------------------------------------------
struct Stats {
	unsigned long total = 0, used = 0;
	unsigned long free() const { return total > used ? total - used : 0; }
	int percent(unsigned long n) const { return total ? (int)((n * 100 + total / 2) / total) : 0; }
};

// ranges: vergebbare Bereiche (Anfang, Ende). Belegt zählt nur, was darin liegt.
inline Stats stats(const std::vector<std::pair<std::string, std::string> >& ranges, const std::vector<Lease>& leases, int subnetId) {
	Stats s;
	for (auto& r : ranges) {
		const uint32_t a = toUint(r.first), b = toUint(r.second);
		if (!a || b < a) continue;
		s.total += (unsigned long)(b - a) + 1;
		for (auto& l : leases) if (l.subnetId == subnetId && toUint(l.ip) >= a && toUint(l.ip) <= b) s.used++;
	}
	return s;
}

} // namespace dhcp
