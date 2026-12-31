// ---------------------------------------------------------------------
// exchange.h -- gemeinsame Bausteine für den Exchange-Nachbau
// (exadmin: Exchange System-Manager, dsadmin: Reiter "E-Mail-Adressen"
// und "Exchange-Features").
//
// Wie Exchange 2000 legt ice2k alles, was einen Empfänger ausmacht, im
// Active Directory ab -- im Attribut proxyAddresses des Benutzers:
//
//     SMTP:lars.wagner@firma.de   primäre SMTP-Adresse (Großbuchstaben)
//     smtp:lars@firma.de          weitere Adresse
//     XMPP:lars@im.firma.de       Instant Messaging aktiviert, Stammserver im.firma.de
//
// Ein Benutzer "hat ein Postfach", sobald er eine SMTP-Adresse besitzt.
// Das Präfix XMPP: steht für das, was Exchange 2000 in eigenen
// Schemaattributen hielt (Samba kennt das Exchange-Schema nicht);
// Lync/Skype for Business machte es mit "sip:" genauso.
//
// Empfängerrichtlinien liegen in /etc/ice2k/exchange-policies.conf, die
// Einstellungen der Dienste in /etc/ice2k/exchange.conf.
//
// Header-only und ohne GUI; Befehle laufen über einen Runner (i2ksudo im
// Programm, direkt im Test).
// ---------------------------------------------------------------------
#pragma once
#include <unistd.h>
#include <string>
#include <vector>
#include <map>
#include <functional>
#include <sstream>
#include <algorithm>
#include <cctype>
#include <cstdint>

