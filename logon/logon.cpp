// logon.cpp
//
// ice2k-logon -- LightDM-Greeter im Aussehen der Windows-2000-Anmeldung,
// umschaltbar auf Windows Server 2003 (windows=srv03)
// (msgina.dll): "Willkommen bei Windows" mit Strg+Alt+Entf, das
// Dialogfeld "Windows-Anmeldung" mit "Optionen <<"/">>" und
// "Anmelden an:", dazu "Windows herunterfahren".
//
// LightDM startet den Greeter ohne Fenstermanager. Deshalb ist das
// Hauptfenster ein randloses Vollbildfenster in der Hintergrundfarbe,
// und die Dialogfelder sind Kindfenster darin, die ihre Titelleiste
// (Farbverlauf, Schließen-Knopf, Ziehen mit der Maus) selbst zeichnen.
// Modale Unterdialoge laufen ohne verschachtelte Ereignisschleife: der
// jeweils oberste Dialog bekommt Tastatur und Fokus, die darunter
// liegenden ignorieren ihre Knöpfe, solange er offen ist.
//
// Backend: liblightdm-gobject (PAM-Anmeldung, Sitzungsstart,
// Herunterfahren). Mit --demo läuft das Programm ohne LightDM, z.B. in
// Xephyr/Xvfb zum Ausprobieren (Kennwort "ice2k").

#include <fx.h>
#include <fxkeys.h>
#include <FXPNGIcon.h>
#include <FXPNGImage.h>
#include <FXBMPImage.h>
#include <FXGIFImage.h>
#include "res/foxres.h"
#include "../common/ui/msgicons.h"
#include "../common/edition/edition.h"

#include <X11/Xlib.h>
#include <X11/cursorfont.h>

#include <glib.h>
#include <lightdm.h>

#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <string>
#include <vector>
#include <deque>
#include <fstream>
#include <functional>
#include <algorithm>
#include <cmath>

// ---------------------------------------------------------------------
// Texte (deutsches Windows 2000, msgina.dll). Wo der Originaltext nicht
// aus der DLL stammt, steht es dabei.
// ---------------------------------------------------------------------
static const char* T_WELCOME_TITLE  = "Willkommen bei Windows";
static const char* T_WELCOME_PRESS  = "Drücken Sie Strg+Alt+Entf, um sich anzumelden.";
static const char* T_WELCOME_INFO   = "Strg-Alt-Entf sichert Ihr Kennwort. Klicken Sie auf \"Hilfe\",\num weitere Informationen zu erhalten.";
static const char* T_HELP_LINK      = "Hilfe";
static const char* T_LOGON_TITLE    = "Windows-Anmeldung";
static const char* T_USER           = "&Benutzername:";
static const char* T_PASSWORD       = "&Kennwort:";
static const char* T_DOMAIN         = "&Anmelden an:";
static const char* T_DIALUP         = "Über das &DFÜ-Netzwerk anmelden";
static const char* T_OK             = "OK";
static const char* T_CANCEL         = "Abbrechen";
static const char* T_SHUTDOWN_BTN   = "Her&unterfahren...";
static const char* T_OPTIONS_MORE   = "&Optionen >>";
static const char* T_OPTIONS_LESS   = "&Optionen <<";
static const char* T_THIS_COMPUTER  = " (dieser Computer)";
static const char* T_SD_TITLE       = "Windows herunterfahren";
static const char* T_SD_CHOOSE      = "Wählen Sie eine der folgenden Optionen:";
static const char* T_SD_SHUTDOWN    = "Herunterfahren";
static const char* T_SD_RESTART     = "Neu starten";
static const char* T_SD_STANDBY     = "Standbymodus";
static const char* T_SD_HIBERNATE   = "Ruhezustand";
static const char* T_SD_D_SHUTDOWN  = "Beendet die Sitzung und fährt Windows herunter.";
static const char* T_SD_D_RESTART   = "Beendet die Sitzung und startet Windows neu.";
static const char* T_SD_D_STANDBY   = "Behält die Sitzung bei, speichert die Daten im Arbeitsspeicher\nund schaltet den Computer in den Energiesparmodus.";
static const char* T_SD_D_HIBERNATE = "Speichert die Sitzung auf dem Datenträger. Beim Neustart von\nWindows wird die Sitzung wiederhergestellt.";
static const char* T_FAIL_TITLE     = "Anmeldemeldung";
static const char* T_FAIL_TEXT      = "Das System konnte Sie nicht anmelden. Überprüfen Sie Benutzernamen und\nDomäne, und geben Sie Ihr Kennwort erneut ein. Bei Kennwörtern wird die\nGroß-/Kleinschreibung beachtet. Stellen Sie sicher, dass die FESTSTELLTASTE\nnicht versehentlich aktiviert ist.";
static const char* T_TAGLINE_1      = "Auf ";
static const char* T_TAGLINE_NT     = "NT";
static const char* T_TAGLINE_2      = "-Technologie basierend";
static const char* T_HELP_TITLE     = "Hilfe bei der Anmeldung";
static const char* T_HELP_HEAD      = "Strg+Alt+Entf verwenden";
static const char* T_HELP_TEXT      = "Drücken Sie Strg+Alt+Entf, um sich anzumelden. Diese Tastenkombination wird nur von Windows anerkannt. Wenn Sie diese Tastenkombination verwenden, wird sichergestellt, dass Ihr Kennwort nur von Windows verarbeitet wird.\n\nDies gilt nur für Ihr Windows- bzw. Domänenkennwort. Kennwörter für Webseiten oder andere Anwendungen erfordern die Tastenkombination Strg+Alt+Entf nicht.";
static const char* T_KEY_CTRL       = "Strg";
static const char* T_KEY_ALT        = "Alt";
static const char* T_KEY_DEL        = "Entf";
static const char* T_PW_CHANGE      = "Kennwort ändern";
static const char* T_POWER_DENIED   = "Sie sind nicht berechtigt, den Computer herunterzufahren.";
static const char* T_POWER_TITLE    = "Herunterfahrnachricht";
// Eigene Texte (nicht aus msgina.dll):
static const char* T_SESSION_FAIL   = "Die Sitzung konnte nicht gestartet werden.";
static const char* T_POWER_FAIL     = "Der Vorgang konnte nicht ausgeführt werden.";
static const char* T_NO_DAEMON      = "Verbindung zu LightDM fehlgeschlagen";

// Abweichende Texte von Windows Server 2003 (R2, deutsch), abgelesen aus
// Bildschirmfotos des Originals.
static const char* T03_WELCOME_INFO = "Durch diese Tastenkombination wird der Computer bei der Anmeldung\ngeschützt. Klicken Sie auf \"Hilfe\", um weitere Informationen zu erhalten.";
static const char* T03_SHUTDOWN_BTN = "&Herunterfahren...";

// Farben des klassischen Windows-2000-Schemas ("Windows-Standard").
static const FXColor C_FACE     = FXRGB(212,208,200);
static const FXColor C_HILITE   = FXRGB(255,255,255);
static const FXColor C_SHADOW   = FXRGB(128,128,128);
static const FXColor C_DKSHADOW = FXRGB(64,64,64);
static const FXColor C_CAPTION1 = FXRGB(10,36,106);
static const FXColor C_CAPTION2 = FXRGB(166,202,240);
static const FXColor C_BANNERBG = FXRGB(252,252,250);
static const FXColor C_DESKTOP  = FXRGB(58,110,165);
static const FXColor C03_DESKTOP = FXRGB(102,111,116);  // Server 2003
static const FXColor C03_LINK    = FXRGB(0,0,128);

// Maße der Originalbanner (aus Bildschirmfotos ausgemessen), für die
// Platzhalter, falls keine Banner aus msgina.dll vorliegen.
static const int BANNER_W = 419, BANNER_H = 88;
static const int SHORT_W  = 411, SHORT_H  = 72;
static const int BAND_H   = 5;
// Rechte Kante und Grundlinie von "Auf NT-Technologie basierend" im
// 88 Pixel hohen Banner aus msgina.dll.
static const int TAGLINE_RIGHT = 358, TAGLINE_BASE = 81;

// Server 2003, ausgemessen aus Bildschirmfotos (Koordinaten ab der linken
// oberen Ecke unter dem Farbband): Dialogfelder innen 411 bzw. 426 breit.
static const int W03_WELCOME = 411, H03_WELCOME = 94;
static const int W03_LOGON = 426;
static const int H03_CLOSED = 116, H03_OPEN = 142;   // ohne "Anmelden an:"
static const int ROW03 = 27;                         // Zeilenabstand

static const char* CONFIG_FILE = "/etc/lightdm/ice2k-logon.conf";

// ---------------------------------------------------------------------
// Einstellungen (/etc/lightdm/ice2k-logon.conf, Abschnitt [greeter])
// ---------------------------------------------------------------------
struct Config {
	bool srv03 = false;               // Aussehen von Server 2003 statt Windows 2000
	bool requireSAS = true;           // "Strg+Alt+Entf" vor der Anmeldung verlangen
	bool allowShutdown = true;        // "Herunterfahren..." auf dem Anmeldedialog
	bool allowSleep = true;           // Standby/Ruhezustand anbieten, falls möglich
	bool rememberUser = true;         // letzten Benutzernamen vorbelegen
	bool detectDomain = true;         // Domäne aus smb.conf ermitteln
	std::string banner, bannerShort, band;
	std::string edition = "Server";   // Ausgabe: Banner aus msgina.dll bzw. Platzhalter-Zeile
	std::string msginaDir;            // von extract-msgina.sh; leer = je nach Version
	bool tagline = true;              // "Auf NT-Technologie basierend" auf das Banner
	std::string font = "Tahoma,80";
	FXColor background = C_DESKTOP;
	std::vector<std::string> domains; // zusätzliche Domänen
	std::string defaultDomain;
	std::string separator = "\\";
	std::string session;              // leer = LightDMs Vorgabe
	std::string smbConf = "/etc/samba/smb.conf";
	std::string computerName;         // Anzeige "… (dieser Computer)"; leer = Hostname
	bool localOnDC = true;            // auf einem DC auch lokal anmelden
	std::string cursorTheme = "standard-with-shadow"; // Mauszeiger von ice2k
	int cursorSize = 0;               // 0 = Größe des Themas
};

static std::string trim(const std::string& s) {
	size_t a = s.find_first_not_of(" \t\r\n");
	if (a == std::string::npos) return "";
	size_t b = s.find_last_not_of(" \t\r\n");
	return s.substr(a, b - a + 1);
}

static std::string upper(std::string s) {
	for (auto& c : s) c = (char)toupper((unsigned char)c);
	return s;
}

static std::string lower(std::string s) {
	for (auto& c : s) c = (char)tolower((unsigned char)c);
	return s;
}

static bool parseColor(const std::string& s, FXColor& out) {
	unsigned r, g, b;
	if (s.size() == 7 && s[0] == '#' && sscanf(s.c_str() + 1, "%02x%02x%02x", &r, &g, &b) == 3) {
		out = FXRGB(r, g, b);
		return true;
	}
	if (sscanf(s.c_str(), "%u,%u,%u", &r, &g, &b) == 3) {
		out = FXRGB(r, g, b);
		return true;
	}
	return false;
}

