#include "prncore.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace prn {

static std::string trim(const std::string& s) {
	const size_t a = s.find_first_not_of(" \t\r\n");
	return a == std::string::npos ? "" : s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}
static std::string lower(std::string s) { for (char& c : s) c = (char)tolower((unsigned char)c); return s; }
static bool starts(const std::string& s, const char* p) { return s.rfind(p, 0) == 0; }

std::string decode(const std::string& s) {
	std::string r;
	for (size_t i = 0; i < s.size(); i++) {
		if (s[i] == '%' && i + 2 < s.size() && isxdigit((unsigned char)s[i + 1]) && isxdigit((unsigned char)s[i + 2])) { r += (char)strtol(s.substr(i + 1, 2).c_str(), NULL, 16); i += 2; }
		else r += s[i];
	}
	return r;
}

// ---------------------------------------------------------------------
// Texte
// ---------------------------------------------------------------------
std::string reasonText(const std::string& reasons) {
	static const std::pair<const char*, const char*> T[] = {
		{ "media-empty", "Kein Papier" }, { "media-needed", "Papier einlegen" }, { "media-jam", "Papierstau" }, { "media-low", "Wenig Papier" },
		{ "toner-empty", "Toner leer" }, { "toner-low", "Wenig Toner" }, { "marker-supply-empty", "Tinte/Toner leer" }, { "marker-supply-low", "Wenig Tinte/Toner" },
		{ "door-open", "Klappe offen" }, { "cover-open", "Abdeckung offen" }, { "offline", "Offline" }, { "connecting-to-device", "Verbindung wird hergestellt" },
		{ "timed-out", "Drucker antwortet nicht" }, { "host-unknown", "Druckername oder Adresse nicht gefunden" }, { "filter-failed", "Treiberprogramm ist gescheitert" }, { "cups-missing-filter", "Treiberprogramm fehlt" }, { "cups-insecure-filter", "Treiberprogramm wird abgelehnt" }, { "other", "Fehler" },
	};
	std::istringstream in(reasons);
	std::string r;
	for (std::string w; std::getline(in, w, ','); ) for (auto& t : T) if (starts(w, t.first)) { r += (r.empty() ? "" : ", ") + std::string(t.second); break; }
	return r;
}

// Ist das Gerät aus oder abgezogen, sagt CUPS das nur als englischen Satz
std::string reasonOf(const std::string& message) {
	static const std::pair<const char*, const char*> T[] = {
		{ "Unable to locate printer", "host-unknown" }, { "not responding", "timed-out" }, { "unreachable", "timed-out" }, { "Unable to get printer status", "timed-out" },
		{ "Unable to connect", "timed-out" }, { "Unable to contact", "timed-out" }, { "may not exist", "timed-out" }, { "Filter failed", "filter-failed" },
	};
	for (auto& t : T) if (message.find(t.first) != std::string::npos) return t.second;
	return "";
}

std::string statusText(const Printer& p) {
	const std::string why = reasonText(p.reasons);
	std::string s = p.state == 5 ? "Angehalten" : !p.accepting ? "Nimmt keine Aufträge an" : p.state == 4 ? "Druckt" : "Bereit";
	if (!why.empty()) s = p.state == 3 && p.accepting ? why : s + " - " + why;
	return s;
}

std::string jobStatus(const Job& j, const Printer* p) {
	switch (j.state) {
	case 3: return p && p->state == 5 ? "Wartet (Drucker angehalten)" : "Wartet";
	case 4: return "Angehalten";
	case 5: return "Wird gedruckt";
	case 6: return "Fehler - angehalten";
	case 7: return "Abgebrochen";
	case 8: return "Fehler";
	case 9: return "Gedruckt";
	}
	return "";
}

std::string sizeText(long k) {
	if (k < 1024) return std::to_string(k) + " KB";
	const long t = k * 10 / 1024;
	return std::to_string(t / 10) + "," + std::to_string(t % 10) + " MB";
}

static std::string hostOf(const std::string& uri) {
	const size_t a = uri.find("://");
	if (a == std::string::npos) return "";
	std::string h = uri.substr(a + 3);
	h = h.substr(0, h.find_first_of("/?"));
	const size_t at = h.rfind('@');
	if (at != std::string::npos) h = h.substr(at + 1);
	if (!h.empty() && h[0] == '[') return h.substr(1, h.find(']') - 1);
	return h.substr(0, h.find(':'));
}

