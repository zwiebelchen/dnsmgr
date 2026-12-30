// dhcpmgr.cpp
//
// DHCP-Manager fuer ice2k -- Nachbau des Windows 2000 "DHCP"-MMC-Snapins.
// Liest/schreibt die Kea-DHCPv4-Konfiguration (/etc/kea/kea-dhcp4.conf)
// ueber Boost.JSON.
//
// Baut auf demselben Muster wie dnsmgr.cpp auf: FXTreeList links,
// Detailansicht rechts, MMC-Toolbar-Icons, Root-Rechte via i2ksudo.

#include <fx.h>
#include <FXPNGIcon.h>
#include <FXGIFIcon.h>
#include "res/foxres.h"

#include <boost/json.hpp>

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <unistd.h>
#include <sys/wait.h>
#include <vector>
#include <string>
#include <fstream>
#include <sstream>
#include <algorithm>
#include "../common/svcprobe/svcprobe.h"
#include "../common/svcprobe/svcprompt.h"
#include "../common/ui/msgbox.h"
#include "../common/mmc/mmc.h"
#include "../common/mmc/overlay.h"
#include "../common/edition/edition.h"

namespace json = boost::json;
#include "dhcpcore.h"
#include "../common/remote/connect.h"

FXApp* app;
static bool g_haveRoot = false;
static const char* KEA_CONF = "/etc/kea/kea-dhcp4.conf";

// ---------------------------------------------------------------------
// Root-Rechte ueber i2ksudo -- identisches Muster wie in dnsmgr.cpp.
// ---------------------------------------------------------------------
static int runAsRoot(const std::vector<FXString>& args) {
	std::vector<char*> argv;
	argv.push_back((char*)"i2ksudo");
	for (auto& a : args) argv.push_back((char*)a.text());
	argv.push_back(NULL);

	pid_t pid = fork();
	if (pid == 0) {
		remote::execvp("i2ksudo", argv.data());
		_exit(127);
	} else if (pid > 0) {
		int status = 0;
		waitpid(pid, &status, 0);
		if (WIFEXITED(status)) return WEXITSTATUS(status);
		return -1;
	}
	return -1;
}

// Wie runAsRoot, liefert aber zusaetzlich die Ausgabe zurueck -- fuer
// Pruefungen, bei denen die Fehlermeldung des Befehls zaehlt.
static int runAsRootCaptured(const std::vector<FXString>& args, std::string& output) {
	std::vector<char*> argv;
	argv.push_back((char*)"i2ksudo");
	for (auto& a : args) argv.push_back((char*)a.text());
	argv.push_back(NULL);

	int pipefd[2];
	if (pipe(pipefd) != 0) return -1;
	pid_t pid = fork();
	if (pid == 0) {
		dup2(pipefd[1], STDOUT_FILENO);
		dup2(pipefd[1], STDERR_FILENO);
		close(pipefd[0]);
		close(pipefd[1]);
		remote::execvp("i2ksudo", argv.data());
		_exit(127);
	} else if (pid > 0) {
		close(pipefd[1]);
		char buf[4096];
		ssize_t n;
		while ((n = read(pipefd[0], buf, sizeof(buf))) > 0) output.append(buf, n);
		close(pipefd[0]);
		int status = 0;
		waitpid(pid, &status, 0);
		if (WIFEXITED(status)) return WEXITSTATUS(status);
		return -1;
	}
	close(pipefd[0]);
	close(pipefd[1]);
	return -1;
}

// Root-Aufruf im Format, das svcprobe erwartet.
static svcprobe::Runner rootRunner() {
	return [](const std::vector<std::string>& args, std::string& out) {
		std::vector<FXString> a;
		for (auto& s : args) a.push_back(FXString(s.c_str()));
		return runAsRootCaptured(a, out);
	};
}

static bool writeFileAsRoot(const FXString& path, const std::string& content) {
	if (remote::active()) {
		std::string err;
		if (!remote::writeFile(path.text(), content, err)) return false;
		return true;
	}
	char tmpname[] = "/tmp/dhcpmgr_XXXXXX";
	int fd = mkstemp(tmpname);
	if (fd < 0) return false;
	FILE* f = fdopen(fd, "w");
	if (!f) { close(fd); unlink(tmpname); return false; }
	fwrite(content.data(), 1, content.size(), f);
	fclose(f);

	int rc = runAsRoot({ FXString("cp"), FXString(tmpname), path });
	unlink(tmpname);
	return rc == 0;
}

// ---------------------------------------------------------------------
// Kea-Konfiguration lesen/schreiben ueber Boost.JSON.
// Keas Standard-Beispielkonfiguration enthaelt "//"-Kommentare, die
// striktes JSON (und damit Boost.JSON) nicht akzeptiert -- deshalb
// entfernen wir Zeilenkommentare vor dem Parsen (grob: alles nach
// einem "//" ausserhalb von Anfuehrungszeichen).
// ---------------------------------------------------------------------
static std::string stripJsonComments(const std::string& in) {
	std::string out;
	out.reserve(in.size());
	bool inString = false;
	for (size_t i = 0; i < in.size(); ++i) {
		if (!inString && i + 1 < in.size() && in[i] == '/' && in[i+1] == '/') {
			while (i < in.size() && in[i] != '\n') ++i;
			out += '\n';
			continue;
		}
		if (in[i] == '"' && (i == 0 || in[i-1] != '\\')) inString = !inString;
		out += in[i];
	}
	return out;
}

// Laedt die Kea-Konfiguration. Gibt bei Parse-Fehlern/leerer Config ein
// leeres json::object zurueck (Aufrufer prueft ueber isValidConfig()).
static json::value loadKeaConfig() {
	std::string content;
	if (g_haveRoot) {
		if (runAsRootCaptured({ "cat", KEA_CONF }, content) != 0) return json::object();
	} else {
		remote::ifstream in(KEA_CONF);
		if (!in.is_open()) return json::object();
		content.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
	}
	content = stripJsonComments(content);
	try {
		return json::parse(content);
	} catch (...) {
		return json::object();
	}
}

// An empty scope list is valid. Never treat unsupported syntax as a new server.
static bool isValidConfig(const json::value& v) {
	if (!v.is_object()) return false;
	auto* dhcp4 = v.as_object().if_contains("Dhcp4");
	if (!dhcp4 || !dhcp4->is_object()) return false;
	auto* subnets = dhcp4->as_object().if_contains("subnet4");
	return subnets && subnets->is_array();
}

// Legacy single-server operations must never overwrite HA membership or
// modify lease files on one side of a synchronized pair.
static bool hasHA(const json::value& v) {
	if (!v.is_object()) return false;
	auto* d = v.as_object().if_contains("Dhcp4");
	if (!d || !d->is_object()) return false;
	auto* hooks = d->as_object().if_contains("hooks-libraries");
	if (!hooks || !hooks->is_array()) return false;
	for (const auto& h : hooks->as_array())
		if (h.is_object() && dhcp::str(h.as_object(), "library").find("libdhcp_ha.so") != std::string::npos) return true;
	return false;
}
static bool refuseLegacyHA(FXWindow* owner) {
	if (!hasHA(loadKeaConfig())) return false;
	ice2kui::warning(owner, MBOX_OK, "DHCP-Failover",
		"Ein HA-Paar darf nicht mit Einzelserver-Operationen verändert werden. Verwenden Sie die Failover-Verwaltung.");
	return true;
}

// Vor dem Überschreiben von Kea selbst prüfen lassen: Mit einer fehlerhaften
// Datei startete der Dienst nicht mehr, und niemand bekäme eine Adresse.
static bool saveKeaConfig(const json::value& v) {
	if (refuseLegacyHA(FXApp::instance()->getActiveWindow()) || hasHA(v)) return false;
	const std::string content = json::serialize(v);
	if (remote::access("/usr/sbin/kea-dhcp4", X_OK) == 0) {
		std::string probeName, out;
		if (runAsRootCaptured({"mktemp", "/etc/kea/.ice2k-pruefung.XXXXXX"}, probeName) != 0) return false;
		const FXString probe = FXString(probeName.c_str()).trim();
		if (!writeFileAsRoot(probe, content)) { runAsRoot({"rm", "-f", probe}); return false; }
		const int rc = runAsRootCaptured({ FXString("/usr/sbin/kea-dhcp4"), FXString("-t"), probe }, out);
		runAsRoot({ FXString("rm"), FXString("-f"), probe });
		if (rc != 0) {
			std::string why;
			std::istringstream in(out);
			for (std::string l; std::getline(in, l); ) if (l.find("rror") != std::string::npos) why = l;
			ice2kui::error(FXApp::instance()->getActiveWindow(), MBOX_OK, "DHCP",
				"Kea lehnt die geänderte Konfiguration ab. Sie wurde nicht gespeichert:\n\n%s", (why.empty() ? out : why).c_str());
			return false;
		}
	}
	return writeFileAsRoot(KEA_CONF, content);
}

// Startet kea-dhcp4-server neu, damit gespeicherte Aenderungen wirksam
// werden (Kea hat -- anders als BINDs "rndc reload" -- ohne den
// separaten Control-Agent keinen Live-Reload-Mechanismus). Gibt true
// zurueck, wenn der Neustart erfolgreich war; sonst false, damit der
// Aufrufer das dem Benutzer sichtbar zurueckmelden kann statt es
// stillschweigend zu verschlucken.
static bool restartKeaService() {
	return runAsRoot({ FXString("systemctl"), FXString("restart"), FXString("kea-dhcp4-server") }) == 0;
}

// ---------------------------------------------------------------------
// IP-Hilfsfunktionen
// ---------------------------------------------------------------------
static uint32_t ipToUint(const FXString& ip) {
	unsigned a=0,b=0,c=0,d=0;
	sscanf(ip.text(), "%u.%u.%u.%u", &a, &b, &c, &d);
	return (a << 24) | (b << 16) | (c << 8) | d;
}
static FXString uintToIp(uint32_t v) {
	char buf[32];
	snprintf(buf, sizeof(buf), "%u.%u.%u.%u", (v>>24)&0xFF, (v>>16)&0xFF, (v>>8)&0xFF, v&0xFF);
	return FXString(buf);
}
static int maskToPrefixLen(const FXString& mask) {
	uint32_t m = ipToUint(mask);
	int len = 0;
	for (int i = 31; i >= 0; --i) { if (m & (1u << i)) len++; else break; }
	return len;
}
static FXString computeSubnetCidr(const FXString& startIp, const FXString& mask) {
	uint32_t ip = ipToUint(startIp);
	int prefix = maskToPrefixLen(mask);
	uint32_t maskBits = (prefix == 0) ? 0 : (0xFFFFFFFFu << (32 - prefix));
	uint32_t network = ip & maskBits;
	return uintToIp(network) + "/" + FXString(std::to_string(prefix).c_str());
}

// Liest die Praefixlaenge aus einem "a.b.c.d/nn"-CIDR-String und gibt
// die zugehoerige Subnetzmaske in Punktnotation zurueck -- fuer die
// (nur informative) Anzeige in den Bereichseigenschaften.
static FXString maskFromCidr(const FXString& cidr) {
	int slash = cidr.find('/');
	if (slash < 0) return "255.255.255.0";
	int prefixLen = atoi(cidr.mid(slash + 1, cidr.length() - slash - 1).text());
	uint32_t maskBits = (prefixLen == 0) ? 0 : (0xFFFFFFFFu << (32 - prefixLen));
	return uintToIp(maskBits);
}

// ---------------------------------------------------------------------
// Datenmodell fuer einen Bereich (Scope), aus dem geparsten Kea-JSON
// ---------------------------------------------------------------------
struct PoolRange { FXString start, end; };
struct Reservation { FXString ip, mac, hostname; FXString router, dns, domain; };
struct ScopeOption { FXString label, value; };

struct ScopeInfo {
	int id = 0;
	FXString subnetCidr;
	FXString name;         // aus "user-context"."name" (Kea kennt selbst keinen Bereichsnamen)
	FXString description;  // aus "user-context"."description"
	long validLifetime = 86400;
	bool active = true;
	std::vector<PoolRange> pools;       // tatsaechlich vergebbare Bloecke (nach Abzug der Ausschluesse)
	std::vector<PoolRange> exclusions;  // aus "user-context"."exclusions" -- Kea kennt den Begriff selbst nicht
	std::vector<Reservation> reservations;
	std::vector<ScopeOption> options;
};

static FXString jsonStr(const json::object& o, const char* key, const FXString& def = "") {
	auto* v = o.if_contains(key);
	if (!v || !v->is_string()) return def;
	return FXString(v->as_string().c_str());
}

// Wandelt Keas "pools"-Array ([{"pool":"a - b"}, ...]) in unser
// PoolRange-Vektor-Modell um -- und zurueck. Wird sowohl beim Parsen
// als auch beim Neuberechnen nach einem Ausschluss gebraucht.
static std::vector<PoolRange> jsonPoolsToVector(const json::array& poolsArr) {
	std::vector<PoolRange> out;
	for (auto& pv : poolsArr) {
		if (!pv.is_object()) continue;
		FXString poolStr = jsonStr(pv.as_object(), "pool");
		int dash = poolStr.find('-');
		PoolRange pr;
		if (dash >= 0) {
			pr.start = poolStr.left(dash).trim();
			pr.end = poolStr.mid(dash+1, poolStr.length()-dash-1).trim();
		} else {
			pr.start = pr.end = poolStr.trim();
		}
		out.push_back(pr);
	}
	return out;
}
static json::array poolsVectorToJson(const std::vector<PoolRange>& pools) {
	json::array arr;
	for (auto& p : pools) arr.push_back(json::object{ {"pool", (p.start + " - " + p.end).text()} });
	return arr;
}

// Zieht einen Ausschlussbereich von einer Liste von Pool-Bloecken ab --
// splittet einen Block in zwei, wenn der Ausschluss mittendrin liegt,
// kappt ihn an einem Rand, oder entfernt ihn ganz, wenn er den
// Ausschluss komplett umfasst (auch fuer den Sonderfall "eine einzelne
// Adresse ausschliessen", bei dem start == ende ist).
static std::vector<PoolRange> subtractExclusion(const std::vector<PoolRange>& pools, const PoolRange& excl) {
	std::vector<PoolRange> out;
	uint32_t exS = ipToUint(excl.start), exE = ipToUint(excl.end);
	for (auto& p : pools) {
		uint32_t pS = ipToUint(p.start), pE = ipToUint(p.end);
		if (exE < pS || exS > pE) { out.push_back(p); continue; } // keine Ueberschneidung
		if (exS > pS) out.push_back(PoolRange{ p.start, uintToIp(exS - 1) });
		if (exE < pE) out.push_back(PoolRange{ uintToIp(exE + 1), p.end });
		// liegt der Ausschluss genau ueber dem ganzen Block (exS<=pS && exE>=pE),
		// wird hier nichts angehaengt -- der Block faellt komplett weg.
	}
	return out;
}

// Fuegt einen zuvor ausgeschlossenen Bereich wieder in die Pool-Liste
// ein und verschmilzt angrenzende/ueberlappende Bloecke zu einem
// zusammenhaengenden Block -- das Gegenstueck zu subtractExclusion(),
// gebraucht beim Loeschen eines Ausschlussbereichs.
static std::vector<PoolRange> mergeBackRange(std::vector<PoolRange> pools, const PoolRange& toAdd) {
	pools.push_back(toAdd);
	std::sort(pools.begin(), pools.end(), [](const PoolRange& a, const PoolRange& b) {
		return ipToUint(a.start) < ipToUint(b.start);
	});
	std::vector<PoolRange> out;
	for (auto& p : pools) {
		if (!out.empty()) {
			uint32_t prevEnd = ipToUint(out.back().end);
			uint32_t curStart = ipToUint(p.start);
			if (curStart <= prevEnd + 1) {
				if (ipToUint(p.end) > prevEnd) out.back().end = p.end;
				continue;
			}
		}
		out.push_back(p);
	}
	return out;
}

static std::vector<ScopeInfo> parseScopes(const json::value& conf) {
	std::vector<ScopeInfo> scopes;
	if (!isValidConfig(conf)) return scopes;
	const auto& subnets = conf.as_object().at("Dhcp4").as_object().at("subnet4").as_array();
	// Ohne eigenen Wert gilt der des Servers, sonst die Vorgabe von Kea.
	long inherited = 7200;
	if (auto* vl = conf.as_object().at("Dhcp4").as_object().if_contains("valid-lifetime")) inherited = vl->to_number<int64_t>();

	for (auto& sv : subnets) {
		if (!sv.is_object()) continue;
		const auto& so = sv.as_object();
		ScopeInfo sc;
		if (auto* id = so.if_contains("id")) sc.id = (int)id->to_number<int64_t>();
		sc.subnetCidr = jsonStr(so, "subnet");
		sc.active = dhcp::scopeActive(so);
		if (auto* uc = so.if_contains("user-context")) {
			if (uc->is_object()) {
				sc.name = jsonStr(uc->as_object(), "name", sc.subnetCidr);
				sc.description = jsonStr(uc->as_object(), "description");
				if (auto* excl = uc->as_object().if_contains("exclusions")) {
					if (excl->is_array()) {
						for (auto& ev : excl->as_array()) {
							if (!ev.is_object()) continue;
							PoolRange pr;
							pr.start = jsonStr(ev.as_object(), "start");
							pr.end = jsonStr(ev.as_object(), "end");
							sc.exclusions.push_back(pr);
						}
					}
				}
			}
		}
		if (sc.name.empty()) sc.name = sc.subnetCidr;
		sc.validLifetime = inherited;
		if (auto* vl = so.if_contains("valid-lifetime")) sc.validLifetime = vl->to_number<int64_t>();

		if (auto* pools = so.if_contains("pools")) {
			if (pools->is_array()) sc.pools = jsonPoolsToVector(pools->as_array());
		}
		if (auto* res = so.if_contains("reservations")) {
			if (res->is_array()) {
				for (auto& rv : res->as_array()) {
					if (!rv.is_object()) continue;
					Reservation r;
					r.ip = jsonStr(rv.as_object(), "ip-address");
					r.mac = jsonStr(rv.as_object(), "hw-address");
					r.hostname = jsonStr(rv.as_object(), "hostname");
					if (auto* o = rv.as_object().if_contains("option-data")) if (o->is_array())
						for (auto& e : o->as_array()) {
							if (!e.is_object()) continue;
							const FXString n = jsonStr(e.as_object(), "name"), d = jsonStr(e.as_object(), "data");
							if (n == "routers") r.router = d;
							else if (n == "domain-name-servers") r.dns = d;
							else if (n == "domain-name") r.domain = d;
						}
					sc.reservations.push_back(r);
				}
			}
		}

		ScopeOption lease;
		lease.label = "051 Verbindungsdauer";
		lease.value = FXString(std::to_string(sc.validLifetime).c_str()) + " s";
		sc.options.push_back(lease);

		if (auto* opts = so.if_contains("option-data")) {
			if (opts->is_array()) {
				for (auto& ov : opts->as_array()) {
					if (!ov.is_object()) continue;
					FXString oname = jsonStr(ov.as_object(), "name");
					FXString oval = jsonStr(ov.as_object(), "data");
					ScopeOption opt;
					if (oname == "routers") opt.label = "003 Router";
					else if (oname == "domain-name-servers") opt.label = "006 DNS-Server";
					else if (oname == "domain-name") opt.label = "015 Domänenname";
					else opt.label = oname;
					opt.value = oval;
					sc.options.push_back(opt);
				}
			}
		}
		scopes.push_back(sc);
	}
	return scopes;
}