static void readConfigFile(const char* path, Config& c, bool& haveBackground) {
	GKeyFile* kf = g_key_file_new();
	if (!g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL)) {
		g_key_file_free(kf);
		return;
	}
	auto str = [&](const char* key, std::string& v) {
		gchar* s = g_key_file_get_string(kf, "greeter", key, NULL);
		if (s) { v = trim(s); g_free(s); }
	};
	auto flag = [&](const char* key, bool& v) {
		GError* e = NULL;
		gboolean b = g_key_file_get_boolean(kf, "greeter", key, &e);
		if (!e) v = b; else g_error_free(e);
	};
	flag("require-ctrl-alt-del", c.requireSAS);
	flag("allow-shutdown", c.allowShutdown);
	flag("allow-sleep", c.allowSleep);
	flag("remember-last-user", c.rememberUser);
	flag("detect-domain", c.detectDomain);
	flag("local-logon-on-dc", c.localOnDC);
	str("banner", c.banner);
	str("banner-short", c.bannerShort);
	str("band", c.band);
	str("edition", c.edition);
	str("msgina-dir", c.msginaDir);
	flag("tagline", c.tagline);
	str("font", c.font);
	str("default-domain", c.defaultDomain);
	str("domain-separator", c.separator);
	str("session", c.session);
	str("smb-conf", c.smbConf);
	str("computer-name", c.computerName);
	str("cursor-theme", c.cursorTheme);
	GError* ce = NULL;
	int cs = g_key_file_get_integer(kf, "greeter", "cursor-size", &ce);
	if (!ce) c.cursorSize = cs; else g_error_free(ce);
	std::string win;
	str("windows", win);
	ice2kedition::Version v;
	if (!win.empty() && ice2kedition::parse(win, v)) c.srv03 = v >= ice2kedition::Srv03;
	std::string bg;
	str("background", bg);
	if (!bg.empty()) haveBackground = parseColor(bg, c.background);
	std::string doms;
	str("domains", doms);
	size_t pos = 0;
	while (pos <= doms.size() && !doms.empty()) {
		size_t e = doms.find_first_of(";,", pos);
		std::string d = upper(trim(doms.substr(pos, e == std::string::npos ? std::string::npos : e - pos)));
		if (!d.empty()) c.domains.push_back(d);
		if (e == std::string::npos) break;
		pos = e + 1;
	}
	g_key_file_free(kf);
}

// Version: windows= in der Konfiguration geht vor, sonst gilt die
// systemweite Einstellung in /etc/ice2k/edition.
static void loadConfig(const char* path, Config& c) {
	bool haveBackground = false;
	c.srv03 = ice2kedition::windows() >= ice2kedition::Srv03;
	readConfigFile(path, c, haveBackground);
	if (!haveBackground) c.background = c.srv03 ? C03_DESKTOP : C_DESKTOP;
	if (c.msginaDir.empty())
		c.msginaDir = c.srv03 ? "/usr/share/ice2k-logon/msgina-srv03" : "/usr/share/ice2k-logon/msgina";
}

// ---------------------------------------------------------------------
// Rechnername und Domäne
// ---------------------------------------------------------------------
struct DomainInfo {
	std::string computer;            // NetBIOS-Name dieses Rechners
	std::vector<std::string> domains;
	bool isDC = false;               // Domänencontroller
	bool hasLocal = true;            // "RECHNER (dieser Computer)" in der Liste
};

static DomainInfo detectDomains(const Config& cfg) {
	DomainInfo info;
	char host[256] = "";
	gethostname(host, sizeof(host) - 1);
	std::string h = host;
	size_t dot = h.find('.');
	if (dot != std::string::npos) h = h.substr(0, dot);
	// Voller Hostname (ohne Domänenteil) -- nicht auf die 15 Zeichen eines
	// NetBIOS-Namens gekürzt; anders wäre "debian13-win2k-lightdm" nicht
	// wiederzuerkennen. computer-name= in der Konfiguration geht vor.
	info.computer = upper(h);

	std::string workgroup, security, role;
	if (cfg.detectDomain) {
		std::ifstream f(cfg.smbConf);
		std::string line, section;
		while (std::getline(f, line)) {
			line = trim(line);
			if (line.empty() || line[0] == '#' || line[0] == ';') continue;
			if (line[0] == '[') { section = lower(line); continue; }
			if (section != "[global]") continue;
			size_t eq = line.find('=');
			if (eq == std::string::npos) continue;
			std::string key = lower(trim(line.substr(0, eq)));
			key.erase(std::remove(key.begin(), key.end(), ' '), key.end());
			std::string val = trim(line.substr(eq + 1));
			if (key == "workgroup") workgroup = upper(val);
			else if (key == "security") security = lower(val);
			else if (key == "serverrole") role = lower(val);

		}
	}
	if (!cfg.computerName.empty()) info.computer = upper(cfg.computerName);
	bool member = security == "ads" || security == "domain" || role.find("member") != std::string::npos;
	info.isDC = role.find("domain controller") != std::string::npos;
	if ((member || info.isDC) && !workgroup.empty()) info.domains.push_back(workgroup);
	// Windows 2000 kennt auf einem DC keine lokalen Konten. Unter Linux gibt
	// es sie dort weiterhin (/etc/passwd, z.B. der Benutzer aus der
	// Debian-Installation) -- deshalb standardmäßig trotzdem anbieten.
	info.hasLocal = !info.isDC || cfg.localOnDC || info.domains.empty();
	for (auto& d : cfg.domains)
		if (std::find(info.domains.begin(), info.domains.end(), d) == info.domains.end()) info.domains.push_back(d);
	return info;
}

// ---------------------------------------------------------------------
// Zustand zwischen zwei Anmeldungen (letzter Benutzer, Domäne, ob die
// Optionen aufgeklappt waren) -- wie Windows ihn in der Registrierung
// hält. Liegt im Cache-Verzeichnis des Greeter-Benutzers.
// ---------------------------------------------------------------------
struct State {
	std::string user, domain;
	bool options = false;
};

static std::string statePath() {
	return std::string(g_get_user_cache_dir()) + "/ice2k-logon/state";
}

static State loadState() {
	State s;
	GKeyFile* kf = g_key_file_new();
	if (g_key_file_load_from_file(kf, statePath().c_str(), G_KEY_FILE_NONE, NULL)) {
		gchar* v;
		if ((v = g_key_file_get_string(kf, "state", "user", NULL))) { s.user = v; g_free(v); }
		if ((v = g_key_file_get_string(kf, "state", "domain", NULL))) { s.domain = v; g_free(v); }
		s.options = g_key_file_get_boolean(kf, "state", "options", NULL);
	}
	g_key_file_free(kf);
	return s;
}

static void saveState(const State& s) {
	std::string path = statePath();
	gchar* dir = g_path_get_dirname(path.c_str());
	g_mkdir_with_parents(dir, 0700);
	g_free(dir);
	GKeyFile* kf = g_key_file_new();
	g_key_file_set_string(kf, "state", "user", s.user.c_str());
	g_key_file_set_string(kf, "state", "domain", s.domain.c_str());
	g_key_file_set_boolean(kf, "state", "options", s.options);
	g_key_file_save_to_file(kf, path.c_str(), NULL);
	g_key_file_free(kf);
}

// ---------------------------------------------------------------------
// Backend: LightDM oder Demo. Rückmeldungen kommen asynchron über die
// drei Callbacks; poll() wird vom Hauptfenster per Timer aufgerufen.
// ---------------------------------------------------------------------
class Backend {
public:
	std::function<void(const std::string&, bool)> onPrompt;   // Text, geheim?
	std::function<void(const std::string&, bool)> onMessage;  // Text, Fehler?
	std::function<void(bool)> onComplete;                     // angemeldet?
	virtual ~Backend() {}
	virtual bool connect(std::string& err) = 0;
	virtual void authenticate(const std::string& user) = 0;
	virtual void respond(const std::string& text) = 0;
	virtual void cancel() = 0;
	virtual bool startSession(const std::string& session, std::string& err) = 0;
	virtual std::string layout() = 0;
	virtual bool can(const std::string& action) = 0;
	virtual bool power(const std::string& action, std::string& err) = 0;
	virtual void poll() {}
};

class LightDMBackend : public Backend {
	LightDMGreeter* greeter = NULL;

	static void cbPrompt(LightDMGreeter*, const gchar* text, LightDMPromptType type, gpointer self) {
		auto b = (LightDMBackend*)self;
		if (b->onPrompt) b->onPrompt(text ? text : "", type == LIGHTDM_PROMPT_TYPE_SECRET);
	}
	static void cbMessage(LightDMGreeter*, const gchar* text, LightDMMessageType type, gpointer self) {
		auto b = (LightDMBackend*)self;
		if (b->onMessage) b->onMessage(text ? text : "", type == LIGHTDM_MESSAGE_TYPE_ERROR);
	}
	static void cbComplete(LightDMGreeter* g, gpointer self) {
		auto b = (LightDMBackend*)self;
		if (b->onComplete) b->onComplete(lightdm_greeter_get_is_authenticated(g));
	}
	static std::string take(GError* e) {
		std::string s = e ? e->message : "";
		if (e) g_error_free(e);
		return s;
	}

public:
	bool connect(std::string& err) override {
		greeter = lightdm_greeter_new();
		g_signal_connect(greeter, LIGHTDM_GREETER_SIGNAL_SHOW_PROMPT, G_CALLBACK(cbPrompt), this);
		g_signal_connect(greeter, LIGHTDM_GREETER_SIGNAL_SHOW_MESSAGE, G_CALLBACK(cbMessage), this);
		g_signal_connect(greeter, LIGHTDM_GREETER_SIGNAL_AUTHENTICATION_COMPLETE, G_CALLBACK(cbComplete), this);
		GError* e = NULL;
		if (!lightdm_greeter_connect_to_daemon_sync(greeter, &e)) {
			err = take(e);
			return false;
		}
		return true;
	}
	void authenticate(const std::string& user) override {
		GError* e = NULL;
		if (!lightdm_greeter_authenticate(greeter, user.c_str(), &e)) {
			fprintf(stderr, "ice2k-logon: authenticate: %s\n", take(e).c_str());
			if (onComplete) onComplete(false);
		}
	}
	void respond(const std::string& text) override {
		GError* e = NULL;
		if (!lightdm_greeter_respond(greeter, text.c_str(), &e))
			fprintf(stderr, "ice2k-logon: respond: %s\n", take(e).c_str());
	}
	void cancel() override {
		GError* e = NULL;
		if (lightdm_greeter_get_in_authentication(greeter) && !lightdm_greeter_cancel_authentication(greeter, &e))
			fprintf(stderr, "ice2k-logon: cancel: %s\n", take(e).c_str());
	}
	bool startSession(const std::string& session, std::string& err) override {
		GError* e = NULL;
		if (!lightdm_greeter_start_session_sync(greeter, session.empty() ? NULL : session.c_str(), &e)) {
			err = take(e);
			return false;
		}
		return true;
	}
	std::string layout() override {
		LightDMLayout* l = lightdm_get_layout();
		const gchar* n = l ? lightdm_layout_get_name(l) : NULL;
		std::string s = n ? n : "";
		size_t cut = s.find_first_of("\t (");
		if (cut != std::string::npos) s = s.substr(0, cut);
		return upper(s.substr(0, 2));
	}
	bool can(const std::string& a) override {
		if (a == "shutdown") return lightdm_get_can_shutdown();
		if (a == "restart") return lightdm_get_can_restart();
		if (a == "suspend") return lightdm_get_can_suspend();
		if (a == "hibernate") return lightdm_get_can_hibernate();
		return false;
	}
	bool power(const std::string& a, std::string& err) override {
		GError* e = NULL;
		gboolean ok = FALSE;
		if (a == "shutdown") ok = lightdm_shutdown(&e);
		else if (a == "restart") ok = lightdm_restart(&e);
		else if (a == "suspend") ok = lightdm_suspend(&e);
		else if (a == "hibernate") ok = lightdm_hibernate(&e);
		if (!ok) err = take(e);
		return ok;
	}
	void poll() override {
		while (g_main_context_pending(NULL)) g_main_context_iteration(NULL, FALSE);
	}
};

// Ohne LightDM: Kennwort "ice2k" gilt; der Benutzer "ablauf" bekommt
// danach eine weitere Abfrage wie bei einem abgelaufenen Kennwort.
class DemoBackend : public Backend {
	std::deque<std::function<void()>> queue;
	std::string user;
	int step = 0;

public:
	bool connect(std::string&) override { return true; }
	void authenticate(const std::string& u) override {
		user = u;
		step = 0;
		fprintf(stderr, "demo: authenticate '%s'\n", u.c_str());
		queue.push_back([this] { if (onPrompt) onPrompt("Password: ", true); });
	}
	void respond(const std::string& text) override {
		if (step == 0) {
			step = 1;
			bool ok = text == "ice2k";
			if (ok && lower(user).find("ablauf") != std::string::npos) {
				queue.push_back([this] {
					if (onMessage) onMessage("Ihr Kennwort ist abgelaufen.", false);
					if (onPrompt) onPrompt("Neues Kennwort:", true);
				});
				return;
			}
			queue.push_back([this, ok] { if (onComplete) onComplete(ok); });
		} else {
			queue.push_back([this] { if (onComplete) onComplete(true); });
		}
	}
	void cancel() override { queue.clear(); }
	bool startSession(const std::string& s, std::string&) override {
		fprintf(stderr, "demo: start session '%s' for '%s'\n", s.c_str(), user.c_str());
		return true;
	}
	std::string layout() override { return "DE"; }
	bool can(const std::string& a) override { return a == "shutdown" || a == "restart"; }
	bool power(const std::string& a, std::string&) override {
		fprintf(stderr, "demo: %s\n", a.c_str());
		return true;
	}
	void poll() override {
		while (!queue.empty()) {
			auto f = queue.front();
			queue.pop_front();
			f();
		}
	}
};