std::string portName(const std::string& uri) {
	if (starts(uri, "socket:") || starts(uri, "lpd:") || starts(uri, "ipp:") || starts(uri, "ipps:") || starts(uri, "http:") || starts(uri, "https:")) {
		const std::string h = decode(hostOf(uri));   // gefundene Geräte heißen "Drucker%20im%20Flur._ipp._tcp.local"
		const size_t p = h.find("._");
		return p == std::string::npos ? "IP_" + h : h.substr(0, p);
	}
	if (starts(uri, "dnssd:")) { const std::string h = decode(hostOf(uri)); return h.substr(0, h.find("._")); }
	if (starts(uri, "usb:")) return "USB";
	if (starts(uri, "parallel:")) return "LPT1:";
	if (starts(uri, "serial:")) return "COM1:";
	if (starts(uri, "cups-pdf:")) return "PDF:";
	if (starts(uri, "file:")) return "FILE:";
	if (starts(uri, "smb:")) { const size_t p = uri.rfind('/'); return "\\\\" + hostOf(uri) + "\\" + decode(uri.substr(p + 1)); }
	return uri;
}

std::string portType(const std::string& uri) {
	if (starts(uri, "socket:")) return "Standard TCP/IP Port (RAW)";
	if (starts(uri, "lpd:")) return "Standard TCP/IP Port (LPR)";
	if (starts(uri, "ipps:") || starts(uri, "https:")) return "Internetdruckanschluss (IPP, verschlüsselt)";
	if (starts(uri, "ipp:") || starts(uri, "http:")) return "Internetdruckanschluss (IPP)";
	if (starts(uri, "dnssd:")) return "Im Netzwerk gefunden (DNS-SD)";
	if (starts(uri, "usb:")) return "USB-Anschluss";
	if (starts(uri, "parallel:")) return "Druckeranschluss";
	if (starts(uri, "serial:")) return "Serieller Anschluss";
	if (starts(uri, "cups-pdf:")) return "Ausgabe in PDF-Datei";
	if (starts(uri, "file:")) return "Ausgabe in Datei";
	if (starts(uri, "smb:")) return "Windows-Freigabe";
	return "Lokaler Anschluss";
}

// ---------------------------------------------------------------------
// Prüfen
// ---------------------------------------------------------------------
std::string checkName(const std::string& n) {
	if (n.empty()) return "Geben Sie einen Namen für den Drucker ein.";
	if (n.size() > 127) return "Der Name ist zu lang.";
	if (n[0] == '-') return "Der Name darf nicht mit einem Bindestrich beginnen.";
	for (unsigned char c : n) if (c <= ' ' || c == 127 || strchr("/\\#?'\"@,[]%", c)) return "Der Druckername darf keine Leerzeichen und keines dieser Zeichen enthalten:  / \\ # ? ' \" @ , [ ] %\n\nEinen freien Text nimmt das Feld \"Kommentar\" auf.";
	return "";
}

std::string checkShare(const std::string& n) {
	if (n.empty()) return "Geben Sie einen Freigabenamen ein.";
	if (n.size() > 80) return "Der Freigabename darf höchstens 80 Zeichen lang sein.";
	for (unsigned char c : n) if (c < ' ' || c == 127 || strchr("/\\[]:;|=,+*?<>\"%", c)) return "Der Freigabename enthält ein ungültiges Zeichen.";
	const std::string l = lower(n);
	if (n != trim(n) || l == "global" || l == "homes" || l == "printers" || l == "print$" || l == "ipc$" || l == "admin$" || l == "sysvol" || l == "netlogon") return "Dieser Freigabename ist reserviert oder ungültig.";
	return "";
}

std::string checkPrincipal(const std::string& n) {
	if (n.empty() || n == "@") return "Geben Sie einen Namen ein.";
	for (unsigned char c : n) if (c < ' ' || c == 127 || strchr(",\"'\\", c)) return "Der Name enthält ein ungültiges Zeichen.";
	if (n[0] == '-') return "Der Name ist ungültig.";
	return "";
}

std::string suggestName(const std::string& model) {
	std::string r;
	const std::string m = model.substr(0, std::min(model.find(','), model.find('(')));
	for (unsigned char c : trim(m)) r += c <= ' ' || strchr("/\\#?'\"@,[]%", c) ? '_' : (char)c;
	return r.substr(0, 60);
}

std::string netUri(Protocol p, const std::string& host, const std::string& port, const std::string& queue, std::string& error) {
	error.clear();
	if (host.empty()) { error = "Geben Sie den Druckernamen oder die IP-Adresse ein."; return ""; }
	for (unsigned char c : host) if (!isalnum(c) && !strchr(".-_:", c)) { error = "Der Name oder die IP-Adresse ist ungültig."; return ""; }
	const int n = port.empty() ? 0 : atoi(port.c_str());
	if (!port.empty() && (n < 1 || n > 65535 || port.find_first_not_of("0123456789") != std::string::npos)) { error = "Die Portnummer muss zwischen 1 und 65535 liegen."; return ""; }
	std::string q;
	for (unsigned char c : queue) {
		if (isalnum(c) || strchr("/._-", c)) q += (char)c;
		else { char b[4]; snprintf(b, sizeof b, "%%%02X", c); q += b; }
	}
	while (!q.empty() && q[0] == '/') q.erase(0, 1);
	const std::string h = host.find(':') != std::string::npos ? "[" + host + "]" : host;
	const std::string a = h + (n ? ":" + std::to_string(n) : "");
	switch (p) {
	case RAW: return "socket://" + h + ":" + std::to_string(n ? n : 9100);
	case LPR: if (q.empty()) { error = "Geben Sie den Warteschlangennamen ein, zum Beispiel lp."; return ""; } return "lpd://" + a + "/" + q;
	case IPP: return "ipp://" + a + "/" + (q.empty() ? "ipp/print" : q);
	case IPPS: return "ipps://" + a + "/" + (q.empty() ? "ipp/print" : q);
	}
	return "";
}

