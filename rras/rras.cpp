// rras.cpp
//
// "Routing und RAS" fuer ice2k -- Nachbau des gleichnamigen Snap-Ins von
// Windows 2000 Server. Aufbau wie im Original: links der Baum mit
// "Serverstatus" und dem lokalen Server, rechts der Startbildschirm bzw.
// die Serverstatusliste.
//
// Unterbau ist der Linux-Kernel: "Routing und RAS konfigurieren und
// aktivieren" schaltet die IP-Weiterleitung ein (sofort per sysctl und
// dauerhaft ueber /etc/sysctl.d), "deaktivieren" wieder aus. Der
// gewaehlte Serverrolle merkt sich /etc/ice2k/rras.conf, damit die
// Konsole beim naechsten Start weiss, was eingerichtet wurde.
//
// Noch nicht umgesetzt: Einwaehlserver (Modem/ISDN) und Routingprotokolle
// -- die Konsole sagt das an den betreffenden Stellen ausdruecklich, statt
// etwas vorzutaeuschen.

#include <fx.h>
#include <FXPNGIcon.h>
#include <FXGIFIcon.h>
#include "../common/ui/german.h"
#include "res/foxres.h"
#include "../common/svcprobe/svcprobe.h"
#include "../common/svcprobe/svcprompt.h"

#include <string>
#include <vector>
#include <fstream>
#include <sstream>
#include <unistd.h>
#include <sys/wait.h>
#include "../common/ui/msgbox.h"
#include "../common/mmc/mmc.h"
#include "../common/remote/connect.h"
#include "../common/edition/edition.h"
#include "../common/ui/dlg.h"
#include "vpnclient.h"
#include "natdlg.h"

static FXApp* app = NULL;
static bool g_haveRoot = false;

static const char* RRAS_CONF = "/etc/ice2k/rras.conf";
static const char* RRAS_SYSCTL = "/etc/sysctl.d/99-ice2k-rras.conf";

// ---------------------------------------------------------------------
// Root-Aufrufe wie in den anderen ice2k-Programmen ueber i2ksudo.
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

static svcprobe::Runner rootRunner() {
	return [](const std::vector<std::string>& args, std::string& out) {
		std::vector<FXString> a;
		for (auto& s : args) a.push_back(FXString(s.c_str()));
		return runAsRootCaptured(a, out);
	};
}

// Schreibt "content" als root nach "path" (erst in eine Temp-Datei, dann
// kopieren -- so laeuft die GUI selbst nicht als root).
static bool writeFileAsRoot(const std::string& path, const std::string& content, FXString& errorMsg) {
	runAsRoot({ FXString("mkdir"), FXString("-p"), FXString(path.substr(0, path.find_last_of('/')).c_str()) });
	std::string err;
	if (remote::writeFile(path, content, err)) return true;
	errorMsg = FXString("Die Datei konnte nicht geschrieben werden:\n") + path.c_str() + "\n\n" + svcprobe::trimmed(err).c_str();
	return false;
}

static std::string readFileUnprivileged(const char* path) {
	remote::ifstream in(path);
	if (!in) return "";
	std::stringstream ss;
	ss << in.rdbuf();
	return ss.str();
}

static std::vector<std::string> splitLines(const std::string& s) {
	std::vector<std::string> out;
	std::string cur;
	for (char c : s) {
		if (c == '\n') { out.push_back(cur); cur.clear(); }
		else if (c != '\r') cur += c;
	}
	if (!cur.empty()) out.push_back(cur);
	return out;
}

// ---------------------------------------------------------------------
// Zustand: Serverrolle und IP-Weiterleitung.
// ---------------------------------------------------------------------
enum ServerRole { ROLE_NONE = 0, ROLE_ROUTER_LAN, ROLE_ROUTER_DIALUP, ROLE_MANUAL, ROLE_VPN, ROLE_INTERNET };

struct RrasState {
	ServerRole role = ROLE_NONE;
	bool forwarding = false;    // net.ipv4.ip_forward des laufenden Systems
	// Nur bei role = vpn gefuellt.
	std::string vpnBackend, vpnName, vpnPort, vpnSubnet, vpnServerIp;
	vpnclient::Net clientNet;   // Angaben für die Clientkonfiguration
	bool configured() const { return role != ROLE_NONE; }
};

static RrasState readState() {
	RrasState st;
	for (auto& line : splitLines(readFileUnprivileged(RRAS_CONF))) {
		size_t eq = line.find('=');
		if (eq == std::string::npos) continue;
		std::string key = svcprobe::trimmed(line.substr(0, eq));
		std::string val = svcprobe::trimmed(line.substr(eq + 1));
		if (key != "role") {
			if (key == "vpn") st.vpnBackend = val;
			else if (key == "vpn-name") st.vpnName = val;
			else if (key == "vpn-port") st.vpnPort = val;
			else if (key == "vpn-subnet") st.vpnSubnet = val;
			else if (key == "vpn-server-ip") st.vpnServerIp = val;
			else if (key == "client-endpoint") st.clientNet.endpoint = val;
			else if (key == "client-nets") st.clientNet.lans = vpnclient::words(val);
			else if (key == "client-dns") st.clientNet.dns = vpnclient::words(val);
			else if (key == "client-domain") st.clientNet.domain = val;
			continue;
		}
		if (val == "router-lan") st.role = ROLE_ROUTER_LAN;
		else if (val == "router-dialup") st.role = ROLE_ROUTER_DIALUP;
		else if (val == "manual") st.role = ROLE_MANUAL;
		else if (val == "vpn") st.role = ROLE_VPN;
		else if (val == "internet") st.role = ROLE_INTERNET;
	}
	st.forwarding = svcprobe::trimmed(readFileUnprivileged("/proc/sys/net/ipv4/ip_forward")) == "1";
	return st;
}

static const char* roleKeyword(ServerRole r) {
	return r == ROLE_ROUTER_LAN ? "router-lan" : r == ROLE_ROUTER_DIALUP ? "router-dialup"
	     : r == ROLE_MANUAL ? "manual" : r == ROLE_VPN ? "vpn" : r == ROLE_INTERNET ? "internet" : "none";
}

// Gemeinsames Wurzelsymbol fuer die Dialoge.
static FXIcon* sharedRootIcon() {
	static FXIcon* ico = NULL;
	if (!ico) { ico = new FXPNGIcon(app, resico_rras_root, IMAGE_NEAREST); ico->create(); }
	return ico;
}

static FXString roleLabel(ServerRole r) {
	return r == ROLE_ROUTER_LAN ? "Netzwerkrouter (nur LAN-Routing)"
	     : r == ROLE_ROUTER_DIALUP ? "Netzwerkrouter (LAN und bei Bedarf wählendes Routing)"
	     : r == ROLE_MANUAL ? "Manuell konfigurierter Server"
	     : r == ROLE_VPN ? "VPN-Server"
	     : r == ROLE_INTERNET ? "Internetverbindungsserver"
	                        : "Nicht konfiguriert";
}

// Schaltet die IP-Weiterleitung sofort und dauerhaft.
static bool applyForwarding(bool on, FXString& errorMsg) {
	std::string sysctl = "# Von ice2k \"Routing und RAS\" verwaltet.\n"
	                     "net.ipv4.ip_forward = " + std::string(on ? "1" : "0") + "\n";
	if (!writeFileAsRoot(RRAS_SYSCTL, sysctl, errorMsg)) return false;
	std::string out;
	if (runAsRootCaptured({ FXString("sysctl"), FXString("-w"),
	                        FXString((std::string("net.ipv4.ip_forward=") + (on ? "1" : "0")).c_str()) }, out) != 0) {
		errorMsg = FXString("Die IP-Weiterleitung konnte nicht umgeschaltet werden:\n") + svcprobe::trimmed(out).c_str();
		return false;
	}
	return true;
}

static bool writeState(const RrasState& st, FXString& errorMsg) {
	std::string conf = "# Von ice2k \"Routing und RAS\" verwaltet.\n"
	                   "role = " + std::string(roleKeyword(st.role)) + "\n";
	if (st.role == ROLE_VPN)
		conf += "vpn = " + st.vpnBackend + "\nvpn-name = " + st.vpnName + "\nvpn-port = " + st.vpnPort +
		        "\nvpn-subnet = " + st.vpnSubnet + "\nvpn-server-ip = " + st.vpnServerIp + "\n"
		        "client-endpoint = " + st.clientNet.endpoint + "\nclient-nets = " + vpnclient::joined(st.clientNet.lans) +
		        "\nclient-dns = " + vpnclient::joined(st.clientNet.dns) + "\nclient-domain = " + st.clientNet.domain + "\n";
	return writeFileAsRoot(RRAS_CONF, conf, errorMsg);
}

// Anzeigename des Systems, wie ihn das Original als "Servertyp" zeigt.
static FXString serverType() {
	for (auto& line : splitLines(readFileUnprivileged("/etc/os-release"))) {
		if (line.rfind("PRETTY_NAME=", 0) != 0) continue;
		std::string v = line.substr(12);
		if (v.size() >= 2 && v.front() == '"' && v.back() == '"') v = v.substr(1, v.size() - 2);
		return v.c_str();
	}
	return "Linux";
}

static FXString hostName() {
	char buf[256] = { 0 };
	if (snprintf(buf, sizeof(buf), "%s", remote::hostname().c_str()) <= 0) return "localhost";
	FXString h = buf;
	int dot = h.find('.');
	if (dot > 0) h = h.left(dot);
	h.upper();
	return h;
}

// ---------------------------------------------------------------------
// Netzwerkschnittstellen und Routen des Systems ("ip" aus iproute2).
// ---------------------------------------------------------------------
struct IfaceInfo {
	std::string name;
	std::string type;      // "Loopback" oder "Dediziert" (ipsnap.dll)
	bool up = false;       // Verwaltungsstatus (IFF_UP)
	bool running = false;  // Verbindung besteht (LOWER_UP)
	std::string address;   // erste IPv4-Adresse mit Praefix
};

static std::vector<IfaceInfo> listInterfaces() {
	std::vector<IfaceInfo> out;
	std::string raw;
	if (runAsRootCaptured({ FXString("ip"), FXString("-o"), FXString("link"), FXString("show") }, raw) != 0) return out;
	for (auto& line : splitLines(raw)) {
		size_t colon = line.find(": ");
		if (colon == std::string::npos) continue;
		size_t second = line.find(':', colon + 2);
		if (second == std::string::npos) continue;
		IfaceInfo i;
		i.name = line.substr(colon + 2, second - colon - 2);
		size_t at = i.name.find('@');
		if (at != std::string::npos) i.name = i.name.substr(0, at);
		i.up = line.find("UP") != std::string::npos;
		i.running = line.find("LOWER_UP") != std::string::npos;
		i.type = i.name == "lo" ? "Loopback" : "Dediziert";   // ipsnap.dll 4004/4006
		out.push_back(i);
	}
	raw.clear();
	runAsRootCaptured({ FXString("ip"), FXString("-o"), FXString("-4"), FXString("addr"), FXString("show") }, raw);
	for (auto& line : splitLines(raw)) {
		std::istringstream iss(line);
		std::string idx, name, fam, addr;
		iss >> idx >> name >> fam >> addr;
		for (auto& i : out) if (i.name == name && i.address.empty()) i.address = addr;
	}
	return out;
}

struct RouteInfo {
	std::string dest;      // "192.168.5.0"
	std::string mask;      // "255.255.255.0"
	std::string gateway;   // leer = direkt verbunden
	std::string iface;
	int metric = 0;
};

// "24" -> "255.255.255.0"
static std::string prefixToMask(int bits) {
	unsigned long m = bits >= 32 ? 0xFFFFFFFFul : (bits <= 0 ? 0ul : (0xFFFFFFFFul << (32 - bits)));
	char buf[20];
	snprintf(buf, sizeof(buf), "%lu.%lu.%lu.%lu", (m >> 24) & 0xFF, (m >> 16) & 0xFF, (m >> 8) & 0xFF, m & 0xFF);
	return buf;
}

static int maskToPrefix(const std::string& mask) {
	unsigned a = 0, b = 0, c = 0, d = 0;
	if (sscanf(mask.c_str(), "%u.%u.%u.%u", &a, &b, &c, &d) != 4) return -1;
	unsigned long m = (a << 24) | (b << 16) | (c << 8) | d;
	int bits = 0;
	while (bits < 32 && (m & (0x80000000ul >> bits))) bits++;
	// Nach den gesetzten Bits darf nichts mehr kommen.
	unsigned long expect = bits == 0 ? 0ul : (0xFFFFFFFFul << (32 - bits)) & 0xFFFFFFFFul;
	return m == expect ? bits : -1;
}

static std::vector<RouteInfo> listRoutes() {
	std::vector<RouteInfo> out;
	std::string raw;
	if (runAsRootCaptured({ FXString("ip"), FXString("-4"), FXString("route"), FXString("show") }, raw) != 0) return out;
	for (auto& line : splitLines(raw)) {
		std::istringstream iss(line);
		std::string tok;
		RouteInfo r;
		if (!(iss >> tok)) continue;
		if (tok == "default") { r.dest = "0.0.0.0"; r.mask = "0.0.0.0"; }
		else {
			size_t slash = tok.find('/');
			r.dest = slash == std::string::npos ? tok : tok.substr(0, slash);
			r.mask = slash == std::string::npos ? "255.255.255.255" : prefixToMask(atoi(tok.c_str() + slash + 1));
		}
		while (iss >> tok) {
			if (tok == "via") iss >> r.gateway;
			else if (tok == "dev") iss >> r.iface;
			else if (tok == "metric") { std::string m; iss >> m; r.metric = atoi(m.c_str()); }
		}
		out.push_back(r);
	}
	return out;
}

// Statische Routen dieser Konsole: zusaetzlich zu "ip route add" in einer
// Datei gemerkt, damit sie beim Aktivieren wieder gesetzt werden koennen
// -- der Kernel vergisst sie beim Neustart.
static const char* RRAS_ROUTES = "/etc/ice2k/rras-routes";

static std::vector<std::string> storedRouteLines() {
	std::vector<std::string> out;
	for (auto& l : splitLines(readFileUnprivileged(RRAS_ROUTES)))
		if (!svcprobe::trimmed(l).empty() && l[0] != '#') out.push_back(svcprobe::trimmed(l));
	return out;
}

static bool storeRouteLines(const std::vector<std::string>& lines, FXString& errorMsg) {
	std::string content = "# Statische Routen, von ice2k \"Routing und RAS\" verwaltet.\n";
	for (auto& l : lines) content += l + "\n";
	return writeFileAsRoot(RRAS_ROUTES, content, errorMsg);
}

// ---------------------------------------------------------------------
// Dialog "Routing und RAS konfigurieren und aktivieren" -- im Original
// ein Assistent; hier eine Seite mit denselben Serverrollen.
// ---------------------------------------------------------------------
class ConfigureDialog : public FXDialogBox {
	FXDECLARE(ConfigureDialog)
private:
	FXint choice = 3;   // Vorauswahl: Netzwerkrouter
	FXDataTarget choiceTarget;
	FXLabel* description = nullptr;
protected:
	ConfigureDialog() {}
public:
	enum { ID_CHOICE = FXDialogBox::ID_LAST, ID_OK };
	// Reihenfolge wie im Assistenten von Windows 2000.
	enum { C_INTERNET = 0, C_RAS = 1, C_VPN = 2, C_ROUTER = 3, C_MANUAL = 4 };

	ConfigureDialog(FXWindow* owner)
		: FXDialogBox(owner, "Setup-Assistent für den Routing- und RAS-Server", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,600,0),
		  choiceTarget(choice, this, ID_CHOICE) {
		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 12,12,12,12, 0,6);
		new FXLabel(main, "Allgemeine Konfigurationen", NULL, JUSTIFY_LEFT);
		new FXLabel(main, "Sie können den Server mit einer der folgenden Konfigurationen einrichten.", NULL, JUSTIFY_LEFT);
		new FXHorizontalSeparator(main, SEPARATOR_GROOVE | LAYOUT_FILL_X);
		// Optionen und Beschreibungen wortgleich aus mprsnap.dll (Dialog 12611).
		FXVerticalFrame* radios = new FXVerticalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 12,0,4,4, 0,2);
		auto option = [&](const char* label, int value, const char* text) {
			new FXRadioButton(radios, label, &choiceTarget, FXDataTarget::ID_OPTION + value);
			FXLabel* l = new FXLabel(radios, text, NULL, JUSTIFY_LEFT | LAYOUT_FILL_X);
			l->setLayoutHints(l->getLayoutHints());
			new FXFrame(radios, LAYOUT_FIX_HEIGHT, 0,0,0,4, 0,0,0,0);
			(void)l;
		};
		option("&Internetverbindungsserver", C_INTERNET, "        Ermöglicht, dass alle Computer dieses Netzwerks eine Internetverbindung haben.");
		option("&RAS-Server", C_RAS, "        Ermöglicht Remotecomputern das Einwählen in dieses Netzwerk.");
		option("&VPN-Server", C_VPN, "        Ermöglicht Remotecomputern eine Verbindung mit diesem Netzwerk durch das Internet.");
		option("&Netzwerkrouter", C_ROUTER, "        Ermöglicht diesem Netzwerk die Kommunikation mit anderen Netzwerken.");
		option("&Manuell konfigurierter Server", C_MANUAL, "        Startet den Server mit Standardeinstellungen.");
		new FXHorizontalSeparator(main, SEPARATOR_GROOVE | LAYOUT_FILL_X);
		// Zusatzzeile: was diese Konsole daraus tatsächlich macht.
		description = new FXLabel(main, "", NULL, JUSTIFY_LEFT | LAYOUT_FILL_X);

		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,8,0, 6,0);
		new FXFrame(btnf, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
		new FXButton(btnf, "&Fertig stellen", NULL, this, ID_OK, BUTTON_NORMAL | BUTTON_DEFAULT | BUTTON_INITIAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 12,12,3,3);
		new FXButton(btnf, "Abbrechen", NULL, this, FXDialogBox::ID_CANCEL, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH, 0,0,88,0, 4,4,3,3);
		onChoice(NULL, 0, NULL);
	}

	long onChoice(FXObject*, FXSelector, void*) {
		switch (choice) {
			case C_INTERNET: description->setText("Verbindet dieses Netzwerk über eine gemeinsame Verbindung mit dem Internet.\n"
			                                      "Richtet die Adressübersetzung (NAT) ein."); break;
			case C_RAS: description->setText("Nimmt Einwählverbindungen entgegen.\n"
			                                 "Noch nicht umgesetzt."); break;
			case C_VPN: description->setText("Nimmt VPN-Verbindungen aus dem Internet entgegen.\n"
			                                 "Zur Auswahl stehen WireGuard, OpenVPN und strongSwan."); break;
			case C_ROUTER: description->setText("Leitet Pakete zwischen den Netzwerken dieses Servers weiter.\n"
			                                    "Schaltet die IP-Weiterleitung des Kernels ein."); break;
			default: description->setText("Aktiviert Routing und RAS, ohne weitere Einstellungen vorzunehmen.\n"
			                              "Schaltet die IP-Weiterleitung des Kernels ein."); break;
		}
		return 1;
	}
	long onOk(FXObject*, FXSelector, void*) {
		if (choice == C_RAS) {
			ice2kui::information(this, MBOX_OK, "Routing und RAS",
				"Diese Serverrolle ist noch nicht umgesetzt.\n\n"
				"Für Verbindungen aus dem Internet gibt es den \"VPN-Server\".");
			return 1;
		}
		return handle(this, FXSEL(SEL_COMMAND, ID_ACCEPT), NULL);
	}
	ServerRole role() const { return choice == C_ROUTER ? ROLE_ROUTER_LAN : choice == C_VPN ? ROLE_VPN : choice == C_INTERNET ? ROLE_INTERNET : ROLE_MANUAL; }
	virtual ~ConfigureDialog() {}
};
FXDEFMAP(ConfigureDialog) ConfigureDialogMap[] = {
	FXMAPFUNC(SEL_COMMAND, ConfigureDialog::ID_CHOICE, ConfigureDialog::onChoice),
	FXMAPFUNC(SEL_COMMAND, ConfigureDialog::ID_OK, ConfigureDialog::onOk),
};
FXIMPLEMENT(ConfigureDialog, FXDialogBox, ConfigureDialogMap, ARRAYNUMBER(ConfigureDialogMap))