// ---------------------------------------------------------------------
// Bilder
// ---------------------------------------------------------------------
static FXImage* loadImageFile(FXApp* app, const std::string& path) {
	if (path.empty() || access(path.c_str(), R_OK) != 0) return NULL;
	std::string ext = lower(path.substr(path.find_last_of('.') + 1));
	FXImage* img = NULL;
	const FXuint opts = IMAGE_KEEP | IMAGE_SHMI | IMAGE_SHMP;
	if (ext == "bmp") {
		// FOX 1.6 zerstört beim Lesen RLE-komprimierter BMPs den Heap:
		// solche Dateien gar nicht erst laden (extract-msgina.sh legt PNGs ab).
		unsigned char h[34] = { 0 };
		FILE* f = fopen(path.c_str(), "rb");
		size_t n = f ? fread(h, 1, sizeof(h), f) : 0;
		if (f) fclose(f);
		unsigned comp = h[30] | (h[31] << 8);
		if (n < sizeof(h) || h[0] != 'B' || h[1] != 'M' || comp == 1 || comp == 2) {
			fprintf(stderr, "ice2k-logon: %s: keine unkomprimierte BMP-Datei, bitte als PNG ablegen\n", path.c_str());
			return NULL;
		}
		img = new FXBMPImage(app, NULL, opts);
	}
	else if (ext == "png") img = new FXPNGImage(app, NULL, opts);
	else if (ext == "gif") img = new FXGIFImage(app, NULL, opts);
	else return NULL;
	FXFileStream s;
	if (!s.open(path.c_str(), FXStreamLoad) || !img->loadPixels(s)) {
		fprintf(stderr, "ice2k-logon: %s nicht lesbar\n", path.c_str());
		delete img;
		return NULL;
	}
	s.close();
	img->create();
	return img;
}

// Eigener Platzhalter, solange keine Banner aus msgina.dll eingerichtet
// sind (siehe extract-msgina.sh): Eiskristall, "ice2k", Ausgabe und
// -- beim großen Banner -- eine Unterzeile. Kein Microsoft-Material.
static FXImage* makePlaceholderBanner(FXApp* app, int w, int h, const std::string& edition, bool tagline) {
	FXFont big(app, "Arial", tagline ? 34 : 30, FXFont::Bold);
	FXFont mid(app, "Arial", 20, FXFont::Bold);
	FXFont small(app, "Arial", 10);
	big.create();
	mid.create();
	small.create();
	FXImage* img = new FXImage(app, NULL, 0, w, h);
	img->create();
	FXDCWindow dc(img);
	dc.setForeground(C_BANNERBG);
	dc.fillRectangle(0, 0, w, h);

	// Eiskristall: drei Achsen mit Seitenästen
	const int cx = 62, cy = h / 2 - (tagline ? 4 : 0), r = h / 2 - 10;
	dc.setLineCap(CAP_ROUND);
	for (int pass = 0; pass < 2; pass++) {
		dc.setForeground(pass == 0 ? C_CAPTION2 : FXRGB(58,110,165));
		dc.setLineWidth(pass == 0 ? 7 : 3);
		for (int i = 0; i < 6; i++) {
			double a = i * 3.14159265 / 3;
			int ex = cx + (int)(r * cos(a)), ey = cy + (int)(r * sin(a));
			dc.drawLine(cx, cy, ex, ey);
			int mx = cx + (int)(r * 0.6 * cos(a)), my = cy + (int)(r * 0.6 * sin(a));
			int b = r / 3;
			dc.drawLine(mx, my, mx + (int)(b * cos(a + 0.8)), my + (int)(b * sin(a + 0.8)));
			dc.drawLine(mx, my, mx + (int)(b * cos(a - 0.8)), my + (int)(b * sin(a - 0.8)));
		}
	}

	// "ice2k" und die Ausgabe auf einer Grundlinie, darunter rechts die
	// Unterzeile -- aufgebaut wie "Windows 2000 / Server".
	const int tx = 118;
	const int base = tagline ? 50 : 48;
	dc.setForeground(FXRGB(0,0,0));
	dc.setFont(&big);
	dc.drawText(tx, base, "ice2k", 5);
	int bw = big.getTextWidth("ice2k", 5);
	if (!edition.empty()) {
		dc.setFont(&mid);
		dc.drawText(tx + bw + 10, base, edition.c_str(), edition.size());
	}
	if (tagline) {
		const char* t = "Auf Linux-Technologie basierend";
		dc.setFont(&small);
		int tw = small.getTextWidth(t, strlen(t));
		dc.drawText(w - tw - 24, base + 26, t, strlen(t));
	}
	return img;
}

// Platzhalter in den Farben von Server 2003: dunkles Blaugrau mit einem
// hellen Schein rechts der Mitte. Eigenes Material, kein Windows-Logo.
static FXImage* makePlaceholderBanner03(FXApp* app, int w, int h, const std::string& edition) {
	FXFont big(app, "Arial", 27, FXFont::Bold);
	FXFont mid(app, "Arial", 11);
	big.create();
	mid.create();
	FXImage* img = new FXImage(app, NULL, IMAGE_KEEP | IMAGE_OWNED | IMAGE_SHMI | IMAGE_SHMP, w, h);
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			double dx = (x - w * 0.70) / (w * 0.42), dy = (y - h * 0.40) / (h * 1.10);
			double g = exp(-2.0 * (dx * dx + dy * dy));
			img->setPixel(x, y, FXRGB((int)(86 + 72 * g), (int)(96 + 68 * g), (int)(104 + 64 * g)));
		}
	}
	img->create();
	FXDCWindow dc(img);
	const int cx = w / 2 - 110, cy = h / 2 - 2, r = h / 2 - 16;
	dc.setLineCap(CAP_ROUND);
	dc.setForeground(FXRGB(214,232,246));
	dc.setLineWidth(3);
	for (int i = 0; i < 6; i++) {
		double a = i * 3.14159265 / 3 + 3.14159265 / 6;
		dc.drawLine(cx, cy, cx + (int)(r * cos(a)), cy + (int)(r * sin(a)));
		int mx = cx + (int)(r * 0.6 * cos(a)), my = cy + (int)(r * 0.6 * sin(a)), b = r / 3;
		dc.drawLine(mx, my, mx + (int)(b * cos(a + 0.8)), my + (int)(b * sin(a + 0.8)));
		dc.drawLine(mx, my, mx + (int)(b * cos(a - 0.8)), my + (int)(b * sin(a - 0.8)));
	}
	dc.setForeground(FXRGB(255,255,255));
	dc.setFont(&big);
	dc.drawText(cx + r + 16, h / 2 + 2, "ice2k", 5);
	dc.setFont(&mid);
	dc.drawText(cx + r + 18, h / 2 + 22, edition.c_str(), edition.size());
	return img;
}

// Farbband von Server 2003: Blau -> Orange -> Blau.
static FXImage* makePlaceholderBand03(FXApp* app, int w) {
	FXImage* img = new FXImage(app, NULL, 0, w, BAND_H);
	img->create();
	FXDCWindow dc(img);
	for (int x = 0; x < w; x++) {
		double t = 1.0 - fabs(2.0 * x / std::max(1, w - 1) - 1.0);   // 0 außen, 1 Mitte
		t = std::min(1.0, std::max(0.0, (t - 0.08) / 0.62));
		dc.setForeground(FXRGB((int)(109 + (244 - 109) * t), (int)(140 + (150 - 140) * t), (int)(225 + (58 - 225) * t)));
		dc.drawLine(x, 0, x, BAND_H - 1);
	}
	return img;
}

// Platzhalter für das Farbband unter dem Banner.
static FXImage* makePlaceholderBand(FXApp* app, int w) {
	FXImage* img = new FXImage(app, NULL, 0, w, BAND_H);
	img->create();
	FXDCWindow dc(img);
	for (int x = 0; x < w; x++) {
		int r = 10 + (166 - 10) * x / w, g = 36 + (202 - 36) * x / w, b = 106 + (240 - 106) * x / w;
		dc.setForeground(FXRGB(r, g, b));
		dc.drawLine(x, 0, x, BAND_H - 1);
	}
	dc.setForeground(FXRGB(158,192,218));
	for (int x = 1; x < w; x += 4) dc.drawPoint(x, 2);
	return img;
}

// Schrift in Zehntelpunkt, auf Wunsch fett. (Der Beschreibungstext
// "Tahoma,90,bold" ergibt in FOX 1.6 keine fette Schrift.)
static FXFont* makeFont(FXApp* app, const char* face, int decipoints, bool bold) {
	// Von der Normalschrift ausgehen (wie die fette Titelleiste) und nur
	// Name, Größe und Gewicht ändern.
	FXFontDesc d;
	app->getNormalFont()->getFontDesc(d);
	strncpy(d.face, face, sizeof(d.face) - 1);
	d.face[sizeof(d.face) - 1] = 0;
	d.size = decipoints;
	d.weight = bold ? FXFont::Bold : FXFont::Normal;
	return new FXFont(app, d);
}

// ---------------------------------------------------------------------
// Ressourcen aus msgina.dll (abgelegt von extract-msgina.sh)
// ---------------------------------------------------------------------

// Bitmap-Nummern in msgina.dll je Ausgabe: Anmeldebanner (413x88, unten
// Platz für "Auf NT-Technologie basierend"), kurzes Banner für
// "Windows herunterfahren" (413x72). 103 ist das Farbband. Daneben gibt es
// 16-Farben-Varianten (111/113, 117) und größere für große Schriftarten.
struct MsginaIds { std::string banner, shortBanner; };
static const int BANNER_MSGINA_H = 88;

static MsginaIds msginaIds(const std::string& edition) {
	std::string e = lower(edition);
	if (e.find("professional") != std::string::npos) return { "107", "101" };
	if (e.find("datacenter") != std::string::npos) return { "122", "121" };
	if (e.find("advanced") != std::string::npos) return { "119", "118" };
	return { "112", "114" };   // Server
}

// "Auf <B>NT</B>-Technologie basierend" (String 8100, Tahoma 13) unten
// rechts ins Banner -- Lage aus einem Bildschirmfoto des Originals.
// "NT" wird doppelt mit einem Pixel Versatz gezeichnet: die Tahoma aus
// Wine (auch die von ice2k) enthält für 12-15 Pixel eingebettete
// Bitmaps, deren fette Fassung nicht fett ist.
static FXFont* g_tagNormal = NULL;

static void drawBoldText(FXDCWindow& dc, int x, int y, const char* t) {
	dc.drawText(x, y, t, strlen(t));
	dc.drawText(x + 1, y, t, strlen(t));
}

static void drawTagline(FXDCWindow& dc) {
	FXFont& normal = *g_tagNormal;
	const int w1 = normal.getTextWidth(T_TAGLINE_1, strlen(T_TAGLINE_1));
	const int w2 = normal.getTextWidth(T_TAGLINE_NT, strlen(T_TAGLINE_NT)) + 1;
	const int w3 = normal.getTextWidth(T_TAGLINE_2, strlen(T_TAGLINE_2));
	int x = TAGLINE_RIGHT - (w1 + w2 + w3);
	dc.setForeground(FXRGB(0,0,0));
	dc.setFont(&normal);
	dc.drawText(x, TAGLINE_BASE, T_TAGLINE_1, strlen(T_TAGLINE_1));
	drawBoldText(dc, x + w1, TAGLINE_BASE, T_TAGLINE_NT);
	dc.drawText(x + w1 + w2, TAGLINE_BASE, T_TAGLINE_2, strlen(T_TAGLINE_2));
}

// Tastatur-Animation (AVI 2413) als Filmstreifen samt INI.
struct Animation {
	FXImage* strip = NULL;
	int width = 0, height = 0, frames = 0, interval = 70;
};

