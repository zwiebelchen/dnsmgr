// ice2k-dhcp -- DHCP-Verwaltung (Kea) auf der Kommandozeile, Ausgabe als
// JSON. Bereiche stehen in der Kea-Konfiguration so, wie dhcpmgr sie anlegt.
#include "run.h"
#include "../dhcpmgr/dhcpcore.h"
#include <fstream>
#include <sys/stat.h>
#include <pwd.h>

static const char* const USAGE =
	"Aufruf (als root):\n"
	"  ice2k-dhcp show\n"
	"  ice2k-dhcp add-scope NETZ/BITS VON BIS NAME ROUTER DNS DOMÄNE STUNDEN\n"
	"  ice2k-dhcp set-scope NETZ/BITS NAME ROUTER DNS DOMÄNE STUNDEN\n"
	"  ice2k-dhcp delete-scope NETZ/BITS\n"
	"  ice2k-dhcp activate|deactivate NETZ/BITS\n"
	"  ice2k-dhcp add-reservation NETZ/BITS IP MAC NAME\n"
	"  ice2k-dhcp delete-reservation NETZ/BITS IP\n"
	"Leere Angaben als \"\". Rückgabewert 3: gespeichert, aber der Dienst startet nicht.\n";

static std::string envOr(const char* n, const char* d) { const char* v = getenv(n); return v ? v : d; }
static const std::string CONF = envOr("ICE2K_KEA_CONF", "/etc/kea/kea-dhcp4.conf"), LEASES = envOr("ICE2K_KEA_LEASES", "/var/lib/kea/kea-leases4.csv");
static const std::string SERVICE = "kea-dhcp4-server";

static std::string readFile(const std::string& f) { std::ifstream in(f); return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()); }
static std::string trim(std::string s) { while (!s.empty() && isspace((unsigned char)s.back())) s.pop_back(); size_t i = 0; while (i < s.size() && isspace((unsigned char)s[i])) i++; return s.substr(i); }

// Kommentare in der Datei sind erlaubt, gehen beim Speichern aber verloren.
// Eine unlesbare Datei wird nie überschrieben.
static bool load(json::value& v, std::string& err) {
	const std::string t = readFile(CONF);
	if (trim(t).empty()) {
		v = dhcp::skeleton();
		return true;
	}
	boost::system::error_code ec;
	v = json::parse(dhcp::strictJson(t), ec);
	if (ec || !v.is_object() || !v.as_object().if_contains("Dhcp4") || !v.at("Dhcp4").is_object()) { err = CONF + " ist nicht lesbar (" + (ec ? ec.message() : "der Abschnitt Dhcp4 fehlt") + "). Es wurde nichts geändert."; return false; }
	json::object& d = v.at("Dhcp4").as_object();
	if (!d.if_contains("subnet4") || !d.at("subnet4").is_array()) d["subnet4"] = json::array{};
	if (dhcp::isExample(v)) v = dhcp::skeleton();
	return true;
}
// 0 = gespeichert, 1 = Fehler (nichts geändert), 3 = gespeichert, aber der Dienst startet nicht
static bool notRestarted = false;
static int done(bool ok, const std::string& err) { return ok ? 0 : (fail(err), notRestarted ? 3 : 1); }
static bool save(const json::value& v, std::string& err) {
	const std::string tmp = CONF + ".ice2k-neu", text = json::serialize(v) + "\n";
	struct stat st;
	const bool had = !stat(CONF.c_str(), &st);
	{ std::ofstream o(tmp); o << text; o.close(); if (!o.good()) { unlink(tmp.c_str()); err = CONF + " konnte nicht geschrieben werden."; return false; } }
	chmod(tmp.c_str(), had ? st.st_mode & 07777 : 0644);
	if (had && chown(tmp.c_str(), st.st_uid, st.st_gid)) {}
	std::string out;
	// Als _kea wie der Dienst: AppArmor nimmt Kea die Sonderrechte von root,
	// und /etc/kea gehört unter Debian 13 _kea (0750).
	std::vector<std::string> check = { "kea-dhcp4", "-t", tmp };
	if (geteuid() == 0 && getpwnam("_kea") && CONF.rfind("/etc/kea/", 0) == 0) check.insert(check.begin(), { "setpriv", "--reuid=_kea", "--regid=_kea", "--init-groups" });
	const int rc = runCommand(check, out);
	if (rc != 0 && rc != 127) {
		std::string why = out;
		std::istringstream in(out);
		for (std::string l; std::getline(in, l);) if (l.find("rror") != std::string::npos) why = l;
		unlink(tmp.c_str());
		err = "Kea lehnt die Änderung ab, sie wurde nicht gespeichert:\n" + trim(why);
		return false;
	}
	const std::string original = CONF + ".original";   // mit den Kommentaren
	if (had && access(original.c_str(), F_OK) != 0 && link(CONF.c_str(), original.c_str())) {}
	if (rename(tmp.c_str(), CONF.c_str())) { unlink(tmp.c_str()); err = CONF + " konnte nicht ersetzt werden."; return false; }
	out.clear();
	if (runCommand({ "systemctl", "restart", SERVICE }, out)) { err = "Die Änderung ist gespeichert, der Dienst " + SERVICE + " ließ sich aber nicht neu starten:\n" + trim(out); notRestarted = true; return false; }
	return true;
}