// ---------------------------------------------------------------------
// Eigenschaften des Servers -- Reiter "Allgemein" wie im Original.
// ---------------------------------------------------------------------
class ServerPropertiesDialog : public FXDialogBox {
	FXDECLARE(ServerPropertiesDialog)
private:
	FXCheckButton* routerCheck = nullptr;
	FXint routing = 0;   // 0 = nur lokales Netzwerk, 1 = LAN- und Einwählrouting
	FXDataTarget routingTarget;
	std::vector<FXWindow*> routerControls;
protected:
	ServerPropertiesDialog() {}
public:
	enum { ID_ROUTER = FXDialogBox::ID_LAST };
	ServerPropertiesDialog(FXWindow* owner, const FXString& serverName, const RrasState& st)
		: FXDialogBox(owner, "Eigenschaften von " + serverName, DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,420,0),
		  routing(st.role == ROLE_ROUTER_DIALUP ? 1 : 0), routingTarget(routing) {
		FXVerticalFrame* outer = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 6,6,6,6, 0,6);
		FXTabBook* tabs = new FXTabBook(outer, NULL, 0, TABBOOK_NORMAL | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		new FXTabItem(tabs, "Allgemein", NULL);
		FXVerticalFrame* page = new FXVerticalFrame(tabs, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 12,12,12,12, 0,6);
		// Aufbau wie mprsnap.dll, Dialog 12517.
		FXHorizontalFrame* head = new FXHorizontalFrame(page, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,4, 12,0);
		new FXLabel(head, "", sharedRootIcon(), LAYOUT_CENTER_Y);
		new FXLabel(head, "Routing und RAS", NULL, JUSTIFY_LEFT | LAYOUT_CENTER_Y);
		new FXHorizontalSeparator(page, SEPARATOR_GROOVE | LAYOUT_FILL_X);
		new FXLabel(page, "Diesen Computer aktivieren als:", NULL, JUSTIFY_LEFT);
		routerCheck = new FXCheckButton(page, "&Router", this, ID_ROUTER);
		routerCheck->setCheck(st.role != ROLE_NONE);
		FXVerticalFrame* sub = new FXVerticalFrame(page, LAYOUT_FILL_X, 0,0,0,0, 20,0,0,0, 0,4);
		routerControls.push_back(new FXRadioButton(sub, "&Nur LAN-Routing", &routingTarget, FXDataTarget::ID_OPTION + 0));
		routerControls.push_back(new FXRadioButton(sub, "&LAN und bei Bedarf wählendes Routing", &routingTarget, FXDataTarget::ID_OPTION + 1));
		(new FXCheckButton(page, "R&AS-Server"))->disable();
		new FXLabel(page, "Einwählverbindungen sind nicht umgesetzt. VPN richtet der Assistent ein.", NULL, JUSTIFY_LEFT);

		FXHorizontalFrame* btnf = new FXHorizontalFrame(outer, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 6,0);
		new FXFrame(btnf, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
		new FXButton(btnf, "OK", NULL, this, FXDialogBox::ID_ACCEPT, BUTTON_NORMAL | BUTTON_DEFAULT | BUTTON_INITIAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH, 0,0,88,0, 4,4,3,3);
		new FXButton(btnf, "Abbrechen", NULL, this, FXDialogBox::ID_CANCEL, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH, 0,0,88,0, 4,4,3,3);
		updateEnabled();
	}
	void updateEnabled() {
		for (auto* w : routerControls) { if (routerCheck->getCheck()) w->enable(); else w->disable(); }
	}
	long onRouter(FXObject*, FXSelector, void*) { updateEnabled(); return 1; }
	ServerRole role() const {
		if (!routerCheck->getCheck()) return ROLE_NONE;
		return routing ? ROLE_ROUTER_DIALUP : ROLE_ROUTER_LAN;
	}
	virtual ~ServerPropertiesDialog() {}
};
FXDEFMAP(ServerPropertiesDialog) ServerPropertiesDialogMap[] = {
	FXMAPFUNC(SEL_COMMAND, ServerPropertiesDialog::ID_ROUTER, ServerPropertiesDialog::onRouter),
};
FXIMPLEMENT(ServerPropertiesDialog, FXDialogBox, ServerPropertiesDialogMap, ARRAYNUMBER(ServerPropertiesDialogMap))

// ---------------------------------------------------------------------
// systemd-Unit: Routen und Paketfilter ueberleben einen Neustart nur,
// wenn sie beim Hochfahren wieder gesetzt werden. Die Konsole legt dazu
// ein kleines Skript und eine oneshot-Unit an und schaltet sie mit
// "Konfigurieren und aktivieren" ein bzw. mit "Deaktivieren" aus.
// ---------------------------------------------------------------------
static const char* RRAS_APPLY_SCRIPT = "/usr/local/sbin/ice2k-rras-apply";
static const char* RRAS_UNIT = "/etc/systemd/system/ice2k-rras.service";

static bool installRrasUnit(FXString& errorMsg) {
	std::string script =
		"#!/bin/sh\n"
		"# Von ice2k \"Routing und RAS\" erzeugt -- setzt beim Systemstart die\n"
		"# IP-Weiterleitung, statische Routen, Paketfilter und Adressübersetzung.\n"
		"set -e\n"
		"conf=/etc/ice2k/rras.conf\n"
		"[ -f \"$conf\" ] || exit 0\n"
		"role=$(sed -n 's/^role *= *//p' \"$conf\")\n"
		"[ \"$role\" = \"none\" ] && exit 0\n"
		"sysctl -q -w net.ipv4.ip_forward=1\n"
		"if [ -f /etc/ice2k/rras-routes ]; then\n"
		"  while read -r line; do\n"
		"    case \"$line\" in ''|\\#*) continue;; esac\n"
		"    ip route replace $line || true\n"
		"  done < /etc/ice2k/rras-routes\n"
		"fi\n"
		"[ -f /etc/ice2k/rras-filter.nft ] && nft -f /etc/ice2k/rras-filter.nft\n"
		"[ -f /etc/ice2k/rras-nat.nft ] && nft -f /etc/ice2k/rras-nat.nft\n"
		"exit 0\n";
	if (!writeFileAsRoot(RRAS_APPLY_SCRIPT, script, errorMsg)) return false;
	runAsRoot({ FXString("chmod"), FXString("755"), FXString(RRAS_APPLY_SCRIPT) });

	std::string unit =
		"# Von ice2k \"Routing und RAS\" erzeugt.\n"
		"[Unit]\n"
		"Description=ice2k Routing und RAS (Weiterleitung, statische Routen, Paketfilter)\n"
		"After=network-online.target\n"
		"Wants=network-online.target\n\n"
		"[Service]\n"
		"Type=oneshot\n"
		"RemainAfterExit=yes\n"
		"ExecStart=" + std::string(RRAS_APPLY_SCRIPT) + "\n\n"
		"[Install]\n"
		"WantedBy=multi-user.target\n";
	if (!writeFileAsRoot(RRAS_UNIT, unit, errorMsg)) return false;
	std::string out;
	runAsRootCaptured({ FXString("systemctl"), FXString("daemon-reload") }, out);
	return true;
}

// note bleibt leer, wenn alles geklappt hat.
static void enableRrasUnit(bool on, std::string& note) {
	std::string out;
	int rc = runAsRootCaptured({ FXString("systemctl"), FXString(on ? "enable" : "disable"), FXString("ice2k-rras.service") }, out);
	if (rc != 0)
		note = std::string(on ? "Die Unit ice2k-rras.service konnte nicht aktiviert werden:\n"
		                      : "Die Unit ice2k-rras.service konnte nicht deaktiviert werden:\n") + svcprobe::trimmed(out);
}

// ---------------------------------------------------------------------
// VPN-Server. Windows 2000 kennt hier PPTP und L2TP/IPSec; unter Linux
// treten WireGuard, OpenVPN und strongSwan an deren Stelle. Der Dialog
// hält sich an den Aufbau des Assistenten, die Felder sind die des
// jeweiligen Dienstes.
// ---------------------------------------------------------------------
enum VpnBackend { VPN_NONE = 0, VPN_WIREGUARD, VPN_OPENVPN, VPN_STRONGSWAN };

static const char* vpnKeyword(VpnBackend b) {
	return b == VPN_WIREGUARD ? "wireguard" : b == VPN_OPENVPN ? "openvpn" : b == VPN_STRONGSWAN ? "strongswan" : "none";
}
static FXString vpnLabel(VpnBackend b) {
	return b == VPN_WIREGUARD ? "WireGuard" : b == VPN_OPENVPN ? "OpenVPN" : b == VPN_STRONGSWAN ? "strongSwan (IPSec)" : "";
}
static const char* vpnUnit(VpnBackend b, const std::string& name) {
	static std::string unit;
	unit = b == VPN_WIREGUARD ? "wg-quick@" + name : b == VPN_OPENVPN ? "openvpn-server@" + name : "strongswan";
	return unit.c_str();
}

// Pakete je VPN-Art (Debian). strongSwan: swanctl + charon-systemd, das
// liefert die Unit "strongswan".
static std::vector<std::string> vpnPackages(VpnBackend b) {
	if (b == VPN_WIREGUARD) return { "wireguard-tools" };
	if (b == VPN_OPENVPN) return { "openvpn" };
	if (b == VPN_STRONGSWAN) return { "strongswan-swanctl", "charon-systemd" };
	return {};
}
static VpnBackend vpnFromKeyword(const std::string& k) {
	return k == "wireguard" ? VPN_WIREGUARD : k == "openvpn" ? VPN_OPENVPN : k == "strongswan" ? VPN_STRONGSWAN : VPN_NONE;
}

struct VpnConfig {
	VpnBackend backend = VPN_NONE;
	std::string name = "vpn0";      // wg-Schnittstelle bzw. Instanzname
	std::string port = "51820";
	std::string subnet = "10.8.0.0/24";
	std::string serverIp = "10.8.0.1";
};

// Dialog "VPN-Server einrichten".
class VpnSetupDialog : public FXDialogBox {
	FXDECLARE(VpnSetupDialog)
private:
	FXint backend = 0;   // 0 WireGuard, 1 OpenVPN, 2 strongSwan
	FXDataTarget backendTarget;
	FXTextField *nameField = nullptr, *portField = nullptr, *subnetField = nullptr, *serverIpField = nullptr;
	FXLabel* hint = nullptr;
	FXCheckButton* pkiCheck = nullptr;
protected:
	VpnSetupDialog() {}
public:
	enum { ID_BACKEND = FXDialogBox::ID_LAST, ID_OK };
	VpnSetupDialog(FXWindow* owner)
		: FXDialogBox(owner, "VPN-Server einrichten", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,560,0),
		  backendTarget(backend, this, ID_BACKEND) {
		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 12,12,12,12, 0,6);
		new FXLabel(main, "VPN-Dienst", NULL, JUSTIFY_LEFT);
		new FXLabel(main, "Windows 2000 verwendet hier PPTP und L2TP/IPSec. Wählen Sie den Dienst,\n"
		                  "der diese Aufgabe auf diesem Server übernimmt.", NULL, JUSTIFY_LEFT);
		new FXHorizontalSeparator(main, SEPARATOR_GROOVE | LAYOUT_FILL_X);
		FXVerticalFrame* radios = new FXVerticalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 12,0,4,4, 0,2);
		auto opt = [&](const char* label, int v, const char* text) {
			new FXRadioButton(radios, label, &backendTarget, FXDataTarget::ID_OPTION + v);
			new FXLabel(radios, text, NULL, JUSTIFY_LEFT | LAYOUT_FILL_X);
			new FXFrame(radios, LAYOUT_FIX_HEIGHT, 0,0,0,4, 0,0,0,0);
		};
		opt("&WireGuard", 0, "        Schlanker VPN-Dienst mit Schlüsselpaaren; wird vollständig eingerichtet.");
		opt("&OpenVPN", 1, "        Wird vollständig eingerichtet; fehlende Zertifikate (eigene CA und\n        Serverzertifikat) werden angelegt.");
		opt("&strongSwan (IPSec)", 2, "        IKEv2; wird vollständig eingerichtet, fehlende Zertifikate und Schlüssel\n        werden angelegt.");
		new FXHorizontalSeparator(main, SEPARATOR_GROOVE | LAYOUT_FILL_X);
		auto row = [&](const char* label, const char* value) {
			FXHorizontalFrame* r = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
			new FXLabel(r, label, NULL, LAYOUT_CENTER_Y | LAYOUT_FIX_WIDTH | JUSTIFY_LEFT, 0,0,150,0);
			FXTextField* tf = new FXTextField(r, 20, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
			tf->setText(value);
			return tf;
		};
		nameField = row("&Name:", "vpn0");
		portField = row("&Port:", "51820");
		subnetField = row("&VPN-Netzwerk:", "10.8.0.0/24");
		serverIpField = row("&Adresse des Servers:", "10.8.0.1");
		pkiCheck = new FXCheckButton(main, "Fehlende &Zertifikate und Schlüssel anlegen (eigene Zertifizierungsstelle)");
		pkiCheck->setCheck(TRUE);
		hint = new FXLabel(main, "", NULL, JUSTIFY_LEFT | LAYOUT_FILL_X);
		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,8,0, 6,0);
		new FXFrame(btnf, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
		new FXButton(btnf, "&Fertig stellen", NULL, this, ID_OK, BUTTON_NORMAL | BUTTON_DEFAULT | BUTTON_INITIAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 12,12,3,3);
		new FXButton(btnf, "Abbrechen", NULL, this, FXDialogBox::ID_CANCEL, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH, 0,0,88,0, 4,4,3,3);
		onBackend(NULL, 0, NULL);
	}
	long onBackend(FXObject*, FXSelector, void*) {
		// WireGuard bringt seine Schlüssel selbst mit; die Option gilt für die
		// beiden zertifikatsbasierten Dienste.
		if (pkiCheck) { if (backend == 0) pkiCheck->disable(); else pkiCheck->enable(); }
		if (backend == 0) { portField->setText("51820"); hint->setText("Schreibt /etc/wireguard/<Name>.conf mit einem neuen Schlüsselpaar und startet wg-quick@<Name>."); }
		else if (backend == 1) { portField->setText("1194"); hint->setText("Schreibt /etc/openvpn/server/<Name>.conf, legt fehlende Zertifikate unter /etc/openvpn/server/pki an und startet den Dienst."); }
		else { portField->setText("500"); hint->setText("Schreibt /etc/swanctl/conf.d/<Name>.conf (IKEv2), legt fehlende Zertifikate unter /etc/swanctl an und startet strongswan."); }
		return 1;
	}
	long onOk(FXObject*, FXSelector, void*) {
		std::string n = svcprobe::trimmed(nameField->getText().text());
		if (n.empty() || n.find('/') != std::string::npos || n.find(' ') != std::string::npos) {
			ice2kui::error(this, MBOX_OK, "VPN-Server", "Geben Sie einen gültigen Namen ohne Leer- und Sonderzeichen an.");
			return 1;
		}
		unsigned a,b,c,d,bits;
		if (sscanf(svcprobe::trimmed(subnetField->getText().text()).c_str(), "%u.%u.%u.%u/%u", &a,&b,&c,&d,&bits) != 5) {
			ice2kui::error(this, MBOX_OK, "VPN-Server", "Geben Sie das VPN-Netzwerk in der Form 10.8.0.0/24 an.");
			return 1;
		}
		if (sscanf(svcprobe::trimmed(serverIpField->getText().text()).c_str(), "%u.%u.%u.%u", &a,&b,&c,&d) != 4) {
			ice2kui::error(this, MBOX_OK, "VPN-Server", "Geben Sie eine gültige Adresse für den Server an.");
			return 1;
		}
		return handle(this, FXSEL(SEL_COMMAND, ID_ACCEPT), NULL);
	}
	bool createPki() const { return backend != 0 && pkiCheck->getCheck(); }
	VpnConfig config() const {
		VpnConfig c;
		c.backend = backend == 0 ? VPN_WIREGUARD : backend == 1 ? VPN_OPENVPN : VPN_STRONGSWAN;
		c.name = svcprobe::trimmed(nameField->getText().text());
		c.port = svcprobe::trimmed(portField->getText().text());
		c.subnet = svcprobe::trimmed(subnetField->getText().text());
		c.serverIp = svcprobe::trimmed(serverIpField->getText().text());
		return c;
	}
	virtual ~VpnSetupDialog() {}
};
FXDEFMAP(VpnSetupDialog) VpnSetupDialogMap[] = {
	FXMAPFUNC(SEL_COMMAND, VpnSetupDialog::ID_BACKEND, VpnSetupDialog::onBackend),
	FXMAPFUNC(SEL_COMMAND, VpnSetupDialog::ID_OK, VpnSetupDialog::onOk),
};
FXIMPLEMENT(VpnSetupDialog, FXDialogBox, VpnSetupDialogMap, ARRAYNUMBER(VpnSetupDialogMap))

// Richtet den gewaehlten Dienst ein. Bei WireGuard komplett (Schluessel,
// Konfiguration, Dienst), bei OpenVPN und strongSwan wird die
// Serverkonfiguration geschrieben -- Zertifikate und Schluessel legt
// diese Konsole bewusst nicht an.
static bool createOpenvpnPki(FXString& errorMsg);
static bool createStrongswanPki(FXString& errorMsg);
static bool rootShell(const std::string& cmd, std::string& out);