static Animation* loadAnimation(FXApp* app, const std::string& base) {
	GKeyFile* kf = g_key_file_new();
	Animation* a = NULL;
	if (g_key_file_load_from_file(kf, (base + ".ini").c_str(), G_KEY_FILE_NONE, NULL)) {
		FXImage* strip = loadImageFile(app, base + ".png");
		if (strip) {
			a = new Animation;
			a->strip = strip;
			a->width = g_key_file_get_integer(kf, "animation", "width", NULL);
			a->height = g_key_file_get_integer(kf, "animation", "height", NULL);
			a->frames = g_key_file_get_integer(kf, "animation", "frames", NULL);
			int iv = g_key_file_get_integer(kf, "animation", "interval", NULL);
			if (iv > 0) a->interval = iv;
			if (a->width <= 0 || a->frames <= 0) { delete a; a = NULL; }
		}
	}
	g_key_file_free(kf);
	return a;
}

// ---------------------------------------------------------------------
// Fensterbausteine
// ---------------------------------------------------------------------

// Dialogfeld innerhalb des Desktops: merkt sich seine Position.
class DlgFrame : public FXVerticalFrame {
public:
	int px = 0, py = 0;
	bool placed = false;
	DlgFrame(FXComposite* p)
		: FXVerticalFrame(p, FRAME_RAISED | FRAME_THICK, 0,0,0,0, 1,1,1,1, 0,0) {}
};

// Vollbild-Hintergrund; ordnet die Dialogfelder an (beim ersten Zeigen
// mittig, danach dort, wohin sie gezogen wurden).
class Desktop : public FXPacker {
public:
	Desktop(FXComposite* p, FXColor bg)
		: FXPacker(p, LAYOUT_FILL_X | LAYOUT_FILL_Y | FRAME_NONE, 0,0,0,0, 0,0,0,0, 0,0) {
		setBackColor(bg);
	}
	virtual void layout() {
		for (FXWindow* c = getFirst(); c; c = c->getNext()) {
			if (!c->shown()) continue;
			int w = c->getDefaultWidth(), h = c->getDefaultHeight();
			DlgFrame* d = dynamic_cast<DlgFrame*>(c);
			int x = 0, y = 0;
			if (d) {
				if (!d->placed && width > 0) {
					d->px = std::max(0, (width - w) / 2);
					d->py = std::max(0, (height - h) / 2 - h / 6);
					d->placed = true;
				}
				x = d->px;
				y = d->py;
			}
			c->position(x, y, w, h);
		}
		flags &= ~FLAG_DIRTY;
	}
};

// Titelleiste mit Farbverlauf, optionalem Schließen-Knopf; zieht das
// Dialogfeld mit der Maus.
class TitleBar : public FXFrame {
	FXDECLARE(TitleBar)
	FXString title;
	FXFont* font = NULL;
	bool closeBox = false, closeDown = false, closeHit = false, dragging = false;
	bool active = true;
	int grabX = 0, grabY = 0;
	FXObject* closeTarget = NULL;
	FXSelector closeSel = 0;

protected:
	TitleBar() {}

	FXRectangle closeRect() const { return FXRectangle(width - 18, 2, 16, 14); }

public:
	long onPaint(FXObject*, FXSelector, void* ptr) {
		FXEvent* ev = (FXEvent*)ptr;
		FXDCWindow dc(this, ev);
		dc.setForeground(C_FACE);
		dc.fillRectangle(0, 0, width, height);
		const int h = 18;
		for (int x = 0; x < width; x++) {
			// aktiv: Dunkelblau -> Hellblau, inaktiv: Grau -> Hellgrau
			const int c1[3] = { active ? 10 : 128, active ? 36 : 128, active ? 106 : 128 };
			const int c2[3] = { active ? 166 : 192, active ? 202 : 192, active ? 240 : 192 };
			const int span = std::max(1, width - 1);
			int r = c1[0] + (c2[0] - c1[0]) * x / span;
			int g = c1[1] + (c2[1] - c1[1]) * x / span;
			int b = c1[2] + (c2[2] - c1[2]) * x / span;
			dc.setForeground(FXRGB(r, g, b));
			dc.drawLine(x, 0, x, h - 1);
		}
		dc.setFont(font);
		dc.setForeground(active ? FXRGB(255,255,255) : C_FACE);
		int ty = (h - font->getFontHeight()) / 2 + font->getFontAscent();
		dc.drawText(3, ty, title.text(), title.length());
		if (closeBox) {
			FXRectangle r = closeRect();
			bool sunk = closeDown && closeHit;
			dc.setForeground(C_FACE);
			dc.fillRectangle(r.x, r.y, r.w, r.h);
			dc.setForeground(sunk ? C_DKSHADOW : C_HILITE);
			dc.drawLine(r.x, r.y, r.x + r.w - 2, r.y);
			dc.drawLine(r.x, r.y, r.x, r.y + r.h - 2);
			dc.setForeground(sunk ? C_HILITE : C_DKSHADOW);
			dc.drawLine(r.x, r.y + r.h - 1, r.x + r.w - 1, r.y + r.h - 1);
			dc.drawLine(r.x + r.w - 1, r.y, r.x + r.w - 1, r.y + r.h - 1);
			dc.setForeground(sunk ? C_FACE : C_SHADOW);
			dc.drawLine(r.x + 1, r.y + r.h - 2, r.x + r.w - 2, r.y + r.h - 2);
			dc.drawLine(r.x + r.w - 2, r.y + 1, r.x + r.w - 2, r.y + r.h - 2);
			// "X": 8x7 Pixel, zwei Pixel breit
			int gx = r.x + 4 + (sunk ? 1 : 0), gy = r.y + 3 + (sunk ? 1 : 0);
			dc.setForeground(FXRGB(0,0,0));
			for (int i = 0; i < 7; i++) {
				dc.fillRectangle(gx + i, gy + i, 2, 1);
				dc.fillRectangle(gx + 6 - i, gy + i, 2, 1);
			}
		}
		return 1;
	}

	long onLeftBtnPress(FXObject*, FXSelector, void* ptr) {
		FXEvent* ev = (FXEvent*)ptr;
		if (!isEnabled()) return 0;
		grab();
		if (closeBox && closeRect().contains(ev->win_x, ev->win_y)) {
			closeDown = closeHit = true;
			update();
			return 1;
		}
		dragging = true;
		grabX = ev->root_x - getParent()->getX();
		grabY = ev->root_y - getParent()->getY();
		return 1;
	}

	long onMotion(FXObject*, FXSelector, void* ptr) {
		FXEvent* ev = (FXEvent*)ptr;
		if (closeDown) {
			bool hit = closeRect().contains(ev->win_x, ev->win_y);
			if (hit != closeHit) { closeHit = hit; update(); }
			return 1;
		}
		if (dragging) {
			DlgFrame* d = (DlgFrame*)getParent();
			FXWindow* desk = d->getParent();
			d->px = std::max(-d->getWidth() + 40, std::min(ev->root_x - grabX, desk->getWidth() - 40));
			d->py = std::max(0, std::min(ev->root_y - grabY, desk->getHeight() - 20));
			d->placed = true;
			d->move(d->px, d->py);
			return 1;
		}
		return 0;
	}

	long onLeftBtnRelease(FXObject*, FXSelector, void* ptr) {
		FXEvent* ev = (FXEvent*)ptr;
		ungrab();
		dragging = false;
		if (closeDown) {
			closeDown = false;
			bool hit = closeRect().contains(ev->win_x, ev->win_y);
			update();
			if (hit && closeTarget) closeTarget->handle(this, FXSEL(SEL_COMMAND, closeSel), NULL);
		}
		return 1;
	}

	TitleBar(FXComposite* p, const FXString& t, FXFont* f)
		: FXFrame(p, FRAME_NONE | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0), title(t), font(f) {
		flags |= FLAG_ENABLED;
	}
	void setCloseTarget(FXObject* t, FXSelector s) { closeBox = true; closeTarget = t; closeSel = s; }
	void setTitle(const FXString& t) { title = t; update(); }
	void setActive(bool a) { if (a != active) { active = a; update(); } }
	virtual FXint getDefaultHeight() { return 19; }
	virtual FXint getDefaultWidth() { return font->getTextWidth(title) + 30; }
};

FXDEFMAP(TitleBar) TitleBarMap[] = {
	FXMAPFUNC(SEL_PAINT, 0, TitleBar::onPaint),
	FXMAPFUNC(SEL_LEFTBUTTONPRESS, 0, TitleBar::onLeftBtnPress),
	FXMAPFUNC(SEL_LEFTBUTTONRELEASE, 0, TitleBar::onLeftBtnRelease),
	FXMAPFUNC(SEL_MOTION, 0, TitleBar::onMotion),
};
FXIMPLEMENT(TitleBar, FXFrame, TitleBarMap, ARRAYNUMBER(TitleBarMap))

// Banner samt Farbband darunter.
// Breite = Breite des Dialogfelds im Original (Vorlage in msgina.dll,
// 274 bzw. 279 DLU); das Bild steht links, der Rest bleibt weiß.
class Banner : public FXFrame {
	FXImage* image;
	FXImage* band;
	int minWidth;
	bool tagline;

public:
	Banner(FXComposite* p, FXImage* img, FXImage* b, int w, bool tag = false)
		: FXFrame(p, FRAME_NONE | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0), image(img), band(b), minWidth(w), tagline(tag) {
		setBackColor(FXRGB(255,255,255));
	}
	virtual FXint getDefaultWidth() { return minWidth; }
	virtual FXint getDefaultHeight() { return image->getHeight() + (band ? band->getHeight() : 0); }
	long onPaint(FXObject*, FXSelector, void* ptr) {
		FXDCWindow dc(this, (FXEvent*)ptr);
		dc.setForeground(FXRGB(255,255,255));
		dc.fillRectangle(0, 0, width, height);
		dc.drawImage(image, 0, 0);
		if (tagline && g_tagNormal) drawTagline(dc);
		if (band) {
			// Band über die ganze Breite kacheln
			for (int x = 0; x < width; x += band->getWidth())
				dc.drawImage(band, x, image->getHeight());
		}
		return 1;
	}
	virtual long handle(FXObject* s, FXSelector sel, void* ptr) {
		if (FXSELTYPE(sel) == SEL_PAINT) return onPaint(s, sel, ptr);
		return FXFrame::handle(s, sel, ptr);
	}
};

// Tastatur-Animation aus "Hilfe bei der Anmeldung" (SysAnimate32 im
// Original), darunter die Beschriftungen "Strg", "Alt", "Entf" an den
// Stellen der Dialogvorlage (DLU-Abstände in Pixel umgerechnet).
class AnimView : public FXFrame {
	FXDECLARE(AnimView)
	Animation* anim = NULL;
	FXFont* font = NULL;
	int frame = 0;
	bool running = false;
protected:
	AnimView() {}
public:
	enum { ID_TICK = FXFrame::ID_LAST, ID_LAST };
	static const int LABEL_H = 16;
	AnimView(FXComposite* p, Animation* a, FXFont* f)
		: FXFrame(p, FRAME_NONE | LAYOUT_CENTER_X, 0,0,0,0, 0,0,0,0), anim(a), font(f) {
		setBackColor(getApp()->getBaseColor());
	}
	virtual ~AnimView() { getApp()->removeTimeout(this, ID_TICK); }
	virtual FXint getDefaultWidth() { return anim->width; }
	virtual FXint getDefaultHeight() { return anim->height + LABEL_H; }
	void start() {
		frame = 0;
		running = true;
		update();
		getApp()->addTimeout(this, ID_TICK, anim->interval);
	}
	void stop() {
		running = false;
		getApp()->removeTimeout(this, ID_TICK);
	}
	long onTick(FXObject*, FXSelector, void*) {
		if (!running) return 1;
		// bis zum letzten Bild, dort kurz stehen bleiben, dann von vorn
		int delay = anim->interval;
		if (++frame >= anim->frames) frame = 0;
		if (frame == anim->frames - 1) delay = 1500;
		update();
		getApp()->addTimeout(this, ID_TICK, delay);
		return 1;
	}
	long onPaint(FXObject*, FXSelector, void* ptr) {
		FXDCWindow dc(this, (FXEvent*)ptr);
		dc.setForeground(backColor);
		dc.fillRectangle(0, 0, width, height);
		dc.setClipRectangle(0, 0, anim->width, anim->height);
		dc.drawImage(anim->strip, -frame * anim->width, 0);
		dc.clearClipRectangle();
		dc.setFont(font);
		dc.setForeground(FXRGB(0,0,0));
		const int ty = anim->height + font->getFontAscent() + 2;
		dc.drawText(19, ty, T_KEY_CTRL, strlen(T_KEY_CTRL));
		dc.drawText(63, ty, T_KEY_ALT, strlen(T_KEY_ALT));
		dc.drawText(142, ty, T_KEY_DEL, strlen(T_KEY_DEL));
		return 1;
	}
};