static bool addr(const std::string& s) { in_addr a; return inet_pton(AF_INET, s.c_str(), &a) == 1; }
static bool addrs(const std::string& s) { for (auto& p : dhcp::csv(s)) if (!addr(trim(p))) return false; return true; }
static bool cidr(const std::string& s, uint32_t& net, uint32_t& mask) {
	const size_t p = s.find('/');
	if (p == std::string::npos || !addr(s.substr(0, p))) return false;
	const std::string b = s.substr(p + 1);
	if (b.empty() || b.size() > 2 || b.find_first_not_of("0123456789") != std::string::npos || atoi(b.c_str()) < 8 || atoi(b.c_str()) > 30) return false;
	mask = 0xFFFFFFFFu << (32 - atoi(b.c_str()));
	net = dhcp::toUint(s.substr(0, p));
	return (net & ~mask) == 0;
}
static std::string pair(const std::string& pool, bool second) {
	const size_t d = pool.find('-');
	return trim(d == std::string::npos ? pool : second ? pool.substr(d + 1) : pool.substr(0, d));
}
static std::string option(const json::object& o, const char* name) {
	if (auto* l = o.if_contains("option-data")) if (l->is_array()) for (auto& e : l->as_array()) if (e.is_object() && dhcp::str(e.as_object(), "name") == name) return dhcp::str(e.as_object(), "data");
	return "";
}

static int show() {
	json::value conf;
	std::string err, active, version;
	if (!load(conf, err)) return fail(err);
	std::vector<std::string> files;
	for (auto s : { ".2", ".1", "" }) files.push_back(readFile(LEASES + s));
	const auto leases = dhcp::parseLeases(files, time(NULL));
	runCommand({ "systemctl", "is-active", SERVICE }, active);
	json::array scopes, ls;
	for (auto& v : conf.at("Dhcp4").at("subnet4").as_array()) {
		if (!v.is_object()) continue;
		const json::object& s = v.as_object();
		const int id = s.if_contains("id") && s.at("id").is_number() ? s.at("id").to_number<int>() : 0;
		std::vector<std::pair<std::string, std::string> > ranges;
		json::array pools, res;
		if (auto* p = s.if_contains("pools")) if (p->is_array()) for (auto& e : p->as_array()) if (e.is_object()) {
			const std::string t = dhcp::str(e.as_object(), "pool");
			ranges.push_back({ pair(t, false), pair(t, true) });
			pools.push_back(json::value(ranges.back().first + " - " + ranges.back().second));
		}
		if (auto* r = s.if_contains("reservations")) if (r->is_array()) for (auto& e : r->as_array()) if (e.is_object())
			res.push_back(json::object{ { "ip", dhcp::str(e.as_object(), "ip-address") }, { "mac", dhcp::str(e.as_object(), "hw-address") }, { "name", dhcp::str(e.as_object(), "hostname") } });
		std::string name;
		if (auto* u = s.if_contains("user-context")) if (u->is_object()) name = dhcp::str(u->as_object(), "name");
		const dhcp::Stats st = dhcp::stats(ranges, leases, id);
		scopes.push_back(json::object{ { "subnet", dhcp::str(s, "subnet") }, { "id", id }, { "name", name }, { "active", dhcp::scopeActive(s) }, { "pools", pools }, { "reservations", res },
			{ "router", option(s, "routers") }, { "dns", option(s, "domain-name-servers") }, { "domain", option(s, "domain-name") },
			{ "hours", (s.if_contains("valid-lifetime") && s.at("valid-lifetime").is_number() ? s.at("valid-lifetime").to_number<long>() : 0) / 3600 }, { "total", st.total }, { "used", st.used } });
	}
	for (auto& l : leases) ls.push_back(json::object{ { "ip", l.ip }, { "mac", l.mac }, { "name", l.hostname }, { "expire", l.expire }, { "subnetId", l.subnetId }, { "declined", l.declined() } });
	return print(json::object{ { "running", trim(active) == "active" }, { "scopes", scopes }, { "leases", ls } });
}