// withPki: fehlende Zertifikate und Schluessel werden angelegt.
static bool setupVpn(const VpnConfig& c, bool withPki, std::string& note, FXString& errorMsg) {
	note.clear();
	if (c.backend == VPN_WIREGUARD) {
		std::string key, pub;
		if (runAsRootCaptured({ FXString("bash"), FXString("-c"), FXString("wg genkey") }, key) != 0 || svcprobe::trimmed(key).empty()) {
			errorMsg = "wg wurde nicht gefunden. Installieren Sie das Paket wireguard-tools.";
			return false;
		}
		key = svcprobe::trimmed(key);
		runAsRootCaptured({ FXString("bash"), FXString("-c"), FXString(("echo '" + key + "' | wg pubkey").c_str()) }, pub);
		std::string conf = "# Von ice2k \"Routing und RAS\" erzeugt.\n[Interface]\n"
		                   "Address = " + c.serverIp + "/" + c.subnet.substr(c.subnet.find('/') + 1) + "\n"
		                   "ListenPort = " + c.port + "\n"
		                   "PrivateKey = " + key + "\n\n"
		                   "# Für jeden Client hier einen Abschnitt anfügen:\n"
		                   "# [Peer]\n# PublicKey = <öffentlicher Schlüssel des Clients>\n# AllowedIPs = 10.8.0.2/32\n";
		if (!writeFileAsRoot("/etc/wireguard/" + c.name + ".conf", conf, errorMsg)) return false;
		runAsRoot({ FXString("chmod"), FXString("600"), FXString(("/etc/wireguard/" + c.name + ".conf").c_str()) });
		std::string out;
		if (runAsRootCaptured({ FXString("systemctl"), FXString("enable"), FXString("--now"), FXString(vpnUnit(c.backend, c.name)) }, out) != 0)
			note = "Die Konfiguration wurde geschrieben, der Dienst konnte aber nicht gestartet werden:\n\n" + svcprobe::trimmed(out);
		note += (note.empty() ? "" : "\n\n") + std::string("Öffentlicher Schlüssel des Servers:\n") + svcprobe::trimmed(pub);
		return true;
	}
	if (c.backend == VPN_OPENVPN) {
		if (withPki && !createOpenvpnPki(errorMsg)) return false;
		std::string conf = "# Von ice2k \"Routing und RAS\" erzeugt.\n"
		                   "port " + c.port + "\nproto udp\ndev tun\n"
		                   // Ohne Diffie-Hellman-Datei: OpenVPN 2.4+ handelt ECDHE aus.
		                   "ca ca.crt\ncert server.crt\nkey server.key\ndh none\n"
		                   "server " + c.subnet.substr(0, c.subnet.find('/')) + " " + prefixToMask(atoi(c.subnet.c_str() + c.subnet.find('/') + 1)) + "\n"
		                   "topology subnet\nkeepalive 10 120\npersist-key\npersist-tun\nuser nobody\ngroup nogroup\nverb 3\n";
		if (!writeFileAsRoot("/etc/openvpn/server/" + c.name + ".conf", conf, errorMsg)) return false;
		bool haveCerts = runAsRoot({ FXString("test"), FXString("-f"), FXString("/etc/openvpn/server/server.crt") }) == 0;
		if (!haveCerts) {
			note = "Die Konfiguration wurde nach /etc/openvpn/server/" + c.name + ".conf geschrieben.\n\n"
			       "Es fehlen noch die Zertifikate (ca.crt, server.crt, server.key) in /etc/openvpn/server.\n"
			       "Legen Sie sie an oder wiederholen Sie die Einrichtung mit der Option\n"
			       "\"Eine eigene Zertifizierungsstelle anlegen\".";
			return true;
		}
		note = "Zertifizierungsstelle und Serverzertifikat liegen unter /etc/openvpn/server/pki.";
		std::string out;
		if (runAsRootCaptured({ FXString("systemctl"), FXString("enable"), FXString("--now"), FXString(vpnUnit(c.backend, c.name)) }, out) != 0)
			note = "Die Konfiguration wurde geschrieben, der Dienst konnte aber nicht gestartet werden:\n\n" + svcprobe::trimmed(out);
		return true;
	}
	// strongSwan
	if (withPki && !createStrongswanPki(errorMsg)) return false;
	std::string conf = "# Von ice2k \"Routing und RAS\" erzeugt.\nconnections {\n"
	                   "    " + c.name + " {\n"
	                   "        version = 2\n        pools = " + c.name + "_pool\n"
	                   "        local {\n            auth = pubkey\n            certs = server.crt\n        }\n"
	                   "        remote {\n            auth = eap-mschapv2\n            eap_id = %any\n        }\n"
	                   "        children {\n            " + c.name + " {\n"
	                   "                local_ts = 0.0.0.0/0\n                esp_proposals = aes256gcm16-x25519\n            }\n        }\n    }\n}\n\n"
	                   "pools {\n    " + c.name + "_pool {\n        addrs = " + c.subnet + "\n    }\n}\n";
	if (!writeFileAsRoot("/etc/swanctl/conf.d/" + c.name + ".conf", conf, errorMsg)) return false;
	std::string out;
	runAsRootCaptured({ FXString("systemctl"), FXString("enable"), FXString("--now"), FXString("strongswan") }, out);
	std::string loadOut;
	rootShell("swanctl --load-all 2>&1", loadOut);
	note = "Die Verbindung wurde nach /etc/swanctl/conf.d/" + c.name + ".conf geschrieben.\n";
	if (withPki)
		note += "Zertifizierungsstelle und Serverzertifikat liegen unter /etc/swanctl/x509ca bzw.\n"
		        "/etc/swanctl/x509; das CA-Zertifikat gehört auf die Clients.\n";
	note += "\nBenutzer legen Sie unter \"RAS-Clients\" an.";
	return true;
}

// Zustand der VPN-Anschluesse fuer den Knoten "Ports".
struct VpnPort {
	std::string name;     // "vpn0"
	std::string device;   // "WireGuard" ...
	std::string status;   // "Aktiv", "Beendet", "Nicht eingerichtet"
};

static std::vector<VpnPort> listVpnPorts(const VpnConfig& c) {
	std::vector<VpnPort> out;
	if (c.backend == VPN_NONE) return out;
	VpnPort p;
	p.name = c.name;
	p.device = vpnLabel(c.backend).text();
	std::string state;
	runAsRootCaptured({ FXString("systemctl"), FXString("is-active"), FXString(vpnUnit(c.backend, c.name)) }, state);
	state = svcprobe::trimmed(state);
	p.status = state == "active" ? "Aktiv" : state.empty() ? "Unbekannt" : ("Beendet (" + state + ")");
	out.push_back(p);
	if (c.backend == VPN_WIREGUARD) {
		// Jeder Peer ist ein "Anschluss".
		std::string raw;
		if (runAsRootCaptured({ FXString("wg"), FXString("show"), FXString(c.name.c_str()), FXString("peers") }, raw) == 0) {
			int n = 1;
			for (auto& line : splitLines(raw)) {
				if (svcprobe::trimmed(line).empty()) continue;
				VpnPort peer;
				peer.name = c.name + "-" + std::to_string(n++);
				peer.device = "WireGuard-Peer";
				peer.status = svcprobe::trimmed(line).substr(0, 20) + "...";
				out.push_back(peer);
			}
		}
	}
	return out;
}

// ---------------------------------------------------------------------
// OpenVPN: eigene kleine Zertifizierungsstelle. Windows 2000 hat dafuer
// die Zertifikatdienste; hier genuegt openssl. Alles liegt unter
// /etc/openvpn/server/pki, die Serverdateien zusaetzlich dort, wo die
// Konfiguration sie erwartet.
// ---------------------------------------------------------------------
static const char* OVPN_DIR = "/etc/openvpn/server";
static const char* OVPN_PKI = "/etc/openvpn/server/pki";

static bool opensslAvailable() {
	std::string out;
	return runAsRootCaptured({ FXString("bash"), FXString("-c"), FXString("command -v openssl") }, out) == 0;
}

// Fuehrt ein Shell-Kommando als root aus und liefert Ausgabe/Erfolg.
static bool rootShell(const std::string& cmd, std::string& out) {
	return runAsRootCaptured({ FXString("bash"), FXString("-c"), FXString(cmd.c_str()) }, out) == 0;
}

static bool createOpenvpnPki(FXString& errorMsg) {
	if (!opensslAvailable()) { errorMsg = "openssl wurde nicht gefunden."; return false; }
	std::string out;
	std::string cmd =
		"set -e\n"
		"umask 077\n"
		"mkdir -p " + std::string(OVPN_PKI) + "/private " + OVPN_PKI + "/issued\n"
		"cd " + OVPN_PKI + "\n"
		"if [ ! -f ca.crt ]; then\n"
		"  openssl req -x509 -newkey rsa:2048 -nodes -keyout private/ca.key -out ca.crt -days 3650 \\\n"
		"    -subj '/CN=ice2k Routing und RAS CA'\n"
		"fi\n"
		"if [ ! -f issued/server.crt ]; then\n"
		"  openssl req -newkey rsa:2048 -nodes -keyout private/server.key -out server.csr -subj '/CN=server'\n"
		"  openssl x509 -req -in server.csr -CA ca.crt -CAkey private/ca.key -CAcreateserial \\\n"
		"    -out issued/server.crt -days 3650 -extfile /dev/stdin <<'EXT'\n"
		"keyUsage = digitalSignature, keyEncipherment\n"
		"extendedKeyUsage = serverAuth\n"
		"EXT\n"
		"  rm -f server.csr\n"
		"fi\n"
		"cp ca.crt " + std::string(OVPN_DIR) + "/ca.crt\n"
		"cp issued/server.crt " + OVPN_DIR + "/server.crt\n"
		"cp private/server.key " + OVPN_DIR + "/server.key\n"
		"chmod 600 " + OVPN_DIR + "/server.key\n";
	if (!rootShell(cmd, out)) {
		errorMsg = FXString("Die Zertifikate konnten nicht erzeugt werden:\n") + svcprobe::trimmed(out).c_str();
		return false;
	}
	return true;
}

// strongSwan braucht ein Serverzertifikat, damit sich Clients per IKEv2
// anmelden koennen. Dieselbe kleine CA wie bei OpenVPN, nur an den
// Stellen, an denen swanctl sucht. Der Servername kommt in den
// alternativen Antragstellernamen -- ohne den lehnen viele Clients ab.
static bool createStrongswanPki(FXString& errorMsg) {
	if (!opensslAvailable()) { errorMsg = "openssl wurde nicht gefunden."; return false; }
	std::string host = hostName().text();
	std::string out;
	std::string cmd =
		"set -e\n"
		"umask 077\n"
		"mkdir -p /etc/swanctl/x509ca /etc/swanctl/x509 /etc/swanctl/private /etc/swanctl/conf.d\n"
		"cd /etc/swanctl\n"
		"if [ ! -f x509ca/ca.crt ]; then\n"
		"  openssl req -x509 -newkey rsa:2048 -nodes -keyout private/ca.key -out x509ca/ca.crt -days 3650 \\\n"
		"    -subj '/CN=ice2k Routing und RAS CA'\n"
		"fi\n"
		"if [ ! -f x509/server.crt ]; then\n"
		"  openssl req -newkey rsa:2048 -nodes -keyout private/server.key -out server.csr -subj '/CN=" + host + "'\n"
		"  openssl x509 -req -in server.csr -CA x509ca/ca.crt -CAkey private/ca.key -CAcreateserial \\\n"
		"    -out x509/server.crt -days 3650 -extfile /dev/stdin <<EXT\n"
		"keyUsage = digitalSignature, keyEncipherment\n"
		"extendedKeyUsage = serverAuth\n"
		"subjectAltName = DNS:" + host + "\n"
		"EXT\n"
		"  rm -f server.csr\n"
		"fi\n"
		"chmod 600 private/*.key\n";
	if (!rootShell(cmd, out)) {
		errorMsg = FXString("Die Zertifikate für strongSwan konnten nicht erzeugt werden:\n") + svcprobe::trimmed(out).c_str();
		return false;
	}
	return true;
}

// ---------------------------------------------------------------------
// Clients bzw. Benutzer eines VPN-Servers.
// ---------------------------------------------------------------------
struct VpnClient {
	std::string name;
	std::string detail;   // WireGuard: Adresse, OpenVPN: gueltig bis, strongSwan: Anmeldung
};

static std::vector<VpnClient> listVpnClients(const RrasState& st) {
	std::vector<VpnClient> out;
	if (st.vpnBackend == "wireguard") {
		// Die Konsole schreibt vor jedem Peer eine Kennzeile "# Client: <Name>".
		std::string raw;
		runAsRootCaptured({ FXString("cat"), FXString(("/etc/wireguard/" + st.vpnName + ".conf").c_str()) }, raw);
		VpnClient cur;
		bool inPeer = false;
		for (auto& line : splitLines(raw)) {
			std::string l = svcprobe::trimmed(line);
			if (l.rfind("# Client:", 0) == 0) { cur = VpnClient(); cur.name = svcprobe::trimmed(l.substr(9)); continue; }
			if (l == "[Peer]") { inPeer = true; continue; }
			if (l.rfind("AllowedIPs", 0) == 0 && inPeer) {
				size_t eq = l.find('=');
				cur.detail = eq == std::string::npos ? "" : svcprobe::trimmed(l.substr(eq + 1));
				if (cur.name.empty()) cur.name = cur.detail;
				out.push_back(cur);
				cur = VpnClient();
				inPeer = false;
			}
		}
	} else if (st.vpnBackend == "openvpn") {
		std::string raw;
		rootShell("ls -1 " + std::string(OVPN_PKI) + "/issued 2>/dev/null", raw);
		for (auto& line : splitLines(raw)) {
			std::string n = svcprobe::trimmed(line);
			if (n.size() < 5 || n.substr(n.size() - 4) != ".crt" || n == "server.crt") continue;
			VpnClient c;
			c.name = n.substr(0, n.size() - 4);
			std::string end;
			rootShell("openssl x509 -enddate -noout -in " + std::string(OVPN_PKI) + "/issued/" + n + " | cut -d= -f2", end);
			c.detail = "gültig bis " + svcprobe::trimmed(end);
			out.push_back(c);
		}
	} else if (st.vpnBackend == "strongswan") {
		std::string raw;
		runAsRootCaptured({ FXString("cat"), FXString("/etc/swanctl/conf.d/ice2k-users.conf") }, raw);
		for (auto& line : splitLines(raw)) {
			std::string l = svcprobe::trimmed(line);
			if (l.rfind("id = ", 0) != 0) continue;
			VpnClient c;
			c.name = svcprobe::trimmed(l.substr(5));
			c.detail = "Kennwort hinterlegt";
			out.push_back(c);
		}
	}
	return out;
}

// Naechste freie Adresse im VPN-Netz (x.x.x.2 aufwaerts).
static std::string nextClientAddress(const RrasState& st, const std::vector<VpnClient>& clients) {
	unsigned a = 0, b = 0, c = 0, d = 0;
	if (sscanf(st.vpnSubnet.c_str(), "%u.%u.%u.%u", &a, &b, &c, &d) != 4) return "";
	for (unsigned host = 2; host < 255; host++) {
		char buf[24];
		snprintf(buf, sizeof(buf), "%u.%u.%u.%u", a, b, c, host);
		bool used = false;
		for (auto& cl : clients) if (cl.detail.rfind(buf, 0) == 0) used = true;
		if (st.vpnServerIp == buf) used = true;
		if (!used) return buf;
	}
	return "";
}

// Legt einen Client an. clientConfig bekommt bei WireGuard/OpenVPN die
// fertige Clientkonfiguration zum Weitergeben.
static bool addVpnClient(const RrasState& st, const std::string& name, const std::string& password,
                         std::string& clientConfig, FXString& errorMsg) {
	clientConfig.clear();
	if (st.vpnBackend == "wireguard") {
		std::string key, pub, serverPub, out;
		if (!rootShell("wg genkey", key)) { errorMsg = "wg genkey ist fehlgeschlagen."; return false; }
		key = svcprobe::trimmed(key);
		rootShell("echo '" + key + "' | wg pubkey", pub);
		pub = svcprobe::trimmed(pub);
		rootShell("sed -n 's/^PrivateKey *= *//p' /etc/wireguard/" + st.vpnName + ".conf | head -1 | wg pubkey", serverPub);
		serverPub = svcprobe::trimmed(serverPub);
		std::vector<VpnClient> existing = listVpnClients(st);
		std::string addr = nextClientAddress(st, existing);
		if (addr.empty()) { errorMsg = "Im VPN-Netzwerk ist keine Adresse mehr frei."; return false; }
		std::string peer = "\n# Client: " + name + "\n[Peer]\nPublicKey = " + pub + "\nAllowedIPs = " + addr + "/32\n";
		if (!rootShell("cat >> /etc/wireguard/" + st.vpnName + ".conf <<'PEEREOF'" + peer + "PEEREOF", out)) {
			errorMsg = FXString("Der Peer konnte nicht eingetragen werden:\n") + svcprobe::trimmed(out).c_str();
			return false;
		}
		// Sofort wirksam, falls die Schnittstelle laeuft.
		rootShell("wg set " + st.vpnName + " peer " + pub + " allowed-ips " + addr + "/32 2>/dev/null", out);
		clientConfig =
			vpnclient::wireguard(st.clientNet, key, addr + "/32", serverPub, st.vpnPort, st.vpnSubnet);
		return true;
	}
	if (st.vpnBackend == "openvpn") {
		std::string out;
		std::string cmd =
			"set -e\numask 077\ncd " + std::string(OVPN_PKI) + "\n"
			"openssl req -newkey rsa:2048 -nodes -keyout private/" + name + ".key -out " + name + ".csr -subj '/CN=" + name + "'\n"
			"openssl x509 -req -in " + name + ".csr -CA ca.crt -CAkey private/ca.key -CAcreateserial "
			"-out issued/" + name + ".crt -days 3650\n"
			"rm -f " + name + ".csr\n";
		if (!rootShell(cmd, out)) {
			errorMsg = FXString("Das Clientzertifikat konnte nicht erzeugt werden:\n") + svcprobe::trimmed(out).c_str();
			return false;
		}
		std::string ca, crt, keyText;
		rootShell("cat " + std::string(OVPN_PKI) + "/ca.crt", ca);
		rootShell("cat " + std::string(OVPN_PKI) + "/issued/" + name + ".crt", crt);
		rootShell("cat " + std::string(OVPN_PKI) + "/private/" + name + ".key", keyText);
		clientConfig =
			vpnclient::openvpnHead(st.clientNet, st.vpnPort) +
			"<ca>\n" + ca + "</ca>\n<cert>\n" + crt + "</cert>\n<key>\n" + keyText + "</key>\n";
		return true;
	}
	// strongSwan: EAP-Benutzer in einer eigenen Datei
	if (password.empty()) { errorMsg = "Für strongSwan wird ein Kennwort benötigt."; return false; }
	std::string existing;
	runAsRootCaptured({ FXString("cat"), FXString("/etc/swanctl/conf.d/ice2k-users.conf") }, existing);
	std::string body = existing.find("secrets") == std::string::npos ? "# Von ice2k \"Routing und RAS\" verwaltet.\nsecrets {\n}\n" : existing;
	size_t close = body.rfind("}");
	std::string entry = "    eap-" + name + " {\n        id = " + name + "\n        secret = \"" + password + "\"\n    }\n";
	body.insert(close, entry);
	if (!writeFileAsRoot("/etc/swanctl/conf.d/ice2k-users.conf", body, errorMsg)) return false;
	std::string out;
	rootShell("chmod 600 /etc/swanctl/conf.d/ice2k-users.conf; swanctl --load-creds 2>/dev/null", out);
	return true;
}