FXDEFMAP(AnimView) AnimViewMap[] = {
	FXMAPFUNC(SEL_PAINT, 0, AnimView::onPaint),
	FXMAPFUNC(SEL_TIMEOUT, AnimView::ID_TICK, AnimView::onTick),
};
FXIMPLEMENT(AnimView, FXFrame, AnimViewMap, ARRAYNUMBER(AnimViewMap))

// Fette Überschrift, doppelt gezeichnet (siehe drawBoldText).
class BoldLabel : public FXLabel {
public:
	BoldLabel(FXComposite* p, const FXString& t, FXFont* f)
		: FXLabel(p, t, NULL, JUSTIFY_LEFT | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0) { setFont(f); }
	virtual FXint getDefaultWidth() { return FXLabel::getDefaultWidth() + 1; }
	long onPaint(FXObject*, FXSelector, void* ptr) {
		FXDCWindow dc(this, (FXEvent*)ptr);
		dc.setForeground(backColor);
		dc.fillRectangle(0, 0, width, height);
		dc.setFont(font);
		dc.setForeground(textColor);
		drawBoldText(dc, padleft, padtop + font->getFontAscent(), label.text());
		return 1;
	}
	virtual long handle(FXObject* s, FXSelector sel, void* ptr) {
		if (FXSELTYPE(sel) == SEL_PAINT) return onPaint(s, sel, ptr);
		return FXLabel::handle(s, sel, ptr);
	}
};

// Verweis "Hilfe": blau, unterstrichen, klickbar.
class LinkLabel : public FXLabel {
	FXDECLARE(LinkLabel)
protected:
	LinkLabel() {}
public:
	LinkLabel(FXComposite* p, const FXString& t, FXObject* tgt, FXSelector sel, FXuint opts)
		: FXLabel(p, t, NULL, opts, 0,0,0,0, 1,1,0,0) {
		setTarget(tgt);
		setSelector(sel);
		setTextColor(FXRGB(0,0,255));
		flags |= FLAG_ENABLED;
	}
	long onPaint(FXObject* s, FXSelector sel, void* ptr) {
		FXLabel::onPaint(s, sel, ptr);
		FXDCWindow dc(this);
		dc.setForeground(getTextColor());
		int tw = font->getTextWidth(label);
		int ty = padtop + font->getFontAscent() + 1;
		int tx = (width - tw) / 2;
		dc.drawLine(tx, ty + 1, tx + tw - 1, ty + 1);
		if (hasFocus()) dc.drawFocusRectangle(tx - 1, 0, tw + 2, height);
		return 1;
	}
	long onLeftBtnRelease(FXObject*, FXSelector, void*) {
		if (target) target->handle(this, FXSEL(SEL_COMMAND, message), NULL);
		return 1;
	}
	long onLeftBtnPress(FXObject*, FXSelector, void*) { return 1; }
	virtual bool canFocus() const { return true; }
};

FXDEFMAP(LinkLabel) LinkLabelMap[] = {
	FXMAPFUNC(SEL_PAINT, 0, LinkLabel::onPaint),
	FXMAPFUNC(SEL_LEFTBUTTONPRESS, 0, LinkLabel::onLeftBtnPress),
	FXMAPFUNC(SEL_LEFTBUTTONRELEASE, 0, LinkLabel::onLeftBtnRelease),
};
FXIMPLEMENT(LinkLabel, FXLabel, LinkLabelMap, ARRAYNUMBER(LinkLabelMap))

// Sprachkennung ("DE") wie in der Windows-Anmeldung: weiß auf Blau.
class LangBox : public FXLabel {
public:
	LangBox(FXComposite* p, const FXString& t)
		: FXLabel(p, t, NULL, LAYOUT_LEFT | LAYOUT_TOP | JUSTIFY_CENTER_X, 0,0,0,0, 2,2,1,1) {
		setBackColor(C_CAPTION1);
		setTextColor(FXRGB(255,255,255));
	}
};

static FXButton* mkButton(FXComposite* p, const char* text, FXObject* tgt, FXSelector sel, int w, FXuint extra = 0) {
	return new FXButton(p, text, NULL, tgt, sel,
		BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT | extra,
		0, 0, w, 23, 4, 4, 2, 2);
}

// Ganze Zweige aktivieren/deaktivieren -- für die Wartezeit während der
// Anmeldung, wie Windows es macht.
static void setBranchEnabled(FXWindow* w, bool en) {
	for (FXWindow* c = w->getFirst(); c; c = c->getNext()) {
		if (en) c->enable(); else c->disable();
		setBranchEnabled(c, en);
	}
}

static bool isInside(FXWindow* w, FXWindow* ancestor) {
	for (; w; w = w->getParent()) if (w == ancestor) return true;
	return false;
}

static FXWindow* deepestFocus(FXWindow* w) {
	while (w && w->getFocus()) w = w->getFocus();
	return w;
}

// ---------------------------------------------------------------------
// Hauptfenster
// ---------------------------------------------------------------------
class LogonWindow : public FXMainWindow {
	FXDECLARE(LogonWindow)

	Config cfg;
	DomainInfo dom;
	State state;
	Backend* backend = NULL;

	FXFont* boldFont = NULL;
	Desktop* desk = NULL;

	DlgFrame* welcome = NULL;
	DlgFrame* logon = NULL;
	DlgFrame* shutdown = NULL;
	DlgFrame* msgBox = NULL;
	DlgFrame* prompt = NULL;

	FXTextField* userField = NULL;
	FXTextField* passField = NULL;
	FXHorizontalFrame* domainRow = NULL;
	FXHorizontalFrame* dialupRow = NULL;
	FXListBox* domainBox = NULL;
	FXCheckButton* dialupCheck = NULL;
	FXButton* okBtn = NULL;
	FXButton* shutdownBtn = NULL;
	FXButton* optionsBtn = NULL;
	FXHorizontalFrame* langHolder = NULL;
	LangBox* langBox = NULL;

	FXListBox* sdBox = NULL;
	FXLabel* sdDesc = NULL;
	std::vector<std::string> sdActions;

	TitleBar* msgTitle = NULL;
	FXLabel* msgIcon = NULL;
	FXLabel* msgText = NULL;
	std::function<void()> msgDone;

	FXLabel* promptText = NULL;
	FXTextField* promptField = NULL;
	TitleBar* promptTitle = NULL;

	Animation* helpAnim = NULL;
	bool withTagline = false;
	DlgFrame* helpDlg = NULL;
	AnimView* helpView = NULL;

	std::vector<DlgFrame*> stack;     // sichtbare Dialoge, oberster zuletzt
	bool optionsOpen = false;
	FXPacker* body03 = NULL;          // Server 2003: Bereich unter dem Banner
	FXButton* cancelBtn = NULL;
	bool busy = false;
	bool passwordSent = false;
	std::string pendingPassword;
	std::string pendingUser;
	std::string messages;
	FXIcon* icons[4] = { NULL, NULL, NULL, NULL };

protected:
	LogonWindow() {}

public:
	enum {
		ID_POLL = FXMainWindow::ID_LAST,
		ID_FOCUS,
		ID_HELP,
		ID_LOGON_OK,
		ID_LOGON_CANCEL,
		ID_SHUTDOWN,
		ID_OPTIONS,
		ID_SD_OK,
		ID_SD_CANCEL,
		ID_SD_SELECT,
		ID_MSG_OK,
		ID_PROMPT_OK,
		ID_PROMPT_CANCEL,
		ID_HELP_OK,
		ID_LAST
	};

	LogonWindow(FXApp* a, const Config& c, Backend* b)
		: FXMainWindow(a, "ice2k-logon", NULL, NULL, DECOR_NONE, 0, 0,
			DisplayWidth((Display*)a->getDisplay(), DefaultScreen((Display*)a->getDisplay())),
			DisplayHeight((Display*)a->getDisplay(), DefaultScreen((Display*)a->getDisplay())),
			0,0,0,0, 0,0),
		  cfg(c), backend(b) {
		dom = detectDomains(cfg);
		state = cfg.rememberUser ? loadState() : State();
		optionsOpen = state.options;

		FXFontDesc fd;
		a->getNormalFont()->getFontDesc(fd);
		fd.weight = FXFont::Bold;
		boldFont = new FXFont(a, fd);

		icons[0] = new FXPNGIcon(a, msg_question, 0, IMAGE_NEAREST);
		icons[1] = new FXPNGIcon(a, msg_warning, 0, IMAGE_NEAREST);
		icons[2] = new FXPNGIcon(a, msg_error, 0, IMAGE_NEAREST);
		icons[3] = new FXPNGIcon(a, msg_info, 0, IMAGE_NEAREST);

		desk = new Desktop(this, cfg.background);
		setBackColor(cfg.background);

		// Banner: ausdrücklich angegebene Datei, sonst die der Ausgabe aus
		// msgina.dll (extract-msgina.sh), sonst der eigene Platzhalter.
		if (cfg.srv03) {
			buildAll03(a);
			return;
		}
		MsginaIds ids = msginaIds(cfg.edition);
		std::string dir = cfg.msginaDir + "/msgina_";
		FXImage* banner = loadImageFile(a, cfg.banner);
		if (!banner) banner = loadImageFile(a, dir + ids.banner + ".png");
		withTagline = banner && cfg.tagline && banner->getHeight() == BANNER_MSGINA_H;
		if (withTagline) {
			g_tagNormal = makeFont(a, "Tahoma", 90, false);
		}
		if (!banner) banner = makePlaceholderBanner(a, BANNER_W, BANNER_H, cfg.edition, true);
		FXImage* shortBanner = loadImageFile(a, cfg.bannerShort);
		if (!shortBanner) shortBanner = loadImageFile(a, dir + ids.shortBanner + ".png");
		if (!shortBanner) shortBanner = makePlaceholderBanner(a, SHORT_W, SHORT_H, cfg.edition, false);
		FXImage* band = loadImageFile(a, cfg.band);
		if (!band) band = loadImageFile(a, dir + "103.png");
		if (!band) band = makePlaceholderBand(a, BANNER_W);
		helpAnim = loadAnimation(a, cfg.msginaDir + "/msgina_avi_2413");

		buildWelcome(banner, band);
		buildLogon(banner, band);
		buildShutdown(shortBanner, band);
		buildCommon();
	}

	// Server 2003: eigene Banner je Dialogfeld, weil "Willkommen" (411)
	// und "Windows-Anmeldung" (426) verschieden breit sind und das Bild
	// jeweils die volle Breite füllt.
	void buildAll03(FXApp* a) {
		FXImage* given = loadImageFile(a, cfg.banner);
		FXImage* givenShort = loadImageFile(a, cfg.bannerShort);
		FXImage* givenBand = loadImageFile(a, cfg.band);
		auto banner = [&](int w) { return given ? given : makePlaceholderBanner03(a, w, BANNER_H, cfg.edition); };
		auto band = [&](int w) { return givenBand ? givenBand : makePlaceholderBand03(a, w); };
		helpAnim = loadAnimation(a, cfg.msginaDir + "/msgina_avi_2413");
		if (!helpAnim) helpAnim = loadAnimation(a, "/usr/share/ice2k-logon/msgina/msgina_avi_2413");
		buildWelcome03(banner(W03_WELCOME), band(W03_WELCOME));
		buildLogon03(banner(W03_LOGON), band(W03_LOGON));
		buildShutdown(givenShort ? givenShort : makePlaceholderBanner03(a, SHORT_W, SHORT_H, cfg.edition), band(SHORT_W));
		buildCommon();
	}

	void buildCommon() {
		buildMsgBox();
		buildPrompt();
		buildHelp();

		backend->onPrompt = [this](const std::string& t, bool secret) { authPrompt(t, secret); };
		backend->onMessage = [this](const std::string& t, bool) {
			if (!messages.empty()) messages += "\n";
			messages += t;
		};
		backend->onComplete = [this](bool ok) { authComplete(ok); };
	}