// ---------------------------------------------------------------------
// Ausgaben der CUPS-Werkzeuge
// ---------------------------------------------------------------------
std::vector<Device> parseDevices(const std::string& t) {
	std::vector<Device> r;
	std::istringstream in(t);
	for (std::string l; std::getline(in, l); ) {
		const size_t e = l.find('=');
		if (e == std::string::npos) continue;
		std::string k = trim(l.substr(0, e));
		const std::string v = trim(l.substr(e + 1));
		if (starts(k, "Device:")) { r.push_back(Device()); k = trim(k.substr(7)); }
		if (r.empty()) continue;
		Device& d = r.back();
		if (k == "uri") d.uri = v; else if (k == "class") d.cls = v; else if (k == "info") d.info = v; else if (k == "make-and-model") d.model = v == "Unknown" ? "" : v; else if (k == "device-id") d.id = v;
	}
	// Bloße Schemata wie "socket" sind Angebote, keine Geräte
	r.erase(std::remove_if(r.begin(), r.end(), [](const Device& d) { return d.uri.find(':') == std::string::npos; }), r.end());
	// Die serielle Schnittstelle meldet CUPS immer, ein Drucker hängt dort fast nie
	std::stable_partition(r.begin(), r.end(), [](const Device& d) { return !starts(d.uri, "serial:"); });
	return r;
}

std::vector<Driver> parseDrivers(const std::string& t) {
	static const char* const TWO[] = { "Fuji Xerox ", "Konica Minolta ", "KONICA MINOLTA ", "Fuji Film ", "Texas Instruments ", "Star Micronics " };
	std::vector<Driver> r;
	std::istringstream in(t);
	for (std::string l; std::getline(in, l); ) {
		const size_t s = l.find(' ');
		if (s == std::string::npos) continue;
		Driver d;
		d.id = l.substr(0, s);
		std::string m = trim(l.substr(s + 1));
		if (d.id == "raw") { d.maker = "Generic"; d.model = "Ohne Treiber (Daten unverändert weitergeben)"; }
		else if (d.id == "everywhere") { d.maker = "Generic"; d.model = "IPP Everywhere (treiberlos, AirPrint)"; }
		else {
			size_t n = m.find(' ');
			for (const char* w : TWO) if (starts(m, w)) n = std::string(w).size() - 1;
			d.maker = m.substr(0, n);
			d.model = n == std::string::npos ? m : trim(m.substr(n));
			const std::string low = lower(d.maker);
			if (isdigit((unsigned char)d.maker[0])) { d.maker = "Sonstige"; d.model = m; }
			else if (low == "hp" || low == "hewlett-packard") d.maker = "HP";
			else if (low == "konica minolta") d.maker = "Konica Minolta";
			else if (low == "epson") d.maker = "Epson";
			else if (low == "ricoh") d.maker = "Ricoh";
		}
		if (!d.model.empty()) r.push_back(d);
	}
	std::stable_sort(r.begin(), r.end(), [](const Driver& a, const Driver& b) { const std::string x = lower(a.maker), y = lower(b.maker); return x != y ? x < y : lower(a.model) < lower(b.model); });
	return r;
}