static bool applyScope(json::object& s, const std::string& name, const std::string& router, const std::string& dns, const std::string& domain, const std::string& hours, std::string& err) {
	if (name.empty()) { err = "Der Name fehlt."; return false; }
	if ((!router.empty() && !addrs(router)) || (!dns.empty() && !addrs(dns))) { err = "Router und DNS-Server müssen IP-Adressen sein, mehrere mit Komma getrennt."; return false; }
	if (domain.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") != std::string::npos) { err = "Der Domänenname ist ungültig."; return false; }
	const long h = hours.find_first_not_of("0123456789") == std::string::npos ? atol(hours.c_str()) : 0;
	if (h < 1 || h > 8760) { err = "Die Leasedauer muss zwischen 1 und 8760 Stunden liegen."; return false; }
	dhcp::setOptions(s, { { "routers", router }, { "domain-name-servers", dns }, { "domain-name", domain } });
	s["valid-lifetime"] = h * 3600;
	if (!s.if_contains("user-context") || !s.at("user-context").is_object()) s["user-context"] = json::object();
	s.at("user-context").as_object()["name"] = name;
	return true;
}

int main(int argc, char** argv) {
	std::vector<std::string> a(argv + 1, argv + argc);
	const std::string cmd = a.empty() ? "" : a[0];
	if (cmd == "show" && a.size() == 1) return show();
	const struct { const char* n; size_t c; } cmds[] = { { "add-scope", 9 }, { "set-scope", 7 }, { "delete-scope", 2 }, { "activate", 2 }, { "deactivate", 2 }, { "add-reservation", 5 }, { "delete-reservation", 3 } };
	bool ok = false;
	for (auto& c : cmds) ok |= cmd == c.n && a.size() == c.c;
	if (!ok) { fputs(USAGE, stderr); return 2; }
	json::value conf;
	std::string err;
	uint32_t net, mask;
	if (!load(conf, err)) return fail(err);
	if (!cidr(a[1], net, mask)) return fail("Geben Sie das Netz als Netzadresse an, zum Beispiel 192.168.1.0/24.");
	json::array& list = conf.at("Dhcp4").as_object().at("subnet4").as_array();
	json::object* s = dhcp::subnet(conf, a[1]);
	auto inside = [&](const std::string& ip) { const uint32_t v = dhcp::toUint(ip); return addr(ip) && (v & mask) == net && v != net && v != (net | ~mask); };
	if (cmd == "add-scope") {
		if (!inside(a[2]) || !inside(a[3]) || dhcp::toUint(a[2]) > dhcp::toUint(a[3])) return fail("Anfang und Ende müssen im Netz liegen, der Anfang vor dem Ende.");
		int id = 1;
		for (auto& v : list) if (v.is_object()) {
			uint32_t n2, m2;
			if (cidr(dhcp::str(v.as_object(), "subnet"), n2, m2) && (net & mask & m2) == (n2 & mask & m2)) return fail("Das Netz überschneidet sich mit dem Bereich " + dhcp::str(v.as_object(), "subnet") + ".");
			if (v.as_object().if_contains("id") && v.at("id").is_number()) id = std::max(id, v.at("id").to_number<int>() + 1);
		}
		json::object n;
		n["id"] = id; n["subnet"] = a[1];
		n["pools"] = json::array{ json::object{ { "pool", a[2] + " - " + a[3] } } };
		n["reservations"] = json::array{};
		if (!applyScope(n, a[4], a[5], a[6], a[7], a[8], err)) return fail(err);
		list.push_back(n);
		return done(save(conf, err), err);
	}
	if (!s) return fail("Den Bereich " + a[1] + " gibt es nicht.");
	if (cmd == "set-scope") { if (!applyScope(*s, a[2], a[3], a[4], a[5], a[6], err)) return fail(err); }
	else if (cmd == "delete-scope") { for (auto it = list.begin(); it != list.end(); ++it) if (it->is_object() && dhcp::str(it->as_object(), "subnet") == a[1]) { list.erase(it); break; } }
	else if (cmd == "activate" || cmd == "deactivate") { std::string v; runCommand({ "kea-dhcp4", "-v" }, v); dhcp::setScopeActive(*s, cmd == "activate", dhcp::wantsClassList(trim(v))); }
	else {
		if (!s->if_contains("reservations") || !s->at("reservations").is_array()) (*s)["reservations"] = json::array{};
		json::array& r = s->at("reservations").as_array();
		if (cmd == "delete-reservation") {
			auto it = std::find_if(r.begin(), r.end(), [&](const json::value& v) { return v.is_object() && dhcp::str(v.as_object(), "ip-address") == a[2]; });
			if (it == r.end()) return fail("Die Reservierung gibt es nicht.");
			r.erase(it);
		} else {
			std::string m;
			for (char c : a[3]) if (isxdigit((unsigned char)c)) m += (char)tolower((unsigned char)c); else if (!strchr(":-. ", c)) return fail("Die MAC-Adresse ist ungültig.");
			if (m.size() != 12) return fail("Eine MAC-Adresse hat zwölf Hexadezimalziffern, zum Beispiel 00:11:22:33:44:55.");
			for (int i = 10; i > 0; i -= 2) m.insert(i, ":");
			if (!inside(a[2])) return fail("Die Adresse " + a[2] + " liegt nicht in diesem Bereich.");
			for (auto& v : r) if (v.is_object()) {
				if (dhcp::str(v.as_object(), "ip-address") == a[2]) return fail("Für diese Adresse gibt es schon eine Reservierung.");
				if (dhcp::str(v.as_object(), "hw-address") == m) return fail("Für dieses Gerät gibt es schon eine Reservierung.");
			}
			json::object n{ { "hw-address", m }, { "ip-address", a[2] } };
			if (!a[4].empty()) n["hostname"] = a[4];
			r.push_back(n);
		}
	}
	return done(save(conf, err), err);
}