	virtual ~LogonWindow() {
		getApp()->removeTimeout(this, ID_POLL);
		getApp()->removeTimeout(this, ID_FOCUS);
	}

	// --- Aufbau -------------------------------------------------------

	DlgFrame* newDialog(const char* title, TitleBar** tb = NULL) {
		DlgFrame* d = new DlgFrame(desk);
		TitleBar* t = new TitleBar(d, title, boldFont);
		if (tb) *tb = t;
		d->hide();
		return d;
	}

	void buildWelcome(FXImage* banner, FXImage* band) {
		welcome = newDialog(T_WELCOME_TITLE);
		new Banner(welcome, banner, band, 411, withTagline);
		FXVerticalFrame* body = new FXVerticalFrame(welcome, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 7,9,14,4, 0,0);
		body->setBackColor(FXRGB(255,255,255));
		FXHorizontalFrame* row = new FXHorizontalFrame(body, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 13,0);
		row->setBackColor(FXRGB(255,255,255));
		FXIcon* kb = new FXPNGIcon(getApp(), resico_logon_keyboard);
		FXLabel* icon = new FXLabel(row, "", kb, LAYOUT_CENTER_Y, 0,0,0,0, 0,0,0,0);
		icon->setBackColor(FXRGB(255,255,255));
		FXLabel* press = new FXLabel(row, T_WELCOME_PRESS, NULL, LAYOUT_CENTER_Y | JUSTIFY_LEFT, 0,0,0,0, 0,0,0,0);
		press->setBackColor(FXRGB(255,255,255));
		// größere Schrift wie im Original (msgina.dll: Tahoma 12)
		press->setFont(makeFont(getApp(), "Tahoma", 85, false));
		FXLabel* info = new FXLabel(body, T_WELCOME_INFO, NULL, JUSTIFY_LEFT, 0,0,0,0, 2,0,16,0);
		info->setBackColor(FXRGB(255,255,255));
		LinkLabel* help = new LinkLabel(body, T_HELP_LINK, this, ID_HELP, LAYOUT_RIGHT);
		help->setBackColor(FXRGB(255,255,255));
	}

	static const FXuint EXPL = LAYOUT_EXPLICIT;

	void buildWelcome03(FXImage* banner, FXImage* band) {
		const FXColor white = FXRGB(255,255,255);
		welcome = newDialog(T_WELCOME_TITLE);
		new Banner(welcome, banner, band, W03_WELCOME);
		FXPacker* body = new FXPacker(welcome, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,W03_WELCOME,H03_WELCOME, 0,0,0,0, 0,0);
		body->setBackColor(white);
		FXLabel* icon = new FXLabel(body, "", new FXPNGIcon(getApp(), resico_logon_keyboard), EXPL, 10,6,34,28, 0,0,0,0);
		icon->setBackColor(white);
		FXLabel* press = new FXLabel(body, T_WELCOME_PRESS, NULL, EXPL | JUSTIFY_LEFT, 52,11,340,18, 0,0,0,0);
		press->setBackColor(white);
		press->setFont(makeFont(getApp(), "Tahoma", 85, false));
		FXLabel* info = new FXLabel(body, T03_WELCOME_INFO, NULL, EXPL | JUSTIFY_LEFT, 10,46,365,30, 0,0,0,0);
		info->setBackColor(white);
		LinkLabel* help = new LinkLabel(body, T_HELP_LINK, this, ID_HELP, EXPL);
		help->setBackColor(white);
		help->setTextColor(C03_LINK);
		help->position(374, 69, 26, 15);
	}

	void buildLogon03(FXImage* banner, FXImage* band) {
		logon = newDialog(T_LOGON_TITLE);
		new Banner(logon, banner, band, W03_LOGON);
		body03 = new FXPacker(logon, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,W03_LOGON,H03_CLOSED, 0,0,0,0, 0,0);
		auto row = [&](const char* label, int y) {
			FXHorizontalFrame* r = new FXHorizontalFrame(body03, EXPL, 0,y,W03_LOGON,20, 0,0,0,0, 0,0);
			new FXLabel(r, label, NULL, LAYOUT_FIX_WIDTH | LAYOUT_CENTER_Y | JUSTIFY_LEFT, 0,0,96,0, 9,0,0,0);
			return r;
		};
		const FXuint field = FRAME_SUNKEN | FRAME_THICK | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT;
		FXHorizontalFrame* r = row(T_USER, 19);
		userField = new FXTextField(r, 30, this, ID_LOGON_OK, TEXTFIELD_ENTER_ONLY | field, 0,0,266,20, 3,2,1,1);
		r = row(T_PASSWORD, 19 + ROW03);
		passField = new FXTextField(r, 30, this, ID_LOGON_OK, TEXTFIELD_PASSWD | TEXTFIELD_ENTER_ONLY | field, 0,0,266,20, 3,2,1,1);
		domainRow = row(T_DOMAIN, 19 + 2 * ROW03);
		domainBox = new FXListBox(domainRow, NULL, 0, field, 0,0,266,20, 1,1,0,0);

		langHolder = new FXHorizontalFrame(body03, EXPL, 9,0,40,16, 0,0,0,0, 0,0);
		std::string lang = backend->layout();
		langBox = new LangBox(langHolder, lang.empty() ? "DE" : lang.c_str());
		okBtn = mkButton(body03, T_OK, this, ID_LOGON_OK, 75, BUTTON_DEFAULT | BUTTON_INITIAL | EXPL);
		cancelBtn = mkButton(body03, T_CANCEL, this, ID_LOGON_CANCEL, 75, EXPL);
		shutdownBtn = mkButton(body03, T03_SHUTDOWN_BTN, this, ID_SHUTDOWN, 96, EXPL);
		optionsBtn = mkButton(body03, T_OPTIONS_MORE, this, ID_OPTIONS, 75, EXPL);
		fillLogon();
	}

	// "Optionen" bei Server 2003: ohne Domäne kommen nur Sprachkennung und
	// "Herunterfahren..." dazu, "Anmelden an:" erst mit einer Domäne. Darf
	// man nicht herunterfahren, ist der Knopf grau statt versteckt.
	void applyOptions03() {
		const bool dm = optionsOpen && !dom.domains.empty();
		const int shift = dm ? ROW03 : 0;
		const int h = (optionsOpen ? H03_OPEN : H03_CLOSED) + shift;
		const int by = h - 34;
		if (dm) domainRow->show(); else domainRow->hide();
		if (optionsOpen) { langHolder->show(); shutdownBtn->show(); }
		else { langHolder->hide(); shutdownBtn->hide(); }
		langHolder->position(9, by - 9, 40, 16);
		okBtn->position(optionsOpen ? 86 : 186, by, 75, 23);
		cancelBtn->position(optionsOpen ? 165 : 265, by, 75, 23);
		shutdownBtn->position(245, by, 96, 23);
		optionsBtn->position(345, by, 75, 23);
		if (!cfg.allowShutdown) shutdownBtn->disable();
		body03->setHeight(h);
		body03->recalc();
	}

	void buildLogon(FXImage* banner, FXImage* band) {
		logon = newDialog(T_LOGON_TITLE);
		new Banner(logon, banner, band, 419, withTagline);
		FXVerticalFrame* body = new FXVerticalFrame(logon, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 8,7,15,7, 0,8);

		auto row = [&](const char* label) {
			FXHorizontalFrame* r = new FXHorizontalFrame(body, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 0,0);
			new FXLabel(r, label, NULL, LAYOUT_FIX_WIDTH | LAYOUT_CENTER_Y | JUSTIFY_LEFT, 0,0,84,0, 1,0,0,0);
			return r;
		};
		FXHorizontalFrame* r = row(T_USER);
		userField = new FXTextField(r, 30, this, ID_LOGON_OK, TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | FRAME_THICK | LAYOUT_FIX_WIDTH, 0,0,242,0, 2,2,2,2);
		r = row(T_PASSWORD);
		passField = new FXTextField(r, 30, this, ID_LOGON_OK, TEXTFIELD_PASSWD | TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | FRAME_THICK | LAYOUT_FIX_WIDTH, 0,0,242,0, 2,2,2,2);
		domainRow = row(T_DOMAIN);
		domainBox = new FXListBox(domainRow, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FIX_WIDTH, 0,0,242,0, 1,1,1,1);
		dialupRow = new FXHorizontalFrame(body, LAYOUT_FILL_X, 0,0,0,0, 84,0,1,0, 0,0);
		dialupCheck = new FXCheckButton(dialupRow, T_DIALUP, NULL, 0, CHECKBUTTON_NORMAL, 0,0,0,0, 0,2,0,0);
		// Einwahl vor der Anmeldung gibt es nicht -- nur zur Optik.
		dialupCheck->disable();

		FXHorizontalFrame* bottom = new FXHorizontalFrame(body, LAYOUT_FILL_X, 0,0,0,0, 0,0,4,0, 0,0);
		langHolder = new FXHorizontalFrame(bottom, LAYOUT_LEFT | LAYOUT_FILL_Y, 0,0,0,0, 1,0,0,0, 0,0);
		std::string lang = backend->layout();
		langBox = new LangBox(langHolder, lang.empty() ? "DE" : lang.c_str());
		FXHorizontalFrame* btns = new FXHorizontalFrame(bottom, LAYOUT_RIGHT | LAYOUT_BOTTOM, 0,0,0,0, 0,0,0,0, 6,0);
		okBtn = mkButton(btns, T_OK, this, ID_LOGON_OK, 59, BUTTON_DEFAULT | BUTTON_INITIAL);
		mkButton(btns, T_CANCEL, this, ID_LOGON_CANCEL, 69);
		shutdownBtn = mkButton(btns, T_SHUTDOWN_BTN, this, ID_SHUTDOWN, 101);
		optionsBtn = mkButton(btns, T_OPTIONS_MORE, this, ID_OPTIONS, 74);
		fillLogon();
	}

	// Auswahlliste und zuletzt benutzte Werte (beide Versionen)
	void fillLogon() {
		// "Anmelden an:" -- dieser Computer (lokale Linux-Konten), dann die
		// Domänen. Auf einem DC fehlt der Computer nur mit
		// local-logon-on-dc=false, wie bei Windows 2000.
		if (dom.hasLocal) domainBox->appendItem((dom.computer + T_THIS_COMPUTER).c_str());
		for (auto& d : dom.domains) domainBox->appendItem(d.c_str());
		domainBox->setNumVisible(std::min(8, std::max(1, domainBox->getNumItems())));
		int sel = 0;
		std::string want = !state.domain.empty() ? state.domain : cfg.defaultDomain;
		if (want.empty() && !dom.domains.empty()) want = dom.domains[0];
		for (int i = 0; i < domainBox->getNumItems(); i++)
			if (domainValue(i) == upper(want)) sel = i;
		if (domainBox->getNumItems() > 0) domainBox->setCurrentItem(sel);

		if (!state.user.empty()) userField->setText(state.user.c_str());
		applyOptions();
	}

	void buildShutdown(FXImage* banner, FXImage* band) {
		TitleBar* tb;
		shutdown = newDialog(T_SD_TITLE, &tb);
		tb->setCloseTarget(this, ID_SD_CANCEL);
		new Banner(shutdown, banner, band, 411);
		FXHorizontalFrame* body = new FXHorizontalFrame(shutdown, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 18,10,12,10, 30,0);
		FXIcon* pc = new FXPNGIcon(getApp(), resico_logon_computer);
		new FXLabel(body, "", pc, LAYOUT_TOP, 0,0,0,0, 0,0,0,0);
		FXVerticalFrame* col = new FXVerticalFrame(body, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,6);
		new FXLabel(col, T_SD_CHOOSE, NULL, JUSTIFY_LEFT, 0,0,0,0, 0,0,0,0);
		sdBox = new FXListBox(col, this, ID_SD_SELECT, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FIX_WIDTH, 0,0,259,0, 1,1,1,1);
		sdDesc = new FXLabel(col, "", NULL, JUSTIFY_LEFT | JUSTIFY_TOP | LAYOUT_FIX_HEIGHT, 0,0,0,62, 0,0,6,0);
		FXHorizontalFrame* btns = new FXHorizontalFrame(col, LAYOUT_RIGHT, 0,0,0,0, 0,0,0,0, 6,0);
		mkButton(btns, T_OK, this, ID_SD_OK, 75, BUTTON_DEFAULT | BUTTON_INITIAL);
		mkButton(btns, T_CANCEL, this, ID_SD_CANCEL, 75);
	}