// ---------------------------------------------------------------------
// smb.conf
// ---------------------------------------------------------------------
namespace {
struct Section { std::string name; size_t from, to; std::map<std::string, std::string> keys; };   // Zeilen [from, to)

std::vector<std::string> split(const std::string& t) {
	std::vector<std::string> v;
	std::istringstream in(t);
	for (std::string l; std::getline(in, l); ) v.push_back(l);
	return v;
}
// Samba beachtet in Schlüsseln weder Leerzeichen noch Groß-/Kleinschreibung
std::string key(const std::string& s) { std::string r; for (char c : lower(s)) if (c != ' ' && c != '\t') r += c; return r; }

std::vector<Section> sections(const std::vector<std::string>& v) {
	std::vector<Section> r;
	for (size_t i = 0; i < v.size(); i++) {
		const std::string l = trim(v[i]);
		if (l.empty() || l[0] == '#' || l[0] == ';') continue;
		if (l[0] == '[' && l.find(']') != std::string::npos) {
			if (!r.empty()) r.back().to = i;
			Section s;
			s.name = l.substr(1, l.find(']') - 1);
			s.from = i;
			s.to = v.size();
			r.push_back(s);
		} else if (!r.empty()) {
			const size_t e = l.find('=');
			if (e != std::string::npos) r.back().keys[key(l.substr(0, e))] = trim(l.substr(e + 1));
		}
	}
	return r;
}
bool yes(const std::map<std::string, std::string>& m, const char* k, bool def) {
	const auto i = m.find(k);
	if (i == m.end()) return def;
	const std::string v = lower(i->second);
	return v == "yes" || v == "true" || v == "1" || v == "on";
}
bool printable(const Section& s) { return yes(s.keys, "printable", false) || yes(s.keys, "printok", false); }
std::string get(const Section& s, const char* k) { const auto i = s.keys.find(k); return i == s.keys.end() ? "" : i->second; }

// Schlüssel in einem Abschnitt setzen; v wird verändert
void put(std::vector<std::string>& v, const std::string& section, const std::string& k, const std::string& value) {
	for (const Section& s : sections(v)) if (lower(s.name) == section) {
		for (size_t i = s.from + 1; i < s.to; i++) {
			const std::string l = trim(v[i]);
			const size_t e = l.find('=');
			if (l.empty() || l[0] == '#' || l[0] == ';' || e == std::string::npos || key(l.substr(0, e)) != key(k)) continue;
			v[i] = "\t" + k + " = " + value;
			return;
		}
		v.insert(v.begin() + s.from + 1, "\t" + k + " = " + value);
		return;
	}
}
}

std::map<std::string, std::string> shares(const std::string& conf) {
	std::map<std::string, std::string> r;
	for (const Section& s : sections(split(conf))) {
		const std::string l = lower(s.name);
		if (l == "global" || l == "printers" || !printable(s) || !yes(s.keys, "available", true)) continue;
		std::string p = get(s, "printername");
		if (p.empty()) p = get(s, "printer");
		r[p.empty() ? s.name : p] = s.name;
	}
	return r;
}

bool sharesAll(const std::string& conf) {
	bool load = true, all = false;
	for (const Section& s : sections(split(conf))) {
		if (lower(s.name) == "global") load = yes(s.keys, "loadprinters", true);
		if (lower(s.name) == "printers") all = yes(s.keys, "available", true);
	}
	(void)load;       // ohne [printers] legt "load printers" nichts an
	return all;
}

bool hasSection(const std::string& conf, const std::string& name) {
	for (const Section& s : sections(split(conf))) if (lower(s.name) == lower(name)) return true;
	return false;
}

std::string setShare(const std::string& conf, const std::string& printer, const std::string& share, const std::string& comment) {
	std::vector<std::string> v = split(conf);
	// alten Abschnitt entfernen, aber Leerzeilen und Kommentare vor dem nächsten stehen lassen
	const std::map<std::string, std::string> old = shares(conf);
	const auto o = old.find(printer);
	std::vector<std::string> kept;     // von Hand ergänzte Zeilen, z.B. "valid users"
	if (o != old.end()) for (const Section& s : sections(v)) if (s.name == o->second) {
		size_t end = s.to;
		while (end > s.from + 1 && (trim(v[end - 1]).empty() || trim(v[end - 1])[0] == '#' || trim(v[end - 1])[0] == ';')) end--;
		for (size_t i = s.from + 1; i < end; i++) {
			const std::string l = trim(v[i]), k = key(l.substr(0, l.find('=')));
			if (k != "comment" && k != "path" && k != "printable" && k != "printok" && k != "printername" && k != "printer" && k != "browseable" && k != "guestok" && !l.empty()) kept.push_back(v[i]);
		}
		if (end < v.size() && trim(v[end]).empty()) end++;
		v.erase(v.begin() + s.from, v.begin() + end);
		break;
	}
	if (!share.empty()) {
		put(v, "global", "load printers", "no");
		put(v, "printers", "available", "no");
		if (!v.empty() && !trim(v.back()).empty()) v.push_back("");
		std::string c;
		for (char x : comment) c += x == '\n' || x == '\r' ? ' ' : x;
		v.push_back("[" + share + "]");
		if (!trim(c).empty()) v.push_back("\tcomment = " + trim(c));
		v.insert(v.end(), { "\tpath = /var/spool/samba", "\tprintable = yes", "\tprinter name = " + printer, "\tbrowseable = yes", "\tguest ok = no" });
		v.insert(v.end(), kept.begin(), kept.end());
	}
	std::string r;
	for (auto& l : v) r += l + "\n";
	return r;
}

} // namespace prn