static bool removeVpnClient(const RrasState& st, const VpnClient& client, FXString& errorMsg) {
	std::string out;
	if (st.vpnBackend == "wireguard") {
		// Den Block "# Client: <Name>" bis zur naechsten Leerzeile entfernen.
		std::string raw;
		runAsRootCaptured({ FXString("cat"), FXString(("/etc/wireguard/" + st.vpnName + ".conf").c_str()) }, raw);
		std::string result;
		bool skip = false;
		std::string pub;
		for (auto& line : splitLines(raw)) {
			std::string l = svcprobe::trimmed(line);
			if (l == "# Client: " + client.name) { skip = true; continue; }
			if (skip) {
				if (l.rfind("PublicKey", 0) == 0) { size_t eq = l.find('='); pub = svcprobe::trimmed(l.substr(eq + 1)); }
				if (l.rfind("AllowedIPs", 0) == 0) { skip = false; continue; }
				continue;
			}
			result += line + "\n";
		}
		if (!writeFileAsRoot("/etc/wireguard/" + st.vpnName + ".conf", result, errorMsg)) return false;
		runAsRoot({ FXString("chmod"), FXString("600"), FXString(("/etc/wireguard/" + st.vpnName + ".conf").c_str()) });
		if (!pub.empty()) rootShell("wg set " + st.vpnName + " peer " + pub + " remove 2>/dev/null", out);
		return true;
	}
	if (st.vpnBackend == "openvpn") {
		rootShell("rm -f " + std::string(OVPN_PKI) + "/issued/" + client.name + ".crt " +
		          OVPN_PKI + "/private/" + client.name + ".key", out);
		return true;
	}
	std::string raw;
	runAsRootCaptured({ FXString("cat"), FXString("/etc/swanctl/conf.d/ice2k-users.conf") }, raw);
	std::string result;
	bool skip = false;
	for (auto& line : splitLines(raw)) {
		std::string l = svcprobe::trimmed(line);
		if (l == "eap-" + client.name + " {") { skip = true; continue; }
		if (skip) { if (l == "}") skip = false; continue; }
		result += line + "\n";
	}
	if (!writeFileAsRoot("/etc/swanctl/conf.d/ice2k-users.conf", result, errorMsg)) return false;
	rootShell("swanctl --load-creds 2>/dev/null", out);
	return true;
}

// Liest eine Datei als root und legt sie dort ab, wo der Benutzer sie
// haben will (die Oberflaeche laeuft nicht als root).
static bool exportFileAsRoot(const std::string& source, const FXString& target, FXString& errorMsg) {
	std::string content;
	if (runAsRootCaptured({ FXString("cat"), FXString(source.c_str()) }, content) != 0) {
		errorMsg = FXString("Die Datei konnte nicht gelesen werden:\n") + source.c_str();
		return false;
	}
	std::ofstream out(target.text(), std::ios::binary);
	if (!out) { errorMsg = FXString("Die Datei konnte nicht geschrieben werden:\n") + target; return false; }
	out << content;
	return true;
}

// Was ein Client jeweils braucht -- das CA-Zertifikat ist bei OpenVPN und
// strongSwan Pflicht, WireGuard kennt keine Zertifikate.
static std::string caCertificatePath(const RrasState& st) {
	if (st.vpnBackend == "openvpn") return std::string(OVPN_PKI) + "/ca.crt";
	if (st.vpnBackend == "strongswan") return "/etc/swanctl/x509ca/ca.crt";
	return "";
}

// Baut die OpenVPN-Clientdatei aus den gespeicherten Dateien neu auf.
static bool buildOvpnProfile(const RrasState& st, const std::string& name, std::string& config, FXString& errorMsg) {
	std::string ca, crt, key;
	if (!rootShell("cat " + std::string(OVPN_PKI) + "/ca.crt", ca) ||
	    !rootShell("cat " + std::string(OVPN_PKI) + "/issued/" + name + ".crt", crt) ||
	    !rootShell("cat " + std::string(OVPN_PKI) + "/private/" + name + ".key", key)) {
		errorMsg = "Zertifikat oder Schlüssel des Clients wurden nicht gefunden.";
		return false;
	}
	config =
		vpnclient::openvpnHead(st.clientNet, st.vpnPort) +
		"<ca>\n" + ca + "</ca>\n<cert>\n" + crt + "</cert>\n<key>\n" + key + "</key>\n";
	return true;
}

// Dialog "Neuer Client" -- Name und (nur bei strongSwan) Kennwort.
class NewVpnClientDialog : public FXDialogBox {
	FXDECLARE(NewVpnClientDialog)
private:
	FXTextField *nameField = nullptr, *passField = nullptr;
protected:
	NewVpnClientDialog() {}
public:
	virtual void create() {
		FXDialogBox::create();
		for (FXTextField* f : { nameField, passField }) if (f) { f->setTextStyle(f->getTextStyle() | TEXTFIELD_ENTER_ONLY); f->setTarget(this); f->setSelector(ID_OK); }
		nameField->setFocus();
	}
	enum { ID_OK = FXDialogBox::ID_LAST };
	NewVpnClientDialog(FXWindow* owner, const FXString& backendLabel, bool needPassword)
		: FXDialogBox(owner, "Neuer Client", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,420,0) {
		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 12,12,12,12, 0,4);
		new FXLabel(main, "Neuer Client für " + backendLabel, NULL, JUSTIFY_LEFT);
		new FXHorizontalSeparator(main, SEPARATOR_GROOVE | LAYOUT_FILL_X);
		auto row = [&](const char* label) {
			FXHorizontalFrame* r = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
			new FXLabel(r, label, NULL, LAYOUT_CENTER_Y | LAYOUT_FIX_WIDTH | JUSTIFY_LEFT, 0,0,110,0);
			return new FXTextField(r, 20, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
		};
		nameField = row("&Name:");
		if (needPassword) {
			passField = row("&Kennwort:");
			passField->setTextStyle(TEXTFIELD_PASSWD);
		}
		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,10,0, 6,0);
		new FXFrame(btnf, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
		new FXButton(btnf, "OK", NULL, this, ID_OK, BUTTON_NORMAL | BUTTON_DEFAULT | BUTTON_INITIAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH, 0,0,88,0, 4,4,3,3);
		new FXButton(btnf, "Abbrechen", NULL, this, FXDialogBox::ID_CANCEL, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH, 0,0,88,0, 4,4,3,3);
	}
	long onOk(FXObject*, FXSelector, void*) {
		std::string n = svcprobe::trimmed(nameField->getText().text());
		if (n.empty() || n.find_first_of(" /\\\"'") != std::string::npos) {
			ice2kui::error(this, MBOX_OK, "Neuer Client", "Geben Sie einen Namen ohne Leer- und Sonderzeichen an.");
			return 1;
		}
		if (passField && svcprobe::trimmed(passField->getText().text()).empty()) {
			ice2kui::error(this, MBOX_OK, "Neuer Client", "Geben Sie ein Kennwort an.");
			return 1;
		}
		return handle(this, FXSEL(SEL_COMMAND, ID_ACCEPT), NULL);
	}
	std::string name() const { return svcprobe::trimmed(nameField->getText().text()); }
	std::string password() const { return passField ? svcprobe::trimmed(passField->getText().text()) : std::string(); }
	virtual ~NewVpnClientDialog() {}
};
FXDEFMAP(NewVpnClientDialog) NewVpnClientDialogMap[] = {
	FXMAPFUNC(SEL_COMMAND, NewVpnClientDialog::ID_OK, NewVpnClientDialog::onOk),
};
FXIMPLEMENT(NewVpnClientDialog, FXDialogBox, NewVpnClientDialogMap, ARRAYNUMBER(NewVpnClientDialogMap))

// Zeigt die Clientkonfiguration und speichert sie auf Wunsch.
class ClientConfigDialog : public FXDialogBox {
	FXDECLARE(ClientConfigDialog)
private:
	FXText* text = nullptr;
	std::string suggested;
protected:
	ClientConfigDialog() {}
public:
	enum { ID_SAVE = FXDialogBox::ID_LAST };
	ClientConfigDialog(FXWindow* owner, const FXString& title, const std::string& content, const std::string& suggestedFile)
		: FXDialogBox(owner, title, DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE | DECOR_RESIZE, 0,0,620,460), suggested(suggestedFile) {
		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 12,12,12,12, 0,6);
		new FXLabel(main, "Diese Konfiguration gehört auf den Client:", NULL, JUSTIFY_LEFT);
		FXPacker* tf = new FXPacker(main, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
		text = new FXText(tf, NULL, 0, TEXT_READONLY | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		text->setText(content.c_str());
		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 6,0);
		new FXButton(btnf, "&Speichern unter...", NULL, this, ID_SAVE, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 10,10,3,3);
		new FXFrame(btnf, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
		new FXButton(btnf, "Schließen", NULL, this, FXDialogBox::ID_ACCEPT, BUTTON_NORMAL | BUTTON_DEFAULT | BUTTON_INITIAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH, 0,0,88,0, 4,4,3,3);
	}
	long onSave(FXObject*, FXSelector, void*) {
		FXString file = FXFileDialog::getSaveFilename(this, "Speichern unter", suggested.c_str());
		if (file.empty()) return 1;
		std::ofstream out(file.text(), std::ios::binary);
		if (!out) { ice2kui::error(this, MBOX_OK, "Speichern", "Die Datei konnte nicht geschrieben werden."); return 1; }
		out << text->getText().text();
		return 1;
	}
	virtual ~ClientConfigDialog() {}
};
FXDEFMAP(ClientConfigDialog) ClientConfigDialogMap[] = {
	FXMAPFUNC(SEL_COMMAND, ClientConfigDialog::ID_SAVE, ClientConfigDialog::onSave),
};
FXIMPLEMENT(ClientConfigDialog, FXDialogBox, ClientConfigDialogMap, ARRAYNUMBER(ClientConfigDialogMap))

// ---------------------------------------------------------------------
// Paketfilter je Schnittstelle -- Dialoge nach rtrfiltr.dll (14002
// "Eingabefilter"/"Ausgabefilter" und 14003 "IP-Filter"). Unterbau ist
// nftables: die Filter stehen in /etc/ice2k/rras-filters, daraus wird
// /etc/ice2k/rras-filter.nft erzeugt und mit "nft -f" geladen.
// ---------------------------------------------------------------------
struct PacketFilter {
	std::string iface;
	bool input = true;          // true = Eingabefilter, false = Ausgabefilter
	bool dropExcept = false;    // false = alle annehmen ausser..., true = alle verwerfen ausser...
	std::string src, srcMask, dst, dstMask;
	std::string proto;          // "", "tcp", "udp", "icmp"
	std::string sport, dport;
};

static const char* RRAS_FILTERS = "/etc/ice2k/rras-filters";
// Ports, die fuer den VPN-Dienst freigegeben wurden ("udp 51820",
// "esp" ...). Stehen im selben Regelwerk wie die Paketfilter, damit die
// Unit sie beim Systemstart mitlaedt.
static const char* RRAS_VPNPORTS = "/etc/ice2k/rras-vpnports";
static const char* RRAS_FILTER_NFT = "/etc/ice2k/rras-filter.nft";

static std::vector<std::string> splitFields(const std::string& line, char sep) {
	std::vector<std::string> out;
	std::string cur;
	for (char c : line) { if (c == sep) { out.push_back(cur); cur.clear(); } else cur += c; }
	out.push_back(cur);
	return out;
}

static std::vector<PacketFilter> loadFilters() {
	std::vector<PacketFilter> out;
	for (auto& line : splitLines(readFileUnprivileged(RRAS_FILTERS))) {
		if (line.empty() || line[0] == '#') continue;
		std::vector<std::string> f = splitFields(line, '|');
		if (f.size() < 10) continue;
		PacketFilter p;
		p.iface = f[0]; p.input = f[1] == "in"; p.dropExcept = f[2] == "drop";
		p.src = f[3]; p.srcMask = f[4]; p.dst = f[5]; p.dstMask = f[6];
		p.proto = f[7]; p.sport = f[8]; p.dport = f[9];
		out.push_back(p);
	}
	return out;
}

static std::vector<std::string> loadVpnPorts() {
	std::vector<std::string> out;
	for (auto& line : splitLines(readFileUnprivileged(RRAS_VPNPORTS))) {
		std::string l = svcprobe::trimmed(line);
		if (!l.empty() && l[0] != '#') out.push_back(l);
	}
	return out;
}

// Erzeugt das nftables-Regelwerk und laedt es.
static bool applyFilters(const std::vector<PacketFilter>& filters, FXString& errorMsg) {
	std::string content = "# Von ice2k \"Routing und RAS\" erzeugt -- nicht von Hand ändern.\n"
	                      "table inet ice2k_rras\ndelete table inet ice2k_rras\n"
	                      "table inet ice2k_rras {\n";
	std::vector<std::string> vpnPorts = loadVpnPorts();
	auto rulesFor = [&](bool input) {
		std::string hook = input ? "input" : "output";
		std::string chain = "\tchain " + hook + " {\n\t\ttype filter hook " + hook + " priority 0; policy accept;\n";
		// Die fuer den VPN-Dienst freigegebenen Ports zuerst -- sie sollen
		// auch dann durchkommen, wenn eine Schnittstelle sonst alles verwirft.
		if (input)
			for (auto& p : vpnPorts) {
				if (p == "esp") chain += "\t\tip protocol esp accept\n";
				else {
					size_t sp = p.find(' ');
					if (sp == std::string::npos) continue;
					chain += "\t\t" + p.substr(0, sp) + " dport " + p.substr(sp + 1) + " accept\n";
				}
			}
		// Je Schnittstelle: die Kriterien zuerst, danach die Grundregel.
		std::vector<std::string> ifaces;
		for (auto& f : filters) {
			if (f.input != input) continue;
			if (std::find(ifaces.begin(), ifaces.end(), f.iface) == ifaces.end()) ifaces.push_back(f.iface);
		}
		for (auto& iface : ifaces) {
			bool dropExcept = false;
			for (auto& f : filters) if (f.input == input && f.iface == iface) dropExcept = f.dropExcept;
			for (auto& f : filters) {
				if (f.input != input || f.iface != iface) continue;
				std::string r = "\t\t" + std::string(input ? "iifname \"" : "oifname \"") + iface + "\"";
				if (!f.src.empty()) r += " ip saddr " + f.src + (f.srcMask.empty() ? "" : "/" + std::to_string(maskToPrefix(f.srcMask)));
				if (!f.dst.empty()) r += " ip daddr " + f.dst + (f.dstMask.empty() ? "" : "/" + std::to_string(maskToPrefix(f.dstMask)));
				if (!f.proto.empty()) r += " ip protocol " + f.proto;
				if (!f.sport.empty() && (f.proto == "tcp" || f.proto == "udp")) r += " " + f.proto + " sport " + f.sport;
				if (!f.dport.empty() && (f.proto == "tcp" || f.proto == "udp")) r += " " + f.proto + " dport " + f.dport;
				r += dropExcept ? " accept\n" : " drop\n";
				chain += r;
			}
			// Grundregel der Schnittstelle
			chain += "\t\t" + std::string(input ? "iifname \"" : "oifname \"") + iface + "\" " + (dropExcept ? "drop\n" : "accept\n");
		}
		chain += "\t}\n";
		return chain;
	};
	content += rulesFor(true);
	content += rulesFor(false);
	content += "}\n";
	if (!writeFileAsRoot(RRAS_FILTER_NFT, content, errorMsg)) return false;
	std::string out;
	if (runAsRootCaptured({ FXString("nft"), FXString("-f"), FXString(RRAS_FILTER_NFT) }, out) != 0) {
		errorMsg = FXString("Die Filter konnten nicht geladen werden:\n") + svcprobe::trimmed(out).c_str();
		return false;
	}
	return true;
}

// Adressübersetzung
static const char* RRAS_NAT = "/etc/ice2k/rras-nat";
static const char* RRAS_NAT_NFT = "/etc/ice2k/rras-nat.nft";

static nat::Config loadNat() { return nat::parse(readFileUnprivileged(RRAS_NAT)); }

// Schreibt und lädt die Regeln. warning: Etwas anderes blockiert die Weiterleitung
static bool applyNat(const nat::Config& c, FXString& errorMsg, std::string& warning) {
	if (auto issue = nat::configProblem(c); !issue.empty()) { errorMsg = issue.c_str(); return false; }
	const std::string old = readFileUnprivileged(RRAS_NAT_NFT);
	const std::string oldConfig = readFileUnprivileged(RRAS_NAT);
	if (!writeFileAsRoot(RRAS_NAT_NFT, nat::nft(c, loadVpnPorts()), errorMsg)) {
		FXString restoreError;
		if (!writeFileAsRoot(RRAS_NAT_NFT, old, restoreError))
			errorMsg += "\nWARNUNG: Vorherige Regeldatei konnte nicht wiederhergestellt werden.";
		return false;
	}
	std::string out;
	if (runAsRootCaptured({ FXString("nft"), FXString("-f"), FXString(RRAS_NAT_NFT) }, out) != 0) {
		FXString e;
		errorMsg = FXString("Die Adressübersetzung konnte nicht geladen werden:\n") + svcprobe::trimmed(out).c_str();
		if (!writeFileAsRoot(RRAS_NAT_NFT, old, e))
			errorMsg += "\nWARNUNG: Vorherige Regeldatei konnte nicht wiederhergestellt werden.";
		return false;
	}
	if (!writeFileAsRoot(RRAS_NAT, nat::save(c), errorMsg)) {
		// Avoid keeping active rules that could not be saved for the next boot.
		FXString restoreError;
		if (!writeFileAsRoot(RRAS_NAT, oldConfig, restoreError))
			errorMsg += "\nWARNUNG: Vorherige Konfiguration konnte nicht wiederhergestellt werden.";
		const std::string restore = old.empty() ? nat::nft(nat::Config{}, {}) : old;
		if (!writeFileAsRoot(RRAS_NAT_NFT, restore, restoreError) ||
		    runAsRootCaptured({ FXString("nft"), FXString("-f"), FXString(RRAS_NAT_NFT) }, out) != 0)
			errorMsg += "\nWARNUNG: Vorherige Regeln konnten nicht wiederhergestellt werden.";
		return false;
	}
	out.clear();
	if (c.active() && runAsRootCaptured({ FXString("nft"), FXString("list"), FXString("ruleset") }, out) == 0) {
		const std::string by = nat::blockedBy(out);
		if (!by.empty()) warning = "Ein anderes Regelwerk auf diesem Server verwirft weitergeleitete Pakete\n(nftables-Tabelle \"" + by + "\", zum Beispiel von Docker oder ufw). Solange es nichts\nanderes erlaubt, kommen die Computer im privaten Netz nicht ins Internet.";
	}
	return true;
}

// Gibt die Ports eines VPN-Dienstes frei (und legt das Regelwerk an,
// falls es noch keines gibt).
static bool openVpnPorts(const std::vector<std::string>& ports, FXString& errorMsg) {
	std::vector<std::string> have = loadVpnPorts();
	for (auto& p : ports) if (std::find(have.begin(), have.end(), p) == have.end()) have.push_back(p);
	std::string content = "# Für den VPN-Dienst freigegebene Ports, von ice2k \"Routing und RAS\" verwaltet.\n";
	for (auto& p : have) content += p + "\n";
	if (!writeFileAsRoot(RRAS_VPNPORTS, content, errorMsg) || !applyFilters(loadFilters(), errorMsg)) return false;
	// Die Basisfirewall lässt diese Ports ebenfalls durch
	std::string w;
	const nat::Config n = loadNat();
	return !n.active() || applyNat(n, errorMsg, w);
}

static bool saveFilters(const std::vector<PacketFilter>& filters, FXString& errorMsg) {
	std::string content = "# Paketfilter, von ice2k \"Routing und RAS\" verwaltet.\n"
	                      "# Schnittstelle|in/out|accept/drop|Quelle|Quellmaske|Ziel|Zielmaske|Protokoll|Quellport|Zielport\n";
	for (auto& f : filters)
		content += f.iface + "|" + (f.input ? "in" : "out") + "|" + (f.dropExcept ? "drop" : "accept") + "|" +
		           f.src + "|" + f.srcMask + "|" + f.dst + "|" + f.dstMask + "|" + f.proto + "|" + f.sport + "|" + f.dport + "\n";
	if (!writeFileAsRoot(RRAS_FILTERS, content, errorMsg)) return false;
	return applyFilters(filters, errorMsg);
}

// Dialog "IP-Filter" (rtrfiltr.dll, 14003).
class IpFilterDialog : public FXDialogBox {
	FXDECLARE(IpFilterDialog)
private:
	FXCheckButton *srcCheck = nullptr, *dstCheck = nullptr;
	FXTextField *srcAddr = nullptr, *srcMask = nullptr, *dstAddr = nullptr, *dstMask = nullptr, *sport = nullptr, *dport = nullptr;
	FXListBox* protoBox = nullptr;
	std::vector<FXWindow*> srcCtrl, dstCtrl;
protected:
	IpFilterDialog() {}
public:
	enum { ID_SRC = FXDialogBox::ID_LAST, ID_DST, ID_PROTO, ID_OK };
	IpFilterDialog(FXWindow* owner, const PacketFilter& f)
		: FXDialogBox(owner, "IP-Filter", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,420,0) {
		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 12,12,12,12, 0,4);
		srcCheck = new FXCheckButton(main, "Quell&netzwerk", this, ID_SRC);
		FXVerticalFrame* sf = new FXVerticalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 16,0,0,0, 0,2);
		auto row = [&](FXComposite* p, const char* label, std::vector<FXWindow*>* reg) {
			FXHorizontalFrame* r = new FXHorizontalFrame(p, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
			FXLabel* l = new FXLabel(r, label, NULL, LAYOUT_CENTER_Y | LAYOUT_FIX_WIDTH | JUSTIFY_LEFT, 0,0,110,0);
			FXTextField* tf = new FXTextField(r, 16, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
			if (reg) { reg->push_back(l); reg->push_back(tf); }
			return tf;
		};
		srcAddr = row(sf, "&IP-Adresse:", &srcCtrl);
		srcMask = row(sf, "Subnetz&maske:", &srcCtrl);
		dstCheck = new FXCheckButton(main, "&Zielnetzwerk", this, ID_DST);
		FXVerticalFrame* df = new FXVerticalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 16,0,0,0, 0,2);
		dstAddr = row(df, "IP-&Adresse:", &dstCtrl);
		dstMask = row(df, "S&ubnetzmaske:", &dstCtrl);
		FXHorizontalFrame* pr = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,6,0);
		new FXLabel(pr, "&Protokoll:", NULL, LAYOUT_CENTER_Y | LAYOUT_FIX_WIDTH | JUSTIFY_LEFT, 0,0,110,0);
		protoBox = new FXListBox(pr, this, ID_PROTO, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LISTBOX_NORMAL);
		// Reihenfolge und Namen wie rtrfiltr.dll (Texte 12-15).
		protoBox->appendItem("Beliebig");
		protoBox->appendItem("TCP");
		protoBox->appendItem("UDP");
		protoBox->appendItem("ICMP");
		protoBox->setNumVisible(4);
		sport = row(main, "&Quellport:", NULL);
		dport = row(main, "Zie&lport:", NULL);