	void buildMsgBox() {
		msgBox = newDialog("", &msgTitle);
		msgTitle->setCloseTarget(this, ID_MSG_OK);
		FXVerticalFrame* body = new FXVerticalFrame(msgBox, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 12,12,12,10, 0,12);
		FXHorizontalFrame* row = new FXHorizontalFrame(body, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 14,0);
		msgIcon = new FXLabel(row, "", NULL, LAYOUT_TOP, 0,0,0,0, 0,0,0,0);
		msgText = new FXLabel(row, "", NULL, JUSTIFY_LEFT | LAYOUT_CENTER_Y, 0,0,0,0, 0,0,0,0);
		mkButton(body, T_OK, this, ID_MSG_OK, 75, BUTTON_DEFAULT | BUTTON_INITIAL | LAYOUT_CENTER_X);
	}

	void buildPrompt() {
		prompt = newDialog(T_LOGON_TITLE, &promptTitle);
		FXVerticalFrame* body = new FXVerticalFrame(prompt, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 12,12,12,10, 0,8);
		promptText = new FXLabel(body, "", NULL, JUSTIFY_LEFT, 0,0,0,0, 0,0,0,0);
		promptField = new FXTextField(body, 30, this, ID_PROMPT_OK, TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | FRAME_THICK | LAYOUT_FIX_WIDTH, 0,0,280,0, 2,2,2,2);
		FXHorizontalFrame* btns = new FXHorizontalFrame(body, LAYOUT_RIGHT, 0,0,0,0, 0,0,4,0, 6,0);
		mkButton(btns, T_OK, this, ID_PROMPT_OK, 75, BUTTON_DEFAULT | BUTTON_INITIAL);
		mkButton(btns, T_CANCEL, this, ID_PROMPT_CANCEL, 75);
	}

	// "Hilfe bei der Anmeldung" (Dialogvorlage 109): Überschrift, Animation,
	// Erklärung in einem schreibgeschützten Textfeld, OK.
	void buildHelp() {
		TitleBar* tb;
		helpDlg = newDialog(T_HELP_TITLE, &tb);
		tb->setCloseTarget(this, ID_HELP_OK);
		FXVerticalFrame* body = new FXVerticalFrame(helpDlg, LAYOUT_FILL_X | LAYOUT_FILL_Y | LAYOUT_FIX_WIDTH, 0,0,378,0, 10,10,10,10, 0,8);
		new BoldLabel(body, T_HELP_HEAD, makeFont(getApp(), "Tahoma", 110, false));
		if (helpAnim) helpView = new AnimView(body, helpAnim, getApp()->getNormalFont());
		FXText* text = new FXText(body, NULL, 0, TEXT_READONLY | TEXT_WORDWRAP | FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,122, 3,3,2,2);
		text->setText(T_HELP_TEXT);
		text->setVisibleColumns(40);
		text->setBackColor(getApp()->getBaseColor());
		mkButton(body, T_OK, this, ID_HELP_OK, 75, BUTTON_DEFAULT | BUTTON_INITIAL | LAYOUT_RIGHT);
	}

	virtual void create() {
		FXMainWindow::create();
		boldFont->create();
		if (g_tagNormal) g_tagNormal->create();
		for (auto i : icons) i->create();
		show(PLACEMENT_DEFAULT);
		move(0, 0);
		if (cfg.requireSAS) showDialog(welcome);
		else showLogon();
		getApp()->addTimeout(this, ID_POLL, 25);
		getApp()->addTimeout(this, ID_FOCUS, 150);
	}

	// --- Dialogverwaltung ----------------------------------------------

	DlgFrame* top() { return stack.empty() ? NULL : stack.back(); }

	void showDialog(DlgFrame* d, DlgFrame* near = NULL) {
		if (near && near->placed) {
			d->px = near->px + 1;
			d->py = near->py + 2;
			d->placed = true;
		}
		stack.erase(std::remove(stack.begin(), stack.end(), d), stack.end());
		stack.push_back(d);
		d->show();
		d->raise();
		desk->recalc();
		updateActive();
		focusTop();
	}

	// Nur das oberste Dialogfeld hat eine aktive (blaue) Titelleiste.
	void updateActive() {
		for (DlgFrame* d : stack) {
			TitleBar* tb = dynamic_cast<TitleBar*>(d->getFirst());
			if (tb) tb->setActive(d == top());
		}
	}

	// Darf ein Maus-Ereignis an dieses Fenster? Nur, wenn es im obersten
	// Dialogfeld liegt -- wie bei einem modalen Windows-Dialog.
	bool acceptsPointer(FXWindow* w) {
		if (getApp()->getPopupWindow()) return true;   // offene Auswahlliste
		DlgFrame* t = top();
		return !t || isInside(w, t);
	}

	void hideDialog(DlgFrame* d) {
		d->hide();
		stack.erase(std::remove(stack.begin(), stack.end(), d), stack.end());
		desk->recalc();
		updateActive();
		focusTop();
	}

	void focusTop() {
		DlgFrame* t = top();
		if (!t) return;
		FXWindow* f = NULL;
		if (t == logon) f = (!userField->getText().empty() && passField->isEnabled()) ? (FXWindow*)passField : (FXWindow*)userField;
		else if (t == shutdown) f = sdBox;
		else if (t == prompt) f = promptField;
		else if (t == msgBox || t == welcome) f = NULL;
		if (f && f->isEnabled()) {
			f->setFocus();
			if (f == passField || f == userField || f == promptField) ((FXTextField*)f)->selectAll();
		} else {
			t->setFocus();
		}
	}

	void showLogon() {
		hideDialog(welcome);
		if (!passField->getText().empty()) passField->setText("");
		showDialog(logon);
	}

	void message(const FXString& title, const FXString& text, int icon, std::function<void()> done = nullptr) {
		msgTitle->setTitle(title);
		msgText->setText(text);
		msgIcon->setIcon(icons[icon]);
		msgDone = done;
		msgBox->placed = false;
		showDialog(msgBox);
	}

	// --- Anmelden an ----------------------------------------------------

	std::string domainValue(int i) {
		if (i < 0 || i >= domainBox->getNumItems()) return "";
		std::string s = domainBox->getItemText(i).text();
		size_t p = s.find(T_THIS_COMPUTER);
		return p == std::string::npos ? s : s.substr(0, p);
	}

	bool localSelected() {
		int i = domainBox->getCurrentItem();
		return dom.hasLocal && i == 0;
	}

	std::string fullUserName(const std::string& user) {
		if (domainBox->getNumItems() == 0 || localSelected()) return user;
		if (user.find('\\') != std::string::npos || user.find('@') != std::string::npos) return user;
		return domainValue(domainBox->getCurrentItem()) + cfg.separator + user;
	}

	void applyOptions() {
		optionsBtn->setText(optionsOpen ? T_OPTIONS_LESS : T_OPTIONS_MORE);
		if (cfg.srv03) {
			applyOptions03();
		} else if (optionsOpen) {
			domainRow->show();
			dialupRow->show();
			langHolder->show();
			if (cfg.allowShutdown) shutdownBtn->show(); else shutdownBtn->hide();
		} else {
			domainRow->hide();
			dialupRow->hide();
			langHolder->hide();
			shutdownBtn->hide();
		}
		// Ausgegraut nur ohne Domäne (Arbeitsgruppe) -- auf einem DC
		// steht nur die Domäne darin, das Feld bleibt aber bedienbar.
		if (dom.domains.empty()) domainBox->disable();
		logon->recalc();
		desk->recalc();
	}

	void setBusy(bool b) {
		busy = b;
		setBranchEnabled(logon, !b);
		if (!b) {
			if (dialupCheck) dialupCheck->disable();
			if (cfg.srv03 && !cfg.allowShutdown) shutdownBtn->disable();
			if (dom.domains.empty()) domainBox->disable();
		}
		setWaitCursor(b);
	}

	// Sanduhr nur, solange wirklich gewartet wird -- nicht mehr, sobald
	// die Meldung über eine fehlgeschlagene Anmeldung dasteht.
	bool waiting = false;
	void setWaitCursor(bool w) {
		if (w == waiting) return;
		waiting = w;
		if (w) getApp()->beginWaitCursor(); else getApp()->endWaitCursor();
	}

	// --- Anmeldung -------------------------------------------------------

	void startLogon() {
		if (busy) return;
		std::string user = trim(userField->getText().text());
		if (user.empty()) {
			userField->setFocus();
			return;
		}
		pendingUser = user;
		pendingPassword = passField->getText().text();
		passwordSent = false;
		messages.clear();
		setBusy(true);
		backend->authenticate(fullUserName(user));
	}

	void authPrompt(const std::string& text, bool secret) {
		if (!busy) return;
		if (secret && !passwordSent) {
			passwordSent = true;
			std::string pw;
			pw.swap(pendingPassword);
			backend->respond(pw);
			return;
		}
		// Weitere Abfrage (z.B. neues Kennwort): eigenes Dialogfeld.
		std::string t = messages.empty() ? text : messages + "\n\n" + text;
		messages.clear();
		promptText->setText(t.c_str());
		promptTitle->setTitle(secret ? T_PW_CHANGE : T_LOGON_TITLE);
		promptField->setText("");
		promptField->setTextStyle((promptField->getTextStyle() & ~TEXTFIELD_PASSWD) | (secret ? TEXTFIELD_PASSWD : 0));
		prompt->placed = false;
		showDialog(prompt);
	}

	void authComplete(bool ok) {
		if (!busy) return;
		hideDialog(prompt);
		if (ok) {
			if (cfg.rememberUser) {
				state.user = pendingUser;
				state.domain = domainBox->getNumItems() ? domainValue(domainBox->getCurrentItem()) : "";
				state.options = optionsOpen;
				saveState(state);
			}
			std::string err;
			if (backend->startSession(cfg.session, err)) {
				getApp()->exit(0);
				return;
			}
			fprintf(stderr, "ice2k-logon: start session: %s\n", err.c_str());
			finishFailure(FXString(T_SESSION_FAIL) + (err.empty() ? "" : ("\n\n" + err).c_str()));
			return;
		}
		FXString text = T_FAIL_TEXT;
		if (!messages.empty()) text += ("\n\n" + messages).c_str();
		finishFailure(text);
	}

	void finishFailure(const FXString& text) {
		messages.clear();
		setWaitCursor(false);
		message(T_FAIL_TITLE, text, 1, [this] {
			setBusy(false);
			passField->setText("");
			focusTop();
		});
	}

	void cancelLogon() {
		if (busy) return;
		passField->setText("");
		if (cfg.requireSAS) {
			hideDialog(logon);
			showDialog(welcome);
		} else {
			focusTop();
		}
	}

	// --- Herunterfahren ---------------------------------------------------

	void openShutdown() {
		sdBox->clearItems();
		sdActions.clear();
		auto add = [&](const char* label, const char* action) {
			sdBox->appendItem(label);
			sdActions.push_back(action);
		};
		if (backend->can("shutdown")) add(T_SD_SHUTDOWN, "shutdown");
		if (backend->can("restart")) add(T_SD_RESTART, "restart");
		if (cfg.allowSleep && backend->can("suspend")) add(T_SD_STANDBY, "suspend");
		if (cfg.allowSleep && backend->can("hibernate")) add(T_SD_HIBERNATE, "hibernate");
		if (sdActions.empty()) {
			// liblightdm fragt logind (CanPowerOff/CanReboot); ohne polkit
			// lautet die Antwort für den Greeter-Benutzer "no"/"challenge".
			fprintf(stderr, "ice2k-logon: logind erlaubt weder Herunterfahren noch Neustart (polkitd installiert?)\n");
			message(T_POWER_TITLE, T_POWER_DENIED, 2);
			return;
		}
		sdBox->setNumVisible(sdActions.size());
		sdBox->setCurrentItem(0);
		updateShutdownText();
		showDialog(shutdown, logon);
	}

