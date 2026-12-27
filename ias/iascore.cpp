// iascore.cpp -- siehe iascore.h
#include "iascore.h"

#include <algorithm>
#include <arpa/inet.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <sstream>

namespace ias {

struct KindInfo { const char *name, *text, *attribute; };
static const KindInfo INFO[KINDS] = {
	{ "Windows-Groups", "Windows-Gruppen, zu denen der Benutzer gehört", NULL },
	{ "Day-And-Time-Restrictions", "Zeiträume und Tage, während der Benutzer Verbindungen herstellen können", NULL },
	{ "Client-Friendly-Name", "Angezeigter Name für den RADIUS-Client", "Tmp-String-0" },
	{ "Client-IP-Address", "IP-Adresse des RADIUS-Clients", "Tmp-String-1" },
	{ "NAS-IP-Address", "IP-Adresse des NAS, von dem die Anforderung stammt", "NAS-IP-Address" },
	{ "NAS-Identifier", "Zeichenfolge, die das NAS identifiziert", "NAS-Identifier" },
	{ "NAS-Port-Type", "Art des physikalischen Anschlusses, den das NAS verwendet", "NAS-Port-Type" },
	{ "Called-Station-ID", "Vom Benutzer gewählte Rufnummer, bei WLAN der Zugangspunkt", "Called-Station-Id" },
	{ "Calling-Station-ID", "Rufnummer des Anrufers, bei WLAN die MAC-Adresse", "Calling-Station-Id" },
	{ "Service-Type", "Vom Benutzer angeforderter Dienst", "Service-Type" },
};
const char* kindName(Kind k) { return INFO[k].name; }
const char* kindText(Kind k) { return INFO[k].text; }

static std::string trim(const std::string& s) {
	size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
	return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}
static Strings split(const std::string& s, char sep) {
	Strings o;
	std::istringstream in(s);
	for (std::string p; std::getline(in, p, sep); ) o.push_back(p);
	return o;
}
static std::string join(const Strings& v, const char* sep) {
	std::string o;
	for (size_t i = 0; i < v.size(); i++) o += (i ? sep : "") + v[i];
	return o;
}
static bool printable(const std::string& s) {
	for (unsigned char c : s) if (c < 32 || c == 127) return false;
	return true;
}

// ---------------------------------------------------------------------
// Eigene Datei
// ---------------------------------------------------------------------
Config parse(const std::string& text) {
	Config c;
	enum { NONE, SERVER, CLIENT, POLICY } in = NONE;
	std::istringstream s(text);
	for (std::string l; std::getline(s, l); ) {
		l = trim(l);
		if (l.empty() || l[0] == '#') continue;
		if (l == "[server]") { in = SERVER; continue; }
		if (l == "[client]") { in = CLIENT; c.clients.push_back(Client()); continue; }
		if (l == "[policy]") {
			in = POLICY;
			Policy p;
			p.pap = p.mschap2 = p.peap = false;
			c.policies.push_back(p);
			continue;
		}
		if (l[0] == '[') { in = NONE; continue; }
		const size_t eq = l.find('=');
		if (eq == std::string::npos) continue;
		const std::string k = l.substr(0, eq), v = l.substr(eq + 1);
		const bool on = v == "1";
		if (in == SERVER) {
			Settings& x = c.settings;
			if (k == "description") x.description = v;
			else if (k == "auth-ports") x.authPorts = v;
			else if (k == "acct-ports") x.acctPorts = v;
			else if (k == "log-auth") x.logAuth = on;
			else if (k == "log-acct") x.logAcct = on;
			else if (k == "log-dir") x.logDir = v;
			else if (k == "log-period") x.logPeriod = atoi(v.c_str());
		} else if (in == CLIENT) {
			Client& x = c.clients.back();
			if (k == "name") x.name = v;
			else if (k == "address") x.address = v;
			else if (k == "secret") x.secret = v;
			else if (k == "signature") x.signature = on;
		} else if (in == POLICY) {
			Policy& x = c.policies.back();
			if (k == "name") x.name = v;
			else if (k == "enabled") x.enabled = on;
			else if (k == "grant") x.grant = on;
			else if (k == "pap") x.pap = on;
			else if (k == "mschap2") x.mschap2 = on;
			else if (k == "peap") x.peap = on;
			else if (k == "session") x.session = atoi(v.c_str());
			else if (k == "idle") x.idle = atoi(v.c_str());
			else if (k == "vlan") x.vlan = v;
			else if (k == "attribute") { const size_t b = v.find('|'); if (b != std::string::npos) x.attributes.push_back({ v.substr(0, b), v.substr(b + 1) }); }
			else if (k == "condition") {
				const size_t b = v.find('|');
				for (int i = 0; i < KINDS && b != std::string::npos; i++) if (v.substr(0, b) == INFO[i].name) {
					Condition d;
					d.kind = (Kind)i;
					if (i == GROUPS) d.values = split(v.substr(b + 1), '|');
					else if (i == TIMES) d.values = split(v.substr(b + 1), ' ');
					else d.values.push_back(v.substr(b + 1));     // ein Muster darf | enthalten
					x.conditions.push_back(d);
				}
			}
		}
	}
	return c;
}

std::string format(const Config& c) {
	std::ostringstream o;
	const Settings& s = c.settings;
	o << "# Internetauthentifizierungsdienst (ice2k). Bearbeitet von \"ias\"; daraus\n# entstehen die Dateien \"ice2k-ias\" in /etc/freeradius/3.0.\n"
	  << "[server]\ndescription=" << s.description << "\nauth-ports=" << s.authPorts << "\nacct-ports=" << s.acctPorts
	  << "\nlog-auth=" << s.logAuth << "\nlog-acct=" << s.logAcct << "\nlog-dir=" << s.logDir << "\nlog-period=" << s.logPeriod << "\n";
	for (auto& x : c.clients) o << "\n[client]\nname=" << x.name << "\naddress=" << x.address << "\nsecret=" << x.secret << "\nsignature=" << x.signature << "\n";
	for (auto& p : c.policies) {
		o << "\n[policy]\nname=" << p.name << "\nenabled=" << p.enabled << "\ngrant=" << p.grant << "\npap=" << p.pap << "\nmschap2=" << p.mschap2 << "\npeap=" << p.peap
		  << "\nsession=" << p.session << "\nidle=" << p.idle << "\nvlan=" << p.vlan << "\n";
		for (auto& d : p.conditions) o << "condition=" << INFO[d.kind].name << "|" << join(d.values, d.kind == TIMES ? " " : "|") << "\n";
		for (auto& a : p.attributes) o << "attribute=" << a.first << "|" << a.second << "\n";
	}
	return o.str();
}

// ---------------------------------------------------------------------
// Prüfen. Die Werte landen in der Konfiguration von FreeRADIUS, dort haben
// " \ % und Zeilenumbrüche eine Bedeutung.
// ---------------------------------------------------------------------
static bool safe(const std::string& s) { return printable(s) && s.find_first_of("\"\\%`{}") == std::string::npos; }

std::string check(const Client& c) {
	if (trim(c.name).empty()) return "Geben Sie einen angezeigten Namen ein.";
	if (!safe(c.name) || c.name.find('\'') != std::string::npos || c.name.find(',') != std::string::npos || c.name.find(';') != std::string::npos) return "Der Name enthält unzulässige Zeichen.";
	std::string a = c.address;
	const size_t p = a.find('/');
	int bits = -1;
	if (p != std::string::npos) {
		const std::string n = a.substr(p + 1);
		if (n.empty() || n.size() > 3 || n.find_first_not_of("0123456789") != std::string::npos) return "Ungültige Clientadresse: " + c.address;
		bits = atoi(n.c_str());
		a = a.substr(0, p);
	}
	unsigned char b[16];
	const bool v4 = inet_pton(AF_INET, a.c_str(), b) == 1, v6 = !v4 && inet_pton(AF_INET6, a.c_str(), b) == 1;
	if ((!v4 && !v6) || bits > (v4 ? 32 : 128)) return "Ungültige Clientadresse: " + c.address + "\n\nGeben Sie eine IP-Adresse oder ein Netz wie 192.168.1.0/24 an.";
	if (c.secret.size() < 8) return "Der gemeinsame geheime Schlüssel muss mindestens 8 Zeichen lang sein.\nEmpfohlen sind 22 oder mehr zufällige Zeichen.";
	if (!safe(c.secret)) return "Der gemeinsame geheime Schlüssel darf keines der folgenden Zeichen enthalten:\n\" \\ % ` { }";
	return "";
}

static bool validHour(const std::string& h) {
	if (h.size() != 4 || h[0] < '0' || h[0] > '6' || h[1] != ':' || !isdigit((unsigned char)h[2]) || !isdigit((unsigned char)h[3])) return false;
	return atoi(h.c_str() + 2) < 24;
}

std::string check(const Condition& c) {
	const std::string n = std::string("Bedingung \"") + INFO[c.kind].name + "\": ";
	if (c.values.empty() || (c.kind != TIMES && trim(c.values[0]).empty())) return n + "Geben Sie einen Wert an.";
	for (auto& v : c.values) {
		if (c.kind == TIMES) { if (!validHour(v)) return n + "ungültige Zeitangabe."; continue; }
		if (c.kind == GROUPS) {
			// DOMÄNE\Gruppe ist erlaubt, der umgekehrte Schrägstrich wird umgesetzt
			std::string g = v;
			const size_t b = g.find('\\');
			if (b != std::string::npos) g[b] = '_';
			if (!safe(g) || g.find('\'') != std::string::npos || g.find('|') != std::string::npos) return n + "Der Gruppenname enthält unzulässige Zeichen.";
			continue;
		}
		if (!printable(v) || v.find_first_of("\"%`") != std::string::npos) return n + "Das Muster darf keines der folgenden Zeichen enthalten: \" % `";
		int depth = 0;
		for (size_t i = 0; i < v.size(); i++) {
			if (v[i] == '\\') { if (++i >= v.size()) return n + "Das Muster endet mit einem umgekehrten Schrägstrich."; }
			else if (v[i] == '(') depth++;
			else if (v[i] == ')' && --depth < 0) break;
		}
		if (depth) return n + "Im Muster fehlt eine Klammer.";
	}
	return "";
}

std::string check(const Policy& p) {
	if (trim(p.name).empty()) return "Geben Sie einen Namen für die Richtlinie ein.";
	if (!safe(p.name) || p.name.find('\'') != std::string::npos || p.name.find(';') != std::string::npos) return "Der Name der Richtlinie enthält unzulässige Zeichen.";
	if (p.conditions.empty()) return "Die Richtlinie braucht mindestens eine Bedingung.";
	for (auto& c : p.conditions) { const std::string e = check(c); if (!e.empty()) return e; }
	if (p.grant && !p.pap && !p.mschap2 && !p.peap) return "Wählen Sie mindestens eine Authentifizierungsmethode aus.";
	if (p.session < 0 || p.idle < 0 || p.session > 60 * 24 * 365 || p.idle > 60 * 24 * 365) return "Ungültige Zeitangabe im Einwählprofil.";
	if (!p.vlan.empty() && (p.vlan.find_first_not_of("0123456789") != std::string::npos || p.vlan.size() > 4 || atoi(p.vlan.c_str()) < 1 || atoi(p.vlan.c_str()) > 4094)) return "Die VLAN-Kennung muss zwischen 1 und 4094 liegen.";
	for (auto& a : p.attributes) {
		if (a.first.empty()) return "Geben Sie den Namen des Attributs an.";
		for (unsigned char c : a.first) if (!isalnum(c) && c != '-' && c != '.' && c != '_') return "Ungültiger Attributname: " + a.first;
		if (a.second.empty() || !safe(a.second)) return "Der Wert des Attributs " + a.first + " fehlt oder enthält eines der Zeichen \" \\ % ` { }";
	}
	return "";
}

static Strings ports(const std::string& s) {
	Strings o;
	for (auto& p : split(s, ',')) if (!trim(p).empty()) o.push_back(trim(p));
	return o;
}

std::string check(const Settings& s) {
	std::set<std::string> seen;
	for (auto* list : { &s.authPorts, &s.acctPorts }) {
		const Strings v = ports(*list);
		if (v.empty()) return "Geben Sie mindestens einen UDP-Anschluss an.";
		for (auto& p : v) {
			if (p.find_first_not_of("0123456789") != std::string::npos || p.size() > 5 || atoi(p.c_str()) < 1 || atoi(p.c_str()) > 65535) return "Ungültiger Anschluss: " + p;
			if (!seen.insert(p).second) return "Der Anschluss " + p + " ist doppelt angegeben.";
		}
	}
	if (!printable(s.description)) return "Die Beschreibung enthält unzulässige Zeichen.";
	if (s.logDir.empty() || s.logDir[0] != '/' || !safe(s.logDir) || s.logDir.find_first_of(" '$;&|") != std::string::npos || s.logDir.find("..") != std::string::npos || s.logDir == "/") return "Geben Sie einen vollständigen Pfad ohne Leer- und Sonderzeichen für die Protokolldatei an.";
	return "";
}

std::string checkAll(const Config& c) {
	std::string e = check(c.settings);
	std::set<std::string> names;
	for (auto& x : c.clients) {
		if (e.empty()) e = check(x);
		if (e.empty() && !names.insert("c" + x.address).second) e = "Für die Adresse " + x.address + " gibt es bereits einen Client.";
	}
	for (auto& p : c.policies) {
		if (e.empty()) e = check(p);
		if (e.empty() && !names.insert("p" + p.name).second) e = "Eine Richtlinie mit dem Namen \"" + p.name + "\" ist bereits vorhanden.";
	}
	return e;
}

// ---------------------------------------------------------------------
// Anzeige
// ---------------------------------------------------------------------
std::string timesText(const Strings& hours) {
	static const char* const DAY[] = { "So", "Mo", "Di", "Mi", "Do", "Fr", "Sa" };
	static const int ORDER[] = { 1, 2, 3, 4, 5, 6, 0 };
	std::string bits[7];
	for (auto& b : bits) b.assign(24, '0');
	for (auto& h : hours) if (validHour(h)) bits[h[0] - '0'][atoi(h.c_str() + 2)] = '1';
	Strings o;
	for (int i = 0; i < 7; ) {
		const std::string& b = bits[ORDER[i]];
		int j = i;
		while (j + 1 < 7 && bits[ORDER[j + 1]] == b) j++;
		if (b.find('1') != std::string::npos) {
			std::string t = DAY[ORDER[i]];
			if (j > i) t += std::string("-") + DAY[ORDER[j]];
			for (size_t a = b.find('1'); a != std::string::npos; ) {
				size_t e = b.find('0', a);
				if (e == std::string::npos) e = 24;
				char x[32];
				snprintf(x, sizeof x, " %02d:00-%02d:00", (int)a, (int)e);
				t += x;
				a = b.find('1', e);
			}
			o.push_back(t);
		}
		i = j + 1;
	}
	return join(o, ", ");
}

std::string describe(const Condition& c) {
	const std::string n = INFO[c.kind].name;
	if (c.kind == GROUPS) return n + " stimmt überein mit \"" + join(c.values, "; ") + "\"";
	if (c.kind == TIMES) return n + " stimmt überein mit \"" + timesText(c.values) + "\"";
	return n + " stimmt überein mit \"" + c.values[0] + "\"";
}

// ---------------------------------------------------------------------
// FreeRADIUS
// ---------------------------------------------------------------------
static const char* const HEAD = "# Erzeugt vom Internetauthentifizierungsdienst (ice2k) aus /etc/ice2k/ias.conf.\n# Änderungen von Hand gehen beim nächsten Speichern verloren.\n\n";

std::string modulesFile(const Config& c, const std::string& workgroup) {
	std::ostringstream o;
	o << HEAD
	  << "# Kennwort im Klartext (PAP): Konten dieses Computers und, über winbind, der\n# Domäne\npam ice2k_pam {\n\tpam_auth = ice2k-ias\n}\n\n"
	  << "# MS-CHAP v2: Samba prüft die Antwort\nmschap ice2k_mschap {\n\tuse_mppe = yes\n\trequire_encryption = yes\n\trequire_strong = yes\n\twith_ntdomain_hack = yes\n"
	  << "\tntlm_auth = \"/usr/bin/ntlm_auth --allow-mschapv2 --request-nt-key --username=%{%{ice2k_mschap:User-Name}:-00}"
	  << (workgroup.empty() ? "" : " --domain=%{%{ice2k_mschap:NT-Domain}:-" + workgroup + "}")
	  << " --challenge=%{%{ice2k_mschap:Challenge}:-00} --nt-response=%{%{ice2k_mschap:NT-Response}:-00}\"\n}\n\n"
	  << "# Geschütztes EAP (PEAP) und EAP-TTLS\neap ice2k_eap {\n\tdefault_eap_type = peap\n\ttimer_expire = 60\n\tignore_unknown_eap_types = no\n\tmax_sessions = ${max_requests}\n"
	  << "\ttls-config ice2k-tls {\n\t\tprivate_key_file = ${confdir}/ice2k/server.key\n\t\tcertificate_file = ${confdir}/ice2k/server.crt\n\t\tcipher_list = \"DEFAULT\"\n\t\ttls_min_version = \"1.2\"\n\t\ttls_max_version = \"1.2\"\n\t\tcache {\n\t\t\tenable = no\n\t\t}\n\t}\n"
	  << "\tpeap {\n\t\ttls = ice2k-tls\n\t\tdefault_eap_type = mschapv2\n\t\tvirtual_server = \"ice2k-ias-tunnel\"\n\t}\n"
	  << "\tttls {\n\t\ttls = ice2k-tls\n\t\tdefault_eap_type = mschapv2\n\t\tvirtual_server = \"ice2k-ias-tunnel\"\n\t}\n\tmschapv2 {\n\t}\n}\n\n"
	  << "# Gruppenzugehörigkeit\nexec ice2k_ingroup {\n\twait = yes\n\tshell_escape = yes\n\ttimeout = 5\n}\n\n";
	static const char* const PERIOD[] = { "IN%Y%m%d.log", "IN%Y%m.log", "iaslog.log" };
	const int p = std::min(std::max(c.settings.logPeriod, 0), 2);
	o << "# Protokoll: Datum, Uhrzeit; Art; Benutzer; Client; Anschluss; Richtlinie;\n# Grund\nlinelog ice2k_log {\n\tfilename = \"" << c.settings.logDir << "/" << PERIOD[p] << "\"\n\tpermissions = 0640\n\treference = \"messages.%{%{reply:Packet-Type}:-%{Packet-Type}}\"\n"
	  << "\tformat = \"%{Packet-Type}\"\n\tmessages {\n";
	const std::string policy = "%{%{session-state:Tmp-String-2}:-%{Tmp-String-2}}", mid = ";%{%{session-state:Tmp-String-4}:-%{User-Name}};%{%{Tmp-String-0}:-%{Packet-Src-IP-Address}};%{%{NAS-Port-Type}:-%{NAS-Port}};";
	const std::string t = "%S";      // FreeRADIUS: vollständiger Zeitstempel
	o << "\t\tAccess-Accept = \"" << t << ";Gewährt" << mid << policy << ";\"\n"
	  << "\t\tAccess-Reject = \"" << t << ";Verweigert" << mid << policy << ";%{%{session-state:Tmp-String-3}:-%{%{Tmp-String-3}:-Anmeldung fehlgeschlagen (%{Module-Failure-Message})}}\"\n"
	  << "\t}\n}\n\nlinelog ice2k_acct {\n\tfilename = \"" << c.settings.logDir << "/" << PERIOD[p] << "\"\n\tpermissions = 0640\n\tformat = \"" << t << ";Konto %{Acct-Status-Type}" << mid
	  << ";%{Acct-Session-Id}, %{%{Acct-Session-Time}:-0} s, %{%{Acct-Input-Octets}:-0}/%{%{Acct-Output-Octets}:-0} Bytes\"\n}\n";
	return o.str();
}

static std::string slashes(const std::string& s) {     // Muster zwischen / /
	std::string o;
	for (size_t i = 0; i < s.size(); i++) {
		if (s[i] == '\\' && i + 1 < s.size()) { o += s[i]; o += s[++i]; }
		else if (s[i] == '/') o += "\\/";
		else o += s[i];
	}
	return o;
}

static std::string condition(const Condition& c, bool tunnel) {
	if (c.kind == GROUPS) {
		std::string o;
		for (auto& g : c.values) {
			std::string n = g;
			std::replace(n.begin(), n.end(), '\\', '/');      // die Hilfe kennt DOMÄNE/Gruppe
			o += (o.empty() ? "" : " || ") + ("(\"%{ice2k_ingroup:/usr/lib/ice2k/ias-ingroup %{hex:&User-Name} '" + n + "'}\" == \"ja\")");
		}
		return "(" + o + ")";
	}
	if (c.kind == TIMES) {
		// %t: "Mon Dec 28 08:12:01 2026"
		static const char* const DAY[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
		std::string o;
		for (int d = 0; d < 7; d++) {
			std::string h;
			for (auto& v : c.values) if (v[0] - '0' == d) h += (h.empty() ? "" : "|") + v.substr(2);
			if (!h.empty()) o += (o.empty() ? "" : " || ") + ("(\"%t\" =~ /^" + std::string(DAY[d]) + " .* (" + h + "):[0-9]+:/)");
		}
		return "(" + o + ")";
	}
	return std::string("(\"%{") + (tunnel ? "outer.request:" : "") + INFO[c.kind].attribute + "}\" =~ /" + slashes(c.values[0]) + "/i)";
}

static void policies(std::ostringstream& o, const Config& c, bool tunnel) {
	const std::string req = tunnel ? "outer.session-state" : "request", rep = tunnel ? "outer.session-state" : "reply";
	o << (tunnel ? "ice2k_ias_tunnel" : "ice2k_ias_direct") << " {\n";
	auto deny = [&](const char* in, const std::string& why) { o << in << "update " << req << " {\n" << in << "\t&Tmp-String-3 := \"" << why << "\"\n" << in << "}\n" << in << "reject\n"; };
	bool first = true;
	for (auto& p : c.policies) {
		if (!p.enabled) continue;
		o << (first ? "\tif (" : "\telsif (");
		first = false;
		for (size_t i = 0; i < p.conditions.size(); i++) o << (i ? " && " : "") << condition(p.conditions[i], tunnel);
		o << ") {\n\t\tupdate " << req << " {\n\t\t\t&Tmp-String-2 := \"" << p.name << "\"\n\t\t}\n";
		if (!p.grant) { deny("\t\t", "Die Richtlinie verweigert den Zugriff"); o << "\t}\n"; continue; }
		const char* const method = "Die Richtlinie lässt diese Authentifizierungsmethode nicht zu";
		if (tunnel) { if (!p.peap) deny("\t\t", method); }
		else {
			if (!p.pap) { o << "\t\tif (&User-Password) {\n"; deny("\t\t\t", method); o << "\t\t}\n"; }
			o << "\t\tif (&MS-CHAP-Response) {\n"; deny("\t\t\t", method); o << "\t\t}\n";
			if (!p.mschap2) { o << "\t\tif (&MS-CHAP2-Response) {\n"; deny("\t\t\t", method); o << "\t\t}\n"; }
		}
		if (!tunnel || p.peap) {
			if (p.session || p.idle || !p.vlan.empty() || !p.attributes.empty()) {
				o << "\t\tupdate " << rep << " {\n";
				if (p.session) o << "\t\t\t&Session-Timeout := " << p.session * 60 << "\n";
				if (p.idle) o << "\t\t\t&Idle-Timeout := " << p.idle * 60 << "\n";
				if (!p.vlan.empty()) o << "\t\t\t&Tunnel-Type := VLAN\n\t\t\t&Tunnel-Medium-Type := IEEE-802\n\t\t\t&Tunnel-Private-Group-Id := \"" << p.vlan << "\"\n";
				std::set<std::string> seen;
				for (auto& a : p.attributes) o << "\t\t\t&" << a.first << (seen.insert(a.first).second ? " := \"" : " += \"") << a.second << "\"\n";
				o << "\t\t}\n";
			}
			o << "\t\tok\n";
		}
		o << "\t}\n";
	}
	const char* const none = "Keine Richtlinie trifft zu";
	if (first) deny("\t", none);
	else { o << "\telse {\n"; deny("\t\t", none); o << "\t}\n"; }
	o << "}\n";
}

std::string policyFile(const Config& c) {
	std::ostringstream o;
	o << HEAD << "# Die Richtlinien gelten der Reihe nach; die erste, deren Bedingungen alle\n# zutreffen, entscheidet. Trifft keine zu, wird abgelehnt.\n\n";
	policies(o, c, false);
	o << "\n";
	policies(o, c, true);
	return o.str();
}

std::string siteFile(const Config& c) {
	std::ostringstream o;
	o << HEAD << "clients ice2k_ias_clients {\n";
	for (size_t i = 0; i < c.clients.size(); i++) {
		const Client& x = c.clients[i];
		o << "\tclient ice2k_" << i + 1 << " {\n\t\t" << (x.address.find(':') != std::string::npos ? "ipv6addr" : "ipaddr") << " = " << x.address
		  << "\n\t\tproto = udp\n\t\tshortname = \"" << x.name << "\"\n\t\tsecret = \"" << x.secret << "\"\n\t\trequire_message_authenticator = " << (x.signature ? "yes" : "no") << "\n\t}\n";
	}
	// Ohne Clients verlangt FreeRADIUS trotzdem einen Eintrag
	if (c.clients.empty()) o << "\tclient ice2k_none {\n\t\tipaddr = 127.0.0.1\n\t\tproto = udp\n\t\tshortname = \"(keiner)\"\n\t\tsecret = \"" << randomSecret() << "\"\n\t}\n";
	o << "}\n\nserver ice2k-ias {\n";
	bool v6 = false;
	for (auto& x : c.clients) if (x.address.find(':') != std::string::npos) v6 = true;
	for (int acct = 0; acct < 2; acct++) for (auto& p : ports(acct ? c.settings.acctPorts : c.settings.authPorts)) for (int six = 0; six <= v6; six++)
		o << "\tlisten {\n\t\ttype = " << (acct ? "acct" : "auth") << "\n\t\t" << (six ? "ipv6addr = ::" : "ipaddr = *") << "\n\t\tport = " << p << "\n\t\tclients = ice2k_ias_clients\n\t}\n";
	const std::string remember = "\t\tupdate request {\n\t\t\t&Tmp-String-0 := \"%{client:shortname}\"\n\t\t\t&Tmp-String-1 := \"%{%{Packet-Src-IP-Address}:-%{Packet-Src-IPv6-Address}}\"\n\t\t}\n";
	const char* const log = "\t\tice2k_log\n";
	o << "\n\tauthorize {\n" << remember << "\t\tfilter_username\n\t\tice2k_mschap\n\t\tice2k_eap {\n\t\t\tok = return\n\t\t}\n"
	  << "\t\tif (!&control:Auth-Type && &User-Password) {\n\t\t\tupdate control {\n\t\t\t\t&Auth-Type := ice2k_pam\n\t\t\t}\n\t\t}\n\t}\n"
	  << "\n\tauthenticate {\n\t\tAuth-Type MS-CHAP {\n\t\t\tice2k_mschap\n\t\t}\n\t\tAuth-Type mschap {\n\t\t\tice2k_mschap\n\t\t}\n\t\tice2k_mschap\n\t\tice2k_pam\n\t\tice2k_eap\n\t}\n"
	  << "\n\tpreacct {\n" << remember << "\t\tpreprocess\n\t}\n"
	  << "\n\taccounting {\n" << (c.settings.logAcct ? "\t\tice2k_acct\n" : "\t\tok\n") << "\t}\n"
	  << "\n\tpost-auth {\n\t\t# Bei PEAP hat der Tunnel schon entschieden\n\t\tif (&EAP-Message) {\n\t\t\tupdate {\n\t\t\t\t&reply: += &session-state:\n\t\t\t}\n\t\t}\n\t\telse {\n\t\t\tice2k_ias_direct\n\t\t}\n"
	  << (c.settings.logAuth ? log : "")
	  << "\t\tPost-Auth-Type REJECT {\n" << (c.settings.logAuth ? "\t\t\tice2k_log\n" : "") << "\t\t\tattr_filter.access_reject\n\t\t\tice2k_eap\n\t\t}\n\t}\n}\n"
	  << "\n# Im PEAP-Tunnel: hier steht der wirkliche Benutzername\nserver ice2k-ias-tunnel {\n"
	  << "\tauthorize {\n\t\tfilter_username\n\t\tupdate outer.session-state {\n\t\t\t&Tmp-String-4 := \"%{User-Name}\"\n\t\t}\n\t\tice2k_mschap\n\t\tice2k_eap {\n\t\t\tok = return\n\t\t}\n"
	  << "\t\tif (!&control:Auth-Type && &User-Password) {\n\t\t\tupdate control {\n\t\t\t\t&Auth-Type := ice2k_pam\n\t\t\t}\n\t\t}\n\t}\n"
	  << "\n\tauthenticate {\n\t\tAuth-Type MS-CHAP {\n\t\t\tice2k_mschap\n\t\t}\n\t\tAuth-Type mschap {\n\t\t\tice2k_mschap\n\t\t}\n\t\tice2k_mschap\n\t\tice2k_pam\n\t\tice2k_eap\n\t}\n"
	  << "\n\tpost-auth {\n\t\tice2k_ias_tunnel\n\t\tupdate outer.session-state {\n\t\t\t&User-Name := &User-Name\n\t\t}\n\t\tPost-Auth-Type REJECT {\n\t\t\tif (!&outer.session-state:Tmp-String-3) {\n\t\t\t\tupdate outer.session-state {\n\t\t\t\t\t&Tmp-String-3 := \"Anmeldung fehlgeschlagen (%{Module-Failure-Message})\"\n\t\t\t\t}\n\t\t\t}\n\t\t\tattr_filter.access_reject\n\t\t}\n\t}\n}\n";
	return o.str();
}

std::string randomSecret() {
	static const char A[] = "ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz23456789";
	std::string o;
	FILE* f = fopen("/dev/urandom", "rb");
	while (f && o.size() < 32) { const int c = fgetc(f); if (c == EOF) break; if (c < 4 * 57) o += A[c % 57]; }
	if (f) fclose(f);
	return o;
}

bool parseLog(const std::string& line, LogEntry& e) {
	Strings p = split(line, ';');
	if (p.size() < 6) return false;
	p.resize(std::max<size_t>(p.size(), 7));
	e.when = p[0]; e.type = p[1]; e.user = p[2]; e.client = p[3]; e.port = p[4]; e.policy = p[5]; e.reason = p[6];
	for (size_t i = 7; i < p.size(); i++) e.reason += ";" + p[i];
	return true;
}

// $1 Ordner mit conf, modules, site, policy; $2 "1", wenn der Server zu einer
// Domäne gehört
const char* const APPLY = R"SH(
T=$1; R=/etc/freeradius/3.0
S=$(mktemp -d /run/ice2k-ias.XXXXXX) || exit 3
FILES="mods-available/ice2k-ias sites-available/ice2k-ias policy.d/ice2k-ias"
LINKS="mods-enabled/ice2k-ias sites-enabled/ice2k-ias sites-enabled/default"
for f in $FILES $LINKS; do [ -e "$R/$f" ] || [ -L "$R/$f" ] && { mkdir -p "$S/$(dirname "$f")"; cp -a "$R/$f" "$S/$f"; }; done
[ -e /etc/ice2k/ias.conf ] && cp -a /etc/ice2k/ias.conf "$S/ias.conf"
undo() {
	for f in $FILES $LINKS; do rm -f "$R/$f"; [ -e "$S/$f" ] || [ -L "$S/$f" ] && cp -a "$S/$f" "$R/$f"; done
	if [ -e "$S/ias.conf" ]; then cp -a "$S/ias.conf" /etc/ice2k/ias.conf; else rm -f /etc/ice2k/ias.conf; fi
	rm -rf "$S"; exit "$1"
}
put() { install -o "$3" -g freerad -m 640 "$T/$1" "$2"; }
install -d -m 755 /etc/ice2k
install -m 600 "$T/conf" /etc/ice2k/ias.conf || undo 3
put modules "$R/mods-available/ice2k-ias" root && put site "$R/sites-available/ice2k-ias" root && put policy "$R/policy.d/ice2k-ias" root || undo 3
ln -sf ../mods-available/ice2k-ias "$R/mods-enabled/ice2k-ias"
ln -sf ../sites-available/ice2k-ias "$R/sites-enabled/ice2k-ias"
rm -f "$R/sites-enabled/default"
cat >/etc/pam.d/ice2k-ias <<'EOP'
# Internetauthentifizierungsdienst (ice2k): Anmeldung mit PAP
auth	sufficient	pam_unix.so
-auth	sufficient	pam_winbind.so use_first_pass
auth	required	pam_deny.so
account	sufficient	pam_unix.so
-account	sufficient	pam_winbind.so
account	required	pam_deny.so
EOP
D=$(sed -n 's/^log-dir=//p' "$T/conf")
[ -d "$D" ] || install -d -o freerad -g freerad -m 750 "$D"
if [ ! -s "$R/ice2k/server.crt" ]; then
	install -d -o root -g freerad -m 750 "$R/ice2k"
	N=$(hostname -f 2>/dev/null || hostname)
	umask 077
	if [ -f /etc/ice2k/ca/openssl.cnf ]; then
		openssl req -newkey rsa:2048 -nodes -keyout "$S/key" -out "$S/csr" -subj "/CN=$N" >/dev/null 2>&1 &&
		openssl ca -batch -notext -config /etc/ice2k/ca/openssl.cnf -extensions v3_server -days 825 -in "$S/csr" -out "$S/crt" >/dev/null 2>&1
	fi
	[ -s "$S/crt" ] || openssl req -x509 -newkey rsa:2048 -nodes -sha256 -days 1825 -keyout "$S/key" -out "$S/crt" -subj "/CN=$N" \
		-addext "subjectAltName=DNS:$N" -addext "extendedKeyUsage=serverAuth" >/dev/null 2>&1
	install -o root -g freerad -m 640 "$S/crt" "$R/ice2k/server.crt"
	install -o root -g freerad -m 640 "$S/key" "$R/ice2k/server.key"
fi
if [ "$2" = 1 ] && getent group winbindd_priv >/dev/null; then id -nG freerad | grep -qw winbindd_priv || usermod -aG winbindd_priv freerad; fi
if ! freeradius -Cx -lstdout >"$S/out" 2>&1; then grep -iE 'error|failed|unknown|expected|invalid|:[[]?[0-9]+[]]?:' "$S/out" | tail -8; undo 1; fi
if systemctl is-active -q freeradius; then systemctl restart freeradius >"$S/out" 2>&1 || { cat "$S/out"; undo 4; }; fi
rm -rf "$S"
)SH";

} // namespace ias