		srcCheck->setCheck(!f.src.empty());
		dstCheck->setCheck(!f.dst.empty());
		srcAddr->setText(f.src.c_str()); srcMask->setText(f.srcMask.empty() ? "255.255.255.0" : f.srcMask.c_str());
		dstAddr->setText(f.dst.c_str()); dstMask->setText(f.dstMask.empty() ? "255.255.255.0" : f.dstMask.c_str());
		protoBox->setCurrentItem(f.proto == "tcp" ? 1 : f.proto == "udp" ? 2 : f.proto == "icmp" ? 3 : 0);
		sport->setText(f.sport.c_str());
		dport->setText(f.dport.c_str());

		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,10,0, 6,0);
		new FXFrame(btnf, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
		new FXButton(btnf, "OK", NULL, this, ID_OK, BUTTON_NORMAL | BUTTON_DEFAULT | BUTTON_INITIAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH, 0,0,88,0, 4,4,3,3);
		new FXButton(btnf, "Abbrechen", NULL, this, FXDialogBox::ID_CANCEL, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH, 0,0,88,0, 4,4,3,3);
		update2();
	}
	void update2() {
		for (auto* w : srcCtrl) { if (srcCheck->getCheck()) w->enable(); else w->disable(); }
		for (auto* w : dstCtrl) { if (dstCheck->getCheck()) w->enable(); else w->disable(); }
		bool ports = protoBox->getCurrentItem() == 1 || protoBox->getCurrentItem() == 2;
		if (ports) { sport->enable(); dport->enable(); } else { sport->disable(); dport->disable(); }
	}
	long onToggle(FXObject*, FXSelector, void*) { update2(); return 1; }
	long onOk(FXObject*, FXSelector, void*) {
		unsigned a,b,c,d;
		if (srcCheck->getCheck() && sscanf(svcprobe::trimmed(srcAddr->getText().text()).c_str(), "%u.%u.%u.%u", &a,&b,&c,&d) != 4) {
			ice2kui::error(this, MBOX_OK, "IP-Filter", "Geben Sie eine IP-Adresse für die Quelle an."); return 1;
		}
		if (dstCheck->getCheck() && sscanf(svcprobe::trimmed(dstAddr->getText().text()).c_str(), "%u.%u.%u.%u", &a,&b,&c,&d) != 4) {
			ice2kui::error(this, MBOX_OK, "IP-Filter", "Geben Sie eine IP-Adresse für das Ziel an."); return 1;
		}
		return handle(this, FXSEL(SEL_COMMAND, ID_ACCEPT), NULL);
	}
	PacketFilter filter() const {
		PacketFilter f;
		if (srcCheck->getCheck()) { f.src = svcprobe::trimmed(srcAddr->getText().text()); f.srcMask = svcprobe::trimmed(srcMask->getText().text()); }
		if (dstCheck->getCheck()) { f.dst = svcprobe::trimmed(dstAddr->getText().text()); f.dstMask = svcprobe::trimmed(dstMask->getText().text()); }
		int p = protoBox->getCurrentItem();
		f.proto = p == 1 ? "tcp" : p == 2 ? "udp" : p == 3 ? "icmp" : "";
		if (p == 1 || p == 2) { f.sport = svcprobe::trimmed(sport->getText().text()); f.dport = svcprobe::trimmed(dport->getText().text()); }
		return f;
	}
	virtual ~IpFilterDialog() {}
};
FXDEFMAP(IpFilterDialog) IpFilterDialogMap[] = {
	FXMAPFUNC(SEL_COMMAND, IpFilterDialog::ID_SRC, IpFilterDialog::onToggle),
	FXMAPFUNC(SEL_COMMAND, IpFilterDialog::ID_DST, IpFilterDialog::onToggle),
	FXMAPFUNC(SEL_COMMAND, IpFilterDialog::ID_PROTO, IpFilterDialog::onToggle),
	FXMAPFUNC(SEL_COMMAND, IpFilterDialog::ID_OK, IpFilterDialog::onOk),
};
FXIMPLEMENT(IpFilterDialog, FXDialogBox, IpFilterDialogMap, ARRAYNUMBER(IpFilterDialogMap))

// Dialog "Eingabefilter"/"Ausgabefilter" (rtrfiltr.dll, 14002).
class FilterListDialog : public FXDialogBox {
	FXDECLARE(FilterListDialog)
private:
	std::vector<PacketFilter> filters;   // nur die dieser Schnittstelle/Richtung
	std::string iface;
	bool input = true;
	FXint action = 0;                    // 0 = alle annehmen ausser..., 1 = alle verwerfen ausser...
	FXDataTarget actionTarget;
	FXIconList* list = nullptr;
protected:
	FilterListDialog() {}
public:
	enum { ID_ADD = FXDialogBox::ID_LAST, ID_EDIT, ID_REMOVE };
	FilterListDialog(FXWindow* owner, const std::string& iface_, bool input_, const std::vector<PacketFilter>& initial)
		: FXDialogBox(owner, input_ ? "Eingabefilter" : "Ausgabefilter", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,620,420),
		  filters(initial), iface(iface_), input(input_), actionTarget(action) {
		if (!filters.empty()) action = filters[0].dropExcept ? 1 : 0;
		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 12,12,12,12, 0,6);
		new FXLabel(main, input
			? "Diese Filter steuern, welche Pakete für Weiterleitung oder Verarbeitung auf\ndieser Schnittstelle empfangen werden."
			: "Diese Filter steuern, welche Pakete über diese Schnittstelle gesendet werden.", NULL, JUSTIFY_LEFT);
		new FXRadioButton(main, input ? "Alle Pakete e&mpfangen, mit Ausnahme derjenigen, die die unten aufgeführten Kriterien erfüllen"
		                              : "Alle Pakete über&tragen, mit Ausnahme derjenigen, die die unten aufgeführten Kriterien erfüllen",
		                  &actionTarget, FXDataTarget::ID_OPTION + 0);
		new FXRadioButton(main, "Alle Pakete &verwerfen, mit Ausnahme derjenigen, die die unten aufgeführten Kriterien erfüllen",
		                  &actionTarget, FXDataTarget::ID_OPTION + 1);
		new FXLabel(main, "&Filter:", NULL, JUSTIFY_LEFT);
		FXPacker* lf = new FXPacker(main, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
		list = new FXIconList(lf, NULL, 0, ICONLIST_DETAILED | ICONLIST_BROWSESELECT | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		// Spalten wie rtrfiltr.dll (Texte 5-11).
		for (auto& c : { std::make_pair("Quelladresse", 110), std::make_pair("Quellmaske", 110), std::make_pair("Zieladresse", 110),
		                 std::make_pair("Zielmaske", 110), std::make_pair("Protokoll", 80), std::make_pair("Quellport oder -typ", 120),
		                 std::make_pair("Zielport oder -code", 120) })
			list->appendHeader(c.first, NULL, c.second);
		FXHorizontalFrame* btns = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 6,0);
		new FXButton(btns, "&Hinzufügen...", NULL, this, ID_ADD, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 10,10,3,3);
		new FXButton(btns, "Be&arbeiten...", NULL, this, ID_EDIT, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 10,10,3,3);
		new FXButton(btns, "&Entfernen", NULL, this, ID_REMOVE, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 10,10,3,3);
		new FXHorizontalSeparator(main, SEPARATOR_GROOVE | LAYOUT_FILL_X);
		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 6,0);
		new FXFrame(btnf, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
		new FXButton(btnf, "OK", NULL, this, FXDialogBox::ID_ACCEPT, BUTTON_NORMAL | BUTTON_DEFAULT | BUTTON_INITIAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH, 0,0,88,0, 4,4,3,3);
		new FXButton(btnf, "Abbrechen", NULL, this, FXDialogBox::ID_CANCEL, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH, 0,0,88,0, 4,4,3,3);
		reload();
	}
	void reload() {
		list->clearItems();
		for (auto& f : filters) {
			FXString proto = f.proto.empty() ? "Beliebig" : f.proto == "tcp" ? "TCP" : f.proto == "udp" ? "UDP" : "ICMP";
			list->appendItem(FXString(f.src.empty() ? "Beliebig" : f.src.c_str()) + "\t" + (f.srcMask.empty() ? "-" : f.srcMask.c_str()) + "\t" +
			                 (f.dst.empty() ? "Beliebig" : f.dst.c_str()) + "\t" + (f.dstMask.empty() ? "-" : f.dstMask.c_str()) + "\t" +
			                 proto + "\t" + (f.sport.empty() ? "-" : f.sport.c_str()) + "\t" + (f.dport.empty() ? "-" : f.dport.c_str()));
		}
	}
	long onAdd(FXObject*, FXSelector, void*) {
		IpFilterDialog dlg(this, PacketFilter());
		if (!dlg.execute(PLACEMENT_OWNER)) return 1;
		PacketFilter f = dlg.filter();
		f.iface = iface; f.input = input;
		filters.push_back(f);
		reload();
		return 1;
	}
	long onEdit(FXObject*, FXSelector, void*) {
		int i = list->getCurrentItem();
		if (i < 0 || i >= (int)filters.size()) return 1;
		IpFilterDialog dlg(this, filters[i]);
		if (!dlg.execute(PLACEMENT_OWNER)) return 1;
		PacketFilter f = dlg.filter();
		f.iface = iface; f.input = input;
		filters[i] = f;
		reload();
		return 1;
	}
	long onRemove(FXObject*, FXSelector, void*) {
		int i = list->getCurrentItem();
		if (i >= 0 && i < (int)filters.size()) { filters.erase(filters.begin() + i); reload(); }
		return 1;
	}
	std::vector<PacketFilter> result() const {
		std::vector<PacketFilter> out = filters;
		for (auto& f : out) f.dropExcept = (action == 1);
		return out;
	}
	virtual ~FilterListDialog() {}
};
FXDEFMAP(FilterListDialog) FilterListDialogMap[] = {
	FXMAPFUNC(SEL_COMMAND, FilterListDialog::ID_ADD, FilterListDialog::onAdd),
	FXMAPFUNC(SEL_COMMAND, FilterListDialog::ID_EDIT, FilterListDialog::onEdit),
	FXMAPFUNC(SEL_COMMAND, FilterListDialog::ID_REMOVE, FilterListDialog::onRemove),
};
FXIMPLEMENT(FilterListDialog, FXDialogBox, FilterListDialogMap, ARRAYNUMBER(FilterListDialogMap))