// Leases aus dem Memfile-Backend. ".2" ist der zuletzt aufgeräumte Stand,
// ".1" das gerade in Arbeit befindliche Protokoll.
static const char* LEASE_FILE = "/var/lib/kea/kea-leases4.csv";

static std::vector<dhcp::Lease> readLeases() {
	std::vector<std::string> files;
	for (const char* suffix : { ".2", ".1", "" }) {
		const std::string path = std::string(LEASE_FILE) + suffix;
		remote::ifstream in(path);
		if (in.is_open()) files.push_back(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
		else {   // Debian: Verzeichnis nur für _kea lesbar
			std::string out;
			if (runAsRootCaptured({ FXString("cat"), FXString(path.c_str()) }, out) == 0) files.push_back(out);
		}
	}
	return dhcp::parseLeases(files, time(NULL));
}

// ---------------------------------------------------------------------
// Baut eine gueltige Kea-Grundkonfiguration (Skeleton) mit leerem
// subnet4-Array -- fuer den Fall, dass /etc/kea/kea-dhcp4.conf fehlt
// oder nur die unveraenderte, auskommentierte Beispieldatei ist.
// ---------------------------------------------------------------------
static json::value buildSkeletonConfig() {
	json::object dhcp4;
	dhcp4["interfaces-config"] = json::object{ {"interfaces", json::array{"*"}} };
	dhcp4["control-socket"] = json::object{
		{"socket-type", "unix"}, {"socket-name", "/run/kea/kea4-ctrl-socket"}
	};
	dhcp4["lease-database"] = json::object{
		{"type", "memfile"}, {"lfc-interval", 3600}
	};
	dhcp4["valid-lifetime"] = 86400;
	dhcp4["renew-timer"] = 43200;
	dhcp4["rebind-timer"] = 75600;
	dhcp4["subnet4"] = json::array{};

	json::object root;
	root["Dhcp4"] = dhcp4;
	return root;
}

static int nextFreeSubnetId(const json::value& conf) {
	int maxId = 0;
	if (isValidConfig(conf)) {
		for (auto& sv : conf.as_object().at("Dhcp4").as_object().at("subnet4").as_array()) {
			if (sv.is_object()) {
				if (auto* id = sv.as_object().if_contains("id")) {
					int v = (int)id->to_number<int64_t>();
					if (v > maxId) maxId = v;
				}
			}
		}
	}
	return maxId + 1;
}

// ---------------------------------------------------------------------
// Kleiner wiederverwendbarer 4-Oktett-IP-Eingabewidget-Helfer
// ---------------------------------------------------------------------
// Nachbau des klassischen Windows-IP-Adressfelds: springt automatisch
// zum naechsten Oktett weiter, sobald 3 Ziffern eingegeben wurden --
// genau wie im Original (z.B. beim Ausschluss-Dialog).
class IpQuad : public FXObject {
	FXDECLARE(IpQuad)
public:
	FXTextField *o1, *o2, *o3, *o4;
	enum { ID_O1 = 1, ID_O2, ID_O3 };

	long onOctetChanged(FXObject* sender, FXSelector, void*) {
		FXTextField* tf = (FXTextField*)sender;
		FXTextField* next = (tf == o1) ? o2 : (tf == o2) ? o3 : (tf == o3) ? o4 : NULL;
		if (next && tf->getText().length() >= 3) {
			next->setFocus();
			next->selectAll();
		}
		return 1;
	}

	void build(FXComposite* parent) {
		FXHorizontalFrame* f = new FXHorizontalFrame(parent, 0,0,0,0,0, 0,0,0,0, 1,1);
		o1 = new FXTextField(f, 3, this, ID_O1, FRAME_SUNKEN | JUSTIFY_CENTER_X); o1->setText("0");
		new FXLabel(f, ".");
		o2 = new FXTextField(f, 3, this, ID_O2, FRAME_SUNKEN | JUSTIFY_CENTER_X); o2->setText("0");
		new FXLabel(f, ".");
		o3 = new FXTextField(f, 3, this, ID_O3, FRAME_SUNKEN | JUSTIFY_CENTER_X); o3->setText("0");
		new FXLabel(f, ".");
		o4 = new FXTextField(f, 3, NULL, 0, FRAME_SUNKEN | JUSTIFY_CENTER_X); o4->setText("0");
	}
	void set(const FXString& ip) {
		FXString c = ip;
		int d1 = c.find('.'), d2 = c.find('.', d1+1), d3 = c.find('.', d2+1);
		if (d1 > 0 && d2 > 0 && d3 > 0) {
			o1->setText(c.mid(0, d1));
			o2->setText(c.mid(d1+1, d2-d1-1));
			o3->setText(c.mid(d2+1, d3-d2-1));
			o4->setText(c.mid(d3+1, c.length()-d3-1));
		}
	}
	// Leert alle vier Felder -- fuer optionale Adressen (z.B. "Letzte
	// IP-Adresse" beim Ausschluss-Dialog, die im Original leer bleiben darf).
	void clear() { o1->setText(""); o2->setText(""); o3->setText(""); o4->setText(""); }
	FXbool isEmpty() const {
		return o1->getText().empty() && o2->getText().empty() && o3->getText().empty() && o4->getText().empty();
	}
	FXString get() const {
		return o1->getText() + "." + o2->getText() + "." + o3->getText() + "." + o4->getText();
	}
};
FXDEFMAP(IpQuad) IpQuadMap[] = {
	FXMAPFUNC(SEL_CHANGED, IpQuad::ID_O1, IpQuad::onOctetChanged),
	FXMAPFUNC(SEL_CHANGED, IpQuad::ID_O2, IpQuad::onOctetChanged),
	FXMAPFUNC(SEL_CHANGED, IpQuad::ID_O3, IpQuad::onOctetChanged),
};
FXIMPLEMENT(IpQuad, FXObject, IpQuadMap, ARRAYNUMBER(IpQuadMap))

// ---------------------------------------------------------------------
// Assistent "Neuer Bereich" -- Name/Beschreibung, Start-/End-IP,
// Subnetzmaske. Entspricht den Kernfeldern des Original-Assistenten
// (Aktivierung/DHCP-Optionen-Seite werden in diesem Prototyp beim
// Anlegen ausgelassen -- Optionen lassen sich danach ueber
// "Bereichsoptionen konfigurieren..." setzen).
// ---------------------------------------------------------------------
class NewScopeWizardDialog : public FXDialogBox {
	FXDECLARE(NewScopeWizardDialog)
private:
	FXTextField *nameField, *descField;
	IpQuad startIp, endIp, mask;
protected:
	NewScopeWizardDialog() {}
public:
	NewScopeWizardDialog(FXWindow* owner)
		: FXDialogBox(owner, "Assistent für neuen Bereich", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,420,0, 0,0,0,0) {

		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10);

		new FXLabel(main, "Bereichsname:");
		nameField = new FXTextField(main, 30, NULL, 0, FRAME_SUNKEN | LAYOUT_FILL_X);

		new FXLabel(main, "Beschreibung:");
		descField = new FXTextField(main, 30, NULL, 0, FRAME_SUNKEN | LAYOUT_FILL_X);

		new FXLabel(main, "Start-IP-Adresse:");
		startIp.build(main);
		new FXLabel(main, "End-IP-Adresse:");
		endIp.build(main);
		new FXLabel(main, "Subnetzmaske:");
		mask.build(main);
		mask.set("255.255.255.0");

		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,10,0);
		new FXFrame(btnf, LAYOUT_FILL_X);
		new FXButton(btnf, "&Fertig stellen", NULL, this, FXDialogBox::ID_ACCEPT,
		             BUTTON_NORMAL | BUTTON_DEFAULT | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
		new FXButton(btnf, "&Abbrechen", NULL, this, FXDialogBox::ID_CANCEL,
		             BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
	}
	FXString getName() const { return nameField->getText(); }
	FXString getDescription() const { return descField->getText(); }
	FXString getStartIp() const { return startIp.get(); }
	FXString getEndIp() const { return endIp.get(); }
	FXString getMask() const { return mask.get(); }
	virtual ~NewScopeWizardDialog() {}
};
FXIMPLEMENT(NewScopeWizardDialog, FXDialogBox, NULL, 0)

// ---------------------------------------------------------------------
// Dialog "Eigenschaften" eines Bereichs -- reine Anzeige, angelehnt an
// den "Allgemein"-Tab der Original-Bereichseigenschaften.
// ---------------------------------------------------------------------
// ---------------------------------------------------------------------
// Dialog "Eigenschaften" eines Bereichs -- editierbar, angelehnt an den
// "Allgemein"-Tab der Original-Bereichseigenschaften: Bereichsname,
// Adressbereich (Erste/Letzte IP-Adresse), Subnetzmaske (nur Anzeige --
// die aendert sich nicht mehr, ohne den Bereich neu anzulegen),
// Gueltigkeitsdauer der Lease (begrenzt in Tagen/Stunden/Minuten oder
// unbegrenzt), Beschreibung.
// ---------------------------------------------------------------------
class ScopePropertiesDialog : public FXDialogBox {
	FXDECLARE(ScopePropertiesDialog)
private:
	FXTextField *nameField, *descField;
	IpQuad startIp, endIp;
	FXTextField *daysField, *hoursField, *minutesField;
	FXRadioButton *rbLimited, *rbUnlimited;
protected:
	ScopePropertiesDialog() {}
public:
	enum { ID_LIMITED = FXDialogBox::ID_LAST, ID_UNLIMITED };

	long onLeaseMode(FXObject* sender, FXSelector, void*) {
		bool unlimited = (sender == rbUnlimited);
		rbLimited->setCheck(!unlimited);
		rbUnlimited->setCheck(unlimited);
		daysField->disable(); hoursField->disable(); minutesField->disable();
		if (!unlimited) { daysField->enable(); hoursField->enable(); minutesField->enable(); }
		return 1;
	}

	ScopePropertiesDialog(FXWindow* owner, const ScopeInfo& sc)
		: FXDialogBox(owner, "Eigenschaften von " + sc.name, DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,400,0, 0,0,0,0) {

		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10);

		new FXLabel(main, "Bereichsname:");
		nameField = new FXTextField(main, 30, this, FXDialogBox::ID_ACCEPT, TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | LAYOUT_FILL_X);
		nameField->setText(sc.name);

		new FXLabel(main, "Erste IP-Adresse:");
		startIp.build(main);
		if (!sc.pools.empty()) startIp.set(sc.pools[0].start);

		new FXLabel(main, "Letzte IP-Adresse:");
		endIp.build(main);
		if (!sc.pools.empty()) endIp.set(sc.pools[0].end);

		new FXLabel(main, "Subnetzmaske: " + maskFromCidr(sc.subnetCidr) + "  (Netz: " + sc.subnetCidr + ")");

		FXGroupBox* leaseBox = new FXGroupBox(main, "Gültigkeitsdauer der Lease für DHCP-Clients", FRAME_GROOVE | LAYOUT_FILL_X);
		FXVerticalFrame* leaseFrame = new FXVerticalFrame(leaseBox, LAYOUT_FILL_X, 0,0,0,0, 6,6,6,6);

		rbLimited = new FXRadioButton(leaseFrame, "Begrenzt auf:", this, ID_LIMITED);
		FXMatrix* dhm = new FXMatrix(leaseFrame, 3, MATRIX_BY_COLUMNS, 0,0,0,0, 20,0,0,0, 8,2);
		new FXLabel(dhm, "Tage:"); new FXLabel(dhm, "Stunden:"); new FXLabel(dhm, "Minuten:");
		long lease = sc.validLifetime;
		bool unlimited = lease >= 2147483647L;
		long days = lease / 86400, rem = lease % 86400;
		long hours = rem / 3600; rem %= 3600;
		long minutes = rem / 60;
		daysField = new FXTextField(dhm, 4, this, FXDialogBox::ID_ACCEPT, TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | JUSTIFY_CENTER_X);
		daysField->setText(FXString(std::to_string(unlimited ? 0 : days).c_str()));
		hoursField = new FXTextField(dhm, 4, this, FXDialogBox::ID_ACCEPT, TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | JUSTIFY_CENTER_X);
		hoursField->setText(FXString(std::to_string(unlimited ? 0 : hours).c_str()));
		minutesField = new FXTextField(dhm, 4, this, FXDialogBox::ID_ACCEPT, TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | JUSTIFY_CENTER_X);
		minutesField->setText(FXString(std::to_string(unlimited ? 0 : minutes).c_str()));

		rbUnlimited = new FXRadioButton(leaseFrame, "Unbegrenzt", this, ID_UNLIMITED);
		rbLimited->setCheck(!unlimited);
		rbUnlimited->setCheck(unlimited);
		if (unlimited) { daysField->disable(); hoursField->disable(); minutesField->disable(); }

		new FXLabel(main, "Beschreibung:");
		descField = new FXTextField(main, 30, this, FXDialogBox::ID_ACCEPT, TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | LAYOUT_FILL_X);
		descField->setText(sc.description);

		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,10,0);
		new FXFrame(btnf, LAYOUT_FILL_X);
		new FXButton(btnf, "OK", NULL, this, FXDialogBox::ID_ACCEPT,
		             BUTTON_NORMAL | BUTTON_DEFAULT | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
		new FXButton(btnf, "Abbrechen", NULL, this, FXDialogBox::ID_CANCEL,
		             BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
	}

	FXString getName() const { return nameField->getText().trim(); }
	FXString getDescription() const { return descField->getText(); }
	FXString getStartIp() const { return startIp.get(); }
	FXString getEndIp() const { return endIp.get(); }
	long getLeaseSeconds() const {
		if (rbUnlimited->getCheck()) return 2147483647L; // vom DHCP-Protokoll her die groesstmoegliche Lease-Dauer
		long d = atol(daysField->getText().text());
		long h = atol(hoursField->getText().text());
		long m = atol(minutesField->getText().text());
		return d*86400 + h*3600 + m*60;
	}
	virtual ~ScopePropertiesDialog() {}
};
FXDEFMAP(ScopePropertiesDialog) ScopePropertiesDialogMap[] = {
	FXMAPFUNC(SEL_COMMAND, ScopePropertiesDialog::ID_LIMITED, ScopePropertiesDialog::onLeaseMode),
	FXMAPFUNC(SEL_COMMAND, ScopePropertiesDialog::ID_UNLIMITED, ScopePropertiesDialog::onLeaseMode),
};
FXIMPLEMENT(ScopePropertiesDialog, FXDialogBox, ScopePropertiesDialogMap, ARRAYNUMBER(ScopePropertiesDialogMap))

// ---------------------------------------------------------------------
// Dialog "Bereichsoptionen konfigurieren" -- Router (003), DNS-Server
// (006), Domänenname (015), Verbindungsdauer. Klassisches OK/Abbrechen
// wie im Original (keine Add-Schleife -- das ist eine Eigenschaftenseite,
// kein Assistent).
// ---------------------------------------------------------------------
class ConfigureOptionsDialog : public FXDialogBox {
	FXDECLARE(ConfigureOptionsDialog)
private:
	FXTextField *routerField, *dnsField, *domainField, *leaseField;
protected:
	ConfigureOptionsDialog() {}
public:
	ConfigureOptionsDialog(FXWindow* owner, const FXString& scopeName, const FXString& router,
	                        const FXString& dns, const FXString& domain, long leaseSeconds)
		: FXDialogBox(owner, "Bereichsoptionen konfigurieren", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,400,0, 0,0,0,0) {

		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10);
		if (leaseSeconds < 0) setTitle("Reservierungsoptionen konfigurieren");
		new FXLabel(main, (leaseSeconds < 0 ? "Optionen für die Reservierung: " : "Bereichsoptionen für: ") + scopeName);

		new FXLabel(main, "003 Router:");
		routerField = new FXTextField(main, 30, this, FXDialogBox::ID_ACCEPT, TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | LAYOUT_FILL_X);
		routerField->setText(router);

		new FXLabel(main, "006 DNS-Server:");
		dnsField = new FXTextField(main, 30, this, FXDialogBox::ID_ACCEPT, TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | LAYOUT_FILL_X);
		dnsField->setText(dns);

		new FXLabel(main, "015 Domänenname:");
		domainField = new FXTextField(main, 30, this, FXDialogBox::ID_ACCEPT, TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | LAYOUT_FILL_X);
		domainField->setText(domain);

		FXLabel* leaseLabel = new FXLabel(main, "051 Verbindungsdauer (Sekunden):");
		leaseField = new FXTextField(main, 30, this, FXDialogBox::ID_ACCEPT, TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | LAYOUT_FILL_X);
		if (leaseSeconds < 0) { leaseLabel->hide(); leaseField->hide(); }
		leaseField->setText(FXString(std::to_string(leaseSeconds).c_str()));

		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,10,0);
		new FXFrame(btnf, LAYOUT_FILL_X);
		new FXButton(btnf, "OK", NULL, this, FXDialogBox::ID_ACCEPT,
		             BUTTON_NORMAL | BUTTON_DEFAULT | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
		new FXButton(btnf, "Abbrechen", NULL, this, FXDialogBox::ID_CANCEL,
		             BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
	}
	FXString getRouter() const { return routerField->getText().trim(); }
	FXString getDns() const { return dnsField->getText().trim(); }
	FXString getDomain() const { return domainField->getText().trim(); }
	long getLease() const { return atol(leaseField->getText().text()); }
	std::vector<std::pair<std::string, std::string> > options() const {
		return { { "routers", getRouter().text() }, { "domain-name-servers", getDns().text() }, { "domain-name", getDomain().text() } };
	}
	virtual void create() { FXDialogBox::create(); routerField->setFocus(); }
	virtual ~ConfigureOptionsDialog() {}
};
FXIMPLEMENT(ConfigureOptionsDialog, FXDialogBox, NULL, 0)

// "Statistiken für ..." (Texte 214/215, Bezeichnungen 750-763).
class StatisticsDialog : public FXDialogBox {
	std::function<std::vector<std::pair<FXString, FXString> >()> read;
	FXIconList* list;
	enum { ID_REFRESH = FXDialogBox::ID_LAST };
	void fill() {
		list->clearItems();
		for (auto& r : read()) list->appendItem(r.first + "\t" + r.second);
	}
public:
	StatisticsDialog(FXWindow* owner, const FXString& title, std::function<std::vector<std::pair<FXString, FXString> >()> read_)
		: FXDialogBox(owner, title, DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE | DECOR_RESIZE, 0,0,360,260), read(read_) {
		FXHorizontalFrame* b = new FXHorizontalFrame(this, LAYOUT_SIDE_BOTTOM | LAYOUT_CENTER_X | PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,6,0, 8,0);
		new FXButton(b, "&Aktualisieren", NULL, this, ID_REFRESH, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
		new FXButton(b, "&Schließen", NULL, this, ID_ACCEPT, BUTTON_NORMAL | BUTTON_DEFAULT | BUTTON_INITIAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
		FXPacker* p = new FXPacker(this, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
		list = new FXIconList(p, NULL, 0, ICONLIST_DETAILED | ICONLIST_BROWSESELECT | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		list->appendHeader("Beschreibung", NULL, 170);
		list->appendHeader("Details", NULL, 165);
		fill();
	}
	virtual long handle(FXObject* s, FXSelector sel, void* p) {
		if (sel == FXSEL(SEL_COMMAND, ID_REFRESH)) { fill(); return 1; }
		return FXDialogBox::handle(s, sel, p);
	}
};

// ---------------------------------------------------------------------
// Dialog "Neue Reservierung" -- wie im Original: "Hinzufügen" legt die
// Reservierung sofort an und der Dialog bleibt fuer weitere offen,
// "Schließen" beendet.
// ---------------------------------------------------------------------
class DhcpManager; // vorwaertsdeklariert

class NewReservationDialog : public FXDialogBox {
	FXDECLARE(NewReservationDialog)
private:
	IpQuad ip;
	FXTextField *macField, *nameField;
	DhcpManager* mgr;
	int scopeIdx;
protected:
	NewReservationDialog() {}
public:
	enum { ID_ADDRES = FXDialogBox::ID_LAST };
	long onAddReservation(FXObject*, FXSelector, void*);

	NewReservationDialog(FXWindow* owner, DhcpManager* m, int sIdx, const FXString& scopeName)
		: FXDialogBox(owner, "Neue Reservierung", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,380,0, 0,0,0,0),
		  mgr(m), scopeIdx(sIdx) {

		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10);
		new FXLabel(main, "Neue Reservierung in Bereich: " + scopeName);

		new FXLabel(main, "IP-Adresse:");
		ip.build(main);

		new FXLabel(main, "MAC-Adresse (z.B. aa:bb:cc:dd:ee:ff):");
		macField = new FXTextField(main, 30, NULL, 0, FRAME_SUNKEN | LAYOUT_FILL_X);

		new FXLabel(main, "Name:");
		nameField = new FXTextField(main, 30, NULL, 0, FRAME_SUNKEN | LAYOUT_FILL_X);

		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,8,0);
		new FXFrame(btnf, LAYOUT_FILL_X);
		new FXButton(btnf, "&Hinzufügen", NULL, this, ID_ADDRES,
		             BUTTON_NORMAL | BUTTON_DEFAULT | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
		new FXButton(btnf, "&Schließen", NULL, this, FXDialogBox::ID_CANCEL,
		             BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
	}
	void resetFields() { ip.set("0.0.0.0"); macField->setText(""); nameField->setText(""); macField->setFocus(); }
	virtual ~NewReservationDialog() {}
};
FXDEFMAP(NewReservationDialog) NewReservationDialogMap[] = {
	FXMAPFUNC(SEL_COMMAND, NewReservationDialog::ID_ADDRES, NewReservationDialog::onAddReservation),
};
FXIMPLEMENT(NewReservationDialog, FXDialogBox, NewReservationDialogMap, ARRAYNUMBER(NewReservationDialogMap))

// ---------------------------------------------------------------------
// Dialog "Eigenschaften" einer bestehenden Reservierung -- klassisches
// OK/Abbrechen (kein Add-Schleifenmuster, das gibt es im Original nur
// beim Anlegen), vorbelegt mit den aktuellen Werten.
// ---------------------------------------------------------------------
class ReservationPropertiesDialog : public FXDialogBox {
	FXDECLARE(ReservationPropertiesDialog)
private:
	IpQuad ip;
	FXTextField *macField, *nameField;
protected:
	ReservationPropertiesDialog() {}
public:
	ReservationPropertiesDialog(FXWindow* owner, const FXString& scopeName, const Reservation& r)
		: FXDialogBox(owner, "Eigenschaften von " + r.ip, DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,380,0, 0,0,0,0) {

		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10);
		new FXLabel(main, "Reservierung in Bereich: " + scopeName);

		new FXLabel(main, "IP-Adresse:");
		ip.build(main);
		ip.set(r.ip);

		new FXLabel(main, "MAC-Adresse:");
		macField = new FXTextField(main, 30, this, FXDialogBox::ID_ACCEPT, TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | LAYOUT_FILL_X);
		macField->setText(r.mac);

		new FXLabel(main, "Name:");
		nameField = new FXTextField(main, 30, this, FXDialogBox::ID_ACCEPT, TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | LAYOUT_FILL_X);
		nameField->setText(r.hostname);

		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,8,0);
		new FXFrame(btnf, LAYOUT_FILL_X);
		new FXButton(btnf, "OK", NULL, this, FXDialogBox::ID_ACCEPT,
		             BUTTON_NORMAL | BUTTON_DEFAULT | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
		new FXButton(btnf, "Abbrechen", NULL, this, FXDialogBox::ID_CANCEL,
		             BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
	}
	FXString getIp() const { return ip.get(); }
	FXString getMac() const { return macField->getText().trim(); }
	FXString getName() const { return nameField->getText().trim(); }
	virtual ~ReservationPropertiesDialog() {}
};
FXIMPLEMENT(ReservationPropertiesDialog, FXDialogBox, NULL, 0)

// ---------------------------------------------------------------------
// Dialog "Neuer Ausschlussbereich" -- entspricht dem Original: schliesst
// eine Teilspanne (auch eine einzelne Adresse, wenn Start == Ende) aus
// dem Adresspool aus. "Hinzufügen" wendet den Ausschluss sofort an und
// haelt den Dialog fuer weitere Ausschluesse offen, "Schließen" beendet.
// ---------------------------------------------------------------------
class NewExclusionDialog : public FXDialogBox {
	FXDECLARE(NewExclusionDialog)
private:
	IpQuad startIp, endIp;
	DhcpManager* mgr;
	int scopeIdx;
protected:
	NewExclusionDialog() {}
public:
	enum { ID_ADDEXCL = FXDialogBox::ID_LAST };
	long onAddExclusion(FXObject*, FXSelector, void*);

	NewExclusionDialog(FXWindow* owner, DhcpManager* m, int sIdx, const FXString& scopeName)
		: FXDialogBox(owner, "Ausschluss hinzufügen", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,400,0, 0,0,0,0),
		  mgr(m), scopeIdx(sIdx) {

		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10);
		new FXLabel(main,
			"Geben Sie den IP-Adressbereich an, den Sie ausschließen möchten.\n"
			"Wenn Sie eine einzelne IP-Adresse ausschließen möchten, geben Sie\n"
			"nur die Adresse in \"Erste IP-Adresse\" an.",
			NULL, JUSTIFY_LEFT);

		new FXLabel(main, "Erste IP-Adresse:");
		startIp.build(main);
		new FXLabel(main, "Letzte IP-Adresse:");
		endIp.build(main);
		endIp.clear(); // bleibt leer, bis der Benutzer eine echte Bereichsobergrenze eingibt

		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,8,0);
		new FXFrame(btnf, LAYOUT_FILL_X);
		new FXButton(btnf, "&Hinzufügen", NULL, this, ID_ADDEXCL,
		             BUTTON_NORMAL | BUTTON_DEFAULT | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
		new FXButton(btnf, "&Schließen", NULL, this, FXDialogBox::ID_CANCEL,
		             BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
	}
	void resetFields() { startIp.set("0.0.0.0"); endIp.clear(); }
	virtual ~NewExclusionDialog() {}
};
FXDEFMAP(NewExclusionDialog) NewExclusionDialogMap[] = {
	FXMAPFUNC(SEL_COMMAND, NewExclusionDialog::ID_ADDEXCL, NewExclusionDialog::onAddExclusion),
};
FXIMPLEMENT(NewExclusionDialog, FXDialogBox, NewExclusionDialogMap, ARRAYNUMBER(NewExclusionDialogMap))

// ---------------------------------------------------------------------
// Hauptfenster
// ---------------------------------------------------------------------

static bool keaWorker(FXWindow*, const std::vector<FXString>&, json::object&);
static bool dhcp6installed();
enum NodeKind { NK_NONE, NK_SCOPE, NK_POOL, NK_LEASES, NK_RESERVATIONS, NK_OPTIONS, NK_SERVEROPTIONS, NK_IPV6 };

class DhcpManager : public FXMainWindow {
	FXDECLARE(DhcpManager)
private:
	FXDockSite* topdock;
	FXHorizontalFrame* statusbarcont;
	FXLabel* statuslbl;

	FXToolBarShell* mbshell;
	FXMenuBar* menubar;
	FXMenuPane *konsolemenu, *fenstermenu, *hilfemenu;

	FXToolBarShell* tbshell;
	FXToolBar* toolbar;

	FXSplitter* splitter;
	FXTreeList* tree;
	mmc::List* list;
	mmc::Console* console = NULL;
	void treeMenu(FXMenuPane* menu);
	void listMenu(FXMenuPane* menu);

	FXTreeItem *rootItem, *serverItem, *serverOptionsItem, *ipv4Item = NULL, *ipv6Item = NULL;
	struct V6Item { json::object scope; FXTreeItem *item, *pool, *leases, *res, *opt; };
	std::vector<V6Item> v6Items;
	int v6Scope = -1;
	static FXString fx6(const std::string& s) { return FXString(s.c_str()); }
	void loadIPv6();
	void reloadIPv6();
	bool showIPv6(FXTreeItem* cur);
	bool menuIPv6(FXMenuPane* menu, FXTreeItem* item);
	std::vector<FXTreeItem*> scopeItems, poolItems, leaseItems, resItems, optItems;
	std::vector<ScopeOption> serverOptions; // globale Optionen, unabhaengig von einem Bereich
	std::vector<ScopeInfo> scopes;
	std::vector<dhcp::Lease> shownLeases;
	int contextLease = -1;

	FXIcon *icoRoot, *icoServer, *icoFolder, *icoClock, *icoKey, *icoComputer;
	FXIcon* icoDelete;

	int contextScopeIdx;      // Bereich, auf dem das Kontextmenue geoeffnet wurde
	NodeKind currentNodeKind; // Art des aktuell in der Liste angezeigten Knotens
	int currentScopeForList;  // zugehoeriger Bereichs-Index fuer die Liste
	FXString contextExclStart, contextExclEnd; // fuer "Ausschlussbereich loeschen" gemerkt
	FXString contextResIp, contextResMac;      // fuer Reservierung Eigenschaften/Loeschen gemerkt

protected:
	DhcpManager() {}
public:
	enum { ID_TREE = FXMainWindow::ID_LAST, ID_LIST, ID_REFRESH, ID_ABOUT, ID_NEWSCOPE,
	       ID_NEWRESERVATION, ID_CONFIGOPTIONS, ID_DELETESCOPE, ID_SCOPEPROPS, ID_NEWEXCLUSION,
	       ID_DELETEEXCLUSION, ID_RESPROPS, ID_DELETERESERVATION, ID_SERVEROPTIONS , ID_SERVICECHECK,
	       ID_ACTIVATE, ID_DEACTIVATE, ID_SCOPESTATS, ID_SERVERSTATS, ID_DELETELEASE, ID_RESOPTIONS, ID_SVCSTART, ID_SVCSTOP, ID_SVCRESTART, ID_BACKUP, ID_RESTORE, ID_PINGCHECK, ID_HA,
	       ID_V6INSTALL, ID_V6SCOPE, ID_V6BIND, ID_V6START, ID_V6STOP, ID_V6DELETE, ID_V6PROPS, ID_V6OPTIONS, ID_V6RESERVE, ID_V6UNRESERVE };

	long onTreeChanged(FXObject*, FXSelector, void*);
	long onTreeRightClick(FXObject*, FXSelector, void*);
	long onListRightClick(FXObject*, FXSelector, void*);
	long onListDouble(FXObject*, FXSelector, void*);
	long onRefresh(FXObject*, FXSelector, void*);
	long onAbout(FXObject*, FXSelector, void*);
	long onNewScope(FXObject*, FXSelector, void*);
	long onNewReservation(FXObject*, FXSelector, void*);
	long onNewExclusion(FXObject*, FXSelector, void*);
	long onDeleteExclusion(FXObject*, FXSelector, void*);
	long onReservationProperties(FXObject*, FXSelector, void*);
	long onDeleteReservation(FXObject*, FXSelector, void*);
	long onConfigureOptions(FXObject*, FXSelector, void*);
	long onServerOptions(FXObject*, FXSelector, void*);
	long onPingCheck(FXObject*, FXSelector, void*);
	long onHA(FXObject*, FXSelector, void*);
	long onIPv6(FXObject*, FXSelector, void*);
	long onActivate(FXObject*, FXSelector, void*);
	long onStatistics(FXObject*, FXSelector, void*);
	long onDeleteLease(FXObject*, FXSelector, void*);
	long onReservationOptions(FXObject*, FXSelector, void*);
	long onServiceControl(FXObject*, FXSelector, void*);
	long onBackup(FXObject*, FXSelector, void*);
	long onDeleteScope(FXObject*, FXSelector, void*);
	long onScopeProperties(FXObject*, FXSelector, void*);

	DhcpManager(FXApp* a);
	void loadScopes();
	void showListFor(NodeKind kind, int scopeIdx);
	bool createReservation(int scopeIdx, const FXString& ip, const FXString& mac, const FXString& hostname, FXString& errorMsg);
	bool updateReservation(int scopeIdx, const FXString& oldIp, const FXString& oldMac, const FXString& newIp, const FXString& newMac, const FXString& newName, FXString& errorMsg);
	bool deleteReservationEntry(int scopeIdx, const FXString& ip, const FXString& mac, FXString& errorMsg);
	bool createExclusion(int scopeIdx, const FXString& start, const FXString& end, FXString& errorMsg);
	bool deleteExclusion(int scopeIdx, const FXString& start, const FXString& end, FXString& errorMsg);
	virtual void create();
	bool checkService();
	long onServiceCheck(FXObject*, FXSelector, void*);
	bool serviceErrorShown = false;
	virtual ~DhcpManager() {}
};

FXDEFMAP(DhcpManager) DhcpManagerMap[] = {
	FXMAPFUNC(SEL_CHANGED, DhcpManager::ID_TREE, DhcpManager::onTreeChanged),
	FXMAPFUNC(SEL_RIGHTBUTTONPRESS, DhcpManager::ID_TREE, DhcpManager::onTreeRightClick),
	FXMAPFUNC(SEL_RIGHTBUTTONPRESS, DhcpManager::ID_LIST, DhcpManager::onListRightClick),
	FXMAPFUNC(SEL_DOUBLECLICKED, DhcpManager::ID_LIST, DhcpManager::onListDouble),
	FXMAPFUNC(SEL_COMMAND, DhcpManager::ID_REFRESH, DhcpManager::onRefresh),
	FXMAPFUNC(SEL_TIMEOUT, DhcpManager::ID_SERVICECHECK, DhcpManager::onServiceCheck),
	FXMAPFUNC(SEL_COMMAND, DhcpManager::ID_ABOUT, DhcpManager::onAbout),
	FXMAPFUNC(SEL_COMMAND, DhcpManager::ID_NEWSCOPE, DhcpManager::onNewScope),
	FXMAPFUNC(SEL_COMMAND, DhcpManager::ID_NEWRESERVATION, DhcpManager::onNewReservation),
	FXMAPFUNC(SEL_COMMAND, DhcpManager::ID_NEWEXCLUSION, DhcpManager::onNewExclusion),
	FXMAPFUNC(SEL_COMMAND, DhcpManager::ID_DELETEEXCLUSION, DhcpManager::onDeleteExclusion),
	FXMAPFUNC(SEL_COMMAND, DhcpManager::ID_RESPROPS, DhcpManager::onReservationProperties),
	FXMAPFUNC(SEL_COMMAND, DhcpManager::ID_DELETERESERVATION, DhcpManager::onDeleteReservation),
	FXMAPFUNC(SEL_COMMAND, DhcpManager::ID_CONFIGOPTIONS, DhcpManager::onConfigureOptions),
	FXMAPFUNC(SEL_COMMAND, DhcpManager::ID_SERVEROPTIONS, DhcpManager::onServerOptions),
	FXMAPFUNC(SEL_COMMAND, DhcpManager::ID_PINGCHECK, DhcpManager::onPingCheck),
	FXMAPFUNC(SEL_COMMAND, DhcpManager::ID_HA, DhcpManager::onHA),
	FXMAPFUNCS(SEL_COMMAND, DhcpManager::ID_V6INSTALL, DhcpManager::ID_V6UNRESERVE, DhcpManager::onIPv6),
	FXMAPFUNCS(SEL_COMMAND, DhcpManager::ID_ACTIVATE, DhcpManager::ID_DEACTIVATE, DhcpManager::onActivate),
	FXMAPFUNCS(SEL_COMMAND, DhcpManager::ID_SCOPESTATS, DhcpManager::ID_SERVERSTATS, DhcpManager::onStatistics),
	FXMAPFUNC(SEL_COMMAND, DhcpManager::ID_DELETELEASE, DhcpManager::onDeleteLease),
	FXMAPFUNC(SEL_COMMAND, DhcpManager::ID_RESOPTIONS, DhcpManager::onReservationOptions),
	FXMAPFUNCS(SEL_COMMAND, DhcpManager::ID_SVCSTART, DhcpManager::ID_SVCRESTART, DhcpManager::onServiceControl),
	FXMAPFUNCS(SEL_COMMAND, DhcpManager::ID_BACKUP, DhcpManager::ID_RESTORE, DhcpManager::onBackup),
	FXMAPFUNC(SEL_COMMAND, DhcpManager::ID_DELETESCOPE, DhcpManager::onDeleteScope),
	FXMAPFUNC(SEL_COMMAND, DhcpManager::ID_SCOPEPROPS, DhcpManager::onScopeProperties),
};
FXIMPLEMENT(DhcpManager, FXMainWindow, DhcpManagerMap, ARRAYNUMBER(DhcpManagerMap))

static void setListColumns(FXIconList* list, std::vector<std::pair<FXString,int>> cols) {
	while (list->getNumHeaders() > 0) list->removeHeader(0);
	for (auto& c : cols) list->appendHeader(c.first, NULL, c.second);
}

DhcpManager::DhcpManager(FXApp* a)
	: FXMainWindow(a, "DHCP", NULL, NULL, DECOR_ALL, 0, 0, 800, 480, 0,0,0,0,0,0),
	  contextScopeIdx(-1), currentNodeKind(NK_NONE), currentScopeForList(-1) {

	topdock = new FXDockSite(this, FRAME_SUNKEN | DOCKSITE_NO_WRAP | LAYOUT_SIDE_TOP | LAYOUT_FILL_X);

	statusbarcont = new FXHorizontalFrame(this, JUSTIFY_LEFT | LAYOUT_FILL_X | LAYOUT_SIDE_BOTTOM,
	                                       0,0,0,0, 0,1,2,0,2,2);
	statuslbl = new FXLabel(statusbarcont, " ", NULL,
	                         LABEL_NORMAL | FRAME_SUNKEN | LAYOUT_FILL_X | JUSTIFY_LEFT, 0,0,0,0, 1,1,1,1);

	mbshell = new FXToolBarShell(this, FRAME_SUNKEN);
	menubar = new FXMenuBar(topdock, mbshell,
	                         LAYOUT_DOCK_SAME | LAYOUT_SIDE_TOP | LAYOUT_FILL_Y | FRAME_RAISED,
	                         0,0,0,0, 2,6,2,2, 4,4);
	new FXToolBarGrip(menubar, menubar, FXMenuBar::ID_TOOLBARGRIP, TOOLBARGRIP_SINGLE, 0,0,0,0, 0,2,0,0);

	konsolemenu = new FXMenuPane(this);
	new FXMenuTitle(menubar, "&Konsole", NULL, konsolemenu);
	new FXMenuCommand(konsolemenu, "&Beenden", NULL, getApp(), FXApp::ID_QUIT);

	console = new mmc::Console(this, ID_REFRESH, ID_ABOUT);
	console->canConnect = true;
	console->treeMenu = [this](FXMenuPane* m) { treeMenu(m); };
	console->listMenu = [this](FXMenuPane* m) { listMenu(m); };
	new FXMenuTitle(menubar, "V&organg", NULL, console->actionMenu());
	new FXMenuTitle(menubar, "&Ansicht", NULL, console->viewPane());

	fenstermenu = new FXMenuPane(this);
	new FXMenuTitle(menubar, "&Fenster", NULL, fenstermenu);
	console->fillWindowMenu(fenstermenu);

	hilfemenu = new FXMenuPane(this);
	new FXMenuTitle(menubar, "&?", NULL, hilfemenu);
	new FXMenuCommand(hilfemenu, "&Info...", NULL, this, ID_ABOUT);

	tbshell = new FXToolBarShell(this, FRAME_SUNKEN);
	toolbar = new FXToolBar(topdock, tbshell,
	                         LAYOUT_FILL_Y | LAYOUT_DOCK_SAME | LAYOUT_SIDE_TOP | FRAME_RAISED,
	                         0,0,0,0, 0,5,0,0, 1,1);
	new FXToolBarGrip(toolbar, toolbar, FXToolBar::ID_TOOLBARGRIP, TOOLBARGRIP_SINGLE, 0,0,0,0, 2,3,2,2);

	console->toolbar(toolbar);
	icoDelete = new FXGIFIcon(getApp(), resico_mmc_delete);
	icoDelete->create();

	new FXSeparator(this, SEPARATOR_NONE|LAYOUT_FIX_HEIGHT, 0,0,0,2);

	splitter = new FXSplitter(this, LAYOUT_FILL_X|LAYOUT_FILL_Y|SPLITTER_TRACKING);

	FXPacker* treeframe = new FXPacker(splitter, FRAME_NORMAL|LAYOUT_FILL_Y, 0,0,270,0, 0,0,0,0);
	tree = new FXTreeList(treeframe, this, ID_TREE,
	                       SCROLLERS_DONT_TRACK|FRAME_NORMAL|LAYOUT_FILL_X|LAYOUT_FILL_Y|
	                       TREELIST_SHOWS_BOXES|TREELIST_SHOWS_LINES|TREELIST_BROWSESELECT|TREELIST_ROOT_BOXES);

	FXPacker* listframe = new FXPacker(splitter, FRAME_NORMAL|LAYOUT_FILL_Y|LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
	list = new mmc::List(listframe, this, ID_LIST, LAYOUT_FILL_X|LAYOUT_FILL_Y|FRAME_NORMAL);
	console->attach(tree, treeframe, list);
	console->part("Standardsym&bolleiste", toolbar);
	console->part("&Statusleiste", statusbarcont);

	icoRoot = new FXPNGIcon(getApp(), resico_network, IMAGE_NEAREST); icoRoot->create();
	icoServer = new FXPNGIcon(getApp(), resico_server, IMAGE_NEAREST); icoServer->create();
	icoFolder = new FXPNGIcon(getApp(), resico_folder, IMAGE_NEAREST); icoFolder->create();
	icoClock = new FXPNGIcon(getApp(), resico_clock, IMAGE_NEAREST); icoClock->create();
	icoKey = new FXPNGIcon(getApp(), resico_key, IMAGE_NEAREST); icoKey->create();
	icoComputer = new FXPNGIcon(getApp(), resico_computer, IMAGE_NEAREST); icoComputer->create();

	char hostname[256];
	snprintf(hostname, sizeof(hostname), "%s", remote::hostname().c_str());

	rootItem = tree->appendItem(0, "DHCP", icoRoot, icoRoot);
	serverItem = tree->appendItem(rootItem, hostname, icoServer, icoServer);
	tree->expandTree(rootItem);
	tree->expandTree(serverItem);

	loadScopes();
}

void DhcpManager::loadScopes() {
	FXTreeItem* loop = serverItem->getFirst();
	while (loop) { FXTreeItem* n = loop->getNext(); tree->removeItem(loop); loop = n; }

	ipv4Item = serverItem; ipv6Item = NULL;
	if (ice2kedition::tools() >= ice2kedition::Srv08) {
		ipv4Item = tree->appendItem(serverItem, "IPv4", icoFolder, icoFolder);
		ipv6Item = tree->appendItem(serverItem, "IPv6", icoFolder, icoFolder);
	}

	json::value conf = loadKeaConfig();
	if (!isValidConfig(conf))
		statuslbl->setText("Keine lesbare DHCPv4-Konfiguration; vorhandene Dateien bleiben unverändert.");

	scopes = parseScopes(conf);
	scopeItems.clear(); poolItems.clear(); leaseItems.clear(); resItems.clear(); optItems.clear();

	if (scopes.empty() && !g_haveRoot) {
		statuslbl->setText("Keine Root-Rechte -- keine Bereiche geladen (nichts wird geschrieben).");
	}

	for (auto& sc : scopes) {
		FXString label = "Bereich [" + sc.subnetCidr + "] " + sc.name;
		FXIcon* ico = sc.active ? icoFolder : mmc::disabledIcon(getApp(), resico_folder);
		FXTreeItem* scopeItem = tree->appendItem(ipv4Item, label, ico, ico);
		FXTreeItem* poolItem = tree->appendItem(scopeItem, "Adresspool", icoFolder, icoFolder);
		FXTreeItem* leaseItem = tree->appendItem(scopeItem, "Adressleases", icoClock, icoClock);
		FXTreeItem* resItem = tree->appendItem(scopeItem, "Reservierungen", icoKey, icoKey);
		FXTreeItem* optItem = tree->appendItem(scopeItem, "Bereichsoptionen", icoFolder, icoFolder);
		scopeItems.push_back(scopeItem);
		poolItems.push_back(poolItem);
		leaseItems.push_back(leaseItem);
		resItems.push_back(resItem);
		optItems.push_back(optItem);
	}

	// "Serveroptionen" -- gleichrangig neben den Bereichen, fuer globale
	// Optionen (Dhcp4-Ebene, oberhalb aller Bereiche), genau wie im Original.
	serverOptions.clear();
	long globalLease = 7200;
	if (isValidConfig(conf)) {
		auto& dhcp4 = conf.as_object().at("Dhcp4").as_object();
		if (auto* vl = dhcp4.if_contains("valid-lifetime")) globalLease = vl->to_number<int64_t>();
		ScopeOption lease;
		lease.label = "051 Verbindungsdauer";
		lease.value = FXString(std::to_string(globalLease).c_str()) + " s";
		serverOptions.push_back(lease);
		if (auto* opts = dhcp4.if_contains("option-data")) {
			if (opts->is_array()) {
				for (auto& ov : opts->as_array()) {
					if (!ov.is_object()) continue;
					FXString oname = jsonStr(ov.as_object(), "name");
					FXString oval = jsonStr(ov.as_object(), "data");
					ScopeOption opt;
					if (oname == "routers") opt.label = "003 Router";
					else if (oname == "domain-name-servers") opt.label = "006 DNS-Server";
					else if (oname == "domain-name") opt.label = "015 Domänenname";
					else opt.label = oname;
					opt.value = oval;
					serverOptions.push_back(opt);
				}
			}
		}
	}
	serverOptionsItem = tree->appendItem(ipv4Item, "Serveroptionen", icoFolder, icoFolder);

	tree->expandTree(serverItem);
	tree->expandTree(ipv4Item);
	loadIPv6();

}

void DhcpManager::showListFor(NodeKind kind, int scopeIdx) {
	list->clearItems();
	currentNodeKind = kind;
	currentScopeForList = scopeIdx;

	if (kind == NK_SERVEROPTIONS) {
		setListColumns(list, { {"Option", 200}, {"Wert", 260} });
		for (auto& o : serverOptions) {
			FXString txt = o.label + "\t" + o.value;
			list->appendItem(txt, icoFolder, icoFolder);
		}
		return;
	}

	if (scopeIdx < 0 || scopeIdx >= (int)scopes.size()) { setListColumns(list, {}); return; }
	ScopeInfo& sc = scopes[scopeIdx];

	if (kind == NK_POOL) {
		setListColumns(list, { {"Startadresse", 160}, {"Endadresse", 160}, {"Beschreibung", 220} });
		for (auto& p : sc.pools) {
			FXString txt = p.start + "\t" + p.end + "\tAdressbereich für Verteilung";
			list->appendItem(txt, icoComputer, icoComputer);
		}
		for (auto& e : sc.exclusions) {
			FXString txt = e.start + "\t" + e.end + "\tAdressbereich für Ausschluss";
			list->appendItem(txt, icoDelete, icoDelete);
		}
	} else if (kind == NK_LEASES) {
		setListColumns(list, { {"IP-Adresse", 140}, {"MAC-Adresse", 140}, {"Hostname", 140}, {"Leaseablauf", 160} });
		shownLeases.clear();
		for (auto& le : readLeases()) {
			if (le.subnetId != sc.id) continue;
			shownLeases.push_back(le);
			FXString txt = FXString(le.ip.c_str()) + "\t" + le.mac.c_str() + "\t" +
			               (le.declined() ? "(ADRESSE WIRD BEREITS VERWENDET)" : le.hostname.c_str()) + "\t" + dhcp::dateText(le.expire).c_str();
			list->appendItem(txt, icoClock, icoClock);
		}
	} else if (kind == NK_RESERVATIONS) {
		setListColumns(list, { {"IP-Adresse", 140}, {"MAC-Adresse", 140}, {"Name", 180} });
		for (auto& r : sc.reservations) {
			FXString txt = r.ip + "\t" + r.mac + "\t" + r.hostname;
			list->appendItem(txt, icoKey, icoKey);
		}
	} else if (kind == NK_OPTIONS) {
		setListColumns(list, { {"Option", 200}, {"Wert", 260} });
		for (auto& o : sc.options) {
			FXString txt = o.label + "\t" + o.value;
			list->appendItem(txt, icoFolder, icoFolder);
		}
	} else {
		setListColumns(list, {});
	}
}

long DhcpManager::onTreeChanged(FXObject*, FXSelector, void*) {
	FXTreeItem* cur = tree->getCurrentItem();
	if (!cur) return 1;
	if (showIPv6(cur)) return 1;
	if (cur == serverOptionsItem) { showListFor(NK_SERVEROPTIONS, -1); return 1; }
	for (size_t i = 0; i < scopeItems.size(); ++i) {
		if (poolItems[i] == cur) { showListFor(NK_POOL, (int)i); return 1; }
		if (leaseItems[i] == cur) { showListFor(NK_LEASES, (int)i); return 1; }
		if (resItems[i] == cur) { showListFor(NK_RESERVATIONS, (int)i); return 1; }
		if (optItems[i] == cur) { showListFor(NK_OPTIONS, (int)i); return 1; }
		if (scopeItems[i] == cur) { list->clearItems(); setListColumns(list, {}); currentNodeKind = NK_SCOPE; currentScopeForList = (int)i; return 1; }
	}
	list->clearItems();
	setListColumns(list, {});
	currentNodeKind = NK_NONE;
	return 1;
}

// Beschriftungen aus dhcpsnap.dll (deutsches Windows 2000 SP4), Texte
// 503-507.
void DhcpManager::treeMenu(FXMenuPane* menu) {
	FXTreeItem* item = tree->getCurrentItem();
	contextScopeIdx = -1;
	if (menuIPv6(menu, item)) return;
	if (item == serverItem || item == ipv4Item) {
		new FXMenuCommand(menu, "&Statistik anzeigen...", NULL, this, ID_SERVERSTATS);
		new FXMenuSeparator(menu);
		new FXMenuCommand(menu, "Neuer B&ereich...", NULL, this, ID_NEWSCOPE);
		new FXMenuCommand(menu, "&Konflikterkennung...", NULL, this, ID_PINGCHECK);
		if (ice2kedition::tools() >= ice2kedition::Srv12)
			new FXMenuCommand(menu, "&Failover konfigurieren...", NULL, this, ID_HA);
		if (ice2kedition::tools() >= ice2kedition::Srv03) {
			new FXMenuSeparator(menu);
			new FXMenuCommand(menu, "Si&chern...", NULL, this, ID_BACKUP);
			new FXMenuCommand(menu, "&Wiederherstellen...", NULL, this, ID_RESTORE);
		}
		new FXMenuSeparator(menu);
		FXMenuPane* tasks = console->submenu(menu, "Alle &Tasks");
		new FXMenuCommand(tasks, "&Starten", NULL, this, ID_SVCSTART);
		new FXMenuCommand(tasks, "&Beenden", NULL, this, ID_SVCSTOP);
		new FXMenuCommand(tasks, "&Neu starten", NULL, this, ID_SVCRESTART);
		return;
	}
	if (item == serverOptionsItem) { new FXMenuCommand(menu, "&Optionen konfigurieren...", NULL, this, ID_SERVEROPTIONS); return; }
	for (size_t i = 0; i < scopeItems.size(); ++i) {
		if (scopeItems[i] == item) {
			contextScopeIdx = (int)i;
			new FXMenuCommand(menu, "S&tatistiken anzeigen...", NULL, this, ID_SCOPESTATS);
			new FXMenuSeparator(menu);
			if (scopes[i].active) new FXMenuCommand(menu, "D&eaktivieren", NULL, this, ID_DEACTIVATE);
			else new FXMenuCommand(menu, "&Aktivieren", NULL, this, ID_ACTIVATE);
			new FXMenuCommand(menu, "&Löschen", NULL, this, ID_DELETESCOPE);
			new FXMenuCommand(menu, "&Eigenschaften", NULL, this, ID_SCOPEPROPS);
		} else if (poolItems[i] == item) {
			contextScopeIdx = (int)i;
			new FXMenuCommand(menu, "Neuer a&usgeschlossener Bereich...", NULL, this, ID_NEWEXCLUSION);
		} else if (resItems[i] == item) {
			contextScopeIdx = (int)i;
			new FXMenuCommand(menu, "Neue &Reservierung...", NULL, this, ID_NEWRESERVATION);
		} else if (optItems[i] == item) {
			contextScopeIdx = (int)i;
			new FXMenuCommand(menu, "&Optionen konfigurieren...", NULL, this, ID_CONFIGOPTIONS);
		}
	}
}

void DhcpManager::listMenu(FXMenuPane* menu) {
	const int row = list->currentRow();
	if (row >= 0 && v6Scope >= 0 && v6Scope < (int)v6Items.size() && tree->getCurrentItem() == v6Items[v6Scope].res) {
		new FXMenuCommand(menu, "&Löschen", NULL, this, ID_V6UNRESERVE);
		return;
	}
	if (row < 0 || currentScopeForList < 0 || currentScopeForList >= (int)scopes.size()) return;
	const ScopeInfo& sc = scopes[currentScopeForList];
	if (currentNodeKind == NK_POOL) {
		// Erst die Adresspools, dann die Ausschlüsse; nur diese sind löschbar.
		const int ex = row - (int)sc.pools.size();
		if (ex < 0 || ex >= (int)sc.exclusions.size()) return;
		contextScopeIdx = currentScopeForList;
		contextExclStart = sc.exclusions[ex].start;
		contextExclEnd = sc.exclusions[ex].end;
		new FXMenuCommand(menu, "&Löschen", NULL, this, ID_DELETEEXCLUSION);
	} else if (currentNodeKind == NK_RESERVATIONS && row < (int)sc.reservations.size()) {
		contextScopeIdx = currentScopeForList;
		contextResIp = sc.reservations[row].ip;
		contextResMac = sc.reservations[row].mac;
		new FXMenuCommand(menu, "&Optionen konfigurieren...", NULL, this, ID_RESOPTIONS);
		new FXMenuCommand(menu, "&Löschen", NULL, this, ID_DELETERESERVATION);
		new FXMenuCommand(menu, "&Eigenschaften", NULL, this, ID_RESPROPS);
	} else if (currentNodeKind == NK_LEASES && row < (int)shownLeases.size()) {
		contextLease = row;
		new FXMenuCommand(menu, "&Löschen", NULL, this, ID_DELETELEASE);
	}
}

long DhcpManager::onTreeRightClick(FXObject*, FXSelector, void* ptr) { return console->treeRightClick(ptr); }
long DhcpManager::onListRightClick(FXObject*, FXSelector, void* ptr) { return console->listRightClick(ptr); }
// Doppelklick auf eine Reservierung: ihre Eigenschaften.
long DhcpManager::onListDouble(FXObject*, FXSelector, void*) {
	if (currentNodeKind == NK_IPV6) {
		if (v6Scope < 0 && !dhcp6installed()) return onIPv6(NULL, FXSEL(SEL_COMMAND, ID_V6INSTALL), NULL);
		if (v6Scope < 0 && list->currentRow() >= 0) console->openChild(list->rowText(list->currentRow()).section('\t', 0));
		return 1;
	}
	if (currentNodeKind == NK_RESERVATIONS && list->currentRow() >= 0) return console->handle(this, FXSEL(SEL_COMMAND, mmc::Console::ID_PROPERTIES), NULL);
	return 1;
}

long DhcpManager::onRefresh(FXObject*, FXSelector, void*) {
	mmc::Console::Path path = console->currentPath();
	list->clearItems();
	setListColumns(list, {});
	loadScopes();
	console->restore(path);
	statuslbl->setText("Aktualisiert.");
	// "Aktualisieren" fragt erneut nach, falls Kea fehlt oder steht.
	serviceErrorShown = false;
	checkService();
	return 1;
}

long DhcpManager::onAbout(FXObject*, FXSelector, void*) {
	ice2kui::information(this, MBOX_OK, "Über DHCP",
		"DHCP-Manager für ice2k\n\n"
		"Ein Nachbau des Windows 2000 DHCP-Manager-Snapins.\n"
		"Liest/schreibt die Kea-DHCPv4-Konfiguration unter /etc/kea/.");
	return 1;
}

long DhcpManager::onNewScope(FXObject*, FXSelector, void*) {
	if (!g_haveRoot) {
		ice2kui::error(this, MBOX_OK, "Keine Root-Rechte",
			"Ohne Root-Rechte kann kein neuer Bereich angelegt werden.\n"
			"Starte den DHCP-Manager neu und gib dein Passwort ein.");
		return 1;
	}

	NewScopeWizardDialog dlg(this);
	if (!dlg.execute(PLACEMENT_OWNER)) return 1;

	FXString name = dlg.getName().trim();
	if (name.empty()) name = "Neuer Bereich";
	FXString desc = dlg.getDescription();
	FXString startIp = dlg.getStartIp();
	FXString endIp = dlg.getEndIp();
	FXString mask = dlg.getMask();

	// Absicherung gegen das leere/unausgefuellte Formular (alle Oktett-Felder
	// stehen standardmaessig auf 0): ohne diese Pruefung entsteht sonst
	// unbemerkt ein sinnloser Bereich "0.0.0.0/24".
	if (ipToUint(startIp) == 0 || ipToUint(endIp) == 0) {
		ice2kui::error(this, MBOX_OK, "Ungültige Adressen",
			"Bitte eine echte Start- und End-IP-Adresse angeben (nicht 0.0.0.0).");
		return 1;
	}
	if (ipToUint(startIp) > ipToUint(endIp)) {
		ice2kui::error(this, MBOX_OK, "Ungültiger Bereich",
			"Die Start-IP-Adresse muss vor (oder gleich) der End-IP-Adresse liegen.");
		return 1;
	}
	{
		uint32_t maskBits = (maskToPrefixLen(mask) == 0) ? 0 : (0xFFFFFFFFu << (32 - maskToPrefixLen(mask)));
		if ((ipToUint(startIp) & maskBits) != (ipToUint(endIp) & maskBits)) {
			ice2kui::error(this, MBOX_OK, "Ungültiger Bereich",
				"Start- und End-IP-Adresse müssen im selben Subnetz liegen (passend zur Subnetzmaske).");
			return 1;
		}
	}

	FXString cidr = computeSubnetCidr(startIp, mask);

	json::value conf = loadKeaConfig();
	if (!isValidConfig(conf)) {
		// If the configuration exists, failure to parse is not permission to replace it.
		if (runAsRoot({ "test", "-e", KEA_CONF }) != 1 ||
		    runAsRoot({ "test", "-L", KEA_CONF }) != 1) {
			if (conf.is_object() && conf.as_object().if_contains("Dhcp4") &&
			    conf.as_object().at("Dhcp4").is_object() &&
			    !conf.as_object().at("Dhcp4").as_object().if_contains("subnet4") &&
			    !conf.as_object().at("Dhcp4").as_object().if_contains("shared-networks"))
				conf.as_object().at("Dhcp4").as_object()["subnet4"] = json::array();
			else {
				ice2kui::error(this, MBOX_OK, "DHCP", "Vorhandene Konfiguration nicht unterstützt. Sie bleibt unverändert.");
				return 1;
			}
		} else conf = buildSkeletonConfig();
	}

	for (auto& sv : conf.as_object().at("Dhcp4").as_object().at("subnet4").as_array()) {
		if (sv.is_object() && jsonStr(sv.as_object(), "subnet") == cidr) {
			ice2kui::error(this, MBOX_OK, "Bereich existiert bereits",
				"Ein Bereich für das Netz \"%s\" ist schon vorhanden.", cidr.text());
			return 1;
		}
	}

	json::object subnet;
	subnet["id"] = nextFreeSubnetId(conf);
	subnet["subnet"] = cidr.text();
	subnet["pools"] = json::array{ json::object{ {"pool", (startIp + " - " + endIp).text()} } };
	subnet["valid-lifetime"] = 86400;
	subnet["option-data"] = json::array{};
	subnet["reservations"] = json::array{};
	subnet["user-context"] = json::object{ {"name", name.text()}, {"description", desc.text()} };

	conf.as_object().at("Dhcp4").as_object().at("subnet4").as_array().push_back(subnet);

	if (saveKeaConfig(conf)) {
		bool restarted = restartKeaService();
		onRefresh(NULL, 0, NULL);
		statuslbl->setText("Bereich " + name + " (" + cidr + ") angelegt."
			+ (restarted ? FXString("") : FXString(" Achtung: kea-dhcp4-server konnte nicht neu gestartet werden -- bitte manuell prüfen.")));
	} else {
		statuslbl->setText("Fehler beim Anlegen des Bereichs " + name + ".");
	}
	return 1;
}

long DhcpManager::onScopeProperties(FXObject*, FXSelector, void*) {
	if (contextScopeIdx < 0 || contextScopeIdx >= (int)scopes.size()) return 1;
	ScopeInfo sc = scopes[contextScopeIdx];
	FXString scopeCidr = sc.subnetCidr;

	ScopePropertiesDialog dlg(this, sc);
	if (!dlg.execute(PLACEMENT_OWNER)) return 1;

	if (!g_haveRoot) {
		ice2kui::error(this, MBOX_OK, "Keine Root-Rechte", "Ohne Root-Rechte können keine Änderungen gespeichert werden.");
		return 1;
	}

	FXString newName = dlg.getName();
	if (newName.empty()) newName = sc.name;
	FXString newDesc = dlg.getDescription();
	FXString newStart = dlg.getStartIp();
	FXString newEnd = dlg.getEndIp();
	long newLease = dlg.getLeaseSeconds();

	// Absicherung: der neue Adressbereich muss weiterhin zum bestehenden
	// Netz passen -- die Subnetzmaske selbst aendert dieser Dialog nicht
	// (das entspricht dem Original, wo das Feld dort ausgegraut ist).
	int slash = scopeCidr.find('/');
	int prefixLen = (slash >= 0) ? atoi(scopeCidr.mid(slash + 1, scopeCidr.length() - slash - 1).text()) : 24;
	uint32_t maskBits = (prefixLen == 0) ? 0 : (0xFFFFFFFFu << (32 - prefixLen));
	uint32_t network = (slash >= 0) ? ipToUint(scopeCidr.left(slash)) : 0;

	if (ipToUint(newStart) > ipToUint(newEnd)) {
		ice2kui::error(this, MBOX_OK, "Ungültiger Bereich",
			"Die erste IP-Adresse muss vor (oder gleich) der letzten IP-Adresse liegen.");
		return 1;
	}
	if ((ipToUint(newStart) & maskBits) != network || (ipToUint(newEnd) & maskBits) != network) {
		ice2kui::error(this, MBOX_OK, "Ungültiger Bereich",
			"Erste und letzte IP-Adresse müssen im Netz %s liegen.\n"
			"Um das Netz selbst zu ändern, muss ein neuer Bereich angelegt werden.", scopeCidr.text());
		return 1;
	}

	json::value conf = loadKeaConfig();
	if (!isValidConfig(conf)) { statuslbl->setText("Konfiguration nicht gefunden."); return 1; }
	bool found = false;
	for (auto& sv : conf.as_object().at("Dhcp4").as_object().at("subnet4").as_array()) {
		if (!sv.is_object() || jsonStr(sv.as_object(), "subnet") != scopeCidr) continue;
		found = true;
		sv.as_object()["pools"] = json::array{ json::object{ {"pool", (newStart + " - " + newEnd).text()} } };
		sv.as_object()["valid-lifetime"] = newLease;
		if (!sv.as_object().if_contains("user-context") || !sv.as_object().at("user-context").is_object()) {
			sv.as_object()["user-context"] = json::object{};
		}
		auto& uc = sv.as_object().at("user-context").as_object();
		uc["name"] = newName.text();
		uc["description"] = newDesc.text();
		break;
	}
	if (!found) { statuslbl->setText("Bereich nicht gefunden."); return 1; }

	if (saveKeaConfig(conf)) {
		bool restarted = restartKeaService();
		onRefresh(NULL, 0, NULL);
		statuslbl->setText("Eigenschaften von " + newName + " aktualisiert."
			+ (restarted ? FXString("") : FXString(" Achtung: kea-dhcp4-server konnte nicht neu gestartet werden -- bitte manuell prüfen.")));
	} else {
		statuslbl->setText("Fehler beim Speichern der Bereichseigenschaften.");
	}
	return 1;
}

long DhcpManager::onDeleteScope(FXObject*, FXSelector, void*) {
	if (contextScopeIdx < 0 || contextScopeIdx >= (int)scopes.size()) return 1;
	ScopeInfo sc = scopes[contextScopeIdx];

	if (!g_haveRoot) {
		ice2kui::error(this, MBOX_OK, "Keine Root-Rechte", "Ohne Root-Rechte kann kein Bereich gelöscht werden.");
		return 1;
	}
	if (ice2kui::question(this, MBOX_YES_NO, "Bereich löschen",
	        "Bereich \"%s\" (%s) wirklich löschen?", sc.name.text(), sc.subnetCidr.text())
	        != MBOX_CLICKED_YES) {
		return 1;
	}

	json::value conf = loadKeaConfig();
	if (!isValidConfig(conf)) return 1;
	auto& arr = conf.as_object().at("Dhcp4").as_object().at("subnet4").as_array();
	for (size_t i = 0; i < arr.size(); ++i) {
		if (arr[i].is_object() && jsonStr(arr[i].as_object(), "subnet") == sc.subnetCidr) {
			arr.erase(arr.begin() + i);
			break;
		}
	}

	if (saveKeaConfig(conf)) {
		bool restarted = restartKeaService();
		onRefresh(NULL, 0, NULL);
		statuslbl->setText("Bereich " + sc.name + " gelöscht."
			+ (restarted ? FXString("") : FXString(" Achtung: kea-dhcp4-server konnte nicht neu gestartet werden -- bitte manuell prüfen.")));
	} else {
		statuslbl->setText("Fehler beim Löschen des Bereichs " + sc.name + ".");
	}
	return 1;
}

long DhcpManager::onNewReservation(FXObject*, FXSelector, void*) {
	if (contextScopeIdx < 0 || contextScopeIdx >= (int)scopes.size()) return 1;
	if (!g_haveRoot) {
		ice2kui::error(this, MBOX_OK, "Keine Root-Rechte", "Ohne Root-Rechte kann keine Reservierung angelegt werden.");
		return 1;
	}
	NewReservationDialog dlg(this, this, contextScopeIdx, scopes[contextScopeIdx].name);
	dlg.execute(PLACEMENT_OWNER);
	return 1;
}

long DhcpManager::onReservationProperties(FXObject*, FXSelector, void*) {
	if (contextScopeIdx < 0 || contextScopeIdx >= (int)scopes.size()) return 1;
	Reservation* found = NULL;
	for (auto& r : scopes[contextScopeIdx].reservations) {
		if (r.ip == contextResIp && r.mac == contextResMac) { found = &r; break; }
	}
	if (!found) return 1;
	FXString scopeName = scopes[contextScopeIdx].name;

	ReservationPropertiesDialog dlg(this, scopeName, *found);
	if (!dlg.execute(PLACEMENT_OWNER)) return 1;
	if (!g_haveRoot) {
		ice2kui::error(this, MBOX_OK, "Keine Root-Rechte", "Ohne Root-Rechte kann nichts geändert werden.");
		return 1;
	}

	FXString errorMsg;
	if (!updateReservation(contextScopeIdx, contextResIp, contextResMac, dlg.getIp(), dlg.getMac(), dlg.getName(), errorMsg)) {
		ice2kui::error(this, MBOX_OK, "Fehler", "%s", errorMsg.text());
	}
	return 1;
}

long DhcpManager::onDeleteReservation(FXObject*, FXSelector, void*) {
	if (contextScopeIdx < 0 || contextScopeIdx >= (int)scopes.size()) return 1;
	if (!g_haveRoot) {
		ice2kui::error(this, MBOX_OK, "Keine Root-Rechte", "Ohne Root-Rechte kann nichts gelöscht werden.");
		return 1;
	}
	if (ice2kui::question(this, MBOX_YES_NO, "Löschen bestätigen",
	        "Reservierung \"%s\" wirklich löschen?", contextResIp.text()) != MBOX_CLICKED_YES) {
		return 1;
	}
	FXString errorMsg;
	if (!deleteReservationEntry(contextScopeIdx, contextResIp, contextResMac, errorMsg)) {
		statuslbl->setText(errorMsg);
	}
	return 1;
}

long DhcpManager::onNewExclusion(FXObject*, FXSelector, void*) {
	if (contextScopeIdx < 0 || contextScopeIdx >= (int)scopes.size()) return 1;
	if (!g_haveRoot) {
		ice2kui::error(this, MBOX_OK, "Keine Root-Rechte", "Ohne Root-Rechte kann kein Ausschlussbereich angelegt werden.");
		return 1;
	}
	NewExclusionDialog dlg(this, this, contextScopeIdx, scopes[contextScopeIdx].name);
	dlg.execute(PLACEMENT_OWNER);
	return 1;
}

long DhcpManager::onDeleteExclusion(FXObject*, FXSelector, void*) {
	if (contextScopeIdx < 0 || contextScopeIdx >= (int)scopes.size()) return 1;
	if (!g_haveRoot) {
		ice2kui::error(this, MBOX_OK, "Keine Root-Rechte", "Ohne Root-Rechte kann nichts gelöscht werden.");
		return 1;
	}
	if (ice2kui::question(this, MBOX_YES_NO, "Löschen bestätigen",
	        "Ausschlussbereich \"%s - %s\" wirklich löschen?", contextExclStart.text(), contextExclEnd.text())
	        != MBOX_CLICKED_YES) {
		return 1;
	}
	FXString errorMsg;
	if (!deleteExclusion(contextScopeIdx, contextExclStart, contextExclEnd, errorMsg)) {
		statuslbl->setText(errorMsg);
	}
	return 1;
}

long DhcpManager::onConfigureOptions(FXObject*, FXSelector, void*) {
	if (contextScopeIdx < 0 || contextScopeIdx >= (int)scopes.size()) return 1;
	ScopeInfo& sc = scopes[contextScopeIdx];
	if (!g_haveRoot) {
		ice2kui::error(this, MBOX_OK, "Keine Root-Rechte", "Ohne Root-Rechte können keine Optionen gesetzt werden.");
		return 1;
	}

	FXString router, dns, domain;
	for (auto& o : sc.options) {
		if (o.label == "003 Router") router = o.value;
		else if (o.label == "006 DNS-Server") dns = o.value;
		else if (o.label == "015 Domänenname") domain = o.value;
	}
	// Vor dem Speichern in lokale Kopien sichern: onRefresh() unten baut
	// den "scopes"-Vektor neu auf, danach waere die Referenz "sc" ungueltig.
	FXString scopeName = sc.name;
	FXString scopeCidr = sc.subnetCidr;

	ConfigureOptionsDialog dlg(this, scopeName, router, dns, domain, sc.validLifetime);
	if (!dlg.execute(PLACEMENT_OWNER)) return 1;

	json::value conf = loadKeaConfig();
	if (!isValidConfig(conf)) return 1;
	for (auto& sv : conf.as_object().at("Dhcp4").as_object().at("subnet4").as_array()) {
		if (!sv.is_object() || jsonStr(sv.as_object(), "subnet") != scopeCidr) continue;

		dhcp::setOptions(sv.as_object(), dlg.options());
		sv.as_object()["valid-lifetime"] = dlg.getLease();
		break;
	}

	if (saveKeaConfig(conf)) {
		bool restarted = restartKeaService();
		onRefresh(NULL, 0, NULL);
		statuslbl->setText("Bereichsoptionen für " + scopeName + " aktualisiert."
			+ (restarted ? FXString("") : FXString(" Achtung: kea-dhcp4-server konnte nicht neu gestartet werden -- bitte manuell prüfen.")));
	} else {
		statuslbl->setText("Fehler beim Speichern der Bereichsoptionen.");
	}
	return 1;
}

static bool needRoot(FXWindow* w) {
	if (g_haveRoot) return true;
	ice2kui::error(w, MBOX_OK, "Keine Root-Rechte", "Ohne Root-Rechte kann nichts geändert werden.");
	return false;
}

#include "backup.h"

static const char* RESTART_FAILED = " Achtung: kea-dhcp4-server konnte nicht neu gestartet werden -- bitte manuell prüfen.";

long DhcpManager::onActivate(FXObject*, FXSelector sel, void*) {
	const bool on = FXSELID(sel) == ID_ACTIVATE;
	if (contextScopeIdx < 0 || contextScopeIdx >= (int)scopes.size() || !needRoot(this)) return 1;
	const ScopeInfo sc = scopes[contextScopeIdx];
	if (!on && ice2kui::question(this, MBOX_YES_NO, "DHCP",   // Text 719
	        "Dieser Bereich ist momentan aktiv. Das Deaktivieren dieses Bereichs führt dazu, dass\n"
	        "Clients keine IP-Adressen mehr bekommen können. Sind Sie sicher, dass Sie diesen\n"
	        "Bereich deaktivieren möchten?") != MBOX_CLICKED_YES) return 1;
	std::string version;
	runAsRootCaptured({ FXString("/usr/sbin/kea-dhcp4"), FXString("-v") }, version);
	json::value conf = loadKeaConfig();
	json::object* s = dhcp::subnet(conf, sc.subnetCidr.text());
	if (!s) return 1;
	dhcp::setScopeActive(*s, on, dhcp::wantsClassList(version));
	if (!saveKeaConfig(conf)) return 1;
	const bool restarted = restartKeaService();
	onRefresh(NULL, 0, NULL);
	statuslbl->setText("Bereich " + sc.name + (on ? " aktiviert." : " deaktiviert.") + (restarted ? "" : RESTART_FAILED));
	return 1;
}

long DhcpManager::onStatistics(FXObject*, FXSelector sel, void*) {
	const bool server = FXSELID(sel) == ID_SERVERSTATS;
	if (!server && (contextScopeIdx < 0 || contextScopeIdx >= (int)scopes.size())) return 1;
	const std::vector<ScopeInfo> which = server ? scopes : std::vector<ScopeInfo>{ scopes[contextScopeIdx] };
	auto read = [=]() {
		std::vector<std::pair<FXString, FXString> > rows;
		if (server) {
			std::string t, up;
			runAsRootCaptured({ FXString("systemctl"), FXString("show"), FXString("-P"), FXString("ActiveEnterTimestampMonotonic"), FXString("kea-dhcp4-server") }, t);
			const long since = (long)(atoll(t.c_str()) / 1000000);
			timespec now;
			clock_gettime(CLOCK_MONOTONIC, &now);
			std::string active;
			runAsRootCaptured({ FXString("systemctl"), FXString("is-active"), FXString("kea-dhcp4-server") }, active);
			if (since > 0 && active.compare(0, 6, "active") == 0) {
				const long run = now.tv_sec - since;
				char b[64];
				snprintf(b, sizeof(b), "%ld Stunden, %ld Minuten, %ld Sekunden", run / 3600, run / 60 % 60, run % 60);
				rows.push_back({ "Startzeit", dhcp::dateText(time(NULL) - run).c_str() });
				rows.push_back({ "Betriebszeit", b });
			} else rows.push_back({ "Startzeit", "Der Dienst läuft nicht" });
			rows.push_back({ "Bereiche insgesamt", FXStringVal((FXint)which.size()) });
		}
		dhcp::Stats sum;
		const auto leases = readLeases();
		for (auto& sc : which) {
			std::vector<std::pair<std::string, std::string> > r;
			for (auto& p : sc.pools) r.push_back({ p.start.text(), p.end.text() });
			const dhcp::Stats s = dhcp::stats(r, leases, sc.id);
			sum.total += s.total;
			sum.used += s.used;
		}
		auto pct = [&](unsigned long n) { return FXString(std::to_string(n).c_str()) + " (" + FXStringVal(sum.percent(n)) + "%)"; };
		rows.push_back({ "Adressen insgesamt", std::to_string(sum.total).c_str() });
		rows.push_back({ "Verwendet", pct(sum.used) });
		rows.push_back({ "Verfügbar", pct(sum.free()) });
		return rows;
	};
	FXString name = server ? serverItem->getText() : which[0].subnetCidr.section('/', 0);
	StatisticsDialog(this, (server ? "Statistiken für Server " : "Statistiken für Bereich ") + name, read).execute(PLACEMENT_OWNER);
	return 1;
}

// Kea hält die Leases im Speicher; ändern lässt sich die Datei nur, während
// der Dienst steht. Eine Zeile mit Dauer 0 löscht den Eintrag.
long DhcpManager::onDeleteLease(FXObject*, FXSelector, void*) {
	if (refuseLegacyHA(this)) return 1;
	if (contextLease < 0 || contextLease >= (int)shownLeases.size() || !needRoot(this)) return 1;
	const dhcp::Lease l = shownLeases[contextLease];
	if (ice2kui::question(this, MBOX_YES_NO, "DHCP",
	        "Möchten Sie den Lease für %s wirklich löschen?\n\n"
	        "Der Client behält die Adresse, bis er sie erneuert; bis dahin könnte sie doppelt\n"
	        "vergeben werden. Der DHCP-Dienst wird dafür kurz angehalten.", l.ip.c_str()) != MBOX_CLICKED_YES) return 1;
	const std::string line = dhcp::deletionLine(l);
	std::string out;
	getApp()->beginWaitCursor();
	const bool stopped = runAsRoot({ FXString("systemctl"), FXString("stop"), FXString("kea-dhcp4-server") }) == 0;
	bool ok = false;
	if (stopped && !line.empty())
		// $1 statt Einsetzen: der Rechnername in der Zeile kommt vom Client.
		ok = runAsRootCaptured({ FXString("sh"), FXString("-c"), FXString("printf '%s\\n' \"$1\" >> \"$2\""), FXString("sh"), FXString(line.c_str()), FXString(LEASE_FILE) }, out) == 0;
	const bool started = !stopped || restartKeaService();
	getApp()->endWaitCursor();
	if (!stopped) ice2kui::error(this, MBOX_OK, "DHCP", "Der DHCP-Dienst konnte nicht angehalten werden. Der Lease wurde nicht gelöscht.");
	else if (!ok) ice2kui::error(this, MBOX_OK, "DHCP", "Der Lease konnte nicht gelöscht werden:\n\n%s", out.c_str());
	onRefresh(NULL, 0, NULL);
	if (ok) statuslbl->setText(FXString("Lease für ") + l.ip.c_str() + " gelöscht." + (started ? "" : RESTART_FAILED));
	return 1;
}

long DhcpManager::onReservationOptions(FXObject*, FXSelector, void*) {
	if (contextScopeIdx < 0 || contextScopeIdx >= (int)scopes.size() || !needRoot(this)) return 1;
	const ScopeInfo sc = scopes[contextScopeIdx];
	for (auto& r : sc.reservations) {
		if (r.ip != contextResIp || r.mac != contextResMac) continue;
		ConfigureOptionsDialog dlg(this, r.hostname.empty() ? r.ip : r.hostname + " (" + r.ip + ")", r.router, r.dns, r.domain, -1);
		if (!dlg.execute(PLACEMENT_OWNER)) return 1;
		json::value conf = loadKeaConfig();
		json::object* s = dhcp::subnet(conf, sc.subnetCidr.text());
		if (!s || !s->if_contains("reservations") || !s->at("reservations").is_array()) return 1;
		for (auto& v : s->at("reservations").as_array())
			if (v.is_object() && jsonStr(v.as_object(), "ip-address") == r.ip && jsonStr(v.as_object(), "hw-address") == r.mac)
				dhcp::setOptions(v.as_object(), dlg.options());
		if (!saveKeaConfig(conf)) return 1;
		const bool restarted = restartKeaService();
		onRefresh(NULL, 0, NULL);
		statuslbl->setText("Optionen für " + r.ip + " gespeichert." + (restarted ? "" : RESTART_FAILED));
		return 1;
	}
	return 1;
}

long DhcpManager::onBackup(FXObject*, FXSelector sel, void*) {
	if (refuseLegacyHA(this)) return 1;
	if (!needRoot(this)) return 1;
	if (FXSELID(sel) == ID_BACKUP) dhcpbackup::backup(this);
	else if (dhcpbackup::restore(this)) onRefresh(NULL, 0, NULL);
	return 1;
}


long DhcpManager::onServiceControl(FXObject*, FXSelector sel, void*) {
	if (!needRoot(this)) return 1;
	const char* verb = FXSELID(sel) == ID_SVCSTART ? "start" : FXSELID(sel) == ID_SVCSTOP ? "stop" : "restart";
	if (hasHA(loadKeaConfig())) {
		if (FXSELID(sel) == ID_SVCSTART) {
			if (ice2kui::question(this, MBOX_YES_NO, "DHCP-Failover",
			    "Sind beide Knoten als zusammengehöriges Paar eingerichtet, die Prüfsummen verglichen und die Lease-Daten geprüft? Dienst starten?") != MBOX_CLICKED_YES) return 1;
		} else {
			json::object state;
			if (!keaWorker(this, {"ha-status"}, state)) return 1;
			bool inMaintenance = false;
			try {
				const auto& runtime = state.at("runtime").as_array();
				const auto& servers = runtime.at(0).as_object().at("ha-servers").as_object();
				const auto& peer = servers.at("remote").as_object();
				inMaintenance = runtime.size() == 1 && dhcp::str(servers.at("local").as_object(), "state") == "in-maintenance" &&
				    dhcp::str(peer, "last-state") == "partner-in-maintenance" && peer.at("in-touch").as_bool() &&
				    !peer.at("communication-interrupted").as_bool();
			} catch (...) {}
			if (!inMaintenance) {
				ice2kui::warning(this, MBOX_OK, "DHCP-Failover",
				    "Für geplantes Stoppen/Neustarten zunächst über den verbleibenden Knoten die Partnerwartung starten.");
				return 1;
			}
		}
	}
	std::string out;
	getApp()->beginWaitCursor();
	const int rc = runAsRootCaptured({ FXString("systemctl"), FXString(verb), FXString("kea-dhcp4-server") }, out);
	getApp()->endWaitCursor();
	if (rc != 0) ice2kui::error(this, MBOX_OK, "DHCP", "Der DHCP-Dienst hat den Befehl nicht ausgeführt:\n\n%s", out.c_str());
	else statuslbl->setText(FXSELID(sel) == ID_SVCSTOP ? "Der DHCP-Dienst wurde beendet." : "Der DHCP-Dienst läuft.");
	return 1;
}

// The packaged worker operates on the selected server, never the console PC.
static bool keaWorker(FXWindow* owner, const std::vector<FXString>& args, json::object& result) {
	std::vector<FXString> cmd{"/usr/lib/ice2k/dhcpmgr-keaops"};
	if (remote::access(cmd[0].text(), X_OK) != 0 &&
	    remote::access("/usr/local/lib/ice2k/dhcpmgr-keaops", X_OK) == 0)
		cmd[0] = "/usr/local/lib/ice2k/dhcpmgr-keaops";
	cmd.insert(cmd.end(), args.begin(), args.end());
	std::string output;
	int rc = runAsRootCaptured(cmd, output);
	try {
		if (rc == 0) { result = json::parse(output).as_object(); return true; }
	} catch (...) {}
	ice2kui::error(owner, MBOX_OK, "DHCP", "%s", output.empty()
		? "Das Hilfsprogramm des DHCP-Managers fehlt. Installieren Sie auf dem Server das Paket ice2k-dhcpmgr neu." : output.c_str());
	return false;
}

#include "ipv6.h"
static bool dhcp6installed() { return dhcp6::installed(); }

// Knoten unter "IPv6": je Bereich Adresspool, Leases, Reservierungen, Optionen
void DhcpManager::loadIPv6() {
	v6Items.clear();
	if (!ipv6Item) return;
	if (!g_haveRoot) return;
	if (!dhcp6::load(this)) return;
	for (auto& v : dhcp6::list(dhcp6::g_state, "scopes")) {
		V6Item s;
		s.scope = v.as_object();
		s.item = tree->appendItem(ipv6Item, fx6("Bereich [" + dhcp::str(s.scope, "subnet") + "]"), icoFolder, icoFolder);
		s.pool = tree->appendItem(s.item, "Adresspool", icoFolder, icoFolder);
		s.leases = tree->appendItem(s.item, "Adressleases", icoClock, icoClock);
		s.res = tree->appendItem(s.item, "Reservierungen", icoKey, icoKey);
		s.opt = tree->appendItem(s.item, "Bereichsoptionen", icoFolder, icoFolder);
		v6Items.push_back(s);
	}
	tree->expandTree(ipv6Item);
}

void DhcpManager::reloadIPv6() {
	mmc::Console::Path path = console->currentPath();
	loadScopes();
	console->restore(path);
}

bool DhcpManager::showIPv6(FXTreeItem* cur) {
	using namespace dhcp6;
	v6Scope = -1;
	if (ipv6Item && cur == ipv6Item) {
		currentNodeKind = NK_IPV6; currentScopeForList = -1;
		list->clearItems();
		if (!installed()) {
			setListColumns(list, { { "Status", 460 } });
			if (g_haveRoot) list->appendItem("Der DHCPv6-Dienst ist nicht installiert. Doppelklicken Sie hier, um ihn zu installieren.", icoServer, icoServer);
			return true;
		}
		setListColumns(list, { { "Inhalt des DHCP-Servers", 300 }, { "Gültigkeitsdauer", 220 } });
		for (auto& s : v6Items) list->appendItem(fx6("Bereich [" + str(s.scope, "subnet") + "]\t" + span(atol(num(s.scope, "valid-lifetime").c_str()))), icoFolder, icoFolder);
		statuslbl->setText(!on("writable") ? "Die DHCPv6-Konfiguration enthält unbekannte Einstellungen und lässt sich nur ansehen."
		                   : on("running") ? "Der DHCPv6-Dienst läuft." : "Der DHCPv6-Dienst ist beendet.");
		return true;
	}
	for (size_t i = 0; i < v6Items.size(); i++) {
		const V6Item& s = v6Items[i];
		if (cur != s.item && cur != s.pool && cur != s.leases && cur != s.res && cur != s.opt) continue;
		v6Scope = (int)i;
		currentNodeKind = NK_IPV6; currentScopeForList = -1;
		list->clearItems();
		if (cur == s.pool) {
			setListColumns(list, { { "Startadresse", 230 }, { "Endadresse", 230 }, { "Beschreibung", 230 } });
			for (auto& p : dhcp6::list(s.scope, "pools")) {
				const std::string r = str(p.as_object(), "pool");
				const size_t c = r.find('-');
				list->appendItem(fx6(ice2kui::trimmed(fx6(r.substr(0, c))) + "\t" + (c == std::string::npos ? "" : ice2kui::trimmed(fx6(r.substr(c + 1)))) + "\tAdressbereich für Verteilung"), icoComputer, icoComputer);
			}
			for (auto& p : dhcp6::list(s.scope, "pd-pools")) {
				auto& o = p.as_object();
				list->appendItem(fx6(str(o, "prefix") + "/" + num(o, "prefix-len") + "\t\tPräfixe der Länge /" + num(o, "delegated-len")), icoComputer, icoComputer);
			}
		} else if (cur == s.leases) {
			setListColumns(list, { { "Client-IPv6-Adresse", 230 }, { "Leaseablauf", 140 }, { "DUID", 260 }, { "Typ", 140 } });
			for (auto& l : dhcp6::leases(this, num(s.scope, "id"))) list->appendItem(fx6(l.address + "\t" + dhcp::dateText(l.expire) + "\t" + l.duid + "\t" + l.type), icoClock, icoClock);
		} else if (cur == s.res) {
			setListColumns(list, { { "IPv6-Adresse", 230 }, { "DUID", 330 } });
			for (auto& r : dhcp6::list(s.scope, "reservations")) {
				std::string a;
				for (auto& x : dhcp6::list(r.as_object(), "ip-addresses")) a += (a.empty() ? "" : ", ") + std::string(x.as_string().c_str());
				list->appendItem(fx6(a + "\t" + str(r.as_object(), "duid")), icoKey, icoKey);
			}
		} else if (cur == s.opt) {
			setListColumns(list, { { "Optionsname", 230 }, { "Wert", 330 } });
			for (auto& v : dhcp6::list(s.scope, "option-data")) {
				const std::string n = str(v.as_object(), "name");
				list->appendItem(fx6((n == "dns-servers" ? "00023 DNS-Server" : n == "domain-search" ? "00024 Domänensuchliste" : n) + "\t" + str(v.as_object(), "data")), icoFolder, icoFolder);
			}
		} else setListColumns(list, {});
		return true;
	}
	return false;
}

bool DhcpManager::menuIPv6(FXMenuPane* menu, FXTreeItem* item) {
	if (ipv6Item && item == ipv6Item) {
		if (!dhcp6::installed()) { new FXMenuCommand(menu, "DHCPv6 &installieren...", NULL, this, ID_V6INSTALL); return true; }
		new FXMenuCommand(menu, "Neuer B&ereich...", NULL, this, ID_V6SCOPE);
		new FXMenuCommand(menu, "B&indungen...", NULL, this, ID_V6BIND);
		new FXMenuSeparator(menu);
		FXMenuPane* tasks = console->submenu(menu, "Alle &Tasks");
		new FXMenuCommand(tasks, "&Starten", NULL, this, ID_V6START);
		new FXMenuCommand(tasks, "&Beenden", NULL, this, ID_V6STOP);
		return true;
	}
	for (auto& s : v6Items) {
		if (item == s.item) {
			new FXMenuCommand(menu, "&Löschen", NULL, this, ID_V6DELETE);
			new FXMenuCommand(menu, "&Eigenschaften", NULL, this, ID_V6PROPS);
		} else if (item == s.res) new FXMenuCommand(menu, "Neue &Reservierung...", NULL, this, ID_V6RESERVE);
		else if (item == s.opt) new FXMenuCommand(menu, "&Optionen konfigurieren...", NULL, this, ID_V6OPTIONS);
		else if (item != s.pool && item != s.leases) continue;
		return true;
	}
	return false;
}

long DhcpManager::onIPv6(FXObject*, FXSelector sel, void*) {
	using namespace dhcp6;
	if (!needRoot(this)) return 1;
	const int id = FXSELID(sel);
	bool done = false;
	if (id == ID_V6INSTALL || !installed()) { if (install(this)) reloadIPv6(); return 1; }
	if (!on("writable") && id != ID_V6START && id != ID_V6STOP) {
		ice2kui::information(this, MBOX_OK, "DHCP", "Die DHCPv6-Konfiguration enthält Einstellungen, die der DHCP-Manager nicht kennt. Sie lässt sich hier nur ansehen.");
		return 1;
	}
	const bool have = v6Scope >= 0 && v6Scope < (int)v6Items.size();
	const json::object scope = have ? v6Items[v6Scope].scope : json::object();
	switch (id) {
	case ID_V6SCOPE:
		done = newScope(this);
		if (done && dhcp6::list(g_state, "interfaces").empty()) { ice2kui::information(this, MBOX_OK, "DHCP", "Wählen Sie jetzt die Verbindungen aus, über die der Server Adressen verteilt."); bindings(this); }
		if (done && !on("running") && !dhcp6::list(g_state, "interfaces").empty() && ask(this, "Der DHCPv6-Dienst ist beendet. Möchten Sie ihn jetzt starten?")) service(this, "start");
		break;
	case ID_V6BIND: done = bindings(this); break;
	case ID_V6START: done = service(this, "start"); break;
	case ID_V6STOP: done = ask(this, "Danach bekommen Clients keine neuen IPv6-Adressen. Möchten Sie den Dienst beenden?") && service(this, "stop"); break;
	case ID_V6DELETE: done = have && ask(this, "Sind Sie sicher, dass Sie diesen Bereich löschen möchten?") && change(this, { "v6-delete", fx6(num(scope, "id")) }); break;
	case ID_V6PROPS: done = have && scopeProps(this, scope, 0); break;
	case ID_V6OPTIONS: done = have && scopeProps(this, scope, 2); break;
	case ID_V6RESERVE: done = have && newReservation(this, scope); break;
	case ID_V6UNRESERVE: {
		const int r = list->currentRow();
		const json::array& a = dhcp6::list(scope, "reservations");
		done = r >= 0 && r < (int)a.size() && ask(this, "Sind Sie sicher, dass Sie diese Reservierung löschen möchten?") &&
		       change(this, { "v6-unreserve", fx6(num(scope, "id")), fx6(str(a[r].as_object(), "duid")) });
		break;
	}
	}
	if (done) reloadIPv6();
	return 1;
}

static bool offerKeaUpgrade(FXWindow* owner) {
	using namespace ice2kui;
	if (question(owner, MBOX_YES_NO, "DHCP",
	    "Dafür ist Kea 3 nötig. Es steht in den Debian-13-Backports.\n\nMöchten Sie nachsehen, welche Pakete dafür installiert würden?") != MBOX_CLICKED_YES) return false;
	json::object plan;
	if (!keaWorker(owner, {"ping-install-plan"}, plan)) return false;
	Dlg preview(owner, "Kea 3 installieren");
	text(&preview, "Folgende Pakete werden installiert oder aktualisiert. Der DHCP-Dienst fällt dabei kurz aus.");
	FXPacker* f = new FXPacker(&preview, FIELD, 0,0,0,0, 0,0,0,0);
	FXText* report = new FXText(f, NULL, 0, TEXT_READONLY | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,620,240);
	report->setText(fx(dhcp::str(plan, "preview")));
	FXHorizontalFrame* b = preview.buttons();
	preview.button(b, "&Installieren", [&] { preview.finish(true); });
	preview.button(b, "Abbrechen", [&] { preview.finish(false); }, BUTTON_DEFAULT | BUTTON_INITIAL);
	if (!preview.execute(PLACEMENT_OWNER)) return false;
	json::object installed;
	owner->getApp()->beginWaitCursor();
	const bool ok = keaWorker(owner, {"ping-install", fx(dhcp::str(plan,"revision"))}, installed);
	owner->getApp()->endWaitCursor();
	return ok;
}

// Registerkarte "Erweitert" der IPv4-Eigenschaften (dhcpsnap.dll, Dialog 19100)
long DhcpManager::onPingCheck(FXObject*, FXSelector, void*) {
	using namespace ice2kui;
	if (!needRoot(this)) return 1;
	json::object state;
	if (!keaWorker(this, {"ping-status"}, state)) return 1;
	if (dhcp::str(state, "library").empty() || dhcp::str(state, "version").rfind("3.", 0) != 0) {
		if (!offerKeaUpgrade(this) || !keaWorker(this, {"ping-status"}, state)) return 1;
	}
	const bool was = state.at("enabled").is_bool() && state.at("enabled").as_bool();
	Dlg dlg(this, "Eigenschaften von IPv4");
	FXHorizontalFrame* b = dlg.buttons();
	FXTabBook* t = new FXTabBook(&dlg, NULL, 0, TABBOOK_NORMAL | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	new FXTabItem(t, "Erweitert", NULL, TAB_TOP_NORMAL, 0,0,0,0, 8,8,2,2);
	FXVerticalFrame* p = new FXVerticalFrame(t, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10, 0,6);
	text(p, "Geben Sie an, wie oft der DHCP-Server versuchen soll, Konflikte für eine\nIP-Adresse zu erkennen, bevor der Server die Adresse einem Client als Lease\nzuweist. 0 schaltet die Erkennung aus.");
	FXMatrix* m = new FXMatrix(p, 2, MATRIX_BY_COLUMNS, 0,0,0,0, 0,0,0,0, 10,6);
	label(m, "Anzahl der &Konflikterkennungsversuche:");
	FXTextField* count = field(m, was ? json::serialize(state.at("requests")) : "0", 6);
	label(m, "&Wartezeit je Versuch (Millisekunden):");
	FXTextField* timeout = field(m, json::serialize(state.at("timeout")), 6);
	if (!state.at("overrides").as_array().empty()) text(p, "Einzelne Bereiche haben eigene Einstellungen. Diese bleiben unverändert.");
	if (state.at("ha").as_bool()) text(p, "Stellen Sie auf dem Failoverpartner dasselbe ein.");
	auto save = [&] {
		const std::string n = trimmed(count->getText());
		const bool on = n != "0" && !n.empty();
		json::object result;
		if (!on && !was) return true;
		return keaWorker(&dlg, {"ping-apply", fx(dhcp::str(state,"revision")), on ? "on" : "off", on ? fx(n) : fx(json::serialize(state.at("requests"))), timeout->getText().trim()}, result);
	};
	dlg.button(b, "OK", [&] { if (save()) dlg.finish(true); }, BUTTON_DEFAULT | BUTTON_INITIAL);
	dlg.button(b, "Abbrechen", [&] { dlg.finish(false); });
	if (dlg.execute(PLACEMENT_OWNER)) loadScopes();
	return 1;
}

static std::string haStateName(const std::string& s) {
	static const char* n[][2] = { { "hot-standby", "Normal" }, { "load-balancing", "Normal" }, { "partner-down", "Partner ausgefallen" }, { "partner-in-maintenance", "Partner wird gewartet" }, { "in-maintenance", "Wird gewartet" },
	                              { "waiting", "Wartet auf den Partner" }, { "syncing", "Gleicht Leases ab" }, { "ready", "Bereit" }, { "communication-recovery", "Verbindung wird wiederhergestellt" }, { "terminated", "Beendet" }, { "backup", "Sicherung" }, { "unavailable", "Nicht erreichbar" } };
	for (auto& x : n) if (s == x[0]) return x[1];
	return s.empty() ? "Unbekannt" : s;
}
long DhcpManager::onHA(FXObject*, FXSelector, void*) {
	using namespace ice2kui;
	if (!needRoot(this)) return 1;
	json::object state;
	if (!keaWorker(this, {"ha-status"}, state)) return 1;
	if (state.at("configured").as_bool()) {
		Dlg dlg(this, "Eigenschaften von IPv4 - Failover");
		dlg.button(dlg.buttons(), "Schließen", [&] { dlg.finish(true); }, BUTTON_DEFAULT | BUTTON_INITIAL);
		FXLabel* mode = text(&dlg, " ");
		mmc::List* servers = listBox(&dlg, 90, { { "Server", 130 }, { "Rolle", 80 }, { "Zustand", 180 }, { "Adresse", 200 } });
		FXLabel* note = text(&dlg, " ");
		auto s = [](const json::value& v, const char* k) -> std::string { return v.is_object() ? dhcp::str(v.as_object(), k) : ""; };
		auto display = [&] {
			mode->setText(dhcp::str(state, "mode") == "load-balancing" ? "Modus: Lastenausgleich" : "Modus: Hot Standby");
			json::value local, partner;
			if (auto* r = state.if_contains("runtime")) if (r->is_array() && r->as_array().size() == 1) {
				boost::system::error_code e1, e2;
				if (auto* x = r->as_array()[0].find_pointer("/ha-servers/local", e1)) local = *x;
				if (auto* x = r->as_array()[0].find_pointer("/ha-servers/remote", e2)) partner = *x;
			}
			servers->clearItems();
			const std::string me = dhcp::str(state, "this-server-name");
			if (auto* a = state.if_contains("peers")) for (auto& p : a->as_array()) {
				const bool own = s(p, "name") == me;
				bool touch = true;
				if (!own && partner.is_object()) if (auto* x = partner.as_object().if_contains("in-touch")) touch = !x->is_bool() || x->as_bool();
				const std::string z = own ? s(local, "state") : touch ? s(partner, "last-state") : "unavailable";
				const std::string role = s(p, "role");
				servers->appendItem(fx(s(p, "name") + (own ? " (dieser)" : "") + "\t" + (role == "primary" ? "Primär" : role == "secondary" ? "Sekundär" : role == "standby" ? "Standby" : role) + "\t" + haStateName(z) + "\t" + s(p, "url")), icoServer, icoServer);
			}
			const std::string err = dhcp::str(state, "runtime-error");
			note->setText(fx(err.empty() ? "Bevor Sie den Partner neu starten, wählen Sie hier \"Partner warten\"." : "Der Zustand ließ sich nicht abfragen: " + err));
		};
		display();
		FXHorizontalFrame* buttons = row(&dlg);
		dlg.button(buttons, "&Aktualisieren", [&] { if (keaWorker(&dlg, {"ha-status"}, state)) display(); });
		dlg.button(buttons, "&Partner warten", [&] {
			if (question(&dlg, MBOX_YES_NO, "DHCP", "Dieser Server beantwortet dann alle Anfragen allein, bis der Partner zurück ist. Möchten Sie fortfahren?") == MBOX_CLICKED_YES &&
			    keaWorker(&dlg, {"ha-maintenance-start"}, state)) display();
		});
		dlg.button(buttons, "&Wartung beenden", [&] { if (keaWorker(&dlg, {"ha-maintenance-cancel"}, state)) display(); });
		dlg.execute(PLACEMENT_OWNER);
		return 1;
	}
	if (dhcp::str(state,"version").rfind("3.",0) != 0 || dhcp::str(state,"ha-library").empty() || dhcp::str(state,"lease-library").empty()) {
		if (!offerKeaUpgrade(this) || !keaWorker(this, {"ha-status"}, state)) return 1;
	}
	Dlg dlg(this, "Failover konfigurieren");
	text(&dlg, "Zwei DHCP-Server teilen sich die Bereiche. Fällt einer aus, verteilt der andere weiter Adressen.\n"
	           "Beenden Sie zuerst auf beiden Servern den DHCP-Dienst, und führen Sie diesen Schritt dann auf\n"
	           "beiden mit denselben Angaben aus. Bereiche und Optionen müssen übereinstimmen.");
	auto fieldRow = [&](FXComposite* p, const char* title, const std::string& value, FXint cols = 34) {
		FXHorizontalFrame* r = row(p);
		label(r, title, 180);
		return field(r, value, cols);
	};
	FXVerticalFrame* g = group(&dlg, "Server");
	FXTextField* first = fieldRow(g, "&Name des ersten Servers:", remote::hostname());
	FXTextField* ip1 = fieldRow(g, "&IPv4-Adresse:", "");
	FXTextField* second = fieldRow(g, "Name des &zweiten Servers:", "");
	FXTextField* ip2 = fieldRow(g, "IP&v4-Adresse:", "");
	FXHorizontalFrame* r = row(g); label(r, "&Dieser Server ist:", 180);
	FXListBox* role = new FXListBox(r, NULL, 0, LISTBOX_NORMAL | FIELD | LAYOUT_FIX_WIDTH, 0,0,240,0);
	role->appendItem("der erste"); role->appendItem("der zweite"); role->setNumVisible(2);
	g = group(&dlg, "Beziehung");
	r = row(g); label(r, "&Modus:", 180);
	FXListBox* mode = new FXListBox(r, NULL, 0, LISTBOX_NORMAL | FIELD | LAYOUT_FIX_WIDTH, 0,0,240,0);
	mode->appendItem("Hot Standby"); mode->appendItem("Lastenausgleich"); mode->setNumVisible(2);
	FXTextField* port = fieldRow(g, "&TCP-Port:", "8005", 8);
	FXCheckButton* autoFail = new FXCheckButton(g, "&Automatisch umschalten, wenn der Partner nicht mehr antwortet");
	autoFail->setCheck(FALSE);
	g = group(&dlg, "Verschlüsselung zwischen den Servern");
	FXTextField* ca = fieldRow(g, "&Zertifizierungsstelle:", "/etc/kea/ha/ca.crt");
	FXTextField* cert = fieldRow(g, "Z&ertifikat dieses Servers:", "/etc/kea/ha/server.crt");
	FXTextField* key = fieldRow(g, "&Schlüssel dieses Servers:", "/etc/kea/ha/server.key");
	json::object result;
	dlg.okCancel([&] {
		return keaWorker(&dlg, {"ha-stage", fx(dhcp::str(state,"revision")), first->getText().trim(), second->getText().trim(),
		    ip1->getText().trim(), ip2->getText().trim(), port->getText().trim(), role->getCurrentItem() == 0 ? "primary" : "partner",
		    mode->getCurrentItem() == 0 ? "hot-standby" : "load-balancing",
		    autoFail->getCheck() ? "on" : "off", ca->getText().trim(), cert->getText().trim(), key->getText().trim()}, result);
	});
	if (!dlg.execute(PLACEMENT_OWNER)) return 1;
	information(this, MBOX_OK, "DHCP",
	    "Failover ist auf diesem Server eingerichtet. Der DHCP-Dienst ist noch beendet.\n\n"
	    "Richten Sie jetzt den Partner ein. Zeigt er dieselbe Prüfsumme, starten Sie den Dienst auf beiden:\n%s", dhcp::str(result,"fingerprint").c_str());
	loadScopes();
	return 1;
}

long DhcpManager::onServerOptions(FXObject*, FXSelector, void*) {
	if (!g_haveRoot) {
		ice2kui::error(this, MBOX_OK, "Keine Root-Rechte", "Ohne Root-Rechte können keine Optionen gesetzt werden.");
		return 1;
	}

	FXString router, dns, domain;
	long lease = 86400;
	for (auto& o : serverOptions) {
		if (o.label == "003 Router") router = o.value;
		else if (o.label == "006 DNS-Server") dns = o.value;
		else if (o.label == "015 Domänenname") domain = o.value;
		else if (o.label == "051 Verbindungsdauer") lease = atol(o.value.text());
	}

	ConfigureOptionsDialog dlg(this, "Server (alle Bereiche)", router, dns, domain, lease);
	if (!dlg.execute(PLACEMENT_OWNER)) return 1;

	json::value conf = loadKeaConfig();
	if (!isValidConfig(conf)) {
		ice2kui::error(this, MBOX_OK, "DHCP", "Keine unterstützte Konfiguration. Erst einen Bereich anlegen.");
		return 1;
	}
	auto& dhcp4 = conf.as_object().at("Dhcp4").as_object();

	dhcp::setOptions(dhcp4, dlg.options());
	dhcp4["valid-lifetime"] = dlg.getLease();

	if (saveKeaConfig(conf)) {
		bool restarted = restartKeaService();
		onRefresh(NULL, 0, NULL);
		statuslbl->setText(FXString("Serveroptionen aktualisiert.")
			+ (restarted ? FXString("") : FXString(" Achtung: kea-dhcp4-server konnte nicht neu gestartet werden -- bitte manuell prüfen.")));
	} else {
		statuslbl->setText("Fehler beim Speichern der Serveroptionen.");
	}
	return 1;
}

// Fuegt eine Reservierung zu scopes[scopeIdx] hinzu. Aufgerufen von
// NewReservationDialog::onAddReservation.
bool DhcpManager::createReservation(int scopeIdx, const FXString& ip, const FXString& mac, const FXString& hostname, FXString& errorMsg) {
	if (scopeIdx < 0 || scopeIdx >= (int)scopes.size()) { errorMsg = "Ungültiger Bereich."; return false; }
	FXString cidr = scopes[scopeIdx].subnetCidr;

	json::value conf = loadKeaConfig();
	if (!isValidConfig(conf)) { errorMsg = "Konfiguration nicht gefunden."; return false; }

	bool found = false;
	for (auto& sv : conf.as_object().at("Dhcp4").as_object().at("subnet4").as_array()) {
		if (!sv.is_object() || jsonStr(sv.as_object(), "subnet") != cidr) continue;
		found = true;
		json::array* resArr;
		if (!sv.as_object().if_contains("reservations") || !sv.as_object().at("reservations").is_array()) {
			sv.as_object()["reservations"] = json::array{};
		}
		resArr = &sv.as_object().at("reservations").as_array();
		resArr->push_back(json::object{
			{"hw-address", mac.text()}, {"ip-address", ip.text()}, {"hostname", hostname.text()}
		});
		break;
	}
	if (!found) { errorMsg = "Bereich nicht gefunden."; return false; }

	if (!saveKeaConfig(conf)) { errorMsg = "Fehler beim Schreiben der Konfiguration."; return false; }
	bool restarted = restartKeaService();
	onRefresh(NULL, 0, NULL);
	statuslbl->setText("Reservierung " + ip + " (" + hostname + ") angelegt."
		+ (restarted ? FXString("") : FXString(" Achtung: kea-dhcp4-server konnte nicht neu gestartet werden -- bitte manuell prüfen.")));
	return true;
}

// Legt einen Ausschlussbereich zu scopes[scopeIdx] an: berechnet die
// verbleibenden Adresspool-Bloecke neu (subtractExclusion) und merkt
// den Ausschluss zusaetzlich in user-context.exclusions vor, damit er
// beim naechsten Laden wieder als eigene Zeile ("Ausschlussbereich")
// angezeigt werden kann. Aufgerufen von NewExclusionDialog::onAddExclusion.
bool DhcpManager::createExclusion(int scopeIdx, const FXString& startIn, const FXString& endIn, FXString& errorMsg) {
	if (scopeIdx < 0 || scopeIdx >= (int)scopes.size()) { errorMsg = "Ungültiger Bereich."; return false; }
	FXString cidr = scopes[scopeIdx].subnetCidr;

	FXString start = startIn, end = endIn;
	if (ipToUint(start) > ipToUint(end)) std::swap(start, end); // Start/Ende ggf. tauschen

	json::value conf = loadKeaConfig();
	if (!isValidConfig(conf)) { errorMsg = "Konfiguration nicht gefunden."; return false; }

	bool found = false;
	for (auto& sv : conf.as_object().at("Dhcp4").as_object().at("subnet4").as_array()) {
		if (!sv.is_object() || jsonStr(sv.as_object(), "subnet") != cidr) continue;
		found = true;

		std::vector<PoolRange> curPools;
		if (auto* p = sv.as_object().if_contains("pools")) {
			if (p->is_array()) curPools = jsonPoolsToVector(p->as_array());
		}

		// Pruefen, ob der Ausschluss ueberhaupt innerhalb eines vorhandenen
		// Adresspool-Blocks liegt -- sonst waere er wirkungslos.
		uint32_t exS = ipToUint(start), exE = ipToUint(end);
		bool overlaps = false;
		for (auto& p : curPools) {
			if (exE >= ipToUint(p.start) && exS <= ipToUint(p.end)) { overlaps = true; break; }
		}
		if (!overlaps) {
			errorMsg = "Der Ausschlussbereich liegt außerhalb des Adresspools.";
			return false;
		}

		std::vector<PoolRange> newPools = subtractExclusion(curPools, PoolRange{ start, end });
		sv.as_object()["pools"] = poolsVectorToJson(newPools);

		if (!sv.as_object().if_contains("user-context") || !sv.as_object().at("user-context").is_object()) {
			sv.as_object()["user-context"] = json::object{};
		}
		auto& uc = sv.as_object().at("user-context").as_object();
		if (!uc.if_contains("exclusions") || !uc.at("exclusions").is_array()) {
			uc["exclusions"] = json::array{};
		}
		uc.at("exclusions").as_array().push_back(json::object{ {"start", start.text()}, {"end", end.text()} });
		break;
	}
	if (!found) { errorMsg = "Bereich nicht gefunden."; return false; }

	if (!saveKeaConfig(conf)) { errorMsg = "Fehler beim Schreiben der Konfiguration."; return false; }
	bool restarted = restartKeaService();
	onRefresh(NULL, 0, NULL);
	statuslbl->setText("Ausschlussbereich " + start + " - " + end + " angelegt."
		+ (restarted ? FXString("") : FXString(" Achtung: kea-dhcp4-server konnte nicht neu gestartet werden -- bitte manuell prüfen.")));
	return true;
}

// Entfernt einen zuvor angelegten Ausschlussbereich wieder: fuegt die
// Spanne per mergeBackRange() in die Pool-Liste zurueck (verschmilzt
// sie mit angrenzenden Bloecken) und entfernt den passenden Eintrag
// aus user-context.exclusions.
bool DhcpManager::deleteExclusion(int scopeIdx, const FXString& start, const FXString& end, FXString& errorMsg) {
	if (scopeIdx < 0 || scopeIdx >= (int)scopes.size()) { errorMsg = "Ungültiger Bereich."; return false; }
	FXString cidr = scopes[scopeIdx].subnetCidr;

	json::value conf = loadKeaConfig();
	if (!isValidConfig(conf)) { errorMsg = "Konfiguration nicht gefunden."; return false; }

	bool found = false;
	for (auto& sv : conf.as_object().at("Dhcp4").as_object().at("subnet4").as_array()) {
		if (!sv.is_object() || jsonStr(sv.as_object(), "subnet") != cidr) continue;
		found = true;

		std::vector<PoolRange> curPools;
		if (auto* p = sv.as_object().if_contains("pools")) {
			if (p->is_array()) curPools = jsonPoolsToVector(p->as_array());
		}
		std::vector<PoolRange> newPools = mergeBackRange(curPools, PoolRange{ start, end });
		sv.as_object()["pools"] = poolsVectorToJson(newPools);

		if (sv.as_object().if_contains("user-context") && sv.as_object().at("user-context").is_object()) {
			auto& uc = sv.as_object().at("user-context").as_object();
			if (uc.if_contains("exclusions") && uc.at("exclusions").is_array()) {
				auto& exclArr = uc.at("exclusions").as_array();
				for (size_t i = 0; i < exclArr.size(); ++i) {
					if (!exclArr[i].is_object()) continue;
					if (jsonStr(exclArr[i].as_object(), "start") == start && jsonStr(exclArr[i].as_object(), "end") == end) {
						exclArr.erase(exclArr.begin() + i);
						break;
					}
				}
			}
		}
		break;
	}
	if (!found) { errorMsg = "Bereich nicht gefunden."; return false; }

	if (!saveKeaConfig(conf)) { errorMsg = "Fehler beim Schreiben der Konfiguration."; return false; }
	bool restarted = restartKeaService();
	onRefresh(NULL, 0, NULL);
	statuslbl->setText("Ausschlussbereich " + start + " - " + end + " gelöscht."
		+ (restarted ? FXString("") : FXString(" Achtung: kea-dhcp4-server konnte nicht neu gestartet werden -- bitte manuell prüfen.")));
	return true;
}

// Findet innerhalb von scopes[scopeIdx] die Reservierung mit
// oldIp+oldMac (eindeutiger Schluessel) und ersetzt sie durch die
// neuen Werte. Aufgerufen von onReservationProperties.
bool DhcpManager::updateReservation(int scopeIdx, const FXString& oldIp, const FXString& oldMac,
                                     const FXString& newIp, const FXString& newMac, const FXString& newName,
                                     FXString& errorMsg) {
	if (scopeIdx < 0 || scopeIdx >= (int)scopes.size()) { errorMsg = "Ungültiger Bereich."; return false; }
	FXString cidr = scopes[scopeIdx].subnetCidr;

	json::value conf = loadKeaConfig();
	if (!isValidConfig(conf)) { errorMsg = "Konfiguration nicht gefunden."; return false; }

	bool found = false;
	for (auto& sv : conf.as_object().at("Dhcp4").as_object().at("subnet4").as_array()) {
		if (!sv.is_object() || jsonStr(sv.as_object(), "subnet") != cidr) continue;
		if (!sv.as_object().if_contains("reservations") || !sv.as_object().at("reservations").is_array()) break;
		auto& resArr = sv.as_object().at("reservations").as_array();
		for (auto& rv : resArr) {
			if (!rv.is_object()) continue;
			if (jsonStr(rv.as_object(), "ip-address") == oldIp && jsonStr(rv.as_object(), "hw-address") == oldMac) {
				rv.as_object()["ip-address"] = newIp.text();
				rv.as_object()["hw-address"] = newMac.text();
				rv.as_object()["hostname"] = newName.text();
				found = true;
				break;
			}
		}
		break;
	}
	if (!found) { errorMsg = "Reservierung nicht gefunden."; return false; }

	if (!saveKeaConfig(conf)) { errorMsg = "Fehler beim Schreiben der Konfiguration."; return false; }
	bool restarted = restartKeaService();
	onRefresh(NULL, 0, NULL);
	statuslbl->setText("Reservierung " + newIp + " (" + newName + ") aktualisiert."
		+ (restarted ? FXString("") : FXString(" Achtung: kea-dhcp4-server konnte nicht neu gestartet werden -- bitte manuell prüfen.")));
	return true;
}

// Entfernt die Reservierung mit ip+mac aus scopes[scopeIdx].
// Aufgerufen von onDeleteReservation.
bool DhcpManager::deleteReservationEntry(int scopeIdx, const FXString& ip, const FXString& mac, FXString& errorMsg) {
	if (scopeIdx < 0 || scopeIdx >= (int)scopes.size()) { errorMsg = "Ungültiger Bereich."; return false; }
	FXString cidr = scopes[scopeIdx].subnetCidr;

	json::value conf = loadKeaConfig();
	if (!isValidConfig(conf)) { errorMsg = "Konfiguration nicht gefunden."; return false; }

	bool found = false;
	for (auto& sv : conf.as_object().at("Dhcp4").as_object().at("subnet4").as_array()) {
		if (!sv.is_object() || jsonStr(sv.as_object(), "subnet") != cidr) continue;
		if (!sv.as_object().if_contains("reservations") || !sv.as_object().at("reservations").is_array()) break;
		auto& resArr = sv.as_object().at("reservations").as_array();
		for (size_t i = 0; i < resArr.size(); ++i) {
			if (!resArr[i].is_object()) continue;
			if (jsonStr(resArr[i].as_object(), "ip-address") == ip && jsonStr(resArr[i].as_object(), "hw-address") == mac) {
				resArr.erase(resArr.begin() + i);
				found = true;
				break;
			}
		}
		break;
	}
	if (!found) { errorMsg = "Reservierung nicht gefunden."; return false; }

	if (!saveKeaConfig(conf)) { errorMsg = "Fehler beim Schreiben der Konfiguration."; return false; }
	bool restarted = restartKeaService();
	onRefresh(NULL, 0, NULL);
	statuslbl->setText("Reservierung " + ip + " gelöscht."
		+ (restarted ? FXString("") : FXString(" Achtung: kea-dhcp4-server konnte nicht neu gestartet werden -- bitte manuell prüfen.")));
	return true;
}

// Muss nach der vollstaendigen DhcpManager-Definition stehen.
long NewReservationDialog::onAddReservation(FXObject*, FXSelector, void*) {
	FXString ipVal = ip.get();
	FXString macVal = macField->getText().trim();
	FXString nameVal = nameField->getText().trim();
	if (macVal.empty()) {
		ice2kui::error(this, MBOX_OK, "MAC-Adresse fehlt", "Bitte eine MAC-Adresse eingeben.");
		return 1;
	}
	FXString errorMsg;
	if (mgr->createReservation(scopeIdx, ipVal, macVal, nameVal, errorMsg)) {
		ice2kui::information(this, MBOX_OK, "Neue Reservierung",
			"Die Reservierung für \"%s\" wurde erfolgreich erstellt.", ipVal.text());
		resetFields();
	} else {
		ice2kui::error(this, MBOX_OK, "Fehler", "%s", errorMsg.text());
	}
	return 1;
}

long NewExclusionDialog::onAddExclusion(FXObject*, FXSelector, void*) {
	FXString startVal = startIp.get();
	// "Letzte IP-Adresse" ist optional -- bleibt sie leer, wird wie im
	// Original nur die eine Adresse aus "Erste IP-Adresse" ausgeschlossen.
	FXString endVal = endIp.isEmpty() ? startVal : endIp.get();
	FXString errorMsg;
	if (mgr->createExclusion(scopeIdx, startVal, endVal, errorMsg)) {
		ice2kui::information(this, MBOX_OK, "Neuer Ausschlussbereich",
			"Der Ausschlussbereich \"%s - %s\" wurde erfolgreich erstellt.", startVal.text(), endVal.text());
		resetFields();
	} else {
		ice2kui::error(this, MBOX_OK, "Fehler", "%s", errorMsg.text());
	}
	return 1;
}

// Prueft, ob der DHCP-Dienst laeuft. dhcpmgr zeigt sonst nur den Inhalt
// von kea-dhcp4.conf und die Leases-Datei -- beides sagt nichts darueber,
// ob gerade Adressen vergeben werden.
//
// Fehlt Kea ganz, wird die Installation angeboten; ist es installiert,
// aber gestoppt (oder fehlgeschlagen/maskiert), der Start. Gefragt wird
// einmal pro Sitzung -- "Aktualisieren" fragt erneut.
bool DhcpManager::checkService() {
	if (hasHA(loadKeaConfig())) {
		const bool running = svcprobe::unitActive(rootRunner(), "kea-dhcp4-server").ok;
		statuslbl->setText(running ? "HA-Dienst läuft – Failover-Status separat prüfen." : "HA-Dienst gestoppt – nur koordiniert starten.");
		return running;
	}
	if (!serviceErrorShown && shown()) {
		serviceErrorShown = true;
		svcprompt::Service svc;
		svc.caption = "DHCP-Manager";
		svc.what = "Der DHCP-Dienst (Kea)";
		svc.unit = "kea-dhcp4-server";
		svc.pkgs = { "kea-dhcp4-server" };
		svc.missingHint = "Ohne ihn werden keine Adressen vergeben; der DHCP-Manager kann nur die\n"
		                  "Konfigurationsdatei bearbeiten.";
		svcprompt::Outcome o = svcprompt::ensure(this, svc, rootRunner(), g_haveRoot,
			[this](const char* t) { statuslbl->setText(t); });
		switch (o) {
		case svcprompt::Installed:
		case svcprompt::InstalledOnly:
			// Protected config is read with the approved root runner.
			list->clearItems();
			setListColumns(list, {});
			loadScopes();
			break;
		default: break;
		}
		if (o == svcprompt::Running || o == svcprompt::Started || o == svcprompt::Installed) {
			if (o != svcprompt::Running) statuslbl->setText("Der DHCP-Dienst läuft.");
			serviceErrorShown = false;
			return true;
		}
		if (o != svcprompt::Unknown) {
			statuslbl->setText(o == svcprompt::NotInstalled
				? "Der DHCP-Dienst (Kea) ist nicht installiert -- Änderungen werden nicht wirksam."
				: "Der DHCP-Dienst ist nicht gestartet -- Änderungen werden nicht wirksam.");
			return false;
		}
		// systemctl nicht befragbar (kein systemd) -- wie bisher melden
		svcprobe::Result r = svcprobe::unitActive(rootRunner(), "kea-dhcp4-server");
		if (r.ok) { serviceErrorShown = false; return true; }
		statuslbl->setText("Der DHCP-Dienst ist nicht erreichbar -- Änderungen werden nicht wirksam.");
		ice2kui::error(this, MBOX_OK, "DHCP-Manager", "%s",
			svcprobe::message("Der DHCP-Dienst (Kea)", "kea-dhcp4-server", r.detail).c_str());
		return false;
	}
	// schon gefragt: nur die Statuszeile aktuell halten
	svcprobe::UnitState st = svcprobe::unitState(svcprobe::localRunner(), "kea-dhcp4-server");
	if (st.known ? st.running() : svcprobe::unitActive(rootRunner(), "kea-dhcp4-server").ok) {
		serviceErrorShown = false;
		return true;
	}
	statuslbl->setText(st.known && !st.installed()
		? "Der DHCP-Dienst (Kea) ist nicht installiert -- Änderungen werden nicht wirksam."
		: "Der DHCP-Dienst ist nicht erreichbar -- Änderungen werden nicht wirksam.");
	return false;
}

long DhcpManager::onServiceCheck(FXObject*, FXSelector, void*) {
	checkService();
	return 1;
}

void DhcpManager::create() {
	FXMainWindow::create();
	show(PLACEMENT_SCREEN);
	getApp()->addTimeout(this, ID_SERVICECHECK, 300);
}

int main(int argc, char* argv[]) {
	remote::start(argc, argv);
	FXApp application("DhcpMgr", "Ice2KProj");
	app = &application;
	application.init(argc, argv);

	// Root-Rechte anfragen, BEVOR das Hauptfenster aufgebaut wird -- wie
	// bei dnsmgr: i2ksudo zeigt die GUI-Passwortabfrage im Win2k-Stil.
	g_haveRoot = (runAsRoot({ FXString("true") }) == 0);

	// Never weaken /etc/kea permissions. Read protected configuration via
	// the explicitly authorized root runner instead.

	DhcpManager* win = new DhcpManager(&application);
	application.create();
	win->show(PLACEMENT_SCREEN);

	if (!g_haveRoot) {
		ice2kui::warning(win, MBOX_OK, "Keine Root-Rechte",
			"Es wurden keine Root-Rechte erlangt.\n\n"
			"Der DHCP-Manager kann bestehende Bereiche weiterhin anzeigen, aber keine\n"
			"neuen Bereiche/Reservierungen anlegen und keine Konfiguration\n"
			"nach /etc/kea/ schreiben.");
	}

	return application.run();
}