namespace exch {

typedef std::function<int(const std::vector<std::string>&, std::string&)> Runner;

inline const char* confFile() { return "/etc/ice2k/exchange.conf"; }
inline const char* policyFile() { return "/etc/ice2k/exchange-policies.conf"; }
inline const char* ldapiUrl() { return "ldapi://%2Fvar%2Flib%2Fsamba%2Fprivate%2Fldap_priv%2Fldapi"; }
inline const char* samLdb() { return "/var/lib/samba/private/sam.ldb"; }

inline std::string trim(const std::string& s) {
	size_t a = s.find_first_not_of(" \t\r\n");
	if (a == std::string::npos) return "";
	size_t b = s.find_last_not_of(" \t\r\n");
	return s.substr(a, b - a + 1);
}

inline std::string lower(std::string s) {
	for (auto& c : s) c = (char)std::tolower((unsigned char)c);
	return s;
}

inline std::string upper(std::string s) {
	for (auto& c : s) c = (char)std::toupper((unsigned char)c);
	return s;
}

inline std::vector<std::string> lines(const std::string& s) {
	std::vector<std::string> out;
	std::istringstream in(s);
	std::string l;
	while (std::getline(in, l)) {
		if (!l.empty() && l.back() == '\r') l.pop_back();
		out.push_back(l);
	}
	return out;
}

// ---------------------------------------------------------------------
// Active Directory (Samba als Domänencontroller)
// ---------------------------------------------------------------------
struct AdInfo {
	bool isDC = false;
	std::string realm;      // TEST.LAN
	std::string dnsDomain;  // test.lan
	std::string baseDN;     // DC=test,DC=lan
	std::string netbios;    // TEST
};

inline std::string smbConfValue(const std::string& conf, const std::string& key) {
	for (auto& l : lines(conf)) {
		std::string t = trim(l);
		size_t eq = t.find('=');
		if (eq == std::string::npos) continue;
		if (lower(trim(t.substr(0, eq))) == key) return trim(t.substr(eq + 1));
	}
	return "";
}

inline AdInfo detectAd(const std::string& smbConf) {
	AdInfo ad;
	std::string role = lower(smbConfValue(smbConf, "server role"));
	if (role.find("domain controller") == std::string::npos) return ad;
	ad.isDC = true;
	ad.realm = upper(smbConfValue(smbConf, "realm"));
	ad.dnsDomain = lower(ad.realm);
	ad.netbios = upper(smbConfValue(smbConf, "workgroup"));
	std::string dn, part;
	std::istringstream in(ad.dnsDomain);
	while (std::getline(in, part, '.')) {
		if (part.empty()) continue;
		if (!dn.empty()) dn += ",";
		dn += "DC=" + part;
	}
	ad.baseDN = dn;
	return ad;
}

// ---------------------------------------------------------------------
// Base64 (LDIF liefert Nicht-ASCII-Werte als "attr:: ...")
// ---------------------------------------------------------------------
inline std::string base64Decode(const std::string& in) {
	static const std::string chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	std::string out;
	int val = 0, bits = -8;
	for (unsigned char c : in) {
		size_t p = chars.find((char)c);
		if (p == std::string::npos) continue;
		val = (val << 6) + (int)p;
		bits += 6;
		if (bits >= 0) { out += (char)((val >> bits) & 0xFF); bits -= 8; }
	}
	return out;
}

inline std::string base64Encode(const std::string& in) {
	static const char* chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	std::string out;
	int val = 0, bits = -6;
	for (unsigned char c : in) {
		val = (val << 8) + c;
		bits += 8;
		while (bits >= 0) { out += chars[(val >> bits) & 0x3F]; bits -= 6; }
	}
	if (bits > -6) out += chars[((val << 8) >> (bits + 8)) & 0x3F];
	while (out.size() % 4) out += '=';
	return out;
}

// Eine LDIF-Zeile "attr: wert" bzw. base64-kodiert, wenn nötig.
inline std::string ldifLine(const std::string& attr, const std::string& value) {
	bool safe = !value.empty() && value[0] != ' ' && value[0] != ':' && value[0] != '<' && value.back() != ' ';
	for (unsigned char c : value) if (c < 32 || c > 126) safe = false;
	return safe ? attr + ": " + value + "\n" : attr + ":: " + base64Encode(value) + "\n";
}

typedef std::multimap<std::string, std::string> LdifRecord;   // Schlüssel klein geschrieben

inline std::vector<LdifRecord> parseLdif(const std::string& text) {
	std::vector<LdifRecord> out;
	LdifRecord rec;
	std::string last;
	auto add = [&](const std::string& l) {
		size_t c = l.find(':');
		if (c == std::string::npos) return;
		std::string k = lower(l.substr(0, c)), v;
		if (c + 1 < l.size() && l[c + 1] == ':') v = base64Decode(trim(l.substr(c + 2)));
		else v = c + 1 < l.size() ? l.substr(c + 1) : "";
		if (!v.empty() && v[0] == ' ') v = v.substr(1);
		rec.insert({ k, v });
	};
	std::vector<std::string> ls = lines(text);
	ls.push_back("");
	for (auto& l : ls) {
		if (!l.empty() && l[0] == ' ') { last += l.substr(1); continue; }   // Fortsetzung
		if (!last.empty()) { add(last); last.clear(); }
		if (l.empty()) { if (!rec.empty()) out.push_back(rec); rec.clear(); continue; }
		if (l[0] == '#') continue;
		last = l;
	}
	return out;
}

inline std::string first(const LdifRecord& r, const std::string& key) {
	auto it = r.find(lower(key));
	return it == r.end() ? "" : it->second;
}

inline std::vector<std::string> all(const LdifRecord& r, const std::string& key) {
	std::vector<std::string> v;
	auto range = r.equal_range(lower(key));
	for (auto it = range.first; it != range.second; ++it) v.push_back(it->second);
	return v;
}

inline std::vector<LdifRecord> ldapiSearch(const Runner& root, const std::string& base, const std::string& filter,
                                           const std::vector<std::string>& attrs, const char* scope = "sub") {
	std::vector<std::string> args = { "ldapsearch", "-x", "-LLL", "-o", "ldif-wrap=no", "-H", ldapiUrl(),
	                                  "-b", base, "-s", scope, filter };
	args.insert(args.end(), attrs.begin(), attrs.end());
	std::string out;
	if (root(args, out) != 0) return {};
	return parseLdif(out);
}

// ---------------------------------------------------------------------
// Proxyadressen
// ---------------------------------------------------------------------
struct Proxy {
	std::string type;      // SMTP, XMPP, X400 ... (groß)
	std::string address;
	bool primary = false;
};

inline Proxy parseProxy(const std::string& s) {
	Proxy p;
	size_t c = s.find(':');
	if (c == std::string::npos) { p.type = "SMTP"; p.address = s; return p; }
	std::string t = s.substr(0, c);
	p.type = upper(t);
	p.primary = (t == p.type);
	p.address = s.substr(c + 1);
	return p;
}

inline std::string renderProxy(const Proxy& p) {
	return (p.primary ? upper(p.type) : lower(p.type)) + ":" + p.address;
}

inline bool hasMailbox(const std::vector<std::string>& proxies) {
	for (auto& s : proxies) if (parseProxy(s).type == "SMTP") return true;
	return false;
}

inline std::string primarySmtp(const std::vector<std::string>& proxies) {
	for (auto& s : proxies) { Proxy p = parseProxy(s); if (p.type == "SMTP" && p.primary) return p.address; }
	return "";
}

// XMPP-Adresse (Instant Messaging) oder leer
inline std::string imAddress(const std::vector<std::string>& proxies) {
	for (auto& s : proxies) { Proxy p = parseProxy(s); if (p.type == "XMPP") return p.address; }
	return "";
}

// Macht genau eine Adresse eines Typs zur Hauptadresse.
inline void setPrimary(std::vector<std::string>& proxies, const std::string& type, const std::string& address) {
	for (auto& s : proxies) {
		Proxy p = parseProxy(s);
		if (p.type != upper(type)) continue;
		p.primary = lower(p.address) == lower(address);
		s = renderProxy(p);
	}
}

inline bool containsAddress(const std::vector<std::string>& proxies, const std::string& type, const std::string& address) {
	for (auto& s : proxies) {
		Proxy p = parseProxy(s);
		if (p.type == upper(type) && lower(p.address) == lower(address)) return true;
	}
	return false;
}

inline bool validSmtp(const std::string& a) {
	size_t at = a.find('@');
	if (at == std::string::npos || at == 0 || at + 1 >= a.size() || a.find('@', at + 1) != std::string::npos) return false;
	for (unsigned char c : a) if (c <= 32 || c > 126 || c == ',' || c == ';' || c == '<' || c == '>') return false;
	return a.find('.', at) != std::string::npos;
}

// ---------------------------------------------------------------------
// Empfängerrichtlinien
// ---------------------------------------------------------------------
struct AddressTemplate {
	std::string type = "SMTP";
	std::string address;          // "@firma.de" (= Alias), "%g.%s@firma.de" ...
	bool primary = false;
};

struct Policy {
	std::string name;
	std::string group;            // leer = alle Postfächer, sonst Mitglieder dieser Gruppe (CN)
	std::vector<AddressTemplate> addresses;
	bool isDefault() const { return name == "Default Policy"; }
};

inline Policy defaultPolicy(const std::string& domain) {
	Policy p;
	p.name = "Default Policy";
	AddressTemplate t;
	t.address = "@" + domain;
	t.primary = true;
	p.addresses.push_back(t);
	return p;
}

// Format:
//   [Name]
//   group = <CN einer Gruppe>   (leer: alle)
//   address = SMTP:@firma.de    (Großbuchstaben = Hauptadresse)
// Reihenfolge in der Datei = Priorität; "Default Policy" steht immer zuletzt.
inline std::vector<Policy> parsePolicies(const std::string& text) {
	std::vector<Policy> out;
	for (auto& l : lines(text)) {
		std::string t = trim(l);
		if (t.empty() || t[0] == '#') continue;
		if (t[0] == '[' && t.back() == ']') { Policy p; p.name = trim(t.substr(1, t.size() - 2)); out.push_back(p); continue; }
		if (out.empty()) continue;
		size_t eq = t.find('=');
		if (eq == std::string::npos) continue;
		std::string k = lower(trim(t.substr(0, eq))), v = trim(t.substr(eq + 1));
		if (k == "group") out.back().group = v;
		else if (k == "address") {
			Proxy px = parseProxy(v);
			AddressTemplate a;
			a.type = px.type; a.address = px.address; a.primary = px.primary;
			out.back().addresses.push_back(a);
		}
	}
	// Standardrichtlinie ans Ende
	std::stable_sort(out.begin(), out.end(), [](const Policy& a, const Policy& b) { return !a.isDefault() && b.isDefault(); });
	return out;
}

inline std::string renderPolicies(const std::vector<Policy>& policies) {
	std::ostringstream o;
	o << "# Empfängerrichtlinien (ice2k, Exchange System-Manager)\n"
	     "# Reihenfolge = Priorität; \"Default Policy\" gilt für alle übrigen Postfächer.\n"
	     "# Adressvorlagen: @domäne = Alias, %g = Vorname, %s = Nachname, %m = Alias,\n"
	     "# %1g = erster Buchstabe des Vornamens. Großgeschriebener Typ = Hauptadresse.\n";
	std::vector<Policy> sorted = policies;
	std::stable_sort(sorted.begin(), sorted.end(), [](const Policy& a, const Policy& b) { return !a.isDefault() && b.isDefault(); });
	for (auto& p : sorted) {
		o << "\n[" << p.name << "]\n";
		if (!p.group.empty()) o << "group = " << p.group << "\n";
		for (auto& a : p.addresses) {
			Proxy px; px.type = a.type; px.address = a.address; px.primary = a.primary;
			o << "address = " << renderProxy(px) << "\n";
		}
	}
	return o.str();
}

// Umlaute und Leerzeichen für Adressen: "Müller" -> "mueller"
inline std::string addressFold(const std::string& s) {
	static const std::map<std::string, std::string> map = {
		{ "ä", "ae" }, { "ö", "oe" }, { "ü", "ue" }, { "Ä", "ae" }, { "Ö", "oe" }, { "Ü", "ue" }, { "ß", "ss" },
		{ "é", "e" }, { "è", "e" }, { "á", "a" }, { "à", "a" }, { "ç", "c" }, { "ñ", "n" },
	};
	std::string out;
	for (size_t i = 0; i < s.size();) {
		bool done = false;
		for (auto& m : map) {
			if (s.compare(i, m.first.size(), m.first) == 0) { out += m.second; i += m.first.size(); done = true; break; }
		}
		if (done) continue;
		unsigned char c = (unsigned char)s[i++];
		if (std::isalnum(c) || c == '.' || c == '-' || c == '_') out += (char)std::tolower(c);
		else if (c >= 0x80) { while (i < s.size() && ((unsigned char)s[i] & 0xC0) == 0x80) i++; }   // anderes UTF-8 weglassen
	}
	return out;
}

struct UserFields {
	std::string sam, given, sn, display;
};

// Wendet eine Vorlage auf einen Benutzer an. Leer, wenn ein benötigtes
// Feld fehlt (z.B. %s ohne Nachnamen).
inline std::string expandTemplate(const std::string& tmpl, const UserFields& u) {
	size_t at = tmpl.rfind('@');
	if (at == std::string::npos) return "";
	std::string local = tmpl.substr(0, at), domain = lower(tmpl.substr(at + 1));
	if (local.empty()) local = "%m";
	std::string out;
	for (size_t i = 0; i < local.size(); i++) {
		if (local[i] != '%' || i + 1 >= local.size()) { out += local[i]; continue; }
		size_t j = i + 1;
		int n = 0;
		while (j < local.size() && std::isdigit((unsigned char)local[j])) n = n * 10 + (local[j++] - '0');
		if (j >= local.size()) break;
		char k = local[j];
		std::string v = k == 'g' ? u.given : k == 's' ? u.sn : k == 'm' ? u.sam : k == 'd' ? u.display : "";
		v = addressFold(v);
		if (v.empty()) return "";
		if (n > 0 && (int)v.size() > n) v = v.substr(0, n);
		out += v;
		i = j;
	}
	out = addressFold(out);
	while (!out.empty() && out[0] == '.') out.erase(0, 1);
	if (out.empty()) return "";
	return out + "@" + domain;
}

// Domänen, für die die Organisation zuständig ist (aus allen Richtlinien)
inline std::vector<std::string> acceptedDomains(const std::vector<Policy>& policies) {
	std::vector<std::string> d;
	for (auto& p : policies)
		for (auto& a : p.addresses) {
			if (a.type != "SMTP") continue;
			size_t at = a.address.rfind('@');
			if (at == std::string::npos) continue;
			std::string dom = lower(a.address.substr(at + 1));
			if (!dom.empty() && std::find(d.begin(), d.end(), dom) == d.end()) d.push_back(dom);
		}
	return d;
}

// Welche Richtlinie gilt für einen Benutzer? (erste passende; memberOf als DNs)
inline const Policy* policyFor(const std::vector<Policy>& policies, const std::vector<std::string>& memberOf) {
	for (auto& p : policies) {
		if (p.group.empty()) return &p;
		for (auto& dn : memberOf)
			if (lower(dn).compare(0, 3 + p.group.size() + 1, lower("CN=" + p.group + ",")) == 0) return &p;
	}
	return nullptr;
}

// Neue proxyAddresses nach einer Richtlinie: fehlende Adressen kommen
// dazu, die Hauptadresse der Richtlinie wird Hauptadresse (wie der
// Empfängeraktualisierungsdienst von Exchange 2000). Vorhandene Adressen
// bleiben erhalten.
inline std::vector<std::string> applyPolicy(const Policy& p, const UserFields& u, std::vector<std::string> proxies) {
	for (auto& a : p.addresses) {
		std::string addr = expandTemplate(a.address, u);
		if (addr.empty()) continue;
		if (!containsAddress(proxies, a.type, addr)) {
			Proxy px; px.type = a.type; px.address = addr; px.primary = false;
			proxies.push_back(renderProxy(px));
		}
		if (a.primary) setPrimary(proxies, a.type, addr);
	}
	return proxies;
}

// ---------------------------------------------------------------------
// Instant Messaging: virtuelle Server (Prosody), die Benutzerkonten aus
// Active Directory führen
// ---------------------------------------------------------------------
struct ImHome {
	std::string domain, name;
	bool ad = false;
};

inline std::vector<ImHome> listImHomes(const Runner& root, const std::string& confDir = "/etc/prosody/conf.d") {
	std::vector<ImHome> out;
	std::string ls;
	root({ "sh", "-c", "ls -1 '" + confDir + "' 2>/dev/null" }, ls);
	for (auto& f : lines(ls)) {
		if (f.compare(0, 9, "ice2k-im-") != 0) continue;
		std::string text;
		root({ "cat", confDir + "/" + f }, text);
		ImHome h;
		for (auto& l : lines(text)) {
			std::string t = trim(l);
			if (t.compare(0, 18, "-- ice2k-im-name: ") == 0) h.name = t.substr(18);
			if (t.compare(0, 11, "VirtualHost") == 0) {
				size_t a = t.find('"'), b = t.rfind('"');
				if (a != std::string::npos && b > a) h.domain = t.substr(a + 1, b - a - 1);
			}
			std::string ns;
			for (char c : t) if (c != ' ' && c != '\t') ns += c;
			if (ns == "authentication=\"ldap\"") h.ad = true;
		}
		if (h.name.empty()) h.name = h.domain;
		if (!h.domain.empty()) out.push_back(h);
	}
	return out;
}

// Rechnername mit Domäne aus "hostname -f". Kennt /etc/hosts den Namen nicht,
// stehen in der Ausgabe auch Warnungen von sudo und hostname: Es zählt nur
// eine Zeile, die wirklich ein Rechnername ist, sonst der Name des Kerns.
inline std::string hostName(const Runner& root) {
	std::string out;
	root({ "hostname", "-f" }, out);
	for (auto& l : lines(out)) {
		std::string h = lower(trim(l));
		if (!h.empty() && h.compare(0, 9, "localhost") != 0 && h.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-") == std::string::npos) return h;
	}
	char host[256] = { 0 };
	gethostname(host, sizeof(host) - 1);
	return lower(host);
}

} // namespace exch