// ---------------------------------------------------------------------
// "Statische Route" -- Aufbau und Beschriftungen wie ipsnap.dll,
// Dialog 13012 (Schnittstelle, Ziel, Netzwerkmaske, Gateway, Metrik).
// "Ansicht" und "Bei Bedarf herzustellende Wählverbindungen über diese
// Route initiieren" entfallen, weil es hier keine Wählverbindungen gibt.
// ---------------------------------------------------------------------
class StaticRouteDialog : public FXDialogBox {
	FXDECLARE(StaticRouteDialog)
private:
	FXListBox* ifaceBox = nullptr;
	FXTextField *destField = nullptr, *maskField = nullptr, *gwField = nullptr, *metricField = nullptr;
	std::vector<std::string> ifaces;
protected:
	StaticRouteDialog() {}
public:
	enum { ID_OK = FXDialogBox::ID_LAST };
	StaticRouteDialog(FXWindow* owner, const std::vector<IfaceInfo>& interfaces)
		: FXDialogBox(owner, "Statische Route", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,400,0) {
		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 12,12,12,12, 0,4);
		auto row = [&](const char* label) {
			FXHorizontalFrame* r = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
			new FXLabel(r, label, NULL, LAYOUT_CENTER_Y | LAYOUT_FIX_WIDTH | JUSTIFY_LEFT, 0,0,120,0);
			return r;
		};
		FXHorizontalFrame* ir = row("&Schnittstelle:");
		ifaceBox = new FXListBox(ir, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LISTBOX_NORMAL);
		for (auto& i : interfaces) { if (i.name == "lo") continue; ifaceBox->appendItem(i.name.c_str()); ifaces.push_back(i.name); }
		ifaceBox->setNumVisible(std::min<int>(8, (int)ifaces.size()));
		destField = new FXTextField(row("&Ziel:"), 18, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
		maskField = new FXTextField(row("&Netzwerkmaske:"), 18, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
		maskField->setText("255.255.255.0");
		gwField = new FXTextField(row("&Gateway:"), 18, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
		metricField = new FXTextField(row("&Metrik:"), 6, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
		metricField->setText("1");
		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,10,0, 6,0);
		new FXFrame(btnf, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
		new FXButton(btnf, "OK", NULL, this, ID_OK, BUTTON_NORMAL | BUTTON_DEFAULT | BUTTON_INITIAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH, 0,0,88,0, 4,4,3,3);
		new FXButton(btnf, "Abbrechen", NULL, this, FXDialogBox::ID_CANCEL, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH, 0,0,88,0, 4,4,3,3);
	}
	long onOk(FXObject*, FXSelector, void*) {
		if (ifaces.empty()) { ice2kui::error(this, MBOX_OK, "Statische Route", "Fügen Sie mindestens eine Schnittstelle hinzu, bevor Sie eine statische Route erstellen."); return 1; }
		unsigned a,b,c,d;
		if (sscanf(svcprobe::trimmed(destField->getText().text()).c_str(), "%u.%u.%u.%u", &a,&b,&c,&d) != 4 ||
		    a > 255 || b > 255 || c > 255 || d > 255) {
			ice2kui::error(this, MBOX_OK, "Statische Route", "Geben Sie eine gültige IP-Adresse für das Ziel an."); return 1;
		}
		// Meldungen wortgleich aus mprsnap.dll (Texte 5700, 3133).
		if (maskToPrefix(svcprobe::trimmed(maskField->getText().text())) < 0) {
			ice2kui::error(this, MBOX_OK, "Statische Route",
				"Die Netzwerkmaske ist ungültig.\nGeben Sie eine zusammenhängende Netzwerkmaske ein."); return 1;
		}
		{
			unsigned long addr = (a << 24) | (b << 16) | (c << 8) | d;
			int bits = maskToPrefix(svcprobe::trimmed(maskField->getText().text()));
			unsigned long mask = bits == 0 ? 0ul : (0xFFFFFFFFul << (32 - bits)) & 0xFFFFFFFFul;
			if ((addr & ~mask & 0xFFFFFFFFul) != 0) {
				ice2kui::error(this, MBOX_OK, "Statische Route",
					"Die angegebene Netzwerkmaske ist ungültig.\n"
					"Die Zieladresse darf nicht detaillierter als die Netzwerkmaske sein.");
				return 1;
			}
		}
		std::string gw = svcprobe::trimmed(gwField->getText().text());
		if (!gw.empty() && sscanf(gw.c_str(), "%u.%u.%u.%u", &a,&b,&c,&d) != 4) {
			ice2kui::error(this, MBOX_OK, "Statische Route", "Geben Sie eine gültige IP-Adresse für das Gateway an."); return 1;
		}
		return handle(this, FXSEL(SEL_COMMAND, ID_ACCEPT), NULL);
	}
	// Route als "ip route"-Argumente, so wie sie auch gespeichert wird.
	std::string routeSpec() const {
		std::string dest = svcprobe::trimmed(destField->getText().text());
		int bits = maskToPrefix(svcprobe::trimmed(maskField->getText().text()));
		std::string gw = svcprobe::trimmed(gwField->getText().text());
		std::string metric = svcprobe::trimmed(metricField->getText().text());
		std::string spec = dest + "/" + std::to_string(bits);
		if (!gw.empty()) spec += " via " + gw;
		spec += " dev " + ifaces[std::max(0, ifaceBox->getCurrentItem())];
		if (!metric.empty() && metric != "0") spec += " metric " + metric;
		return spec;
	}
	virtual ~StaticRouteDialog() {}
};
FXDEFMAP(StaticRouteDialog) StaticRouteDialogMap[] = {
	FXMAPFUNC(SEL_COMMAND, StaticRouteDialog::ID_OK, StaticRouteDialog::onOk),
};
FXIMPLEMENT(StaticRouteDialog, FXDialogBox, StaticRouteDialogMap, ARRAYNUMBER(StaticRouteDialogMap))

// ---------------------------------------------------------------------
// Hauptfenster
// ---------------------------------------------------------------------
class RrasWindow : public FXMainWindow {
	FXDECLARE(RrasWindow)
private:
	FXMenuBar* menubar = nullptr;
	FXToolBar* toolbar = nullptr;
	FXMenuPane* hilfemenu = nullptr;
	FXTreeList* tree = nullptr;
	FXSwitcher* rightPane = nullptr;
	mmc::List* statusList = nullptr;
	mmc::Console* console = nullptr;
	FXLabel* welcomeTitle = nullptr, *welcomeText = nullptr;
	FXLabel* statusbar = nullptr;
	FXTreeItem *rootItem = nullptr, *statusItem = nullptr, *serverItem = nullptr;
	// Knoten unterhalb des Servers -- nur, solange Routing und RAS aktiv ist
	// (wie im Original).
	FXTreeItem *ifacesItem = nullptr, *portsItem = nullptr, *ipRoutingItem = nullptr,
	           *ipGeneralItem = nullptr, *staticRoutesItem = nullptr, *clientsItem = nullptr, *natItem = nullptr;
	std::vector<std::string> shownNat;     // Schnittstellen in der Liste
	std::vector<VpnClient> shownClients;
	mmc::List* itemList = nullptr;
	void treeMenu(FXMenuPane* menu);
	void listMenu(FXMenuPane* menu);
	std::vector<RouteInfo> shownRoutes;
	FXIcon *icoRoot = nullptr, *icoStatus = nullptr, *icoServerStopped = nullptr, *icoServerStarted = nullptr,
	       *icoInfo = nullptr, *icoNetwork = nullptr;
	RrasState state;
protected:
	RrasWindow() {}
public:
	enum { ID_TREE = FXMainWindow::ID_LAST, ID_CONFIGURE, ID_DEACTIVATE, ID_PROPERTIES, ID_REFRESH, ID_ABOUT,
	       ID_LIST, ID_NEW_ROUTE, ID_DELETE_ROUTE, ID_IN_FILTER, ID_OUT_FILTER, ID_NEW_CLIENT, ID_CLIENT_SETTINGS, ID_DELETE_CLIENT,
	       ID_EXPORT_CLIENT, ID_EXPORT_CA, ID_EXPORT_SERVER, ID_SERVICECHECK,
	       ID_NAT_NEW, ID_NAT_PROPS, ID_NAT_DELETE, ID_NAT_MAPPINGS };
	bool saveNat(const nat::Config& c);
	long onNat(FXObject*, FXSelector, void*);
	bool serviceAsked = false;
	void checkVpnService();
	long onServiceCheck(FXObject*, FXSelector, void*);

	RrasWindow(FXApp* a);
	virtual void create();

	long onTreeChanged(FXObject*, FXSelector, void*);
	long onTreeRightClick(FXObject*, FXSelector, void*);
	long onConfigure(FXObject*, FXSelector, void*);
	long onDeactivate(FXObject*, FXSelector, void*);
	long onUpdDeactivate(FXObject*, FXSelector, void*);
	long onUpdConfigure(FXObject*, FXSelector, void*);
	long onProperties(FXObject*, FXSelector, void*);
	long onRefresh(FXObject*, FXSelector, void*);
	long onAbout(FXObject*, FXSelector, void*);
	long onListRightClick(FXObject*, FXSelector, void*);
	long onNewRoute(FXObject*, FXSelector, void*);
	long onFilter(FXObject*, FXSelector, void*);
	long onNewClient(FXObject*, FXSelector, void*);
	bool clientSettings(bool force);
	long onClientSettings(FXObject*, FXSelector, void*);
	long onDeleteClient(FXObject*, FXSelector, void*);
	long onExportClient(FXObject*, FXSelector, void*);
	long onExportCa(FXObject*, FXSelector, void*);
	long onExportServer(FXObject*, FXSelector, void*);
	long onDeleteRoute(FXObject*, FXSelector, void*);
	void buildServerNodes();
	void setColumns(const std::vector<std::pair<const char*, int>>& cols);

	void reload();
	void showFor(FXTreeItem* item);
	virtual ~RrasWindow() {}
};

FXDEFMAP(RrasWindow) RrasWindowMap[] = {
	FXMAPFUNC(SEL_CHANGED, RrasWindow::ID_TREE, RrasWindow::onTreeChanged),
	FXMAPFUNC(SEL_RIGHTBUTTONRELEASE, RrasWindow::ID_TREE, RrasWindow::onTreeRightClick),
	FXMAPFUNC(SEL_COMMAND, RrasWindow::ID_CONFIGURE, RrasWindow::onConfigure),
	FXMAPFUNC(SEL_UPDATE, RrasWindow::ID_CONFIGURE, RrasWindow::onUpdConfigure),
	FXMAPFUNC(SEL_COMMAND, RrasWindow::ID_DEACTIVATE, RrasWindow::onDeactivate),
	FXMAPFUNC(SEL_UPDATE, RrasWindow::ID_DEACTIVATE, RrasWindow::onUpdDeactivate),
	FXMAPFUNC(SEL_COMMAND, RrasWindow::ID_PROPERTIES, RrasWindow::onProperties),
	FXMAPFUNC(SEL_COMMAND, RrasWindow::ID_REFRESH, RrasWindow::onRefresh),
	FXMAPFUNC(SEL_COMMAND, RrasWindow::ID_ABOUT, RrasWindow::onAbout),
	FXMAPFUNC(SEL_RIGHTBUTTONRELEASE, RrasWindow::ID_LIST, RrasWindow::onListRightClick),
	FXMAPFUNC(SEL_COMMAND, RrasWindow::ID_NEW_ROUTE, RrasWindow::onNewRoute),
	FXMAPFUNCS(SEL_COMMAND, RrasWindow::ID_IN_FILTER, RrasWindow::ID_OUT_FILTER, RrasWindow::onFilter),
	FXMAPFUNC(SEL_COMMAND, RrasWindow::ID_NEW_CLIENT, RrasWindow::onNewClient),
	FXMAPFUNC(SEL_COMMAND, RrasWindow::ID_CLIENT_SETTINGS, RrasWindow::onClientSettings),
	FXMAPFUNC(SEL_COMMAND, RrasWindow::ID_DELETE_CLIENT, RrasWindow::onDeleteClient),
	FXMAPFUNC(SEL_COMMAND, RrasWindow::ID_EXPORT_CLIENT, RrasWindow::onExportClient),
	FXMAPFUNC(SEL_COMMAND, RrasWindow::ID_EXPORT_CA, RrasWindow::onExportCa),
	FXMAPFUNC(SEL_COMMAND, RrasWindow::ID_EXPORT_SERVER, RrasWindow::onExportServer),
	FXMAPFUNC(SEL_COMMAND, RrasWindow::ID_DELETE_ROUTE, RrasWindow::onDeleteRoute),
	FXMAPFUNCS(SEL_COMMAND, RrasWindow::ID_NAT_NEW, RrasWindow::ID_NAT_MAPPINGS, RrasWindow::onNat),
	FXMAPFUNC(SEL_TIMEOUT, RrasWindow::ID_SERVICECHECK, RrasWindow::onServiceCheck),
};
FXIMPLEMENT(RrasWindow, FXMainWindow, RrasWindowMap, ARRAYNUMBER(RrasWindowMap))

RrasWindow::RrasWindow(FXApp* a)
	: FXMainWindow(a, "Routing und RAS", NULL, NULL, DECOR_ALL, 0,0, 900,560) {
	// Symbole aus mprsnap.dll (deutsches Windows 2000 SP4).
	icoRoot = new FXPNGIcon(a, resico_rras_root, IMAGE_NEAREST);
	icoStatus = new FXPNGIcon(a, resico_rras_status, IMAGE_NEAREST);
	icoServerStopped = new FXPNGIcon(a, resico_rras_server_stopped, IMAGE_NEAREST);
	icoServerStarted = new FXPNGIcon(a, resico_rras_server_started, IMAGE_NEAREST);
	icoInfo = new FXPNGIcon(a, resico_key, IMAGE_NEAREST);
	icoNetwork = new FXPNGIcon(a, resico_rras_network, IMAGE_NEAREST);
	for (FXIcon* i : { icoRoot, icoStatus, icoServerStopped, icoServerStarted, icoInfo, icoNetwork }) i->create();

	menubar = new FXMenuBar(this, LAYOUT_SIDE_TOP | LAYOUT_FILL_X);
	console = new mmc::Console(this, ID_REFRESH, ID_ABOUT);
	console->canConnect = true;
	console->treeMenu = [this](FXMenuPane* m) { treeMenu(m); };
	console->listMenu = [this](FXMenuPane* m) { listMenu(m); };
	console->activeList = [this]() { return rightPane->getCurrent() == 1 ? statusList : rightPane->getCurrent() == 2 ? itemList : (mmc::List*)NULL; };
	new FXMenuTitle(menubar, "V&organg", NULL, console->actionMenu());
	new FXMenuTitle(menubar, "&Ansicht", NULL, console->viewPane());
	hilfemenu = new FXMenuPane(this);
	new FXMenuTitle(menubar, "&?", NULL, hilfemenu);
	new FXMenuCommand(hilfemenu, "&Info", NULL, this, ID_ABOUT);

	toolbar = new FXToolBar(this, LAYOUT_SIDE_TOP | LAYOUT_FILL_X | FRAME_RAISED);
	console->toolbar(toolbar);
	new FXToolTip(getApp());

	statusbar = new FXLabel(this, " ", NULL, LABEL_NORMAL | FRAME_SUNKEN | LAYOUT_SIDE_BOTTOM | LAYOUT_FILL_X | JUSTIFY_LEFT, 0,0,0,0, 4,4,2,2);

	FXSplitter* splitter = new FXSplitter(this, LAYOUT_FILL_X | LAYOUT_FILL_Y | SPLITTER_TRACKING);
	FXPacker* treeframe = new FXPacker(splitter, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_Y, 0,0,300,0, 0,0,0,0);
	tree = new FXTreeList(treeframe, this, ID_TREE,
	                      LAYOUT_FILL_X | LAYOUT_FILL_Y | TREELIST_SHOWS_BOXES | TREELIST_SHOWS_LINES | TREELIST_BROWSESELECT | TREELIST_ROOT_BOXES);
	rightPane = new FXSwitcher(splitter, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);

	// Seite 0: Startbildschirm wie im Original
	FXVerticalFrame* welcome = new FXVerticalFrame(rightPane, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 20,20,20,20, 0,12);
	welcome->setBackColor(FXRGB(255,255,255));
	FXHorizontalFrame* head = new FXHorizontalFrame(welcome, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 10,0);
	head->setBackColor(FXRGB(255,255,255));
	FXLabel* infoIcon = new FXLabel(head, "", icoInfo, LAYOUT_TOP);
	infoIcon->setBackColor(FXRGB(255,255,255));
	welcomeTitle = new FXLabel(head, "Willkommen", NULL, JUSTIFY_LEFT | LAYOUT_CENTER_Y);
	welcomeTitle->setBackColor(FXRGB(255,255,255));
	welcomeText = new FXLabel(welcome, "", NULL, JUSTIFY_LEFT | LAYOUT_FILL_X);
	welcomeText->setBackColor(FXRGB(255,255,255));

	// Seite 1: Serverstatus
	FXPacker* listframe = new FXPacker(rightPane, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	statusList = new mmc::List(listframe, this, ID_LIST, LAYOUT_FILL_X | LAYOUT_FILL_Y);
	statusList->appendHeader("Servername", NULL, 130);
	statusList->appendHeader("Servertyp", NULL, 220);
	statusList->appendHeader("Status", NULL, 180);
	statusList->appendHeader("Verwendete Ports", NULL, 110);
	statusList->appendHeader("Ports gesamt", NULL, 90);
	statusList->appendHeader("Betriebszeit (Tage:Std.:Min.)", NULL, 160);

	// Seite 2: Listen der Knoten unterhalb des Servers
	FXPacker* itemframe = new FXPacker(rightPane, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	itemList = new mmc::List(itemframe, this, ID_LIST, LAYOUT_FILL_X | LAYOUT_FILL_Y);
	console->attach(tree, treeframe, itemList);
	console->part("Standardsym&bolleiste", toolbar);
	console->part("&Statusleiste", statusbar);

	rootItem = tree->appendItem(0, "Routing und RAS", icoRoot, icoRoot);
	statusItem = tree->appendItem(rootItem, "Serverstatus", icoStatus, icoStatus);
	serverItem = tree->appendItem(rootItem, hostName() + (remote::active() ? "" : " (lokal)"), icoServerStopped, icoServerStopped);
	tree->expandTree(rootItem);
	tree->setCurrentItem(rootItem);
	tree->selectItem(rootItem);
}

void RrasWindow::create() {
	FXMainWindow::create();
	reload();
	show(PLACEMENT_SCREEN);
	getApp()->addTimeout(this, ID_SERVICECHECK, 300);
}

// Ist ein VPN-Server eingerichtet, muss dessen Dienst laufen: fehlt das
// Paket -> installieren?, steht der Dienst -> starten? Einmal pro
// Sitzung, "Aktualisieren" fragt erneut.
void RrasWindow::checkVpnService() {
	if (serviceAsked || !shown()) return;
	VpnBackend b = vpnFromKeyword(state.vpnBackend);
	if (!state.configured() || b == VPN_NONE) return;
	serviceAsked = true;
	svcprompt::Service svc;
	svc.caption = "Routing und RAS";
	svc.what = std::string("Der VPN-Dienst (") + vpnLabel(b).text() + ")";
	svc.unit = vpnUnit(b, state.vpnName.empty() ? "vpn0" : state.vpnName);
	svc.pkgs = vpnPackages(b);
	svc.missingHint = "Ohne ihn können sich keine RAS-Clients verbinden.";
	svcprompt::Outcome o = svcprompt::ensure(this, svc, rootRunner(), g_haveRoot,
		[this](const char* t) { if (statusbar) statusbar->setText(t); });
	if (o == svcprompt::Unknown) {
		svcprobe::Result r = svcprobe::unitActive(rootRunner(), svc.unit);
		if (!r.ok) ice2kui::error(this, MBOX_OK, "Routing und RAS", "%s",
			svcprobe::message(svc.what, svc.unit, r.detail).c_str());
	}
	if (o == svcprompt::Started || o == svcprompt::Installed || o == svcprompt::InstalledOnly) reload();
}

long RrasWindow::onServiceCheck(FXObject*, FXSelector, void*) {
	checkVpnService();
	return 1;
}

// Unterhalb des Servers erscheinen die Knoten des Originals, sobald
// Routing und RAS aktiviert ist (Namen aus mprsnap.dll: 13, 21).
void RrasWindow::buildServerNodes() {
	for (FXTreeItem* it : { natItem, staticRoutesItem, ipGeneralItem, ipRoutingItem, clientsItem, portsItem, ifacesItem })
		if (it) tree->removeItem(it);
	ifacesItem = portsItem = ipRoutingItem = ipGeneralItem = staticRoutesItem = clientsItem = natItem = nullptr;
	if (!state.configured()) return;
	ifacesItem = tree->appendItem(serverItem, "Routingschnittstellen", icoNetwork, icoNetwork);
	portsItem = tree->appendItem(serverItem, "Ports", icoStatus, icoStatus);
	// "RAS-Clients" (mprsnap.dll, Text 20) -- hier die Peers bzw. Benutzer
	// des eingerichteten VPN-Dienstes.
	if (state.role == ROLE_VPN) clientsItem = tree->appendItem(serverItem, "RAS-Clients", icoNetwork, icoNetwork);
	ipRoutingItem = tree->appendItem(serverItem, "IP-Routing", icoNetwork, icoNetwork);
	ipGeneralItem = tree->appendItem(ipRoutingItem, "Allgemein", icoNetwork, icoNetwork);
	staticRoutesItem = tree->appendItem(ipRoutingItem, "Statische Routen", icoNetwork, icoNetwork);
	natItem = tree->appendItem(ipRoutingItem, ice2kedition::tools() >= ice2kedition::Srv03 ? "NAT/Basisfirewall" : "Netzwerkadressübersetzung (NAT)", icoNetwork, icoNetwork);
	tree->expandTree(serverItem);
	tree->expandTree(ipRoutingItem);
}

void RrasWindow::setColumns(const std::vector<std::pair<const char*, int>>& cols) {
	while (itemList->getNumHeaders() > 0) itemList->removeHeader(0);
	for (auto& c : cols) itemList->appendHeader(c.first, NULL, c.second);
	itemList->clearItems();
}

void RrasWindow::reload() {
	state = readState();
	// Serverstatusliste
	statusList->clearItems();
	// Zustandstexte wie mprsnap.dll (102 "Beendet", 105 "Gestartet",
	// 97 "%s (nicht konfiguriert)").
	FXString status = state.configured()
		? (state.forwarding ? FXString("Gestartet") : FXString("Beendet"))
		: FXString("Beendet (nicht konfiguriert)");
	// Symbol des Serverknotens wie im Original je nach Zustand.
	FXIcon* srvIcon = (state.configured() && state.forwarding) ? icoServerStarted : icoServerStopped;
	serverItem->setOpenIcon(srvIcon);
	serverItem->setClosedIcon(srvIcon);
	tree->updateItem(serverItem);
	statusList->appendItem(hostName() + "\t" + serverType() + "\t" + status + "\t-\t-\t-", srvIcon, srvIcon);
	statusbar->setText(state.configured()
		? FXString(" ") + roleLabel(state.role) + (state.forwarding ? ", IP-Weiterleitung aktiv" : ", IP-Weiterleitung aus")
		: FXString(" Routing und RAS ist auf diesem Server nicht konfiguriert."));
	mmc::Console::Path path = console->currentPath();
	buildServerNodes();
	console->restore(path);
}

void RrasWindow::showFor(FXTreeItem* item) {
	if (item == statusItem) { rightPane->setCurrent(1); return; }
	if (item && (item == ifacesItem || item == portsItem || item == ipGeneralItem || item == staticRoutesItem || item == clientsItem || item == natItem)) {
		rightPane->setCurrent(2);
		shownRoutes.clear();
		shownClients.clear();
		if (item == clientsItem) {
			setColumns({ { "Name", 220 }, { "Typ", 180 }, { "Details", 300 } });
			shownClients = listVpnClients(state);
			FXString typeName = state.vpnBackend == "wireguard" ? "WireGuard-Peer"
			                  : state.vpnBackend == "openvpn" ? "OpenVPN-Zertifikat" : "EAP-Benutzer";
			for (auto& c : shownClients)
				itemList->appendItem(FXString(c.name.c_str()) + "\t" + typeName + "\t" + c.detail.c_str(), icoNetwork, icoNetwork);
			statusbar->setText(" Rechtsklick in die Liste: Neuen Client anlegen oder einen Client löschen.");
			return;
		}
		if (item == natItem) {
			setColumns({ { "Schnittstelle", 180 }, { "Typ", 160 }, { "IP-Adresse", 140 }, { "SNAT-Pool", 170 }, { "Basisfirewall", 100 }, { "Weiterleitungen", 110 } });
			const nat::Config c = loadNat();
			const std::vector<IfaceInfo> have = listInterfaces();
			shownNat.clear();
			for (auto& i : c.ifaces) {
				std::string address = "(fehlt)";
				for (auto& h : have) if (h.name == i.name) address = h.address.empty() ? "-" : h.address;
				int n = 0;
				for (auto& p : c.ports) n += p.iface == i.name && p.on;
				itemList->appendItem((i.name + "\t" + nat::kindText(i.kind) + "\t" + address + "\t" + (i.kind != nat::PUBLIC ? "-" : i.poolFirst.empty() ? "Masquerade" : i.poolFirst + (i.poolLast.empty() ? "" : "-" + i.poolLast)) + "\t" + (i.kind == nat::PRIVATE ? "-" : i.guarded() ? "aktiviert" : "aus") + "\t" + (i.kind == nat::PRIVATE ? "-" : std::to_string(n))).c_str(), icoNetwork, icoNetwork);
				shownNat.push_back(i.name);
			}
			statusbar->setText(c.active() ? " Adressübersetzung aktiv" : " Rechtsklick auf den Knoten: Neue Schnittstelle... Die öffentliche Schnittstelle führt ins Internet.");
			return;
		}
		if (item == ifacesItem) {
			// Spalten wie mprsnap.dll (14-17); Typ und Verbindungsstatus mit den
			// Werten aus ipsnap.dll (4004/4006, 4008/4010).
			setColumns({ { "Schnittstelle", 200 }, { "Typ", 160 }, { "Status", 120 }, { "Status der Verbindung", 160 } });
			for (auto& i : listInterfaces())
				itemList->appendItem(FXString(i.name.c_str()) + "\t" + i.type.c_str() + "\t" +
				                     (i.up ? "Aktiviert" : "Deaktiviert") + "\t" + (i.running ? "Verbindung hergestellt" : "Verbindung getrennt"),
				                     icoNetwork, icoNetwork);
			statusbar->setText(" LAN-Schnittstellen und Schnittstellen für Wählen bei Bedarf");
		} else if (item == portsItem) {
			setColumns({ { "Name", 220 }, { "Gerät", 200 }, { "Status", 220 } });
			VpnConfig c;
			c.backend = state.vpnBackend == "wireguard" ? VPN_WIREGUARD : state.vpnBackend == "openvpn" ? VPN_OPENVPN
			          : state.vpnBackend == "strongswan" ? VPN_STRONGSWAN : VPN_NONE;
			c.name = state.vpnName;
			for (auto& p : listVpnPorts(c))
				itemList->appendItem(FXString(p.name.c_str()) + "\t" + p.device.c_str() + "\t" + p.status.c_str(), icoNetwork, icoNetwork);
			statusbar->setText(state.role == ROLE_VPN
				? FXString(" VPN-Server: ") + state.vpnBackend.c_str() + ", Netzwerk " + state.vpnSubnet.c_str() + ", Port " + state.vpnPort.c_str()
				: FXString(" Es ist kein VPN-Server eingerichtet. Einwählanschlüsse (Modem/ISDN) sind nicht umgesetzt."));
		} else if (item == ipGeneralItem) {
			setColumns({ { "Schnittstelle", 200 }, { "Typ", 160 }, { "IP-Adresse", 180 }, { "Verwaltungsstatus", 130 }, { "Betriebsstatus", 130 } });
			for (auto& i : listInterfaces())
				itemList->appendItem(FXString(i.name.c_str()) + "\t" + i.type.c_str() + "\t" +
				                     (i.address.empty() ? FXString("-") : FXString(i.address.c_str())) + "\t" +
				                     (i.up ? "Aktiviert" : "Deaktiviert") + "\t" + (i.running ? "Betriebsbereit" : "Nicht betriebsbereit"),
				                     icoNetwork, icoNetwork);
			statusbar->setText(" IP-Schnittstellen dieses Servers");
		} else {
			setColumns({ { "Ziel", 150 }, { "Netzwerkmaske", 140 }, { "Gateway", 150 }, { "Schnittstelle", 140 }, { "Metrik", 70 } });
			shownRoutes = listRoutes();
			for (auto& r : shownRoutes)
				itemList->appendItem(FXString(r.dest.c_str()) + "\t" + r.mask.c_str() + "\t" +
				                     (r.gateway.empty() ? FXString("Direkt verbunden") : FXString(r.gateway.c_str())) + "\t" +
				                     r.iface.c_str() + "\t" + FXString(std::to_string(r.metric).c_str()),
				                     icoNetwork, icoNetwork);
			statusbar->setText(" Rechtsklick in die Liste: Neue Statische Route anlegen oder eine Route löschen.");
		}
		return;
	}
	rightPane->setCurrent(0);
	if (item == serverItem) {
		welcomeTitle->setText(state.configured() ? "Routing und RAS ist aktiviert" : "Den Routing- und RAS-Server konfigurieren");
		welcomeText->setText(state.configured()
			? FXString("Dieser Server ist eingerichtet als: ") + roleLabel(state.role) + ".\n\n"
			  "Klicken Sie im Menü \"Vorgang\" auf \"Routing und RAS deaktivieren\", um die\n"
			  "Weiterleitung wieder abzuschalten."
			// Texte 301 und 302 aus mprsnap.dll.
			: FXString("Klicken Sie im Menü \"Vorgang\" auf \"Routing und RAS konfigurieren und aktivieren\",\n"
			  "um Routing und RAS einzurichten.\n\n"
			  "Weitere Informationen bezüglich der Einrichtung eines Routing- und RAS-Servers finden\n"
			  "Sie in der Onlinehilfe.\n\n"
			  "Zur Wahl stehen Internetverbindungsserver (NAT), VPN-Server, Netzwerkrouter und\n"
			  "manuell konfigurierter Server."));
		return;
	}
	welcomeTitle->setText("Willkommen");
	// Text 291 aus mprsnap.dll; der zweite Absatz weicht ab, weil es hier
	// (noch) kein "Server hinzufügen" gibt.
	welcomeText->setText("Routing und RAS bietet integriertes Multiprotokollrouting, Remotezugriff- und\n"
	                     "VPN-Funktionalität.\n\n"
	                     "Wählen Sie links den Server aus, um ihn zu konfigurieren, oder \"Serverstatus\",\n"
	                     "um seinen Zustand zu sehen.");
}

long RrasWindow::onTreeChanged(FXObject*, FXSelector, void*) {
	showFor(tree->getCurrentItem());
	return 1;
}

void RrasWindow::treeMenu(FXMenuPane* menu) {
	FXTreeItem* item = tree->getCurrentItem();
	if (item == serverItem) {
		new FXMenuCommand(menu, "Routing und RAS k&onfigurieren und aktivieren", NULL, this, ID_CONFIGURE);
		new FXMenuCommand(menu, "Routing und RAS &deaktivieren", NULL, this, ID_DEACTIVATE);
		new FXMenuCommand(menu, "&Eigenschaften", NULL, this, ID_PROPERTIES);
	} else if (item && item == clientsItem) {
		new FXMenuCommand(menu, "&Neuer Client...", NULL, this, ID_NEW_CLIENT);
		new FXMenuCommand(menu, "&Angaben für Clients...", NULL, this, ID_CLIENT_SETTINGS);
		if (!caCertificatePath(state).empty()) {
			new FXMenuSeparator(menu);
			new FXMenuCommand(menu, "&CA-Zertifikat exportieren...", NULL, this, ID_EXPORT_CA);
			new FXMenuCommand(menu, "&Serverzertifikat exportieren...", NULL, this, ID_EXPORT_SERVER);
		}
	} else if (item && item == staticRoutesItem) {
		new FXMenuCommand(menu, "Neue &Statische Route...", NULL, this, ID_NEW_ROUTE);
	} else if (item && item == natItem) {
		new FXMenuCommand(menu, "&Neue Schnittstelle...", NULL, this, ID_NAT_NEW);
	}
}

long RrasWindow::onTreeRightClick(FXObject*, FXSelector, void* ptr) { return console->treeRightClick(ptr); }

long RrasWindow::onUpdConfigure(FXObject* sender, FXSelector, void*) {
	sender->handle(this, FXSEL(SEL_COMMAND, state.configured() ? ID_DISABLE : ID_ENABLE), NULL);
	return 1;
}

long RrasWindow::onUpdDeactivate(FXObject* sender, FXSelector, void*) {
	sender->handle(this, FXSEL(SEL_COMMAND, state.configured() ? ID_ENABLE : ID_DISABLE), NULL);
	return 1;
}

long RrasWindow::onConfigure(FXObject*, FXSelector, void*) {
	if (!g_haveRoot) {
		ice2kui::error(this, MBOX_OK, "Routing und RAS", "Ohne Root-Rechte kann nichts geändert werden.");
		return 1;
	}
	ConfigureDialog dlg(this);
	if (!dlg.execute(PLACEMENT_OWNER)) return 1;
	FXString errorMsg;
	RrasState st = state;
	st.role = dlg.role();
	std::string vpnNote;
	if (st.role == ROLE_INTERNET) {
		std::vector<nat::Choice> ifaces;
		std::string preferred, name;
		for (auto& i : listInterfaces()) if (i.name != "lo") ifaces.push_back({ i.name, i.address.empty() ? "-" : i.address });
		for (auto& r : listRoutes()) if (r.dest == "0.0.0.0" && preferred.empty()) preferred = r.iface;
		bool firewall = false;
		ice2kui::dialogTitle() = "Routing und RAS";
		if (!nat::chooseInternet(this, ifaces, preferred, name, firewall)) return 1;
		nat::Config c = loadNat();
		c.remove(name);
		nat::Iface pub;
		pub.name = name; pub.kind = nat::PUBLIC; pub.firewall = firewall;
		c.ifaces.push_back(pub);
		if (firewall) {
			const FXuint a = ice2kui::question(this, MBOX_YES_NO_CANCEL, "Routing und RAS", "Die Basisfirewall sperrt auf %s alle Verbindungen von außen, auch SSH.\nVerwalten Sie diesen Server über %s, verlieren Sie sonst den Zugriff.\n\nSoll SSH (TCP-Port 22) offen bleiben?", name.c_str(), name.c_str());
			if (a == MBOX_CLICKED_CANCEL) return 1;
			if (a == MBOX_CLICKED_YES) { nat::Port p; p.iface = name; p.port = "22"; p.text = "SSH"; c.ports.push_back(p); }
		}
		if (!saveNat(c)) return 1;
		vpnNote = "Die Adressübersetzung über " + name + " ist eingerichtet. Tragen Sie bei den Computern im\nprivaten Netz (oder im DHCP) die private Adresse dieses Servers als Standardgateway ein.";
	}
	if (st.role == ROLE_VPN) {
		VpnSetupDialog vdlg(this);
		if (!vdlg.execute(PLACEMENT_OWNER)) return 1;
		VpnConfig c = vdlg.config();
		if (!svcprompt::ensurePackages(this, "Routing und RAS", std::string("den VPN-Server (") + vpnLabel(c.backend).text() + ")",
		        vpnPackages(c.backend), rootRunner(), g_haveRoot,
		        [this](const char* t) { if (statusbar) statusbar->setText(t); }))
			return 1;
		if (!setupVpn(c, vdlg.createPki(), vpnNote, errorMsg)) {
			ice2kui::error(this, MBOX_OK, "VPN-Server", "%s", errorMsg.text());
			return 1;
		}
		// Ohne offene Ports nützt der beste VPN-Dienst nichts -- wie im
		// Original nachfragen, statt stillschweigend Regeln zu setzen.
		std::vector<std::string> ports;
		FXString portText;
		if (c.backend == VPN_WIREGUARD) { ports = { "udp " + c.port }; portText = FXString("UDP ") + c.port.c_str(); }
		else if (c.backend == VPN_OPENVPN) { ports = { "udp " + c.port }; portText = FXString("UDP ") + c.port.c_str(); }
		else { ports = { "udp 500", "udp 4500", "esp" }; portText = "UDP 500 und UDP 4500 sowie das Protokoll ESP"; }
		if (ice2kui::question(this, MBOX_YES_NO, "Routing und RAS",
		        "Für %s werden %s benötigt.\n\n"
		        "Sollen diese Ports in der Firewall geöffnet werden?",
		        vpnLabel(c.backend).text(), portText.text()) == MBOX_CLICKED_YES &&
		    svcprompt::ensurePackages(this, "Routing und RAS", "die Firewall-Regeln", { "nftables" }, rootRunner(), g_haveRoot)) {
			FXString e;
			if (!openVpnPorts(ports, e))
				ice2kui::error(this, MBOX_OK, "Routing und RAS", "Die Ports konnten nicht geöffnet werden:\n\n%s", e.text());
			else
				vpnNote += (vpnNote.empty() ? "" : "\n\n") + std::string("Freigegeben: ") + portText.text() + ".";
		}
		st.vpnBackend = vpnKeyword(c.backend);
		st.vpnName = c.name;
		st.vpnPort = c.port;
		st.vpnSubnet = c.subnet;
		st.vpnServerIp = c.serverIp;
	}
	if (!applyForwarding(true, errorMsg) || !writeState(st, errorMsg)) {
		ice2kui::error(this, MBOX_OK, "Routing und RAS", "%s", errorMsg.text());
		reload();
		return 1;
	}
	// Damit Routen und Filter einen Neustart überstehen.
	{
		FXString e;
		if (installRrasUnit(e)) {
			std::string note;
			enableRrasUnit(true, note);
			if (!note.empty()) vpnNote += (vpnNote.empty() ? "" : "\n\n") + note;
		} else {
			vpnNote += (vpnNote.empty() ? "" : "\n\n") + std::string(e.text());
		}
	}
	// Gemerkte Paketfilter wieder laden.
	{
		std::vector<PacketFilter> f = loadFilters();
		if (!f.empty()) { FXString e; applyFilters(f, e); }
		const nat::Config n = loadNat();
		if (n.active() && st.role != ROLE_INTERNET) { FXString e; std::string w; applyNat(n, e, w); }
	}
	// Gemerkte statische Routen wieder setzen (der Kernel hat sie nach
	// einem Neustart nicht mehr).
	for (auto& spec : storedRouteLines()) {
		std::vector<FXString> args = { FXString("ip"), FXString("route"), FXString("replace") };
		std::istringstream iss(spec);
		std::string tok;
		while (iss >> tok) args.push_back(FXString(tok.c_str()));
		std::string out;
		runAsRootCaptured(args, out);
	}
	reload();
	FXString msg = "Routing und RAS wurde aktiviert.\n\nDie IP-Weiterleitung ist eingeschaltet und bleibt es auch nach einem Neustart.";
	if (!vpnNote.empty()) msg += FXString("\n\n") + vpnNote.c_str();
	ice2kui::information(this, MBOX_OK, "Routing und RAS", "%s", msg.text());
	return 1;
}

long RrasWindow::onDeactivate(FXObject*, FXSelector, void*) {
	if (ice2kui::question(this, MBOX_YES_NO, "Routing und RAS",
	        "Möchten Sie Routing und RAS wirklich deaktivieren?\n\n"
	        "Die IP-Weiterleitung und die Adressübersetzung werden abgeschaltet.") != MBOX_CLICKED_YES) return 1;
	FXString errorMsg;
	RrasState st = state;
	st.role = ROLE_NONE;
	std::string note;
	enableRrasUnit(false, note);
	// Übersetzung und Basisfirewall abschalten; die Einstellungen bleiben
	{ std::string out; runAsRootCaptured({ FXString("nft"), FXString("delete"), FXString("table"), FXString("inet"), FXString("ice2k_nat") }, out); }
	if (!applyForwarding(false, errorMsg) || !writeState(st, errorMsg))
		ice2kui::error(this, MBOX_OK, "Routing und RAS", "%s", errorMsg.text());
	reload();
	return 1;
}

long RrasWindow::onProperties(FXObject*, FXSelector, void*) {
	ServerPropertiesDialog dlg(this, hostName(), state);
	if (!dlg.execute(PLACEMENT_OWNER)) return 1;
	// VPN- und Internetverbindungsserver sind ebenfalls Router: nichts zu ändern
	const bool other = state.role != ROLE_ROUTER_LAN && state.role != ROLE_ROUTER_DIALUP && state.role != ROLE_NONE;
	if (dlg.role() == state.role || (other && dlg.role() != ROLE_NONE)) return 1;
	if (!g_haveRoot) {
		ice2kui::error(this, MBOX_OK, "Routing und RAS", "Ohne Root-Rechte kann nichts geändert werden.");
		return 1;
	}
	FXString errorMsg;
	RrasState st = state;
	st.role = dlg.role();
	if (!applyForwarding(st.role != ROLE_NONE, errorMsg) || !writeState(st, errorMsg))
		ice2kui::error(this, MBOX_OK, "Routing und RAS", "%s", errorMsg.text());
	reload();
	return 1;
}

void RrasWindow::listMenu(FXMenuPane* menu) {
	FXTreeItem* item = tree->getCurrentItem();
	const int row = console->list() ? console->list()->currentRow() : -1;
	if (!item || row < 0) return;
	if (item == ifacesItem || item == ipGeneralItem) {
		// Ein-/Ausgabefilter wie im Original.
		new FXMenuCommand(menu, "&Eingabefilter...", NULL, this, ID_IN_FILTER);
		new FXMenuCommand(menu, "&Ausgabefilter...", NULL, this, ID_OUT_FILTER);
	} else if (item == clientsItem && row < (int)shownClients.size()) {
		new FXMenuCommand(menu, "&Konfiguration exportieren...", NULL, this, ID_EXPORT_CLIENT);
		new FXMenuCommand(menu, "&Löschen", NULL, this, ID_DELETE_CLIENT);
	} else if (item == natItem && row < (int)shownNat.size()) {
		new FXMenuCommand(menu, "&Zuordnungen anzeigen...", NULL, this, ID_NAT_MAPPINGS);
		new FXMenuCommand(menu, "&Löschen", NULL, this, ID_NAT_DELETE);
		new FXMenuCommand(menu, "&Eigenschaften", NULL, this, ID_NAT_PROPS);
	} else if (item == staticRoutesItem && row < (int)shownRoutes.size()) {
		new FXMenuCommand(menu, "&Löschen", NULL, this, ID_DELETE_ROUTE);
	}
}

long RrasWindow::onListRightClick(FXObject*, FXSelector, void* ptr) { return console->listRightClick(ptr); }

bool RrasWindow::saveNat(const nat::Config& c) {
	if (!svcprompt::ensurePackages(this, "Routing und RAS", "die Adressübersetzung", { "nftables" }, rootRunner(), g_haveRoot)) return false;
	FXString error;
	std::string warning;
	getApp()->beginWaitCursor();
	const bool ok = applyNat(c, error, warning);
	getApp()->endWaitCursor();
	if (!ok) ice2kui::error(this, MBOX_OK, "Routing und RAS", "%s", error.text());
	else if (!warning.empty()) ice2kui::warning(this, MBOX_OK, "Routing und RAS", "%s", warning.c_str());
	return ok;
}

long RrasWindow::onNat(FXObject*, FXSelector sel, void*) {
	using namespace ice2kui;
	const FXuint id = FXSELID(sel);
	dialogTitle() = "Adressübersetzung";
	if (!g_haveRoot) { error(this, MBOX_OK, "Routing und RAS", "Ohne Root-Rechte kann nichts geändert werden."); return 1; }
	nat::Config c = loadNat();
	const int row = itemList->currentRow();
	const std::string name = id != ID_NAT_NEW && row >= 0 && row < (int)shownNat.size() ? shownNat[row] : "";
	if (id == ID_NAT_NEW) {
		// Alle Schnittstellen, die noch nicht dabei sind
		std::vector<IfaceInfo> have;
		for (auto& i : listInterfaces()) if (i.name != "lo" && !c.find(i.name)) have.push_back(i);
		if (have.empty()) { information(this, MBOX_OK, "Adressübersetzung", "Alle Schnittstellen dieses Servers sind schon eingetragen."); return 1; }
		std::string pick;
		{
			Dlg d(this, "Neue Schnittstelle");
			mmc::List* l;
			d.okCancel([&] { const int k = l->currentRow(); if (k < 0) return d.fail("Wählen Sie eine Schnittstelle."); pick = have[k].name; return true; });
			text(&d, "Für welche Schnittstelle soll die Adressübersetzung gelten?");
			l = listBox(&d, 140, { { "Schnittstelle", 170 }, { "IP-Adresse", 200 } });
			for (auto& i : have) l->appendItem((i.name + "\t" + (i.address.empty() ? "-" : i.address)).c_str(), icoNetwork, icoNetwork);
			l->selectRow(0);
			if (!d.execute(PLACEMENT_OWNER)) return 1;
		}
		if (nat::editIface(this, c, pick)) saveNat(c);
	} else if (name.empty()) return 1;
	else if (id == ID_NAT_PROPS) { if (nat::editIface(this, c, name)) saveNat(c); }
	else if (id == ID_NAT_DELETE) {
		if (question(this, MBOX_YES_NO, "Adressübersetzung", "Möchten Sie %s wirklich aus der Adressübersetzung entfernen?\n\nAuch die Weiterleitungen dieser Schnittstelle werden gelöscht.", name.c_str()) != MBOX_CLICKED_YES) return 1;
		c.remove(name);
		saveNat(c);
	} else {
		if (!svcprompt::ensurePackages(this, "Routing und RAS", "die Anzeige der Zuordnungen", { "conntrack" }, rootRunner(), g_haveRoot)) return 1;
		std::string out;
		Dlg d(this, "Zuordnungstabelle der Netzwerkadressübersetzung");
		mmc::List* l = listBox(&d, 300, { { "Protokoll", 65 }, { "Richtung", 75 }, { "Private Adresse", 110 }, { "Port", 55 }, { "Öffentliche Adresse", 120 }, { "Port", 55 }, { "Remoteadresse", 115 }, { "Port", 55 }, { "Zustand", 100 } }, 0);
		auto fill = [&] {
			out.clear();
			runAsRootCaptured({ FXString("sh"), FXString("-c"), FXString("conntrack -L 2>/dev/null") }, out);
			l->clearItems();
			for (auto& m : nat::mappings(out)) l->appendItem((m.proto + "\t" + m.direction + "\t" + m.inside + "\t" + m.insidePort + "\t" + m.outside + "\t" + m.outsidePort + "\t" + m.remote + "\t" + m.remotePort + "\t" + m.state).c_str());
		};
		new FXFrame(&d, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,770,1);
		FXHorizontalFrame* b = d.buttons();
		d.button(b, "Schließen", [&] { d.finish(true); }, BUTTON_DEFAULT | BUTTON_INITIAL);
		d.button(b, "&Aktualisieren", fill);
		fill();
		d.execute(PLACEMENT_OWNER);
		return 1;
	}
	showFor(tree->getCurrentItem());
	return 1;
}

// Setzt die Route sofort und merkt sie sich, damit sie beim naechsten
// Aktivieren wieder gesetzt werden kann -- der Kernel vergisst Routen
// beim Neustart.
long RrasWindow::onNewRoute(FXObject*, FXSelector, void*) {
	if (!g_haveRoot) { ice2kui::error(this, MBOX_OK, "Routing und RAS", "Ohne Root-Rechte kann nichts geändert werden."); return 1; }
	StaticRouteDialog dlg(this, listInterfaces());
	if (!dlg.execute(PLACEMENT_OWNER)) return 1;
	std::string spec = dlg.routeSpec();
	std::string out;
	std::vector<FXString> args = { FXString("ip"), FXString("route"), FXString("add") };
	std::istringstream iss(spec);
	std::string tok;
	while (iss >> tok) args.push_back(FXString(tok.c_str()));
	if (runAsRootCaptured(args, out) != 0) {
		ice2kui::error(this, MBOX_OK, "Statische Route", "Die Route konnte nicht gesetzt werden:\n\n%s", svcprobe::trimmed(out).c_str());
		return 1;
	}
	std::vector<std::string> lines = storedRouteLines();
	lines.push_back(spec);
	FXString errorMsg;
	if (!storeRouteLines(lines, errorMsg))
		ice2kui::warning(this, MBOX_OK, "Statische Route",
			"Die Route ist gesetzt, konnte aber nicht dauerhaft gespeichert werden:\n\n%s", errorMsg.text());
	showFor(tree->getCurrentItem());
	return 1;
}

long RrasWindow::onDeleteRoute(FXObject*, FXSelector, void*) {
	int idx = itemList->currentRow();
	if (idx < 0 || idx >= (int)shownRoutes.size()) return 1;
	const RouteInfo& r = shownRoutes[idx];
	if (ice2kui::question(this, MBOX_YES_NO, "Statische Route",
	        "Möchten Sie die Route zu %s wirklich löschen?", r.dest.c_str()) != MBOX_CLICKED_YES) return 1;
	int bits = maskToPrefix(r.mask);
	std::string dest = r.dest + "/" + std::to_string(bits < 0 ? 32 : bits);
	std::vector<FXString> args = { FXString("ip"), FXString("route"), FXString("del"), FXString(dest.c_str()) };
	if (!r.gateway.empty()) { args.push_back("via"); args.push_back(FXString(r.gateway.c_str())); }
	if (!r.iface.empty()) { args.push_back("dev"); args.push_back(FXString(r.iface.c_str())); }
	std::string out;
	if (runAsRootCaptured(args, out) != 0) {
		ice2kui::error(this, MBOX_OK, "Statische Route", "Die Route konnte nicht gelöscht werden:\n\n%s", svcprobe::trimmed(out).c_str());
		return 1;
	}
	// Auch aus der gespeicherten Liste nehmen.
	std::vector<std::string> keep;
	for (auto& l : storedRouteLines()) if (l.compare(0, dest.size(), dest) != 0) keep.push_back(l);
	FXString errorMsg;
	storeRouteLines(keep, errorMsg);
	showFor(tree->getCurrentItem());
	return 1;
}

// Ein-/Ausgabefilter der markierten Schnittstelle.
long RrasWindow::onFilter(FXObject* , FXSelector sel, void*) {
	bool input = FXSELID(sel) == ID_IN_FILTER;
	int idx = itemList->currentRow();
	if (idx < 0) return 1;
	std::string iface = itemList->rowText(idx).section('\t', 0).text();
	std::vector<PacketFilter> all = loadFilters(), mine, others;
	for (auto& f : all) {
		if (f.iface == iface && f.input == input) mine.push_back(f);
		else others.push_back(f);
	}
	FilterListDialog dlg(this, iface, input, mine);
	if (!dlg.execute(PLACEMENT_OWNER)) return 1;
	if (!g_haveRoot) { ice2kui::error(this, MBOX_OK, "Routing und RAS", "Ohne Root-Rechte kann nichts geändert werden."); return 1; }
	std::vector<PacketFilter> result = others;
	for (auto& f : dlg.result()) result.push_back(f);
	if (!svcprompt::ensurePackages(this, "Routing und RAS", "die IP-Filter", { "nftables" }, rootRunner(), g_haveRoot)) return 1;
	FXString errorMsg;
	if (!saveFilters(result, errorMsg))
		ice2kui::error(this, MBOX_OK, input ? "Eingabefilter" : "Ausgabefilter", "%s", errorMsg.text());
	return 1;
}

// Öffentliche Adresse, Firmennetze und DNS für die Clientkonfiguration.
// force: auch fragen, wenn die Angaben schon da sind
bool RrasWindow::clientSettings(bool force) {
	if (!force && !state.clientNet.empty()) return true;
	vpnclient::Net n = state.clientNet;
	if (n.empty()) {      // Vorschläge aus dem Server
		std::string addr, out;
		rootShell("ip -4 -o addr show", addr);
		n.lans = vpnclient::localNets(addr, state.vpnSubnet);
		// DNS: dieser Server, wenn er selbst antwortet, sonst sein eigener Eintrag
		rootShell("if ss -lunH 'sport = :53' | grep -v '127\\.' | grep -q .; then ip -4 route get 192.0.2.1 | sed -n 's/.* src \\([0-9.]*\\).*/\\1/p'; else sed -n 's/^nameserver \\([0-9.]*\\)$/\\1/p' /etc/resolv.conf | grep -v '^127\\.'; fi", out);
		for (auto& d : vpnclient::words(out)) if (vpnclient::ipv4(d)) n.dns.push_back(d);
		out.clear();
		rootShell("d=$(hostname -d); [ -n \"$d\" ] || d=$(testparm -s --parameter-name=realm 2>/dev/null </dev/null | tr A-Z a-z); echo \"$d\"", out);
		out = svcprobe::trimmed(out);
		if (vpnclient::hostName(out)) n.domain = out;
	}
	ice2kui::Dlg d(this, "Angaben für Clients");
	FXTextField *end = nullptr, *lans = nullptr, *dns = nullptr, *domain = nullptr;
	d.okCancel([&] {
		n.endpoint = ice2kui::trimmed(end->getText()); n.lans = vpnclient::words(lans->getText().text()); n.dns = vpnclient::words(dns->getText().text()); n.domain = ice2kui::trimmed(domain->getText());
		const std::string bad = vpnclient::problem(n, state.vpnSubnet);
		if (!bad.empty()) return d.fail(bad);
		return !vpnclient::privateAddress(n.endpoint) || ice2kui::question(&d, MBOX_YES_NO, "Angaben für Clients",
			"%s ist eine interne Adresse. Von außen ist der Server darüber nicht erreichbar.\n\nMöchten Sie sie trotzdem verwenden?", n.endpoint.c_str()) == MBOX_CLICKED_YES;
	});
	new FXFrame(&d, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,430,1);
	ice2kui::text(&d, "Diese Angaben stehen in jeder Clientkonfiguration, die Sie ab jetzt erstellen.\nSchon verteilte Dateien ändern sich nicht.");
	ice2kui::text(&d, "&Öffentliche Adresse dieses Servers (Name oder IP-Adresse):"); end = ice2kui::field(&d, n.endpoint);
	ice2kui::text(&d, "&Netze, die Clients erreichen sollen:"); lans = ice2kui::field(&d, vpnclient::joined(n.lans));
	ice2kui::text(&d, "&DNS-Server:"); dns = ice2kui::field(&d, vpnclient::joined(n.dns));
	ice2kui::text(&d, "DNS-D&omäne:"); domain = ice2kui::field(&d, n.domain);
	d.focus(end);
	if (!d.execute(PLACEMENT_OWNER)) return false;
	FXString errorMsg;
	RrasState st = state;
	st.clientNet = n;
	if (!writeState(st, errorMsg)) { ice2kui::error(this, MBOX_OK, "Angaben für Clients", "%s", errorMsg.text()); return false; }
	state = st;
	return true;
}
long RrasWindow::onClientSettings(FXObject*, FXSelector, void*) {
	if (!g_haveRoot) { ice2kui::error(this, MBOX_OK, "Routing und RAS", "Ohne Root-Rechte kann nichts geändert werden."); return 1; }
	clientSettings(true);
	return 1;
}

// Neuer Peer (WireGuard), neues Clientzertifikat (OpenVPN) oder neuer
// EAP-Benutzer (strongSwan).
long RrasWindow::onNewClient(FXObject*, FXSelector, void*) {
	if (!g_haveRoot) { ice2kui::error(this, MBOX_OK, "Routing und RAS", "Ohne Root-Rechte kann nichts geändert werden."); return 1; }
	if (!clientSettings(false)) return 1;
	bool needPassword = state.vpnBackend == "strongswan";
	FXString backendLabel = state.vpnBackend == "wireguard" ? "WireGuard" : state.vpnBackend == "openvpn" ? "OpenVPN" : "strongSwan";
	NewVpnClientDialog dlg(this, backendLabel, needPassword);
	if (!dlg.execute(PLACEMENT_OWNER)) return 1;
	std::string config;
	FXString errorMsg;
	getApp()->beginWaitCursor();
	bool ok = addVpnClient(state, dlg.name(), dlg.password(), config, errorMsg);
	getApp()->endWaitCursor();
	if (!ok) { ice2kui::error(this, MBOX_OK, "Neuer Client", "%s", errorMsg.text()); return 1; }
	showFor(tree->getCurrentItem());
	if (!config.empty()) {
		std::string file = dlg.name() + (state.vpnBackend == "wireguard" ? ".conf" : ".ovpn");
		ClientConfigDialog cfg(this, FXString("Clientkonfiguration für ") + dlg.name().c_str(), config, file);
		cfg.execute(PLACEMENT_OWNER);
	} else {
		ice2kui::information(this, MBOX_OK, "Neuer Client", "Der Benutzer wurde angelegt.");
	}
	return 1;
}

long RrasWindow::onDeleteClient(FXObject*, FXSelector, void*) {
	int idx = itemList->currentRow();
	if (idx < 0 || idx >= (int)shownClients.size()) return 1;
	if (ice2kui::question(this, MBOX_YES_NO, "Client löschen",
	        "Möchten Sie den Client \"%s\" wirklich löschen?", shownClients[idx].name.c_str()) != MBOX_CLICKED_YES) return 1;
	FXString errorMsg;
	if (!removeVpnClient(state, shownClients[idx], errorMsg))
		ice2kui::error(this, MBOX_OK, "Client löschen", "%s", errorMsg.text());
	showFor(tree->getCurrentItem());
	return 1;
}

// Alles, was eine Gegenstelle braucht: bei OpenVPN die fertige
// .ovpn-Datei, bei WireGuard der Peer-Eintrag (der private Schlüssel des
// Clients wird bewusst nicht gespeichert), bei strongSwan der Hinweis auf
// Benutzer und CA.
long RrasWindow::onExportClient(FXObject*, FXSelector, void*) {
	int idx = itemList->currentRow();
	if (idx < 0 || idx >= (int)shownClients.size()) return 1;
	if (g_haveRoot && !clientSettings(false)) return 1;
	const VpnClient c = shownClients[idx];
	FXString errorMsg;
	if (state.vpnBackend == "openvpn") {
		std::string config;
		if (!buildOvpnProfile(state, c.name, config, errorMsg)) {
			ice2kui::error(this, MBOX_OK, "Exportieren", "%s", errorMsg.text());
			return 1;
		}
		ClientConfigDialog dlg(this, FXString("Clientkonfiguration für ") + c.name.c_str(), config, c.name + ".ovpn");
		dlg.execute(PLACEMENT_OWNER);
		return 1;
	}
	if (state.vpnBackend == "wireguard") {
		std::string serverPub;
		rootShell("sed -n 's/^PrivateKey *= *//p' /etc/wireguard/" + state.vpnName + ".conf | head -1 | wg pubkey", serverPub);
		std::string config =
			"# Vorlage für " + c.name + " -- der private Schlüssel dieses Clients wird auf dem\n"
			"# Server nicht gespeichert. Tragen Sie ihn hier ein oder legen Sie den Client neu an.\n" + vpnclient::wireguard(state.clientNet, "<privater Schlüssel des Clients>", c.detail, svcprobe::trimmed(serverPub), state.vpnPort, state.vpnSubnet);
		ClientConfigDialog dlg(this, FXString("Clientkonfiguration für ") + c.name.c_str(), config, c.name + ".conf");
		dlg.execute(PLACEMENT_OWNER);
		return 1;
	}
	std::string config =
		"# Angaben für " + c.name + " (strongSwan, IKEv2/EAP)\n"
		"Server:        " + (state.clientNet.empty() ? "<Serveradresse>" : state.clientNet.endpoint) + "\n"
		"Benutzername:  " + c.name + "\n"
		"Kennwort:      <beim Anlegen vergeben>\n"
		"Zertifikat:    das CA-Zertifikat dieses Servers (siehe \"CA-Zertifikat exportieren...\")\n";
	ClientConfigDialog dlg(this, FXString("Angaben für ") + c.name.c_str(), config, c.name + ".txt");
	dlg.execute(PLACEMENT_OWNER);
	return 1;
}

long RrasWindow::onExportCa(FXObject*, FXSelector, void*) {
	std::string path = caCertificatePath(state);
	if (path.empty()) return 1;
	FXString target = FXFileDialog::getSaveFilename(this, "CA-Zertifikat exportieren", "ca.crt");
	if (target.empty()) return 1;
	FXString errorMsg;
	if (!exportFileAsRoot(path, target, errorMsg)) ice2kui::error(this, MBOX_OK, "Exportieren", "%s", errorMsg.text());
	return 1;
}

long RrasWindow::onExportServer(FXObject*, FXSelector, void*) {
	std::string path = state.vpnBackend == "openvpn" ? std::string(OVPN_PKI) + "/issued/server.crt"
	                 : state.vpnBackend == "strongswan" ? "/etc/swanctl/x509/server.crt" : "";
	if (path.empty()) return 1;
	FXString target = FXFileDialog::getSaveFilename(this, "Serverzertifikat exportieren", "server.crt");
	if (target.empty()) return 1;
	FXString errorMsg;
	if (!exportFileAsRoot(path, target, errorMsg)) ice2kui::error(this, MBOX_OK, "Exportieren", "%s", errorMsg.text());
	return 1;
}

long RrasWindow::onRefresh(FXObject*, FXSelector, void*) {
	reload();
	serviceAsked = false;
	checkVpnService();
	return 1;
}

long RrasWindow::onAbout(FXObject*, FXSelector, void*) {
	ice2kui::information(this, MBOX_OK, "Info",
		"Routing und RAS (ice2k)\n\n"
		"Nachbau des Snap-Ins von Windows 2000 Server.\n"
		"Umgesetzt: Serverstatus sowie Aktivieren/Deaktivieren der IP-Weiterleitung\n"
		"(sofort per sysctl, dauerhaft über /etc/sysctl.d/99-ice2k-rras.conf).\n\n"
		"Noch nicht umgesetzt: Einwähl- und VPN-Server, Adressumsetzung,\n"
		"Routingprotokolle und Schnittstellenverwaltung.");
	return 1;
}

int main(int argc, char* argv[]) {
	remote::start(argc, argv);
	FXApp application("Rras", "Ice2KProj");
	ice2kui::Session ice2kSession(application);
	app = &application;
	application.init(argc, argv);

	g_haveRoot = (runAsRoot({ FXString("true") }) == 0);

	RrasWindow* win = new RrasWindow(&application);
	application.create();
	if (!g_haveRoot)
		ice2kui::warning(win, MBOX_OK, "Keine Root-Rechte",
			"Es wurden keine Root-Rechte erlangt.\n\nDer Zustand wird angezeigt, kann aber nicht geändert werden.");
	return application.run();
}