	void updateShutdownText() {
		int i = sdBox->getCurrentItem();
		std::string a = i >= 0 && i < (int)sdActions.size() ? sdActions[i] : "";
		const char* d = a == "shutdown" ? T_SD_D_SHUTDOWN : a == "restart" ? T_SD_D_RESTART
			: a == "suspend" ? T_SD_D_STANDBY : a == "hibernate" ? T_SD_D_HIBERNATE : "";
		sdDesc->setText(d);
	}

	// --- Nachrichten ------------------------------------------------------

	long onPoll(FXObject*, FXSelector, void*) {
		backend->poll();
		getApp()->addTimeout(this, ID_POLL, 25);
		return 1;
	}

	// Ohne Fenstermanager bekommt niemand den Tastaturfokus von selbst.
	long onFocusTimer(FXObject*, FXSelector, void*) {
		Display* dpy = (Display*)getApp()->getDisplay();
		XWindowAttributes wa;
		if (XGetWindowAttributes(dpy, (Window)id(), &wa) && wa.map_state == IsViewable) {
			XSetInputFocus(dpy, (Window)id(), RevertToParent, CurrentTime);
			XFlush(dpy);
			focusTop();
		} else {
			getApp()->addTimeout(this, ID_FOCUS, 100);
		}
		return 1;
	}

	long onKeyPress(FXObject* s, FXSelector sel, void* ptr) {
		FXEvent* ev = (FXEvent*)ptr;
		bool del = ev->code == KEY_Delete || ev->code == KEY_KP_Delete || ev->code == KEY_KP_Decimal;
		if ((ev->state & CONTROLMASK) && (ev->state & ALTMASK) && del) {
			if (top() == welcome) showLogon();
			return 1;
		}
		// Offene Auswahlliste: Tasten gehören ihr.
		if (getApp()->getPopupWindow()) return FXMainWindow::onKeyPress(s, sel, ptr);
		DlgFrame* t = top();
		if (ev->code == KEY_Escape && t) {
			if (t == msgBox) handle(this, FXSEL(SEL_COMMAND, ID_MSG_OK), NULL);
			else if (t == helpDlg) handle(this, FXSEL(SEL_COMMAND, ID_HELP_OK), NULL);
			else if (t == prompt) handle(this, FXSEL(SEL_COMMAND, ID_PROMPT_CANCEL), NULL);
			else if (t == shutdown) handle(this, FXSEL(SEL_COMMAND, ID_SD_CANCEL), NULL);
			else if (t == logon) handle(this, FXSEL(SEL_COMMAND, ID_LOGON_CANCEL), NULL);
			return 1;
		}
		if ((ev->code == KEY_Return || ev->code == KEY_KP_Enter) && t) {
			FXWindow* f = deepestFocus(this);
			bool onButton = f && f->isMemberOf(FXMETACLASS(FXButton)) && isInside(f, t);
			if (!onButton) {
				if (t == msgBox) return handle(this, FXSEL(SEL_COMMAND, ID_MSG_OK), NULL);
				if (t == helpDlg) return handle(this, FXSEL(SEL_COMMAND, ID_HELP_OK), NULL);
				if (t == shutdown) return handle(this, FXSEL(SEL_COMMAND, ID_SD_OK), NULL);
				if (t == logon && !f->isMemberOf(FXMETACLASS(FXTextField)))
					return handle(this, FXSEL(SEL_COMMAND, ID_LOGON_OK), NULL);
			}
		}
		// Eingaben gehören immer dem obersten Dialogfeld.
		if (t) {
			FXWindow* f = deepestFocus(this);
			if (!f || !isInside(f, t)) focusTop();
		}
		return FXMainWindow::onKeyPress(s, sel, ptr);
	}

	// Klicks in verdeckte Dialogfelder bewirken nichts.
	bool blocked(DlgFrame* d) { return top() != d; }

	long onHelp(FXObject*, FXSelector, void*) {
		if (blocked(welcome)) return 1;
		helpDlg->placed = false;
		showDialog(helpDlg);
		if (helpView) helpView->start();
		return 1;
	}

	long onLogonOk(FXObject*, FXSelector, void*) {
		if (blocked(logon)) return 1;
		startLogon();
		return 1;
	}

	long onLogonCancel(FXObject*, FXSelector, void*) {
		if (blocked(logon)) return 1;
		cancelLogon();
		return 1;
	}

	long onShutdown(FXObject*, FXSelector, void*) {
		if (blocked(logon) || busy) return 1;
		openShutdown();
		return 1;
	}

	long onOptions(FXObject*, FXSelector, void*) {
		if (blocked(logon) || busy) return 1;
		optionsOpen = !optionsOpen;
		applyOptions();
		return 1;
	}

	long onSdSelect(FXObject*, FXSelector, void*) {
		updateShutdownText();
		return 1;
	}

	long onSdOk(FXObject*, FXSelector, void*) {
		if (blocked(shutdown)) return 1;
		int i = sdBox->getCurrentItem();
		if (i < 0 || i >= (int)sdActions.size()) return 1;
		std::string err;
		hideDialog(shutdown);
		if (!backend->power(sdActions[i], err)) {
			fprintf(stderr, "ice2k-logon: %s: %s\n", sdActions[i].c_str(), err.c_str());
			message(T_SD_TITLE, FXString(T_POWER_FAIL) + (err.empty() ? "" : ("\n\n" + err).c_str()), 2);
		}
		return 1;
	}

	long onSdCancel(FXObject*, FXSelector, void*) {
		if (blocked(shutdown)) return 1;
		hideDialog(shutdown);
		return 1;
	}

	long onMsgOk(FXObject*, FXSelector, void*) {
		if (blocked(msgBox)) return 1;
		hideDialog(msgBox);
		auto done = msgDone;
		msgDone = nullptr;
		if (done) done();
		return 1;
	}

	long onPromptOk(FXObject*, FXSelector, void*) {
		if (blocked(prompt)) return 1;
		std::string answer = promptField->getText().text();
		promptField->setText("");
		hideDialog(prompt);
		backend->respond(answer);
		return 1;
	}

	long onHelpOk(FXObject*, FXSelector, void*) {
		if (blocked(helpDlg)) return 1;
		if (helpView) helpView->stop();
		hideDialog(helpDlg);
		return 1;
	}

	long onPromptCancel(FXObject*, FXSelector, void*) {
		if (blocked(prompt)) return 1;
		promptField->setText("");
		hideDialog(prompt);
		backend->cancel();
		setBusy(false);
		passField->setText("");
		focusTop();
		return 1;
	}
};

FXDEFMAP(LogonWindow) LogonWindowMap[] = {
	FXMAPFUNC(SEL_KEYPRESS, 0, LogonWindow::onKeyPress),
	FXMAPFUNC(SEL_TIMEOUT, LogonWindow::ID_POLL, LogonWindow::onPoll),
	FXMAPFUNC(SEL_TIMEOUT, LogonWindow::ID_FOCUS, LogonWindow::onFocusTimer),
	FXMAPFUNC(SEL_COMMAND, LogonWindow::ID_HELP, LogonWindow::onHelp),
	FXMAPFUNC(SEL_COMMAND, LogonWindow::ID_LOGON_OK, LogonWindow::onLogonOk),
	FXMAPFUNC(SEL_COMMAND, LogonWindow::ID_LOGON_CANCEL, LogonWindow::onLogonCancel),
	FXMAPFUNC(SEL_COMMAND, LogonWindow::ID_SHUTDOWN, LogonWindow::onShutdown),
	FXMAPFUNC(SEL_COMMAND, LogonWindow::ID_OPTIONS, LogonWindow::onOptions),
	FXMAPFUNC(SEL_COMMAND, LogonWindow::ID_SD_SELECT, LogonWindow::onSdSelect),
	FXMAPFUNC(SEL_COMMAND, LogonWindow::ID_SD_OK, LogonWindow::onSdOk),
	FXMAPFUNC(SEL_COMMAND, LogonWindow::ID_SD_CANCEL, LogonWindow::onSdCancel),
	FXMAPFUNC(SEL_COMMAND, LogonWindow::ID_MSG_OK, LogonWindow::onMsgOk),
	FXMAPFUNC(SEL_COMMAND, LogonWindow::ID_PROMPT_OK, LogonWindow::onPromptOk),
	FXMAPFUNC(SEL_COMMAND, LogonWindow::ID_PROMPT_CANCEL, LogonWindow::onPromptCancel),
	FXMAPFUNC(SEL_COMMAND, LogonWindow::ID_HELP_OK, LogonWindow::onHelpOk),
};
FXIMPLEMENT(LogonWindow, FXMainWindow, LogonWindowMap, ARRAYNUMBER(LogonWindowMap))

// ---------------------------------------------------------------------

// Filtert Mausereignisse, bevor FOX sie verteilt: Klicks, Ziehen und
// Mausrad in verdeckten Dialogfeldern (und auf dem Hintergrund) kommen
// nicht an; Windows quittiert das mit einem Signalton.
class LogonApp : public FXApp {
public:
	std::function<bool(FXWindow*)> acceptsPointer;
	LogonApp() : FXApp("ice2k-logon", "ice2k") {}
protected:
	virtual bool dispatchEvent(FXRawEvent& ev) {
		if (acceptsPointer && (ev.xany.type == ButtonPress || ev.xany.type == ButtonRelease || ev.xany.type == MotionNotify)) {
			FXWindow* w = findWindowWithId(ev.xany.window);
			if (w && !acceptsPointer(w)) {
				if (ev.xany.type == ButtonPress && ev.xbutton.button <= 3) XBell((Display*)getDisplay(), 0);
				return true;
			}
		}
		return FXApp::dispatchEvent(ev);
	}
};

static void usage() {
	fprintf(stderr,
		"Aufruf: ice2k-logon [--demo] [--config DATEI]\n"
		"  --demo          ohne LightDM ausprobieren (Kennwort: ice2k)\n"
		"  --config DATEI  statt %s\n", CONFIG_FILE);
}

int main(int argc, char* argv[]) {
	bool demo = false;
	const char* configPath = CONFIG_FILE;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--demo")) demo = true;
		else if (!strcmp(argv[i], "--config") && i + 1 < argc) configPath = argv[++i];
		else if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) { usage(); return 0; }
	}

	Config cfg;
	loadConfig(configPath, cfg);

	Backend* backend = demo ? (Backend*)new DemoBackend : (Backend*)new LightDMBackend;
	std::string err;
	if (!backend->connect(err)) {
		fprintf(stderr, "ice2k-logon: %s: %s\n", T_NO_DAEMON, err.c_str());
		return 1;
	}

	// Mauszeiger: FOX nimmt die Standardzeiger des X-Servers (left_ptr,
	// watch ...), libXcursor ersetzt sie durch das Thema aus
	// XCURSOR_THEME -- gesucht in ~/.icons, /usr/share/icons usw.
	if (!cfg.cursorTheme.empty()) setenv("XCURSOR_THEME", cfg.cursorTheme.c_str(), 1);
	if (cfg.cursorSize > 0) setenv("XCURSOR_SIZE", std::to_string(cfg.cursorSize).c_str(), 1);

	// Der Greeter-Benutzer hat keine ice2k-Einstellungen: klassisches
	// Farbschema und Schrift fest setzen.
	LogonApp app;
	app.init(argc, argv);

	// Auch der Hintergrund des X-Servers bekommt den Pfeil statt des
	// "X" -- sichtbar, bis das Vollbildfenster steht.
	Display* dpy = (Display*)app.getDisplay();
	XDefineCursor(dpy, DefaultRootWindow(dpy), XCreateFontCursor(dpy, XC_left_ptr));
	XFlush(dpy);
	app.setBaseColor(C_FACE);
	app.setHiliteColor(C_HILITE);
	app.setShadowColor(C_SHADOW);
	app.setBorderColor(C_DKSHADOW);
	app.setBackColor(FXRGB(255,255,255));
	app.setForeColor(FXRGB(0,0,0));
	app.setSelforeColor(FXRGB(255,255,255));
	app.setSelbackColor(C_CAPTION1);
	app.setTipbackColor(FXRGB(255,255,225));
	app.setNormalFont(new FXFont(&app, cfg.font.c_str()));

	LogonWindow* win = new LogonWindow(&app, cfg, backend);
	app.acceptsPointer = [win](FXWindow* w) { return win->acceptsPointer(w); };
	app.create();
	int rc = app.run();
	delete backend;
	return rc;
}
