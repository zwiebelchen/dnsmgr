// dcpromo.cpp
//
// Assistent zum Installieren von Active Directory fuer ice2k --
// Nachbau des Windows-2000-"dcpromo"-Assistenten. Backend: Samba als
// AD-Domain-Controller (samba-tool domain provision).
//
// Bietet zwei Wege fuer den DNS-Teil der Domaene:
//  - "Windows-2000-kompatibel": Funktionsebene 2000, Sambas eigener
//    DNS-Server (SAMBA_INTERNAL) auf Port 53; BIND9 (das dnsmgr
//    verwaltet) zieht auf einen anderen Port um und wird ueber
//    Sambas "dns forwarder" fuer alle anderen Zonen erreichbar.
//  - "Moderne AD-Integration": Funktionsebene 2003, BIND9 bedient die
//    AD-Zone direkt ueber das DLZ-Modul, bleibt alleiniger
//    Port-53-Server.
// Ein spaeterer Wechsel von Windows-2000-kompatibel zur modernen
// Variante ist als eigene Aktion moeglich (samba_upgradedns).

#include <fx.h>
#include <FXPNGIcon.h>
#include <FXGIFIcon.h>
#include <FXThread.h>
#include "res/foxres.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <unistd.h>
#include <time.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <ifaddrs.h>
#include "joincore.h"
#include "../common/ad/dcrole.h"
#include <atomic>
#include <vector>
#include <string>
#include <fstream>
#include <sstream>
#include <algorithm>
#include "../common/ui/msgbox.h"
#include "../common/ui/wizard03.h"
#include "../common/ui/wizard2k.h"
#include "../common/edition/edition.h"

FXApp* app;
static bool g_haveRoot = false;

// Geteilter Zustand zwischen dem Hintergrund-Thread (fuehrt
// samba-tool/apt-get aus) und dem GUI-Thread (pollt per Timer, ohne
// dabei selbst zu blockieren -- das Fenster bleibt die ganze Zeit
// bedienbar/repaintbar).
static std::atomic<bool> g_workerDone(false);
static bool g_workerResult = false;
static FXString g_workerErrorMsg;
static std::string g_workerLog;
// Ergebnis der Dienstprüfung am Ende -- bestimmt den Abschlusstext.
static bool g_servicesRunning = true;
static bool g_servicesEnabled = true;

static const char* SMB_CONF = "/etc/samba/smb.conf";
static const char* DEMOTE_MARKER = "/var/lib/samba/ice2k-demotion";
static const char* BIND_LOCAL = "/etc/bind/named.conf.local";
static const char* BIND_OPTIONS = "/etc/bind/named.conf.options";
static const int BIND_ALT_PORT = 5353; // Port, auf den BIND9 im Win2k-kompatiblen Modus ausweicht
static const char* RESOLV_CONF_EARLY = "/etc/resolv.conf";

// ---------------------------------------------------------------------
// Root-Rechte ueber i2ksudo -- identisches Muster wie in dnsmgr/dhcpmgr/
// compmgmt.
// ---------------------------------------------------------------------
static int runAsRoot(const std::vector<FXString>& args) {
	std::vector<char*> argv;
	argv.push_back((char*)"i2ksudo");
	for (auto& a : args) argv.push_back((char*)a.text());
	argv.push_back(NULL);

	pid_t pid = fork();
	if (pid == 0) {
		execvp("i2ksudo", argv.data());
		_exit(127);
	} else if (pid > 0) {
		int status = 0;
		waitpid(pid, &status, 0);
		if (WIFEXITED(status)) return WEXITSTATUS(status);
		return -1;
	}
	return -1;
}

static int runAsRootWithStdin(const std::vector<FXString>& args, const std::string& input) __attribute__((unused));
static int runAsRootWithStdin(const std::vector<FXString>& args, const std::string& input) {
	std::vector<char*> argv;
	argv.push_back((char*)"i2ksudo");
	for (auto& a : args) argv.push_back((char*)a.text());
	argv.push_back(NULL);

	int pipefd[2];
	if (pipe(pipefd) != 0) return -1;

	pid_t pid = fork();
	if (pid == 0) {
		dup2(pipefd[0], STDIN_FILENO);
		close(pipefd[0]);
		close(pipefd[1]);
		execvp("i2ksudo", argv.data());
		_exit(127);
	} else if (pid > 0) {
		close(pipefd[0]);
		ssize_t written = write(pipefd[1], input.data(), input.size());
		(void)written;
		close(pipefd[1]);
		int status = 0;
		waitpid(pid, &status, 0);
		if (WIFEXITED(status)) return WEXITSTATUS(status);
		return -1;
	}
	return -1;
}

// Wie runAsRoot(), gibt aber zusaetzlich die kombinierte stdout/stderr-
// Ausgabe zurueck -- fuer das Fortschritts-Protokoll im Assistenten.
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
		execvp("i2ksudo", argv.data());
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
	return -1;
}

// ---------------------------------------------------------------------
// Prueft, ob alle fuer Samba-AD-DC noetigen Pakete installiert sind --
// wir hatten selbst beim Testen erlebt, dass mehrere davon auf einem
// frisch installierten Debian noch fehlen (samba-tool allein reicht
// nicht: Schema-Dateien, DSDB-/VFS-Module und winbind kommen erst mit
// separaten Paketen). Erkennung ueber eine representative Datei je
// Paket statt "dpkg -s", damit es auch dann korrekt erkennt, wenn ein
// Paket nur unvollstaendig konfiguriert wurde.
// ---------------------------------------------------------------------
struct PkgCheck { const char* pkg; const char* checkFile; };
static const PkgCheck REQUIRED_PACKAGES[] = {
	{ "samba", "/usr/sbin/samba" },
	{ "samba-common-bin", "/usr/bin/samba-tool" },
	{ "samba-ad-provision", "/usr/share/samba/setup/ad-schema/AD_DS_Attributes_Windows_Server_v1903.ldf" },
	{ "samba-dsdb-modules", "/usr/lib/x86_64-linux-gnu/samba/ldb/samba_secrets.so" },
	{ "samba-vfs-modules", "/usr/lib/x86_64-linux-gnu/samba/vfs/acl_xattr.so" },
	{ "winbind", "/usr/sbin/winbindd" },
	// Anmeldung mit Domaenenkonten am Server selbst (LightDM/ice2k-logon,
	// Konsole, SSH): PAM- und NSS-Modul von winbind.
	{ "libpam-winbind", "/usr/lib/x86_64-linux-gnu/security/pam_winbind.so" },
	{ "libnss-winbind", "/usr/lib/x86_64-linux-gnu/libnss_winbind.so.2" },
	{ "bind9", "/usr/sbin/named" },
	// ldapadd/ldapmodify/ldapsearch braucht dsadmin fuer GPO-Erweiterungen
	// (Softwareinstallation, Skripte, Ordnerumleitung); smbclient ist zum
	// Pruefen von Freigaben auf dem Server selbst kaum zu ersetzen.
	{ "ldap-utils", "/usr/bin/ldapadd" },
	{ "smbclient", "/usr/bin/smbclient" },
	// Ein Domaenencontroller muss Zeitgeber sein: Windows-Clients holen
	// ihre Uhr beim DC, und Kerberos laesst nur fuenf Minuten Abweichung
	// zu. Ohne Zeitdienst scheitert die Computerrichtlinie mit
	// SEC_E_TIME_SKEW (0x80090324) -- der Client meldet dann nur
	// "Die Abfrage der Liste der Gruppenrichtlinienobjekte ist
	// fehlgeschlagen", was in eine voellig falsche Richtung weist.
	{ "ntpsec", "/usr/sbin/ntpd" },
};

static std::vector<FXString> findMissingPackages() {
	std::vector<FXString> missing;
	for (auto& p : REQUIRED_PACKAGES) {
		if (access(p.checkFile, F_OK) != 0) missing.push_back(FXString(p.pkg));
	}
	return missing;
}

// Installiert die fehlenden Pakete per apt-get. Nicht-interaktiv und
// mit "--force-confold", damit ein Rueckfrage-Dialog zu named.conf.local
// (haben wir selbst erlebt: dnsmgr legt dort schon eine eigene Datei
// an) den Assistenten nicht haengen laesst -- die bestehende, von
// dnsmgr verwaltete Datei bleibt dabei unangetastet.
static bool installMissingPackages(const std::vector<FXString>& pkgs, std::string& log, FXString& errorMsg) {
	log += "Aktualisiere Paketlisten (apt-get update)...\n";
	std::string out;
	runAsRootCaptured({ FXString("apt-get"), FXString("update") }, out);
	log += out + "\n";

	FXString pkgList;
	for (auto& p : pkgs) pkgList += p + " ";
	log += "Installiere fehlende Pakete: " + std::string(pkgList.text()) + "\n";

	std::vector<FXString> args = {
		FXString("env"), FXString("DEBIAN_FRONTEND=noninteractive"),
		FXString("apt-get"), FXString("install"), FXString("-y"),
		FXString("-o"), FXString("Dpkg::Options::=--force-confold"),
	};
	for (auto& p : pkgs) args.push_back(p);

	out.clear();
	int rc = runAsRootCaptured(args, out);
	log += out + "\n";
	if (rc != 0) { errorMsg = "Installation der fehlenden Pakete ist fehlgeschlagen (siehe Protokoll)."; return false; }
	log += "Pakete erfolgreich installiert.\n\n";
	return true;
}

static bool writeFileAsRoot(const FXString& path, const std::string& content) {
	char tmpname[] = "/tmp/dcpromo_XXXXXX";
	int fd = mkstemp(tmpname);
	if (fd < 0) return false;
	FILE* f = fdopen(fd, "w");
	if (!f) { close(fd); unlink(tmpname); return false; }
	fwrite(content.data(), 1, content.size(), f);
	fclose(f);

	int rc = runAsRoot({ FXString("cp"), FXString(tmpname), path });
	unlink(tmpname);
	if (rc != 0) return false;
	runAsRoot({ FXString("chmod"), FXString("644"), path });
	return true;
}

// Liest eine Datei; ist sie für den angemeldeten Benutzer nicht lesbar,
// über root. Nötig z.B. für /var/lib/samba/bind-dns/named.conf: Samba legt
// das Verzeichnis mit 0770 root:bind an, der Benutzer der Oberfläche darf
// dort nicht hinein -- ohne diesen Umweg meldete dcpromo die Datei als
// "nicht gefunden", obwohl die Provisionierung sie geschrieben hatte.
static std::string readFile(const FXString& path) {
	std::ifstream in(path.text());
	if (in.is_open()) return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	std::string out;
	if (runAsRootCaptured({ FXString("cat"), path }, out) != 0) return "";
	return out;
}

// Gibt es die Datei (als root geprüft)?
static bool fileExistsAsRoot(const FXString& path) {
	return runAsRoot({ FXString("test"), FXString("-f"), path }) == 0;
}

// ---------------------------------------------------------------------
// Aktuellen Domaenenstatus ermitteln -- reines Auslesen von smb.conf,
// unprivilegiert (die Datei ist nach der Provisionierung 644).
// ---------------------------------------------------------------------
static ice2kdc::Role localDcRole() {
	std::string out;
	int rc=runAsRootCaptured({"timeout","30","/usr/bin/python3","-I","-c",ice2kdc::probe},out);
	return ice2kdc::parse(rc,out);
}

struct DomainState {
	ice2kdc::Role dcRole = ice2kdc::Unknown;
	bool isProvisioned = false;
	bool win2kCompatible = false; // true = SAMBA_INTERNAL + dns forwarder, false = BIND9_DLZ
	FXString realm, workgroup;
};

static FXString smbConfValue(const std::string& conf, const char* key) {
	std::istringstream iss(conf);
	std::string line;
	while (std::getline(iss, line)) {
		size_t p = line.find('=');
		if (p == std::string::npos) continue;
		std::string k = line.substr(0, p);
		// Trim
		size_t a = k.find_first_not_of(" \t");
		size_t b = k.find_last_not_of(" \t");
		if (a == std::string::npos) continue;
		k = k.substr(a, b - a + 1);
		if (k != key) continue;
		std::string v = line.substr(p + 1);
		a = v.find_first_not_of(" \t");
		b = v.find_last_not_of(" \t\r\n");
		if (a == std::string::npos) return "";
		return FXString(v.substr(a, b - a + 1).c_str());
	}
	return "";
}

static DomainState detectDomainState() {
	DomainState st;
	std::string conf = readFile(SMB_CONF);
	if (conf.empty()) return st;
	FXString role = smbConfValue(conf, "server role");
	if (role.find("domain controller") < 0) return st;
	st.isProvisioned = true;
	if (g_haveRoot) st.dcRole=localDcRole();
	st.realm = smbConfValue(conf, "realm");
	st.workgroup = smbConfValue(conf, "workgroup");
	FXString forwarder = smbConfValue(conf, "dns forwarder");
	st.win2kCompatible = !forwarder.empty();
	return st;
}

// ---------------------------------------------------------------------
// Hilfsfunktionen fuer die BIND9-Seite (analog zu den Handgriffen, die
// wir beim manuellen Testen gebraucht haben).
// ---------------------------------------------------------------------

// Steht eine Anweisung aktiv (nicht auskommentiert) in der Datei?
// Debians named.conf.options enthaelt z.B. "// forwarders {" als
// Beispiel -- das darf nicht als vorhandene Weiterleitung zaehlen.
static bool bindConfHasActive(const std::string& conf, const std::string& needle) {
	std::istringstream iss(conf);
	std::string line;
	while (std::getline(iss, line)) {
		size_t a = line.find_first_not_of(" \t");
		if (a == std::string::npos) continue;
		std::string t = line.substr(a);
		if (t.compare(0, 2, "//") == 0 || t[0] == '#') continue;
		if (t.find(needle) != std::string::npos) return true;
	}
	return false;
}

// Position direkt hinter der Zeile mit "options {" (nicht auskommentiert),
// std::string::npos, wenn es keine gibt.
static size_t bindOptionsBlockStart(const std::string& conf) {
	size_t pos = 0;
	while (pos < conf.length()) {
		size_t end = conf.find('\n', pos);
		if (end == std::string::npos) end = conf.length();
		std::string line = conf.substr(pos, end - pos);
		size_t a = line.find_first_not_of(" \t");
		if (a != std::string::npos && line.compare(a, 7, "options") == 0 &&
		    line.find('{', a + 7) != std::string::npos)
			return end;
		pos = end + 1;
	}
	return std::string::npos;
}

// Ergaenzt eine einzelne Zeile (z.B. "listen-on port ...") in der
// options{}-Sektion von named.conf.options, direkt nach der
// dnssec-validation-Zeile (marker). Fehlt die -- Debian 13 (BIND 9.20)
// liefert named.conf.options ohne "dnssec-validation auto;", weil das
// dort ohnehin Vorgabe ist --, kommt die Zeile direkt hinter
// "options {".
static bool bindOptionsAddLine(std::string& conf, const std::string& marker, const std::string& line) {
	if (conf.find(line) != std::string::npos) return true; // schon vorhanden
	size_t pos = conf.find(marker);
	if (pos != std::string::npos) {
		pos = conf.find('\n', pos);
	} else {
		pos = bindOptionsBlockStart(conf);
		if (pos == std::string::npos) return false;
	}
	if (pos == std::string::npos || pos >= conf.length()) {
		conf += "\n";
		pos = conf.length() - 1;
	}
	conf.insert(pos + 1, "\t" + line + "\n");
	return true;
}

static void bindOptionsRemoveLineContaining(std::string& conf, const std::string& needle) {
	std::istringstream iss(conf);
	std::string line, out;
	while (std::getline(iss, line)) {
		if (line.find(needle) == std::string::npos) out += line + "\n";
	}
	conf = out;
}

// Stellt BIND9 auf den Win2k-kompatiblen Modus um: Port BIND_ALT_PORT
// statt 53, damit Samba (SAMBA_INTERNAL) Port 53 fuer sich hat.
static const FXString BACKUP_SUFFIX = ".vor-dcpromo";

// Sichert eine Datei einmalig (nur falls noch keine Sicherung existiert),
// damit eine spaetere Migration den urspruenglichen Zustand nicht
// versehentlich als "Sicherung" ueberschreibt.
static void backupFileOnce(const FXString& path) {
	FXString backup = path + BACKUP_SUFFIX;
	if (access(backup.text(), F_OK) == 0) return; // schon gesichert
	if (access(path.text(), F_OK) != 0) return;    // nichts zu sichern
	runAsRoot({ FXString("cp"), path, backup });
}

// Stellt eine zuvor gesicherte Datei wieder her (fuer "Active Directory
// entfernen"). Existiert keine Sicherung, wird die Datei ersatzlos
// entfernt -- sie wurde dann erst durch die AD-Installation angelegt.
// Fuer smb.conf: kein Backup vorhanden bedeutet "gab es vor der
// AD-Installation nicht" -- also ersatzlos entfernen ist hier korrekt
// (Samba erzeugt beim naechsten Paket-Trigger/Neuinstallieren wieder
// eine sinnvolle Default-smb.conf).
static void restoreBackupOrRemove(const FXString& path) {
	FXString backup = path + BACKUP_SUFFIX;
	if (access(backup.text(), F_OK) == 0) {
		runAsRoot({ FXString("mv"), backup, path });
	} else {
		runAsRoot({ FXString("rm"), FXString("-f"), path });
	}
}

// Fuer named.conf.local/named.conf.options: diese Dateien existieren
// so gut wie immer schon VOR jeder AD-Installation (dnsmgr verwaltet
// named.conf.local!). "Kein Backup vorhanden" heisst hier NICHT "gab
// es vorher nicht", sondern meistens "das ist schon der unveraenderte
// Originalzustand" (z.B. weil ein frueherer Entfernen-Vorgang das
// Backup bereits konsumiert/wiederhergestellt hat). Deshalb NIE
// loeschen, wenn kein Backup existiert -- nur wiederherstellen, wenn
// eins da ist, sonst die Datei unangetastet lassen. Ein faelschlich
// geloeschtes named.conf.local hat bei einem echten Test bereits
// dnsmgrs komplette Zonenkonfiguration zerstoert.
static void restoreBackupOrLeaveAlone(const FXString& path) {
	FXString backup = path + BACKUP_SUFFIX;
	if (access(backup.text(), F_OK) == 0) {
		runAsRoot({ FXString("mv"), backup, path });
	}
	// kein "else rm -f" hier -- absichtlich!
}

// Ermittelt den DNS-Server, den das System VOR der Heraufstufung
// benutzt hat -- der wird BIND9s Weiterleitungsziel. Ohne das loest
// BIND9 selbst ab den Root-Servern auf, was in vielen Netzen nicht
// funktioniert: dann beantwortet BIND9 alles Externe mit SERVFAIL, und
// weil Samba im Win2k-Modus genau dorthin weiterleitet, steht der
// Domaenencontroller ohne Internet-DNS da. Genau das ist bei einem
// Nutzer passiert.
//
// pointDnsAtSelf() ueberschreibt /etc/resolv.conf mit 127.0.0.1 und
// legt vorher ein Backup an -- deshalb schauen wir in beide Dateien,
// damit die Reihenfolge der Schritte keine Rolle spielt.
static FXString detectUpstreamResolver() {
	// Das Backup zuerst: liegt eins vor, ist dort der urspruengliche
	// Resolver, waehrend die aktive Datei schon auf 127.0.0.1 zeigt.
	FXString sources[] = { FXString(RESOLV_CONF_EARLY) + BACKUP_SUFFIX, FXString(RESOLV_CONF_EARLY) };
	for (int i = 0; i < 2; i++) {
		std::istringstream iss(readFile(sources[i]));
		std::string line;
		while (std::getline(iss, line)) {
			FXString l = line.c_str();
			l.trim();
			if (l.left(11) != "nameserver ") continue;
			FXString ip = l.mid(11, l.length() - 11);
			ip.trim();
			// Uns selbst als Weiterleitungsziel einzutragen ergaebe eine
			// Schleife -- solche Eintraege ueberspringen.
			if (ip.left(4) == "127." || ip == "::1" || ip.empty()) continue;
			return ip;
		}
	}
	return "";
}

// Traegt die Weiterleitung in named.conf.options ein. Nur, wenn dort
// noch gar keine steht -- eine zweite forwarders-Anweisung waere ein
// Syntaxfehler, und eine vorhandene gehoert dem Nutzer.
static void bindOptionsSetForwarder(std::string& opts, const FXString& resolver, std::string& log) {
	if (resolver.empty()) {
		log += "Kein vorheriger DNS-Server gefunden -- BIND9 bekommt keine Weiterleitung.\n"
		       "Externe Namen lassen sich dann evtl. nicht auflösen; die Weiterleitung\n"
		       "kann später in /etc/bind/named.conf.options nachgetragen werden.\n";
		return;
	}
	if (bindConfHasActive(opts, "forwarders")) {
		log += "In named.conf.options steht bereits eine Weiterleitung -- bleibt unverändert.\n";
		return;
	}
	std::string line = "forwarders { " + std::string(resolver.text()) + "; };";
	bindOptionsAddLine(opts, "dnssec-validation auto;", line);
	// Ohne "forward only" versucht BIND9 bei Problemen zusaetzlich die
	// Root-Server -- in einem Netz, das das nicht zulaesst, endet das in
	// langen Wartezeiten und SERVFAIL statt in einer klaren Antwort.
	bindOptionsAddLine(opts, "dnssec-validation auto;", "forward only;");
	log += "BIND9 leitet externe Anfragen an " + std::string(resolver.text()) + " weiter.\n";
}

static bool configureBindForWin2k(FXString& errorMsg) {
	backupFileOnce(BIND_LOCAL);
	backupFileOnce(BIND_OPTIONS);
	std::string opts = readFile(BIND_OPTIONS);
	if (opts.empty()) { errorMsg = "named.conf.options nicht gefunden."; return false; }

	bindOptionsRemoveLineContaining(opts, "listen-on port");
	bindOptionsRemoveLineContaining(opts, "listen-on-v6");
	bindOptionsRemoveLineContaining(opts, "tkey-gssapi-keytab");
	bindOptionsRemoveLineContaining(opts, "minimal-responses yes;");

	std::string portLine = "listen-on port " + std::to_string(BIND_ALT_PORT) + " { 127.0.0.1; };";
	if (!bindOptionsAddLine(opts, "dnssec-validation auto;", portLine)) {
		errorMsg = "Konnte named.conf.options nicht anpassen (kein options{}-Block gefunden).";
		return false;
	}
	// Ohne diese Zeile lauscht BIND9 per IPv6 unveraendert auf dem
	// Standardport 53 weiter (die "listen-on port"-Zeile oben betrifft
	// nur IPv4!) -- das kollidiert mit Sambas eigenem DNS-Server, der
	// im Windows-2000-kompatiblen Modus Port 53 fuer sich braucht.
	bindOptionsAddLine(opts, "dnssec-validation auto;", "listen-on-v6 { none; };");
	bindOptionsSetForwarder(opts, detectUpstreamResolver(), g_workerLog);
	return writeFileAsRoot(BIND_OPTIONS, opts);
}

// Stellt BIND9 auf die moderne AD-Integration um: Port 53, DLZ-Include,
// GSS-TSIG-Keytab. Gibt ueber "dlzModuleFile" den Namen des zur
// installierten BIND-Version passenden dlz_bind9_XX.so zurueck.
static FXString detectDlzModuleName() {
	// named -v liefert z.B. "BIND 9.18.39-...": wir extrahieren die
	// Minor-Version und suchen die naechstliegende vorhandene .so-Datei.
	std::string out;
	FXString dummy;
	runAsRootCaptured({ FXString("bash"), FXString("-c"), FXString("named -v 2>&1") }, out);
	int major = 9, minor = 18;
	size_t p = out.find("BIND ");
	if (p != std::string::npos) sscanf(out.c_str() + p, "BIND %d.%d", &major, &minor);

	std::vector<int> candidates = { minor, 18, 16, 14, 12, 11, 10, 9 };
	for (int m : candidates) {
		FXString path = FXString("/usr/lib/x86_64-linux-gnu/samba/bind9/dlz_bind9_") + FXString(std::to_string(m).c_str()) + ".so";
		if (access(path.text(), F_OK) == 0) return FXString("dlz_bind9_") + FXString(std::to_string(m).c_str()) + ".so";
	}
	return "dlz_bind9_9.so";
}

static bool configureBindForModernAd(const FXString& realm, FXString& errorMsg, bool keepExistingZones = false) {
	backupFileOnce(BIND_LOCAL);
	backupFileOnce(BIND_OPTIONS);
	FXString bindDnsConf = "/var/lib/samba/bind-dns/named.conf";
	std::string snippet = readFile(bindDnsConf);
	if (snippet.empty()) {
		errorMsg = fileExistsAsRoot(bindDnsConf)
			? "Von Samba erzeugte BIND-Konfiguration konnte nicht gelesen werden (" + bindDnsConf + ")."
			: "Von Samba erzeugte BIND-Konfiguration nicht gefunden (" + bindDnsConf + ").\n\n"
			  "Die Provisionierung hat sie nicht angelegt; sie lässt sich mit\n"
			  "    samba_upgradedns --dns-backend=BIND9_DLZ\n"
			  "nachträglich erzeugen.";
		return false;
	}

	FXString moduleName = detectDlzModuleName();
	std::string commentedLine = "# database \"dlopen /usr/lib/x86_64-linux-gnu/samba/bind9/" + std::string(moduleName.text()) + "\";";
	std::string activeLine = "database \"dlopen /usr/lib/x86_64-linux-gnu/samba/bind9/" + std::string(moduleName.text()) + "\";";
	size_t p = snippet.find(commentedLine);
	if (p != std::string::npos) snippet.replace(p, commentedLine.length(), activeLine);
	if (!writeFileAsRoot(bindDnsConf, snippet)) { errorMsg = "Konnte " + bindDnsConf + " nicht schreiben."; return false; }

	runAsRoot({ FXString("chgrp"), FXString("-R"), FXString("bind"), FXString("/var/lib/samba/bind-dns") });
	runAsRoot({ FXString("chmod"), FXString("-R"), FXString("g+rX"), FXString("/var/lib/samba/bind-dns") });

	std::string local = "// BIND9-DLZ: bedient die AD-Zone direkt aus der Samba-Datenbank.\n"
	                     "// Von dnsmgr verwaltete Zonen stehen als eigene zone{}-Bloecke weiterhin\n"
	                     "// unabhaengig davon in dieser Datei bzw. per include.\n"
	                     "include \"/var/lib/samba/bind-dns/named.conf\";\n";
	if (keepExistingZones) {
		std::string previous = readFile(BIND_LOCAL);
		if (!bindConfHasActive(previous, "/var/lib/samba/bind-dns/named.conf"))
			local = previous + "\ninclude \"/var/lib/samba/bind-dns/named.conf\";\n";
		else local = previous;
	}
	if (!writeFileAsRoot(BIND_LOCAL, local)) { errorMsg = "Konnte named.conf.local nicht schreiben."; return false; }

	std::string opts = readFile(BIND_OPTIONS);
	if (opts.empty()) { errorMsg = "named.conf.options nicht gefunden."; return false; }
	bindOptionsRemoveLineContaining(opts, "listen-on port");
	bindOptionsAddLine(opts, "dnssec-validation auto;", "tkey-gssapi-keytab \"/var/lib/samba/bind-dns/dns.keytab\";");
	bindOptionsAddLine(opts, "dnssec-validation auto;", "minimal-responses yes;");
	// Auch hier noetig: in der DLZ-Variante ist BIND9 der einzige
	// DNS-Server und muss alles Externe selbst weiterreichen.
	bindOptionsSetForwarder(opts, detectUpstreamResolver(), g_workerLog);
	return writeFileAsRoot(BIND_OPTIONS, opts);
}

// ---------------------------------------------------------------------
// Editiert smb.conf: setzt/entfernt eine "key = value"-Zeile im
// [global]-Abschnitt. Wird fuer "dns forwarder" und "server services"
// gebraucht.
// ---------------------------------------------------------------------
static bool configureNtpForWindows(std::string& log, FXString& errorMsg); // weiter unten definiert

static std::string smbConfSetOrRemove(const std::string& conf, const char* key, const std::string& value /* leer = entfernen */) {
	std::istringstream iss(conf);
	std::string line, out;
	bool replaced = false;
	bool inGlobal = false;
	while (std::getline(iss, line)) {
		std::string trimmed = line;
		size_t a = trimmed.find_first_not_of(" \t");
		if (a != std::string::npos) trimmed = trimmed.substr(a); else trimmed = "";
		if (!trimmed.empty() && trimmed[0] == '[') inGlobal = (trimmed.substr(0, 8) == "[global]");

		size_t p = line.find('=');
		bool isKeyLine = false;
		if (p != std::string::npos) {
			std::string k = line.substr(0, p);
			size_t ka = k.find_first_not_of(" \t");
			size_t kb = k.find_last_not_of(" \t");
			if (ka != std::string::npos) {
				k = k.substr(ka, kb - ka + 1);
				isKeyLine = (k == key);
			}
		}
		if (isKeyLine && inGlobal) {
			replaced = true;
			if (!value.empty()) out += "\t" + std::string(key) + " = " + value + "\n";
			continue; // Zeile weglassen (bzw. durch neue ersetzen)
		}
		out += line + "\n";
	}
	if (!replaced && !value.empty()) {
		// [global] Abschnitt suchen und Zeile direkt danach einfuegen
		size_t gp = out.find("[global]");
		if (gp != std::string::npos) {
			size_t nl = out.find('\n', gp);
			if (nl != std::string::npos) {
				out.insert(nl + 1, "\t" + std::string(key) + " = " + value + "\n");
			}
		}
	}
	return out;
}

// ---------------------------------------------------------------------
// Provisioniert eine komplett neue Domaene (neue Domaenenstruktur,
// neue Gesamtstruktur -- die einzige Variante, die dieser Assistent
// unterstuetzt; siehe README fuer die bewusst weggelassenen Faelle).
// ---------------------------------------------------------------------
// Ein "systemctl restart" kann selbst mit Erfolg zurueckkommen, auch
// wenn der Dienst Sekunden spaeter abstuerzt (z.B. durch einen
// Portkonflikt). Deshalb nach dem Neustart den TATSAECHLICHEN Status
// abfragen statt uns nur auf den Rueckgabewert von "restart" zu
// verlassen.
static bool isServiceActive(const FXString& name) {
	return runAsRoot({ FXString("systemctl"), FXString("is-active"), FXString("--quiet"), name }) == 0;
}

// Startet bind9 und samba-ad-dc neu und aktiviert beide für den
// Systemstart. samba-ad-dc ist unter Debian nach der Paketinstallation
// maskiert, und "Active Directory entfernen" schaltet ihn aus -- ohne
// unmask/enable liefe der Domänencontroller nur bis zum nächsten Neustart.
// Name der BIND-Unit: Debian 13 (BIND 9.20) nennt sie named.service,
// bind9.service ist dort nur noch ein Alias -- und "systemctl enable" auf
// einen Alias scheitert mit "Refusing to operate on linked unit file".
static FXString bindUnit() {
	const char* dirs[] = { "/usr/lib/systemd/system/", "/lib/systemd/system/", "/etc/systemd/system/" };
	for (const char* d : dirs) {
		std::string path = std::string(d) + "named.service";
		struct stat st;
		// echte Datei, kein Alias-Symlink
		if (lstat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode)) return "named";
	}
	return "bind9";
}

static void restartAndEnableAdServices(std::string& log) {
	runAsRoot({ FXString("systemctl"), FXString("unmask"), FXString("samba-ad-dc") });
	runAsRoot({ FXString("systemctl"), FXString("enable"), FXString("samba-ad-dc") });
	const FXString bind = bindUnit();
	runAsRoot({ FXString("systemctl"), FXString("enable"), bind });
	runAsRoot({ FXString("systemctl"), FXString("restart"), bind });
	runAsRoot({ FXString("systemctl"), FXString("restart"), FXString("samba-ad-dc") });
	sleep(2); // kurz warten, damit ein Absturz kurz nach dem Start erkannt wird
	bool bindOk = isServiceActive(bind);
	bool sambaOk = isServiceActive("samba-ad-dc");
	bool bindEn = runAsRoot({ FXString("systemctl"), FXString("is-enabled"), FXString("--quiet"), bind }) == 0;
	bool sambaEn = runAsRoot({ FXString("systemctl"), FXString("is-enabled"), FXString("--quiet"), FXString("samba-ad-dc") }) == 0;
	g_servicesRunning = bindOk && sambaOk;
	g_servicesEnabled = bindEn && sambaEn;
	if (!g_servicesRunning) {
		log += "Achtung: ";
		if (!bindOk) log += "bind9 läuft nicht (mehr). ";
		if (!sambaOk) log += "samba-ad-dc läuft nicht (mehr). ";
		log += "Bitte 'systemctl status bind9'/'systemctl status samba-ad-dc' und\n"
		       "'journalctl -xeu <dienst>' prüfen.\n";
	} else {
		log += "bind9 und samba-ad-dc laufen.\n";
	}
	if (!g_servicesEnabled)
		log += "Achtung: bind9 oder samba-ad-dc ist nicht für den Systemstart aktiviert.\n";
	else
		log += "bind9 und samba-ad-dc starten auch nach einem Neustart des Systems automatisch.\n";
}

static const char* RESOLV_CONF = "/etc/resolv.conf";
static const char* RESOLV_CONF_HEAD = "/etc/resolv.conf.head";

// Ein AD-Domaenencontroller MUSS sich selbst als DNS-Server verwenden --
// sonst kann er seine eigenen Kerberos-/LDAP-SRV-Records nicht finden
// (genau das haben wir live bei einem Nutzer erlebt: "kinit: unable to
// reach any KDC", obwohl Samba und die DNS-Daten selbst laengst korrekt
// waren -- nur /etc/resolv.conf zeigte noch auf den alten Netzwerk-DNS).
// /etc/resolv.conf wird auf vielen Systemen (z.B. von dhcpcd) bei jeder
// Lease-Erneuerung neu geschrieben -- deshalb zusaetzlich in
// /etc/resolv.conf.head eintragen, das dhcpcd unveraendert an den
// Anfang der generierten Datei stellt und damit DHCP-Neustarts
// ueberlebt.
static void pointDnsAtSelf(std::string& log) {
	log += "Stelle sicher, dass dieser Server sich selbst als DNS-Server verwendet\n"
	       "(nötig, damit Kerberos/LDAP die eigenen SRV-Records finden)...\n";
	backupFileOnce(RESOLV_CONF);
	writeFileAsRoot(RESOLV_CONF, "nameserver 127.0.0.1\n");
	backupFileOnce(RESOLV_CONF_HEAD);
	writeFileAsRoot(RESOLV_CONF_HEAD, "nameserver 127.0.0.1\n");
}

// Der eigene Name eines Domaenencontrollers muss auf seine echte
// Netzwerkadresse zeigen. Debian traegt den Hostnamen bei der Installation
// als "127.0.1.1 name.domaene name" in /etc/hosts ein; dann findet winbind
// den DC (sich selbst) nicht -- jede Anmeldung mit einem Domaenenkonto
// endet mit "No logon servers". Genau so aufgetreten.
static std::string primaryIPv4() {
	FILE* p = popen("ip -4 -o route get 1.1.1.1 2>/dev/null", "r");
	if (!p) return "";
	char buf[512] = "";
	size_t n = fread(buf, 1, sizeof(buf) - 1, p);
	pclose(p);
	buf[n] = 0;
	std::string out = buf;
	size_t pos = out.find(" src ");
	if (pos == std::string::npos) return "";
	pos += 5;
	size_t end = out.find_first_of(" \n", pos);
	return out.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
}

// Alle Netzwerkkarten mit IPv4-Adresse
static std::vector<std::string> ipv4Interfaces() {
	std::vector<std::string> names;
	ifaddrs* list = nullptr;
	if (getifaddrs(&list) != 0) return names;
	for (auto* p = list; p; p = p->ifa_next)
		if (p->ifa_addr && p->ifa_addr->sa_family == AF_INET) {
			std::string n = p->ifa_name;
			names.push_back(n.substr(0, n.find(':')));
		}
	freeifaddrs(list);
	return names;
}

static void fixHostsForDC(const FXString& dnsName, std::string& log) {
	char host[256] = "";
	gethostname(host, sizeof(host) - 1);
	std::string shortName = host;
	size_t dot = shortName.find('.');
	if (dot != std::string::npos) shortName = shortName.substr(0, dot);
	FXString realm = dnsName;
	realm.lower();
	std::string fqdn = shortName + "." + realm.text();
	std::string ip = primaryIPv4();
	if (ip.empty()) {
		log += "Achtung: keine Netzwerkadresse ermittelt -- /etc/hosts bleibt unverändert.\n";
		return;
	}
	log += "Trage " + fqdn + " mit " + ip + " in /etc/hosts ein (statt 127.0.1.1)...\n";

	std::istringstream iss(readFile("/etc/hosts"));
	std::string line, out;
	while (std::getline(iss, line)) {
		// Zeilen, die den eigenen Namen einer Loopback- oder der eigenen
		// Adresse zuordnen, ersetzen; alles andere bleibt.
		std::istringstream ls(line);
		std::string addr, name;
		ls >> addr;
		bool own = false;
		if (!addr.empty() && addr[0] != '#' && (addr.compare(0, 4, "127.") == 0 || addr == ip) && addr != "127.0.0.1") {
			while (ls >> name)
				if (name == shortName || name == fqdn) own = true;
		}
		if (!own) out += line + "\n";
	}
	out += ip + "\t" + fqdn + "\t" + shortName + "\n";
	backupFileOnce("/etc/hosts");
	writeFileAsRoot("/etc/hosts", out);
}

// Kerberos-Konfiguration, die Samba bei der Provisionierung erzeugt.
static void installKrb5Conf(std::string& log) {
	const char* src = "/var/lib/samba/private/krb5.conf";
	if (!fileExistsAsRoot(src)) return;
	log += "Übernehme Sambas krb5.conf nach /etc/krb5.conf...\n";
	backupFileOnce("/etc/krb5.conf");
	runAsRoot({ FXString("cp"), FXString(src), FXString("/etc/krb5.conf") });
}

static void restoreDnsResolver() {
	restoreBackupOrLeaveAlone(RESOLV_CONF);
	restoreBackupOrLeaveAlone(RESOLV_CONF_HEAD);
}

// Startreihenfolge auf einem DC (samba-ad-dc wartet auf die eigene
// IP-Adresse, der Anmeldebildschirm auf Samba) liefert das Paket
// ice2k-dcpromo bzw. "make install" mit (dcpromo/boot) -- nicht mehr
// dcpromo selbst. Hier nur noch die Dateien entfernen, die frühere
// dcpromo-Stände angelegt haben (sie überdeckten die mitgelieferten).
static void removeLegacyWaitFiles() {
	runAsRoot({ FXString("bash"), FXString("-c"), FXString(
		"for f in /etc/systemd/system/lightdm.service.d/ice2k-wait-dc.conf "
		"/etc/systemd/system/samba-ad-dc.service.d/ice2k-wait-ip.conf /usr/local/sbin/ice2k-wait-own-ip; do "
		"grep -qs 'Von dcpromo (ice2k) angelegt' \"$f\" && rm -f \"$f\"; done; systemctl daemon-reload") });
}

// Anmeldung mit Domaenenkonten am Server selbst: winbind in
// nsswitch.conf (passwd/group), PAM-Profile winbind und mkhomedir, dazu
// der Elternordner /home/<DOMAENE> fuer "template homedir".
static void enableDomainLogon(const FXString& netbios, std::string& log) {
	log += "Richte die Anmeldung mit Domänenkonten an diesem Server ein\n"
	       "(winbind in nsswitch.conf, PAM winbind und mkhomedir)...\n";

	const char* NSSWITCH = "/etc/nsswitch.conf";
	std::string ns = readFile(NSSWITCH);
	if (!ns.empty()) {
		std::istringstream iss(ns);
		std::string line, out;
		bool changed = false;
		while (std::getline(iss, line)) {
			bool db = line.compare(0, 7, "passwd:") == 0 || line.compare(0, 6, "group:") == 0;
			if (db && line.find("winbind") == std::string::npos) {
				line += " winbind";
				changed = true;
			}
			out += line + "\n";
		}
		if (changed) writeFileAsRoot(NSSWITCH, out);
	}

	runAsRoot({ FXString("env"), FXString("DEBIAN_FRONTEND=noninteractive"),
	            FXString("pam-auth-update"), FXString("--enable"), FXString("winbind"), FXString("mkhomedir") });

	FXString dom = netbios;
	dom.upper();   // %D in "template homedir" ist der Domaenenname in Grossbuchstaben
	FXString base = FXString("/home/") + dom;
	runAsRoot({ FXString("mkdir"), FXString("-p"), base });
	runAsRoot({ FXString("chmod"), FXString("755"), base });
}

static bool provisionDomain(const FXString& dnsName, const FXString& netbios, const FXString& adminPass,
                             bool win2kCompatible, std::string& log, FXString& errorMsg) {
	if (runAsRoot({"test","!","-e","/var/lib/samba/private/sam.ldb"})!=0 ||
	    runAsRoot({"test","!","-e","/var/lib/samba/ice2k-replica-join"})!=0 ||
	    runAsRoot({"test","!","-e",DEMOTE_MARKER})!=0) {
		errorMsg = "Auf diesem Server liegen noch Daten einer früheren Domäne. Setzen Sie ihn neu auf.";
		return false;
	}
	fixHostsForDC(dnsName, log);

	log += "Bestehende smb.conf sichern (falls vorhanden)...\n";
	backupFileOnce(SMB_CONF);
	runAsRoot({ FXString("rm"), FXString("-f"), FXString(SMB_CONF) }); // samba-tool provision verlangt eine nicht existierende smb.conf

	std::vector<FXString> args = {
		FXString("samba-tool"), FXString("domain"), FXString("provision"),
		FXString("--realm=") + dnsName,
		FXString("--domain=") + netbios,
		FXString("--server-role=dc"),
		FXString("--adminpass=") + adminPass,
	};
	// Ohne Vorgabe nähme Samba irgendeine Adresse -- auf einem VM-Host auch
	// 192.168.122.1 von virbr0. Clients fänden die Domäne dann nicht.
	const std::string hostIp = primaryIPv4(), interfaces = ice2kjoin::adInterfaces(ipv4Interfaces());
	if (!hostIp.empty()) args.push_back(FXString("--host-ip=") + hostIp.c_str());
	if (!interfaces.empty()) {
		args.push_back(FXString("--option=interfaces=") + interfaces.c_str());
		log += "Virtuelle Netzwerkkarten (virbr0, docker0...) kommen nicht ins DNS; verwendet: " + interfaces + "\n";
	}
	if (win2kCompatible) {
		args.push_back(FXString("--dns-backend=SAMBA_INTERNAL"));
		args.push_back(FXString("--function-level=2000"));
		args.push_back(FXString("--option=dns forwarder=127.0.0.1:") + FXString(std::to_string(BIND_ALT_PORT).c_str()));
	} else {
		args.push_back(FXString("--dns-backend=BIND9_DLZ"));
		args.push_back(FXString("--function-level=2003"));
	}

	log += "Führe 'samba-tool domain provision' aus -- das kann einen Moment dauern...\n";
	std::string out;
	int rc = runAsRootCaptured(args, out);
	log += out + "\n";
	if (rc != 0) {
		// Nichts halb Eingerichtetes zurücklassen: Die smb.conf wurde oben
		// für samba-tool gelöscht -- ohne Rücksicherung stünde der
		// bisherige Dateiserver ohne Konfiguration da. /etc/hosts ebenso.
		log += "Stelle die bisherige smb.conf und /etc/hosts wieder her...\n";
		restoreBackupOrLeaveAlone(SMB_CONF);
		restoreBackupOrLeaveAlone("/etc/hosts");
		errorMsg = "samba-tool domain provision ist fehlgeschlagen (siehe Protokoll).\n"
		           "Die bisherige smb.conf und /etc/hosts wurden wiederhergestellt.";
		return false;
	}
	log += "Provisionierung abgeschlossen.\n";
	installKrb5Conf(log);

	// Windows 2000 kann nur SMB1 (NT LM 0.12) -- moderne Samba-Versionen
	// lehnen SMB1 seit 4.11 standardmaessig komplett ab. Ohne dies
	// scheitert jeder Legacy-Vorgang, der ueber SMB1/IPC$ laeuft (z.B.
	// die klassische Computerkonto-Erstellung beim Domänenbeitritt),
	// mit nur schwer zu deutenden Fehlermeldungen wie "Der angegebene
	// Netzwerkname ist nicht mehr verfügbar" -- waehrend Kerberos und
	// LDAP (die kein SMB brauchen) ganz normal funktionieren. Da dieses
	// Projekt explizit echte Windows-2000-Clients unterstuetzen soll,
	// aktivieren wir SMB1/NTLMv1 hier bewusst.
	log += win2kCompatible
	     ? "Aktiviere SMB1/NTLMv1 und die Netlogon-Ausnahmen für echte\nWindows-2000-Clients...\n"
	     : "Entferne die Legacy-Ausnahmen für Windows 2000 (moderne AD-Integration)...\n";
	{
		std::string conf = readFile(SMB_CONF);
		const std::string legacy = win2kCompatible ? "no" : "";  // leer = Zeile entfernen
		conf = smbConfSetOrRemove(conf, "server min protocol", win2kCompatible ? "NT1" : "");
		conf = smbConfSetOrRemove(conf, "ntlm auth", win2kCompatible ? "ntlmv1-permitted" : "");
		// CVE-2022-38023: Samba lehnt MD5-basierte Netlogon-Schannel-
		// Verschluesselung seit diesem Sicherheitsfix standardmaessig ab --
		// Windows 2000 kann aber nur MD5, nicht das modernere AES. Ohne
		// dies scheitert der Domänenbeitritt an genau der Stelle, an der
		// das Computerkonto den sicheren Kanal aufbaut ("NT_STATUS_
		// DOWNGRADE_DETECTED" im Samba-Log). WICHTIG: "server reject md5
		// schannel = no" (ohne Konto-Suffix) ist KEIN gueltiger globaler
		// Parameter -- der existiert nur als Pro-Konto-Ausnahme
		// ("...:KONTONAME$ = no", siehe Samba-eigene CVE-Seite). Der
		// tatsaechliche globale Schalter heisst "reject md5 clients".
		conf = smbConfSetOrRemove(conf, "reject md5 clients", legacy);

		// Zweite Haelfte derselben Absicherung: "server schannel require
		// seal" verlangt einen verschluesselten Netlogon-Kanal, den
		// Windows 2000 nicht liefert. Fehlt diese Ausnahme, tritt der
		// Client der Domaene zwar bei, kann danach aber die Liste der
		// Gruppenrichtlinienobjekte nicht abfragen -- der Client meldet
		// dann nur Userenv-Ereignis 1000 ("Die Abfrage der Liste der
		// Gruppenrichtlinienobjekte ist fehlgeschlagen"), waehrend im
		// Samba-Log dcesrv_netr_ServerAuthenticate3_check_downgrade
		// auftaucht. In der Praxis genau so aufgetreten.
		conf = smbConfSetOrRemove(conf, "server schannel require seal", legacy);

		// Domaenenkonten, die sich am Server selbst anmelden (wie unter
		// Windows 2000 am DC), brauchen eine echte Shell -- Sambas Vorgabe
		// ist /bin/false -- und ein Home, das nicht mit gleichnamigen
		// lokalen Konten kollidiert. Angelegt wird es bei der ersten
		// Anmeldung von pam_mkhomedir (siehe enableDomainLogon()).
		conf = smbConfSetOrRemove(conf, "template shell", "/bin/bash");
		conf = smbConfSetOrRemove(conf, "template homedir", "/home/%D/%U");
		if (!interfaces.empty()) conf = smbConfSetOrRemove(conf, "interfaces", interfaces);
		// Sambas DNS-Server belegt sonst 0.0.0.0:53 und scheitert an libvirts
		// dnsmasq auf 192.168.122.1:53 -- samba-ad-dc bricht dann ganz ab.
		if (!interfaces.empty() && win2kCompatible) conf = smbConfSetOrRemove(conf, "bind interfaces only", "yes");

		writeFileAsRoot(SMB_CONF, conf);
	}
	enableDomainLogon(netbios, log);

	// Der klassische smbd/nmbd/winbind-Dienst (z.B. von compmgmt als
	// Datei-Server genutzt) kollidiert mit samba-ad-dc -- der vereinheit-
	// lichte AD-DC-Prozess uebernimmt SMB/NetBIOS/Winbind selbst. Ohne
	// dies zu stoppen, scheitert samba-ad-dc beim Start (z.B. "nmbd is
	// already running").
	log += "Stoppe klassische Samba-Dienste (smbd/nmbd/winbind), die mit samba-ad-dc kollidieren würden...\n";
	runAsRoot({ FXString("systemctl"), FXString("disable"), FXString("--now"), FXString("smbd") });
	runAsRoot({ FXString("systemctl"), FXString("disable"), FXString("--now"), FXString("nmbd") });
	runAsRoot({ FXString("systemctl"), FXString("disable"), FXString("--now"), FXString("winbind") });

	if (win2kCompatible) {
		log += "Stelle BIND9 auf Port " + std::to_string(BIND_ALT_PORT) + " um (Samba braucht Port 53 für sich)...\n";
		if (!configureBindForWin2k(errorMsg)) return false;
	} else {
		log += "Richte BIND9-DLZ-Integration ein (BIND9 bedient die AD-Zone direkt)...\n";
		if (!configureBindForModernAd(dnsName, errorMsg)) return false;
	}

	if (!configureNtpForWindows(log, errorMsg)) return false;

	log += "kea-dhcp4-server läuft unverändert weiter; starte bind9 und samba-ad-dc neu\n"
	       "und aktiviere beide für den Systemstart...\n";
	restartAndEnableAdServices(log);

	pointDnsAtSelf(log);
	return true;
}

// ---------------------------------------------------------------------
// NTP mit Signatur fuer Windows-Clients.
//
// Windows uebernimmt die Zeit vom Domaenencontroller nur, wenn dieser
// die Antworten signiert (MS-SNTP). ntpsec macht das ueber einen Socket,
// den Samba bereitstellt: /var/lib/samba/ntp_signd. Noetig sind dafuer
// drei Dinge -- "ntpsigndsocket", das Flag "mssntp" in der
// restrict-Zeile und Lesezugriff des ntpsec-Benutzers auf das
// Verzeichnis.
// ---------------------------------------------------------------------
static const char* NTP_CONF = "/etc/ntpsec/ntp.conf";
static const char* NTP_SIGND_DIR = "/var/lib/samba/ntp_signd";

std::string ntpConfWithSigning(const std::string& conf) {
	std::string out;
	bool haveSocket = conf.find("ntpsigndsocket") != std::string::npos;
	bool patchedRestrict = false;

	std::istringstream iss(conf);
	std::string line;
	while (std::getline(iss, line)) {
		std::string trimmed = line;
		size_t a = trimmed.find_first_not_of(" \t");
		trimmed = (a == std::string::npos) ? "" : trimmed.substr(a);

		// An eine vorhandene "restrict default"-Zeile nur das fehlende
		// mssntp anhaengen, statt die Zeile des Nutzers zu ersetzen.
		if (trimmed.compare(0, 16, "restrict default") == 0 && trimmed.find("mssntp") == std::string::npos) {
			line += " mssntp";
			patchedRestrict = true;
		} else if (trimmed.compare(0, 16, "restrict default") == 0) {
			patchedRestrict = true;
		}
		out += line + "\n";
	}

	if (!patchedRestrict)
		out += "\n# Von ice2k ergaenzt: signierte Zeitantworten fuer Windows-Clients\n"
		       "restrict default kod nomodify notrap nopeer mssntp\n";
	if (!haveSocket)
		out += "\n# Von ice2k ergaenzt: Signatur-Socket von Samba\n"
		       "ntpsigndsocket " + std::string(NTP_SIGND_DIR) + "\n";
	return out;
}

static bool configureNtpForWindows(std::string& log, FXString& errorMsg) {
	log += "Richte Zeitdienst für Windows-Clients ein (signiertes NTP)...\n";

	std::string conf = readFile(NTP_CONF);
	if (conf.empty()) {
		log += "Achtung: " + std::string(NTP_CONF) + " nicht gefunden -- Zeitdienst bitte von Hand einrichten.\n";
		return true; // kein Abbruchgrund fuer die Heraufstufung
	}

	std::string patched = ntpConfWithSigning(conf);
	if (patched != conf && !writeFileAsRoot(NTP_CONF, patched)) {
		errorMsg = "Konnte " + FXString(NTP_CONF) + " nicht schreiben.";
		return false;
	}

	// Ohne Gruppenzugriff kann ntpd den Socket nicht lesen und signiert
	// stillschweigend nicht -- der Client meldet dann nur "Der NTP-Server
	// hat nicht reagiert".
	std::string out;
	runAsRoot({ FXString("chgrp"), FXString("ntpsec"), FXString(NTP_SIGND_DIR) });
	runAsRoot({ FXString("chmod"), FXString("750"), FXString(NTP_SIGND_DIR) });
	runAsRootCaptured({ FXString("systemctl"), FXString("enable"), FXString("--now"), FXString("ntpsec") }, out);
	log += out + "\n";
	out.clear();
	runAsRootCaptured({ FXString("systemctl"), FXString("restart"), FXString("ntpsec") }, out);

	if (!isServiceActive("ntpsec"))
		log += "Achtung: ntpsec läuft nicht. Ohne Zeitdienst scheitert die\n"
		       "Computerrichtlinie auf Windows-Clients mit einem Zeitversatz-Fehler.\n";
	else
		log += "Zeitdienst läuft und signiert Antworten für Windows-Clients.\n";
	return true;
}

// Additional writable DC. The host must already have a static IP, working
// AD DNS and a correct hostname. Never replace local domain/member state.
static std::string shortHostName() {
	char host[256] = "";
	if (gethostname(host, sizeof(host)-1) != 0) return {};
	return std::string(host).substr(0, std::string(host).find('.'));
}

static std::vector<std::string> ipv4Addresses(const std::string& host) {
	std::vector<std::string> addresses;
	addrinfo hints{}, *res = nullptr;
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;
	if (getaddrinfo(host.c_str(), nullptr, &hints, &res) != 0) return addresses;
	for (auto* p = res; p; p = p->ai_next) {
		char addr[INET_ADDRSTRLEN];
		if (inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(p->ai_addr)->sin_addr, addr, sizeof(addr)))
			addresses.emplace_back(addr);
	}
	freeaddrinfo(res);
	return addresses;
}

static bool ownIPv4(const std::string& address) {
	if (address.compare(0,4,"127.") == 0) return false;
	ifaddrs* list = nullptr;
	if (getifaddrs(&list) != 0) return false;
	bool found = false;
	for (auto* p = list; p; p = p->ifa_next) {
		if (!p->ifa_addr || p->ifa_addr->sa_family != AF_INET) continue;
		char addr[INET_ADDRSTRLEN];
		if (inet_ntop(AF_INET,&reinterpret_cast<sockaddr_in*>(p->ifa_addr)->sin_addr,addr,sizeof(addr))
			&& address == addr) found = true;
	}
	freeifaddrs(list);
	return found;
}

static int captureJoinCommand(const std::vector<std::string>& args, std::string& out) {
	std::vector<FXString> fx;
	for (const auto& a : args) fx.emplace_back(a.c_str());
	return runAsRootCaptured(fx, out);
}

// Bei Funktionsebene 2000 trägt "samba-tool domain join" weder die gehaltenen
// Partitionen (msDS-hasMasterNCs) noch die eigene Ebene (msDS-Behavior-Version)
// ein. "drs showrepl" zeigt dann nichts, und die Domäne ließe sich später nicht
// heraufstufen. Dieselben Werte setzt samba-tool selbst beim ersten DC.
static const char COMPLETE_NTDS[] = R"PY(
import ldb
from samba.auth import system_session
from samba.param import LoadParm
from samba.samdb import SamDB
lp = LoadParm(); lp.load_default()
db = SamDB(url=lp.private_path('sam.ldb'), session_info=system_session(lp), lp=lp)
me = ldb.Dn(db, db.get_dsServiceName())
have = db.search(base=me, scope=ldb.SCOPE_BASE, attrs=['hasMasterNCs', 'msDS-hasMasterNCs', 'msDS-HasDomainNCs', 'msDS-Behavior-Version'])[0]
msg = ldb.Message(); msg.dn = me
want = {'msDS-hasMasterNCs': [str(x) for x in have['hasMasterNCs']], 'msDS-HasDomainNCs': [str(db.domain_dn())], 'msDS-Behavior-Version': ['4']}
for name, values in want.items():
    if name not in have: msg[name] = ldb.MessageElement(values, ldb.FLAG_MOD_ADD, name)
if len(msg): db.modify(msg)
)PY";

static const char* JOIN_MARKER = "/var/lib/samba/ice2k-replica-join";

static bool replicaJoin(const FXString& domain, const FXString& source, const FXString& account,
                        const FXString& secret, bool rodc, const FXString& site, std::string& log, FXString& errorMsg) {
	const std::string dom=domain.text(), dc=source.text(), host=shortHostName(), user=account.text();
	auto fail = [&](const char* msg) { errorMsg = msg; return false; };
	if (!ice2kjoin::validTarget(dom,dc,host) || !ice2kad::validAccount(user) || !ice2kjoin::validSite(site.text()) ||
	    (rodc && ice2kedition::tools()<ice2kedition::Srv08))
		return fail("Ungültige Domäne, Quell-DC, Kontoname oder eigener Computername.");
	ice2kad::AuthFile auth(secret.text());
	if (!auth) return fail("Geschützte Kennwortdatei konnte nicht erstellt werden.");
	// Fail closed if access checks fail, or remnants of a previous join exist.
	if (runAsRoot({"test","!","-e","/var/lib/samba/private/sam.ldb"}) != 0 ||
	    runAsRoot({"test","!","-e",JOIN_MARKER}) != 0 ||
	    runAsRoot({"test","!","-e",DEMOTE_MARKER}) != 0 ||
	    runAsRoot({"test","!","-e",FXString(SMB_CONF)+BACKUP_SUFFIX}) != 0)
		return fail("Auf diesem Server liegen noch Daten einer früheren Domäne oder eines abgebrochenen Beitritts\n(/var/lib/samba/private/sam.ldb, /var/lib/samba/ice2k-replica-join, smb.conf-Sicherung). Setzen Sie ihn neu auf.");
	std::string out;
	if (runAsRootCaptured({"testparm","-s","--parameter-name=server role"},out) != 0 ||
	    !ice2kjoin::containsLine(out,"standalone server"))
		return fail("Dieser Server gehört schon zu einer Domäne. Der Beitritt geht nur mit einem eigenständigen Server.");
	if (isServiceActive("samba-ad-dc")) return fail("Der AD-Dienst läuft bereits.");
	auto self=ipv4Addresses(host+"."+dom), remote=ipv4Addresses(dc);
	if (self.empty() || !std::all_of(self.begin(),self.end(),ownIPv4))
		return fail("Der vollständige Name dieses Servers muss auf seine feste IPv4-Adresse zeigen, nicht auf 127.0.0.1.\nPrüfen Sie /etc/hosts und DNS.");
	// A source with libvirt/Docker also publishes 192.168.122.1 or similar;
	// that address may exist here as well. Only the others identify it.
	const auto unusable=[](const std::string& a){return a.compare(0,4,"127.")==0 || ownIPv4(a);};
	const auto published=remote.size();
	remote.erase(std::remove_if(remote.begin(),remote.end(),unusable),remote.end());
	if (remote.empty())
		return fail(published ? "Der Quell-DC steht im DNS nur mit einer Adresse, die auch dieser Server hat\n(etwa 192.168.122.1 einer virtuellen Netzwerkkarte). Dort dcpromo starten und die DNS-Adresse berichtigen."
		                      : "Quell-DC muss über AD-DNS auf einen anderen Rechner aufgelöst werden.");
	if (remote.size()!=published)
		return fail("Der Quell-DC steht im DNS auch mit einer Adresse, die dieser Server selbst hat\n(etwa 192.168.122.1 einer virtuellen Netzwerkkarte). Dort dcpromo starten und die DNS-Adresse berichtigen.");
	log += "Überprüfe Domäne und Quell-DC...\n";
	out.clear();
	if (captureJoinCommand({"timeout","30","samba-tool","domain","info",remote.front()},out)!=0 ||
	    ice2kjoin::lower(ice2kjoin::infoValue(out,"Domain"))!=ice2kjoin::lower(dom) ||
	    ice2kjoin::lower(ice2kjoin::infoValue(out,"DC name"))!=ice2kjoin::lower(dc)) {
		log += out+"\n";
		return fail("Der Quelldomänencontroller antwortet nicht, oder er gehört nicht zu dieser Domäne.");
	}
	log += out+"\n";
	// An authenticated, successful list is required to rule out reusing
	// an existing computer/DC name. A failed LDAP request is not absence.
	out.clear();
	if (captureJoinCommand({"timeout","90","samba-tool","computer","list","-H","ldap://"+dc,
	    "-U",ice2kad::qualifiedAccount(user,dom),"-A",auth.path()},out)!=0)
		return fail("Die Anmeldung am Quelldomänencontroller ist fehlgeschlagen. Prüfen Sie Benutzername, Kennwort, DNS und Uhrzeit.");
	if (!ice2kjoin::accountExists(out, dc.substr(0,dc.find('.'))) || ice2kjoin::accountExists(out,host))
		return fail("In der Domäne gibt es schon ein Computerkonto mit dem Namen dieses Servers. Benennen Sie den Server um.");

	out.clear();
	if (captureJoinCommand({"timeout","90","samba-tool","domain","level","show","-H","ldap://"+dc,
	    "-U",ice2kad::qualifiedAccount(user,dom),"-A",auth.path()},out)!=0 || ice2kjoin::infoValue(out,"Domain function level").empty())
		return fail("Funktionsebene der Domäne konnte nicht gelesen werden.");
	const bool win2k=ice2kjoin::level2000(out);
	if (win2k && rodc) return fail("Eine Windows-2000-kompatible Domäne kann keinen RODC aufnehmen.");
	log += win2k ? "Windows-2000-kompatible Domäne: Sambas eigener DNS-Server, wie auf dem Quell-DC.\n" : "";

	if (rodc) {
		// Native authenticated reads; do not make a local change until the
		// source is verified as writable and the functional levels qualify.
		const auto qualified=ice2kad::qualifiedAccount(user,dom);
		out.clear();
		if (captureJoinCommand({"timeout","90","samba-tool","computer","show",dc.substr(0,dc.find('.')),
			"--attributes=dNSHostName,userAccountControl","-H","ldap://"+dc,
			"--use-kerberos=required","-U",qualified,"-A",auth.path()},out)!=0 ||
		    !ice2kjoin::writableSource(out,dc))
			return fail("Ein RODC braucht als Quelle einen schreibbaren Domänencontroller, der sich mit Kerberos ansprechen lässt.");
		out.clear();
		if (captureJoinCommand({"timeout","90","samba-tool","domain","level","show","-H","ldap://"+dc,
			"--use-kerberos=required","-U",qualified,"-A",auth.path()},out)!=0 || !ice2kjoin::rodcLevels(out))
			return fail("Für einen RODC müssen Gesamtstruktur und Domäne mindestens die Funktionsebene Windows Server 2008 haben.\nHeraufstufen lassen sie sich mit domadmin.");
		log += out+"\n";
	}

	if (!site.empty()) {
		out.clear();
		if (captureJoinCommand({"timeout","90","samba-tool","sites","list","-H","ldap://"+dc,
			"--use-kerberos=required","-U",ice2kad::qualifiedAccount(user,dom),"-A",auth.path()},out)!=0 ||
		    !ice2kjoin::containsLine(out,site.text()))
			return fail("Den angegebenen Standort gibt es in der Domäne nicht.");
	}

	// The root-owned marker is also an atomic guard against simultaneous
	// join attempts. Keep it even on errors to prevent blind retries.
	if (runAsRoot({"mkdir","-m","700",JOIN_MARKER})!=0 ||
	    !writeFileAsRoot(FXString(JOIN_MARKER)+"/details",std::string(rodc?"RODC of ":"Replica of ")+dom+" via "+dc+"\n"))
		return fail("Es läuft schon ein Beitritt, oder /var/lib/samba ist nicht beschreibbar.");
	log += "Sichere lokale Samba-Konfiguration und stoppe klassische Samba-Dienste...\n";
	if (runAsRoot({"cp","-a","--",SMB_CONF,FXString(SMB_CONF)+BACKUP_SUFFIX})!=0)
		return fail("smb.conf konnte nicht gesichert werden.");
	if (runAsRoot({"systemctl","stop","smbd","nmbd","winbind"})!=0)
		return fail("Klassische Samba-Dienste konnten nicht gestoppt werden.");
	if (rodc && runAsRoot({"systemctl","mask","--now","samba-ad-dc"})!=0)
		return fail("RODC: AD-Dienst konnte vor dem Beitritt nicht gesperrt werden.");
	if (runAsRoot({"rm","--",SMB_CONF})!=0) return fail("Alte smb.conf konnte nicht entfernt werden.");

	log += "Führe Samba-DC-Beitritt mit AD-Replikation aus...\n";
	out.clear();
	const std::string interfaces=ice2kjoin::adInterfaces(ipv4Interfaces());
	auto args=ice2kjoin::joinArgs(dom,dc,host,user,auth.path(),rodc,site.text(),interfaces,win2k);
	int rc=captureJoinCommand(args,out);
	log += out+"\n";
	if (rc!=0)
		return fail("Der Beitritt ist fehlgeschlagen. Der Grund steht im Protokoll. Entfernen Sie auf dem Quelldomänencontroller\nein eventuell angelegtes Konto dieses Servers, und setzen Sie diesen Server vor dem nächsten Versuch neu auf.");
	DomainState state=detectDomainState();
	if (!state.isProvisioned || ice2kjoin::lower(state.realm.text())!=ice2kjoin::lower(dom) ||
	    state.dcRole!=(rodc?ice2kdc::ReadOnly:ice2kdc::Writable))
		return fail("Samba hat den Beitritt gemeldet, die lokale Konfiguration passt aber nicht dazu. Der Grund steht im Protokoll.");
	if (win2k) {
		out.clear();
		if (runAsRootCaptured({"timeout","60","/usr/bin/python3","-Es","-c",COMPLETE_NTDS},out)!=0)
			log+="Achtung: Angaben zum Domänencontroller unvollständig, samba-tool drs showrepl zeigt nichts an:\n"+out+"\n";
	}
	installKrb5Conf(log);
	std::string conf=readFile(SMB_CONF);
	conf=smbConfSetOrRemove(conf,"template shell","/bin/bash");
	conf=smbConfSetOrRemove(conf,"template homedir","/home/%D/%U");
	if (!interfaces.empty()) conf=smbConfSetOrRemove(conf,"interfaces",interfaces);
	if (!interfaces.empty() && win2k) conf=smbConfSetOrRemove(conf,"bind interfaces only","yes"); // siehe provisionDomain()
	if (rodc) conf=ice2kjoin::readOnlySysvol(conf);
	if (win2k) {
		// Ohne DomainDnsZones hält samba-tool die Domäne für eine ohne DNS und
		// schaltet Sambas DNS-Server ab ("server services" ohne dns).
		conf=smbConfSetOrRemove(conf,"server services","");
		// Dieselben Ausnahmen für Windows-2000-Clients wie in provisionDomain()
		conf=smbConfSetOrRemove(conf,"server min protocol","NT1");
		conf=smbConfSetOrRemove(conf,"ntlm auth","ntlmv1-permitted");
		conf=smbConfSetOrRemove(conf,"reject md5 clients","no");
		conf=smbConfSetOrRemove(conf,"server schannel require seal","no");
	}
	if (!writeFileAsRoot(SMB_CONF,conf)) return fail("smb.conf konnte nicht ergänzt werden.");
	if (rodc) {
		for (const char* section:{"sysvol","netlogon"}) {
			out.clear();
			if (runAsRootCaptured({"testparm","-s",FXString("--section-name=")+section,"--parameter-name=read only"},out)!=0 ||
			    !ice2kjoin::containsLine(out,"yes"))
				return fail("SYSVOL und NETLOGON ließen sich nicht schreibgeschützt einrichten. Der AD-Dienst bleibt beendet.");
		}
		log+="RODC bestätigt. SYSVOL und NETLOGON sind schreibgeschützt; keine lokale Domänenanmeldung eingerichtet.\n";
	} else enableDomainLogon(state.workgroup,log);
	if (win2k ? !configureBindForWin2k(errorMsg) : !configureBindForModernAd(domain,errorMsg,true)) return false;
	out.clear();
	if (runAsRootCaptured({"named-checkconf"},out)!=0) {
		log+=out+"\n";
		return fail("BIND-Konfiguration ungültig. Beitritt bleibt erhalten; DNS vor Dienststart korrigieren.");
	}
	if (!configureNtpForWindows(log,errorMsg)) return false;
	if (runAsRoot({"systemctl","disable","--now","smbd","nmbd","winbind"})!=0)
		return fail("Klassische Samba-Dienste konnten nicht deaktiviert werden.");
	restartAndEnableAdServices(log);
	// Keep the known-working upstream AD resolver until replication/DNS
	// has been verified explicitly by the administrator.
	if (!g_servicesRunning || !g_servicesEnabled)
		return fail("Der Server ist beigetreten, aber nicht alle Dienste laufen. Der Grund steht im Protokoll.");
	// Samba legt die Replikationsverbindungen erst einige Sekunden nach dem
	// Start an, und der andere DC stellt erst Kerberos-Tickets für diesen aus,
	// wenn er dessen Dienstnamen (SPNs) kennt -- die kommen mit der Replikation.
	// Deshalb den ersten Abgleich in beide Richtungen ausdrücklich anstoßen.
	log += "Warte auf die Replikation mit "+dc+"...\n";
	for (int i=0; i<10; i++) {
		runAsRootCaptured({"sh","-c",
			"for s in \"$1\" \"$2\"; do timeout 30 samba-tool drs kcc \"$s\" -P >/dev/null 2>&1; done\n"
			"for nc in $(ldbsearch -H /var/lib/samba/private/sam.ldb -s base -b '' namingContexts | sed -n 's/^namingContexts: //p'); do\n"
			"timeout 120 samba-tool drs replicate \"$2\" \"$1\" \"$nc\" -P >/dev/null 2>&1; timeout 120 samba-tool drs replicate \"$1\" \"$2\" \"$nc\" -P >/dev/null 2>&1; done\n"
			"timeout 60 samba_spnupdate >/dev/null 2>&1; sleep 5","sh",FXString((host+"."+dom).c_str()),FXString(dc.c_str())},out);
		out.clear();
		rc=runAsRootCaptured({"timeout","90","samba-tool","drs","showrepl"},out);
		if (rc==0 && ice2kjoin::hasInboundReplication(out)) break;
	}
	log+=out+"\n";
	if (rc!=0 || !ice2kjoin::hasInboundReplication(out))
		return fail("Der Server ist beigetreten, empfängt aber noch keine Replikation.");
	out.clear();
	rc=runAsRootCaptured({"timeout","90","samba-tool","drs","showrepl","--summary"},out);
	log+=out+"\n";
	if (rc!=0 || out.find("[ALL GOOD]")==std::string::npos)
		return fail("Der Server ist beigetreten, die Replikation meldet aber Fehler. Prüfen Sie sie mit \"samba-tool drs showrepl\".");
	out.clear();
	rc=runAsRootCaptured({"timeout","90","samba-tool","dbcheck"},out);
	log+=out+"\n";
	if (rc!=0) return fail("DC beigetreten, aber Datenbankprüfung fehlgeschlagen.");
	log += "AD-Datenbank/DNS-Dienste wurden eingerichtet. Replikationsausgabe auf Fehler prüfen.\n"
	       "WICHTIG: SYSVOL-Synchronisation über SYSVOL verwalten auf der Statusseite einrichten.\n"
	       "Vor Client-Nutzung SYSVOL mit ACLs synchronisieren, DNS und Kerberos testen; "
	       "bis dahin neuen DC nur in einer kontrollierten Testumgebung betreiben.\n";
	return true;
}

// Ältere Fassungen ließen Samba die Adressen virtueller Netzwerkkarten
// (192.168.122.1 von virbr0) ins DNS eintragen. Liefert die nötige
// "interfaces"-Zeile, leer = nichts zu tun oder vom Administrator gesetzt.
static std::string missingAdInterfaces() {
	const std::string want = ice2kjoin::adInterfaces(ipv4Interfaces());
	std::string out;
	if (want.empty() || runAsRootCaptured({ "sh", "-c", "testparm -s --parameter-name=interfaces 2>/dev/null" }, out) != 0) return {};
	return ice2kjoin::trim(out).empty() ? want : std::string();
}

static bool repairAdAddresses(const FXString& realm, const std::string& interfaces, std::string& log) {
	std::string conf = readFile(SMB_CONF);
	conf = conf.empty() ? conf : smbConfSetOrRemove(conf, "interfaces", interfaces);
	// Windows-2000-Modus: Sambas DNS-Server neben libvirts dnsmasq, siehe provisionDomain()
	if (conf.find("dns forwarder") != std::string::npos) conf = smbConfSetOrRemove(conf, "bind interfaces only", "yes");
	if (conf.empty() || !writeFileAsRoot(SMB_CONF, conf)) { log = "smb.conf ließ sich nicht ändern."; return false; }
	if (runAsRoot({ "systemctl", "restart", "samba-ad-dc" }) != 0) { log = "samba-ad-dc ließ sich nicht neu starten."; return false; }
	std::string dom = ice2kjoin::lower(realm.text());
	const std::string host = shortHostName();
	bool ok = true;
	ifaddrs* list = nullptr;
	if (getifaddrs(&list) != 0) return false;
	for (auto* p = list; p; p = p->ifa_next) {
		if (!p->ifa_addr || p->ifa_addr->sa_family != AF_INET || !ice2kjoin::virtualInterface(p->ifa_name)) continue;
		char ip[INET_ADDRSTRLEN];
		if (!inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(p->ifa_addr)->sin_addr, ip, sizeof ip)) continue;
		std::string out;
		// Erst die richtige Adresse eintragen, dann die falsche löschen
		if (runAsRootCaptured({ "sh", "-c",
			"i=0; while [ $i -lt 12 ]; do timeout 20 samba-tool dns serverinfo 127.0.0.1 -P >/dev/null 2>&1 && break; i=$((i+1)); sleep 2; done\n"
			"timeout 90 samba_dnsupdate >/dev/null 2>&1\n"
			"host -t A \"$1.$2\" 127.0.0.1 | grep 'has address' | grep -qv \" $3\\$\" || { echo \"Für $1.$2 steht noch keine richtige Adresse im DNS.\"; exit 1; }\n"
			"for z in \"$1 $2\" \"@ $2\" \"DomainDnsZones $2\" \"ForestDnsZones $2\" \"gc _msdcs.$2\" \"gc._msdcs $2\"; do set -- \"$1\" \"$2\" \"$3\" $z; timeout 30 samba-tool dns delete 127.0.0.1 \"$5\" \"$4\" A \"$3\" -P >/dev/null 2>&1; done\n"
			"for n in \"$1.$2\" \"$2\" \"gc._msdcs.$2\"; do host -t A \"$n\" 127.0.0.1 | grep -q \" $3\\$\" && { echo \"$n steht weiter mit $3 im DNS.\"; exit 1; }; done; exit 0",
			"sh", host.c_str(), dom.c_str(), ip }, out) != 0) { ok = false; log += out; }
	}
	freeifaddrs(list);
	return ok;
}

// The existing destructive local removal is only permitted if Samba can
// prove there is exactly one NTDS Settings object in the local forest.
static bool singleDcRemovalAllowed() {
	if (localDcRole()!=ice2kdc::Writable) return false;
	if (runAsRoot({"test","!","-e",JOIN_MARKER})!=0 ||
	    runAsRoot({"test","!","-e",DEMOTE_MARKER})!=0) return false;
	std::string out;
	const char* script =
		"from samba.param import LoadParm\n"
		"from samba.auth import system_session\n"
		"from samba.samdb import SamDB\n"
		"import ldb\n"
		"lp=LoadParm(); lp.load_default()\n"
		"db=SamDB(session_info=system_session(),lp=lp)\n"
		"rows=db.search(base=db.get_config_basedn(),scope=ldb.SCOPE_SUBTREE,"
		"expression='(objectClass=nTDSDSA)',attrs=['objectGUID'])\n"
		"own=db.search(base=db.get_config_basedn(),scope=ldb.SCOPE_SUBTREE,expression='(objectGUID=%s)' % db.get_ntds_GUID(),attrs=['objectGUID'])\n"
		"raise SystemExit(0 if len(rows)==1 and len(own)==1 and rows[0].dn==own[0].dn else 1)\n";
	// Use a direct local Samba database read rather than interpreting a
	// failed network discovery as proof that no partners exist.
	return runAsRootCaptured({"timeout","30","/usr/bin/python3","-c",script},out)==0;
}

// ---------------------------------------------------------------------
// Migration: Windows-2000-Kompatibilität aufheben, auf die moderne
// BIND9-DLZ-Integration wechseln.
// ---------------------------------------------------------------------
static bool migrateToModernAd(const FXString& dnsName, std::string& log, FXString& errorMsg) {
	if (localDcRole()!=ice2kdc::Writable) { errorMsg="Nur auf einem nachweislich schreibbaren DC zulässig."; return false; }
	if (runAsRoot({"test","!","-e",DEMOTE_MARKER})!=0) {
		errorMsg="Eine frühere Herabstufung wurde nicht abgeschlossen. Klären Sie sie zuerst."; return false;
	}
	log += "Hebe Funktions-/Gesamtstrukturebene auf 2003 an...\n";
	std::string out;
	int rc = runAsRootCaptured({ FXString("samba-tool"), FXString("domain"), FXString("level"), FXString("raise"),
	                              FXString("--domain-level=2003"), FXString("--forest-level=2003") }, out);
	log += out + "\n";
	if (rc != 0) { errorMsg = "Anheben der Funktionsebene fehlgeschlagen (siehe Protokoll)."; return false; }

	log += "Migriere DNS-Backend auf BIND9_DLZ ('samba_upgradedns')...\n";
	out.clear();
	rc = runAsRootCaptured({ FXString("samba_upgradedns"), FXString("--dns-backend=BIND9_DLZ") }, out);
	log += out + "\n";
	if (rc != 0) { errorMsg = "samba_upgradedns ist fehlgeschlagen (siehe Protokoll)."; return false; }

	log += "Passe smb.conf an (Sambas eigenen DNS-Dienst abschalten, Legacy-\n"
	       "Ausnahmen für Windows 2000 entfernen)...\n";
	std::string conf = readFile(SMB_CONF);
	conf = smbConfSetOrRemove(conf, "dns forwarder", "");
	conf = smbConfSetOrRemove(conf, "bind interfaces only", "");

	// Mit dem Heraufstufen entfaellt die Windows-2000-Unterstuetzung --
	// dann gehoeren auch die Aufweichungen wieder raus, sonst bleibt der
	// Server ohne Grund angreifbarer als noetig (CVE-2022-38023).
	conf = smbConfSetOrRemove(conf, "server min protocol", "");
	conf = smbConfSetOrRemove(conf, "ntlm auth", "");
	conf = smbConfSetOrRemove(conf, "reject md5 clients", "");
	conf = smbConfSetOrRemove(conf, "server schannel require seal", "");
	conf = smbConfSetOrRemove(conf, "server services",
		"s3fs, rpc, nbt, wrepl, ldap, cldap, kdc, drepl, winbindd, ntp_signd, kcc, dnsupdate");
	if (!writeFileAsRoot(SMB_CONF, conf)) { errorMsg = "Konnte smb.conf nicht schreiben."; return false; }

	log += "Richte BIND9-DLZ-Integration ein...\n";
	if (!configureBindForModernAd(dnsName, errorMsg)) return false;

	log += "Starte bind9 und samba-ad-dc neu und aktiviere beide für den Systemstart...\n";
	restartAndEnableAdServices(log);
	log += "Migration abgeschlossen -- Windows-2000-Kompatibilität wurde aufgehoben.\n";
	return true;
}

// ---------------------------------------------------------------------
// "Active Directory entfernen" -- das Gegenstueck zu provisionDomain().
// Genau wie im Original: einfach 'dcpromo' auf einem bestehenden DC
// nochmal ausfuehren entfernt AD wieder und macht den Server zu einem
// eigenstaendigen Server mit lokaler Benutzerverwaltung. Der destruktive Weg ist nur bei lokal nachweisbarem Einzel-DC zulässig.
// ---------------------------------------------------------------------
static bool removeActiveDirectory(std::string& log, FXString& errorMsg) {
	if (!singleDcRemovalAllowed()) {
		errorMsg = "Entfernen gesperrt: Einzel-DC-Topologie nicht sicher nachweisbar. Replizierte DCs regulär mit samba-tool domain demote herunterstufen.";
		return false;
	}
	log += "Stoppe Samba (AD) und BIND9...\n";
	runAsRoot({ FXString("systemctl"), FXString("stop"), FXString("samba-ad-dc") });
	runAsRoot({ FXString("systemctl"), FXString("stop"), bindUnit() });

	log += "Entferne Active-Directory-Datenbank (sysvol, private Daten)...\n";
	int rc = runAsRoot({ FXString("bash"), FXString("-c"),
		FXString("rm -rf /var/lib/samba/private/* /var/lib/samba/sysvol/* /var/lib/samba/bind-dns") });
	if (rc != 0) { errorMsg = "Konnte die AD-Datenbank nicht vollständig entfernen."; return false; }

	log += "Stelle ursprüngliche smb.conf wieder her (falls vorhanden)...\n";
	restoreBackupOrRemove(SMB_CONF);
	restoreBackupOrLeaveAlone("/etc/hosts");
	restoreBackupOrLeaveAlone("/etc/krb5.conf");

	log += "Stelle ursprüngliche BIND9-Konfiguration wieder her (falls ein Backup\n"
	       "existiert -- sonst bleibt die Datei unangetastet, da sie dann vermutlich\n"
	       "schon dnsmgrs unveränderter Originalzustand ist)...\n";
	restoreBackupOrLeaveAlone(BIND_LOCAL);
	restoreBackupOrLeaveAlone(BIND_OPTIONS);

	log += "Stelle ursprünglichen DNS-Resolver wieder her (falls verändert)...\n";
	restoreDnsResolver();
	removeLegacyWaitFiles();

	log += "Starte bind9 und smbd/nmbd/winbind neu, deaktiviere samba-ad-dc...\n";
	bool r1 = runAsRoot({ FXString("systemctl"), FXString("disable"), FXString("--now"), FXString("samba-ad-dc") }) == 0;
	bool r2 = runAsRoot({ FXString("systemctl"), FXString("restart"), bindUnit() }) == 0;
	bool r3 = runAsRoot({ FXString("systemctl"), FXString("enable"), FXString("--now"), FXString("smbd") }) == 0;
	runAsRoot({ FXString("systemctl"), FXString("enable"), FXString("--now"), FXString("nmbd") });
	runAsRoot({ FXString("systemctl"), FXString("enable"), FXString("--now"), FXString("winbind") });
	if (!r1 || !r2 || !r3) {
		log += "Achtung: Dienste konnten nicht automatisch umgestellt werden -- bitte manuell prüfen.\n";
	} else {
		log += "Dienste umgestellt.\n";
	}

	log += "Active Directory wurde entfernt -- der Server ist wieder ein eigenständiger Server.\n"
	       "Die lokale Benutzerverwaltung (Computerverwaltung) funktioniert wieder wie zuvor.\n";
	return true;
}

// ---------------------------------------------------------------------
// Fuehrt die eigentliche (potenziell mehrminuetige) Arbeit in einem
// Hintergrund-Thread aus, damit die GUI waehrenddessen bedienbar
// bleibt und nicht wie abgestuerzt wirkt.
// ---------------------------------------------------------------------
// Installiert, sonst neben dem Programm im Quellverzeichnis
static std::string helperPath(const char* name) {
	for (const char* dir : { "/usr/lib/ice2k/dcpromo/", "/usr/local/lib/ice2k/dcpromo/" })
		if (access((std::string(dir) + name).c_str(), R_OK) == 0) return std::string(dir) + name;
	char exe[4096];
	const ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
	if (n > 0) {
		std::string p(exe, n);
		p = p.substr(0, p.rfind('/') + 1) + "demotion/" + name;
		if (access(p.c_str(), R_OK) == 0) return p;
	}
	return {};
}

// Andere Domänencontroller laut Verzeichnis: Name und Betriebsmasterrollen
static bool listOtherDcs(std::vector<std::pair<std::string,std::string>>& dcs, std::string& out) {
	const std::string helper = helperPath("removedead.py");
	if (helper.empty()) { out = "Modul removedead.py fehlt. Aktuelles ice2k-dcpromo-Paket installieren."; return false; }
	if (runAsRootCaptured({"timeout","60","/usr/bin/python3","-Es",helper.c_str(),"list"}, out) != 0) return false;
	std::istringstream in(out);
	for (std::string l; std::getline(in, l); )
		if (l.compare(0, 3, "dc=") == 0) dcs.emplace_back(l.substr(3, l.find('|') - 3), l.substr(l.find('|') + 1));
	return true;
}

static bool removeDeadDc(const FXString& host, const FXString& typed, bool checkOnly, std::string& log, FXString& errorMsg) {
	const std::string helper = helperPath("removedead.py");
	if (helper.empty()) { errorMsg = "Modul removedead.py fehlt. Aktuelles ice2k-dcpromo-Paket installieren."; return false; }
	std::vector<FXString> args = { "/usr/bin/python3", "-Es", helper.c_str(), checkOnly ? "check" : "apply", "--host", host };
	if (!checkOnly) { args.push_back("--confirm-host"); args.push_back(typed); args.push_back("--verified-backup"); }
	if (runAsRootCaptured(args, log) == 0) return true;
	const size_t p = log.rfind("FEHLER: ");
	errorMsg = p == std::string::npos ? FXString("Austragen fehlgeschlagen (siehe Protokoll).") : FXString(log.substr(p + 8).c_str()).trim();
	return false;
}

static bool demoteReplica(const FXString& partner, const FXString& account, const FXString& pw,
                          const FXString& host, bool checkOnly, std::string& log, FXString& errorMsg) {
	const std::string path = helperPath("demote.py");
	const char* helper = path.c_str();
	if (path.empty()) {
		errorMsg="Herabstufungsmodul fehlt. Aktuelles ice2k-dcpromo-Paket installieren.";
		return false;
	}
	ice2kad::AuthFile auth(pw.text());
	if (!auth) { errorMsg="Geschützte Kennwortdatei konnte nicht erstellt werden."; return false; }
	std::vector<FXString> args={"/usr/bin/python3","-Es",helper,checkOnly?"check":"apply",
		"--partner",partner,"--account",account,"--auth-file",auth.path().c_str()};
	if (!checkOnly) { args.push_back("--confirm-host"); args.push_back(host); args.push_back("--verified-backup-and-sysvol"); }
	int rc=runAsRootCaptured(args,log);
	if (rc!=0) {
		errorMsg="Die Herabstufung ist nicht möglich oder wurde abgebrochen. Der Grund steht im Protokoll.";
		return false;
	}
	return true;
}

class ProvisionWorker : public FXThread {
public:
	bool isMigration = false;
	bool isRemoval = false;
	bool isJoin = false, joinRodc = false;
	FXString joinSite;
	bool isDemotion = false, demotionCheck = true;
	bool isDead = false;
	FXString dnsName, netbios, adminPw, realm, sourceDc, joinAccount, confirmHost;
	bool win2kCompatible = false;
	std::vector<FXString> missingPkgs;

	virtual FXint run() {
		std::string log;
		FXString errorMsg;
		bool ok = true;
		if (!missingPkgs.empty()) {
			ok = installMissingPackages(missingPkgs, log, errorMsg);
		}
		if (ok) {
			if (isDead) ok = removeDeadDc(sourceDc, confirmHost, demotionCheck, log, errorMsg);
			else if (isDemotion) ok = demoteReplica(sourceDc,joinAccount,adminPw,confirmHost,demotionCheck,log,errorMsg);
			else if (isRemoval) ok = removeActiveDirectory(log, errorMsg);
			else if (isMigration) ok = migrateToModernAd(realm, log, errorMsg);
			else if (isJoin) ok = replicaJoin(dnsName, sourceDc, joinAccount, adminPw, joinRodc, joinSite, log, errorMsg);
			else ok = provisionDomain(dnsName, netbios, adminPw, win2kCompatible, log, errorMsg);
		}
		adminPw.clear();
		g_workerLog = log;
		g_workerResult = ok;
		g_workerErrorMsg = errorMsg;
		g_workerDone = true;
		return 0;
	}
};

// ---------------------------------------------------------------------
// Assistent (Hauptfenster) -- Seiten per FXSwitcher, mit
// Zurück/Weiter/Abbrechen/Fertig-stellen-Navigation, wie im Original.
// ---------------------------------------------------------------------

enum {
	PAGE_STATUS = 0,     // Falls schon eine Domaene existiert: Status + ggf. Migration
	PAGE_WELCOME,
	PAGE_DOMAINDATA,
	PAGE_DNSCHOICE,
	PAGE_SUMMARY,
	PAGE_RUNNING,
	PAGE_FINISH,
	// Zusätzliche Seiten ab Windows Server 2003
	PAGE03_COMPAT,
	PAGE03_DCTYPE,
	PAGE03_DOMAINTYPE,
	PAGE03_DNSNAME,
	PAGE03_NETBIOS,
	PAGE03_FOLDERS,
	PAGE03_SYSVOL,
	PAGE03_DNSDIAG,
	PAGE03_PERMISSIONS,
	PAGE03_PASSWORD,
	PAGE_COUNT
};

// Ab Server 2003 gelten Aufbau, Reihenfolge und Texte des dortigen
// Assistenten (nach Bildschirmfotos eines deutschen 2003 R2).
static const bool V03 = ice2kedition::tools() >= ice2kedition::Srv03;

static const int ORDER03[] = {
	PAGE_WELCOME, PAGE03_COMPAT, PAGE03_DCTYPE, PAGE03_DOMAINTYPE, PAGE03_DNSNAME, PAGE03_NETBIOS,
	PAGE03_FOLDERS, PAGE03_SYSVOL, PAGE03_DNSDIAG, PAGE03_PERMISSIONS, PAGE03_PASSWORD,
	PAGE_SUMMARY, PAGE_RUNNING, PAGE_FINISH
};

// Titel und Untertitel der Kopfleiste
static void header03(int page, FXString& t, FXString& sub) {
	switch (page) {
	case PAGE_STATUS:         t = "Active Directory ist bereits installiert"; sub = "Dieser Server ist ein Domänencontroller."; break;
	case PAGE03_COMPAT:       t = "Betriebssystemkompatibilität"; sub = "Erhöhte Sicherheitseinstellungen in Windows Server 2003 haben Auswirkungen\nauf ältere Windows-Versionen."; break;
	case PAGE03_DCTYPE:       t = "Typ des Domänencontrollers"; sub = "Geben Sie an, in welcher Funktion dieser Server eingesetzt werden soll."; break;
	case PAGE03_DOMAINTYPE:   t = "Neue Domänenstruktur erstellen"; sub = "Wählen Sie den Domänentyp, der erstellt werden soll."; break;
	case PAGE03_DNSNAME:      t = "Name der neuen Domäne"; sub = "Geben Sie einen Namen für die neue Domäne an."; break;
	case PAGE03_NETBIOS:      t = "NetBIOS-Domänenname"; sub = "Geben Sie einen NetBIOS-Namen für die neue Domäne an."; break;
	case PAGE03_FOLDERS:      t = "Datenbank und Protokollordner"; sub = "Ordner, die die Active Directory-Datenbank und -Protokolldateien enthalten."; break;
	case PAGE03_SYSVOL:       t = "Freigegebenes Systemvolume"; sub = "Ordner, der als Systemvolume freigegeben wird."; break;
	case PAGE03_DNSDIAG:      t = "DNS-Registrierungsdiagnose"; sub = "Vergewissern Sie sich, dass DNS auf diesem Computer unterstützt wird.\nFalls nicht, muss DNS installiert werden."; break;
	case PAGE03_PERMISSIONS:  t = "Berechtigungen"; sub = "Wählen Sie die Standardberechtigungen für die Benutzer- und Gruppenobjekte."; break;
	case PAGE03_PASSWORD:     t = "Administratorkennwort der Domäne"; sub = "Dieses Kennwort bekommt das Konto \"Administrator\" der neuen Domäne."; break;
	case PAGE_SUMMARY:        t = "Zusammenfassung"; sub = "Stellen Sie sicher, dass die gewählten Optionen richtig sind."; break;
	case PAGE_RUNNING:        t = "Active Directory wird konfiguriert"; sub = "Der Vorgang kann einige Minuten in Anspruch nehmen oder, abhängig von der\nAuswahl der Optionen, auch erheblich länger dauern."; break;
	case PAGE_FINISH:         t = "Fertigstellen des Assistenten"; sub = ""; break;
	default:                  t = ""; sub = ""; break;
	}
}

class DcPromoWizard : public FXMainWindow {
	FXDECLARE(DcPromoWizard)
private:
	FXSwitcher* switcher;
	FXButton *btnBack, *btnNext, *btnCancel, *btnFinish;

	// Status-Seite
	FXLabel* statusLabel;
	FXButton* btnMigrate;
	FXButton* btnRemoveAD;

	// Domaenendaten
	FXTextField *dnsNameField, *netbiosField, *adminPwField, *adminPwConfirmField;
	bool netbiosAutoFilled;

	// DNS-Wahl
	FXRadioButton *rbWin2k, *rbModern;

	// Zusammenfassung
	FXText* summaryText;
	FXLabel* finishLabel;

	// Ausfuehren
	FXText* logText;

	DomainState domainState;
	bool migrating; // true, wenn PAGE_RUNNING fuer die Migration statt Neuprovisionierung laeuft
	bool wasJoin = false, wasDead = false;
	bool wasDemotion = false, demotionCheck = true;
	bool wasRemoval = false; // true, wenn PAGE_RUNNING fuer "Active Directory entfernen" laeuft
	ProvisionWorker* worker = NULL;
	time_t runStartTime = 0;
	int initialPage = 0;

	// Windows Server 2003
	FXSwitcher* headSwitcher = NULL;
	wiz03::Header* header = NULL;
	FXText* diagText = NULL;
	FXRadioButton* rbDiag[3] = { NULL, NULL, NULL };
	FXRadioButton* rbType[2] = { NULL, NULL };
	int diagRuns = 0;
	FXTextField* pathFields[3] = { NULL, NULL, NULL };
	void build03();
	void runDiagnosis();
	bool checkHostName();
	bool checkDnsName();
	bool checkNetbios();
	bool checkPassword();
	void showSummary();

protected:
	DcPromoWizard() {}
public:
	enum {
		ID_BACK = FXMainWindow::ID_LAST, ID_NEXT, ID_CANCEL, ID_FINISH, ID_MIGRATE, ID_REMOVE_AD,
		ID_DNSCHOICE_WIN2K, ID_DNSCHOICE_MODERN, ID_DNSNAME_CHANGED, ID_NETBIOS_CHANGED, ID_POLLTIMER, ID_CHECKIP, ID_FIXED, ID_JOIN, ID_SYSVOL, ID_DEAD
	};

	long onJoin(FXObject*, FXSelector, void*);
	long onSysvol(FXObject*, FXSelector, void*);
	long onDemote(FXObject*, FXSelector, void*);
	long onDead(FXObject*, FXSelector, void*);
	long onWindowClose(FXObject*, FXSelector, void*);
	long onBack(FXObject*, FXSelector, void*);
	long onNext(FXObject*, FXSelector, void*);
	long onCancelBtn(FXObject*, FXSelector, void*);
	long onFinish(FXObject*, FXSelector, void*);
	long onMigrate(FXObject*, FXSelector, void*);
	long removeLast();
	long onPollTimer(FXObject*, FXSelector, void*);
	long onCheckIp(FXObject*, FXSelector, void*);
	bool ipChecked = false;
	long onDnsChoice(FXObject*, FXSelector, void*);
	long onDnsNameChanged(FXObject*, FXSelector, void*);
	long onNetbiosChanged(FXObject*, FXSelector, void*);
	long onFixedChoice(FXObject*, FXSelector, void*);
	long onNext03();

	DcPromoWizard(FXApp* a);
	void gotoPage(int page);
	void logSet(const FXString& text);
	void logAppend(const FXString& text);
	virtual void create();
	virtual ~DcPromoWizard() {}
};

FXDEFMAP(DcPromoWizard) DcPromoWizardMap[] = {
	FXMAPFUNC(SEL_CLOSE, 0, DcPromoWizard::onWindowClose),
	FXMAPFUNC(SEL_COMMAND, DcPromoWizard::ID_JOIN, DcPromoWizard::onJoin),
	FXMAPFUNC(SEL_COMMAND, DcPromoWizard::ID_SYSVOL, DcPromoWizard::onSysvol),
	FXMAPFUNC(SEL_COMMAND, DcPromoWizard::ID_DEAD, DcPromoWizard::onDead),
	FXMAPFUNC(SEL_COMMAND, DcPromoWizard::ID_BACK, DcPromoWizard::onBack),
	FXMAPFUNC(SEL_COMMAND, DcPromoWizard::ID_NEXT, DcPromoWizard::onNext),
	FXMAPFUNC(SEL_COMMAND, DcPromoWizard::ID_CANCEL, DcPromoWizard::onCancelBtn),
	FXMAPFUNC(SEL_COMMAND, DcPromoWizard::ID_FINISH, DcPromoWizard::onFinish),
	FXMAPFUNC(SEL_COMMAND, DcPromoWizard::ID_MIGRATE, DcPromoWizard::onMigrate),
	FXMAPFUNC(SEL_COMMAND, DcPromoWizard::ID_REMOVE_AD, DcPromoWizard::onDemote),
	FXMAPFUNC(SEL_COMMAND, DcPromoWizard::ID_DNSCHOICE_WIN2K, DcPromoWizard::onDnsChoice),
	FXMAPFUNC(SEL_COMMAND, DcPromoWizard::ID_DNSCHOICE_MODERN, DcPromoWizard::onDnsChoice),
	FXMAPFUNC(SEL_CHANGED, DcPromoWizard::ID_DNSNAME_CHANGED, DcPromoWizard::onDnsNameChanged),
	FXMAPFUNC(SEL_CHANGED, DcPromoWizard::ID_NETBIOS_CHANGED, DcPromoWizard::onNetbiosChanged),
	FXMAPFUNC(SEL_COMMAND, DcPromoWizard::ID_FIXED, DcPromoWizard::onFixedChoice),
	FXMAPFUNC(SEL_TIMEOUT, DcPromoWizard::ID_POLLTIMER, DcPromoWizard::onPollTimer),
	FXMAPFUNC(SEL_TIMEOUT, DcPromoWizard::ID_CHECKIP, DcPromoWizard::onCheckIp),
};
FXIMPLEMENT(DcPromoWizard, FXMainWindow, DcPromoWizardMap, ARRAYNUMBER(DcPromoWizardMap))

DcPromoWizard::DcPromoWizard(FXApp* a)
	: FXMainWindow(a, "Assistent zum Installieren von Active Directory", NULL, NULL, DECOR_ALL, 0, 0, 640, 460, 0,0,0,0,0,0),
	  netbiosAutoFilled(true), migrating(false) {

	domainState = detectDomainState();
	initialPage = domainState.isProvisioned ? PAGE_STATUS : PAGE_WELCOME;
	if (V03) {
		build03();
		return;
	}

	FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,0);

	switcher = new FXSwitcher(main, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 20,20,20,20);

	// --- PAGE_STATUS ---
	{
		FXVerticalFrame* p = new FXVerticalFrame(switcher, LAYOUT_FILL_X | LAYOUT_FILL_Y);
		new FXLabel(p, "Active Directory bereits installiert", NULL, LABEL_NORMAL | JUSTIFY_LEFT);
		statusLabel = new FXLabel(p, "", NULL, LABEL_NORMAL | JUSTIFY_LEFT | LAYOUT_FILL_X);
		new FXFrame(p, LAYOUT_FILL_Y);
		btnMigrate = new FXButton(p, "Windows-2000-Kompatib&ilität aufheben...", NULL, this, ID_MIGRATE,
		                          BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,6,6);
		btnRemoveAD = new FXButton(p, "&Active Directory entfernen...", NULL, this, ID_REMOVE_AD,
		                           BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,6,6);
		new FXButton(p, "SYSVOL verwalten...", NULL, this, ID_SYSVOL, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,6,6);
		new FXButton(p, "Ausgefallenen DC austragen...", NULL, this, ID_DEAD, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,6,6);
	}

	// --- PAGE_WELCOME ---
	{
		FXVerticalFrame* p = new FXVerticalFrame(switcher, LAYOUT_FILL_X | LAYOUT_FILL_Y);
		new FXLabel(p, "Willkommen", NULL, LABEL_NORMAL | JUSTIFY_LEFT);
		new FXLabel(p,
			"Mit diesem Assistenten werden die Active Directory-Dienste\n"
			"auf diesem Server installiert, und dadurch wird der Server zu\n"
			"einem Domänencontroller.\n\n"
			"Klicken Sie auf \"Weiter\", um eine neue Domäne in einer neuen\n"
			"Gesamtstruktur anzulegen.\n\n"
			"Soll der Server ein zusätzlicher Domänencontroller einer\n"
			"vorhandenen Domäne werden, wählen Sie stattdessen:",
			NULL, JUSTIFY_LEFT);
		new FXButton(p, "&Zusätzlicher Domänencontroller...", NULL, this, ID_JOIN, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,6,6);
	}

	// --- PAGE_DOMAINDATA ---
	{
		FXVerticalFrame* p = new FXVerticalFrame(switcher, LAYOUT_FILL_X | LAYOUT_FILL_Y);
		new FXLabel(p, "Name der neuen Domäne", NULL, LABEL_NORMAL | JUSTIFY_LEFT);
		new FXLabel(p, "Geben Sie den gesamten DNS-Namen für die neue Domäne ein.", NULL, JUSTIFY_LEFT);
		new FXLabel(p, "Gesamter DNS-Name für die neue Domäne:");
		dnsNameField = new FXTextField(p, 30, this, ID_DNSNAME_CHANGED, FRAME_SUNKEN | LAYOUT_FILL_X);

		new FXLabel(p, "NetBIOS-Domänenname (für ältere Clients):");
		netbiosField = new FXTextField(p, 30, this, ID_NETBIOS_CHANGED, FRAME_SUNKEN | LAYOUT_FILL_X);

		new FXLabel(p, "Administrator-Kennwort:");
		adminPwField = new FXTextField(p, 30, NULL, 0, FRAME_SUNKEN | LAYOUT_FILL_X | TEXTFIELD_PASSWD);
		new FXLabel(p, "Kennwort bestätigen:");
		adminPwConfirmField = new FXTextField(p, 30, NULL, 0, FRAME_SUNKEN | LAYOUT_FILL_X | TEXTFIELD_PASSWD);
	}

	// --- PAGE_DNSCHOICE ---
	{
		FXVerticalFrame* p = new FXVerticalFrame(switcher, LAYOUT_FILL_X | LAYOUT_FILL_Y);
		new FXLabel(p, "DNS-Integration der Domäne", NULL, LABEL_NORMAL | JUSTIFY_LEFT);
		new FXLabel(p,
			"Windows 2000 selbst kannte das AD-integrierte DNS-Speichermodell\n"
			"(\"DomainDnsZones\"), das für die direkte BIND9-Integration nötig\n"
			"ist, noch nicht -- das kam erst mit Windows Server 2003.",
			NULL, JUSTIFY_LEFT);
		rbWin2k = new FXRadioButton(p, "&Windows-2000-kompatibel", this, ID_DNSCHOICE_WIN2K);
		new FXLabel(p, "  (Nur für Clients mit Windows 2000 oder XP: erlaubt SMB 1 und NTLMv1.\n"
		               "  Funktionsebene 2000, Sambas eigener DNS-Server, BIND9 nur für andere Zonen)", NULL, JUSTIFY_LEFT);
		rbModern = new FXRadioButton(p, "&Moderne AD-Integration", this, ID_DNSCHOICE_MODERN);
		new FXLabel(p, "  (Funktionsebene 2003, BIND9 bedient die AD-Zone direkt über DLZ)", NULL, JUSTIFY_LEFT);
		// Vorgabe ist die sichere Variante: Windows-2000-kompatibel schaltet
		// SMB 1 und NTLMv1 ein und soll eine bewusste Wahl sein.
		rbModern->setCheck(TRUE);
		new FXLabel(p,
			"(Ein späterer Wechsel von \"Windows-2000-kompatibel\" zur modernen\n"
			"Variante ist über \"Windows-2000-Kompatibilität aufheben\" möglich.)",
			NULL, JUSTIFY_LEFT);
	}

	// --- PAGE_SUMMARY ---
	{
		FXVerticalFrame* p = new FXVerticalFrame(switcher, LAYOUT_FILL_X | LAYOUT_FILL_Y);
		new FXLabel(p, "Zusammenfassung", NULL, LABEL_NORMAL | JUSTIFY_LEFT);
		new FXLabel(p, "Stellen Sie sicher, dass die gewählten Optionen richtig sind.", NULL, JUSTIFY_LEFT);
		summaryText = new FXText(p, NULL, 0, TEXT_READONLY | FRAME_SUNKEN | LAYOUT_FILL_X | LAYOUT_FILL_Y);
	}

	// --- PAGE_RUNNING ---
	{
		FXVerticalFrame* p = new FXVerticalFrame(switcher, LAYOUT_FILL_X | LAYOUT_FILL_Y);
		new FXLabel(p, "Active Directory konfigurieren", NULL, LABEL_NORMAL | JUSTIFY_LEFT);
		logText = new FXText(p, NULL, 0, TEXT_READONLY | FRAME_SUNKEN | LAYOUT_FILL_X | LAYOUT_FILL_Y);
	}

	// --- PAGE_FINISH ---
	{
		FXVerticalFrame* p = new FXVerticalFrame(switcher, LAYOUT_FILL_X | LAYOUT_FILL_Y);
		new FXLabel(p, "Fertigstellen des Assistenten", NULL, LABEL_NORMAL | JUSTIFY_LEFT);
		// Der eigentliche Text wird in gotoPage() je nach Ergebnis gesetzt.
		finishLabel = new FXLabel(p, "", NULL, JUSTIFY_LEFT);
	}

	new FXHorizontalSeparator(main, SEPARATOR_GROOVE | LAYOUT_FILL_X);
	FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 14,14,10,10);
	new FXFrame(btnf, LAYOUT_FILL_X);
	btnBack = new FXButton(btnf, "< &Zurück", NULL, this, ID_BACK, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
	btnNext = new FXButton(btnf, "&Weiter >", NULL, this, ID_NEXT, BUTTON_NORMAL | BUTTON_DEFAULT | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
	btnCancel = new FXButton(btnf, "Abbrechen", NULL, this, ID_CANCEL, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
	btnFinish = new FXButton(btnf, "&Schließen", NULL, this, ID_FINISH, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
}

// ---------------------------------------------------------------------
// Aufbau ab Windows Server 2003: 499 Pixel breit, Kopfleiste 58, Inhalt
// 252, Knopfleiste 47; "Willkommen" weiß mit Bild am linken Rand.
// ---------------------------------------------------------------------
void DcPromoWizard::build03() {
	using namespace wiz03;
	const int W = 499, BODY = 252;
	const FXColor face = getApp()->getBaseColor();
	setDecorations(DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE | DECOR_MINIMIZE);
	FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,0);

	headSwitcher = new FXSwitcher(main, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,W,58 + 2 + BODY, 0,0,0,0);
	// 0: Willkommen
	{
		FXPacker* p = new FXPacker(headSwitcher, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,0);
		p->setBackColor(WHITE);
		new FXLabel(p, "", new FXPNGIcon(getApp(), resico_srv03_side, 0, IMAGE_OPAQUE), LAYOUT_FIX_X | LAYOUT_FIX_Y, 0,0,0,0, 0,0,0,0);
		text(p, "Willkommen", 174, 14, WHITE, font(getApp(), 120, false));
		text(p, "Mit diesem Assistenten werden die Active Directory-Dienste\nauf diesem Server installiert und der Server zu einem\nDomänencontroller heraufgestuft.", 174, 66, WHITE);
		text(p, "Grundlage ist Samba; DNS übernimmt BIND, die Zeit ntpsec.\nFehlende Pakete werden auf Nachfrage installiert.", 174, 216, WHITE);
		text(p, "Klicken Sie auf \"Weiter\", um den Vorgang fortzusetzen.", 174, 276, WHITE);
	}
	// 1: Kopfleiste und wechselnder Inhalt
	FXVerticalFrame* std = new FXVerticalFrame(headSwitcher, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,0);
	header = new Header(std, new FXPNGIcon(getApp(), resico_srv03_ad, 0, IMAGE_OPAQUE), W, 58, 23, 45);
	new FXHorizontalSeparator(std, SEPARATOR_GROOVE | LAYOUT_FILL_X);
	switcher = new FXSwitcher(std, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);

	FXPacker* pg[PAGE_COUNT];
	for (auto& p : pg) p = new FXPacker(switcher, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,0);
	auto field = [&](FXComposite* p, int x, int y, int w, FXSelector sel = 0, FXuint o = 0) {
		return new FXTextField(p, 10, sel ? this : NULL, sel, FRAME_SUNKEN | FRAME_THICK | LAYOUT_EXPLICIT | o, x, y, w, 22, 2,2,1,1);
	};
	auto radio = [&](FXComposite* p, const char* t, int x, int y, bool on, bool enabled) {
		FXRadioButton* b = new FXRadioButton(p, t, this, ID_FIXED, RADIOBUTTON_NORMAL | JUSTIFY_LEFT | LAYOUT_FIX_X | LAYOUT_FIX_Y, x, y, 0, 0, 0,0,0,0);
		b->setCheck(on);
		if (!enabled) b->disable();
		return b;
	};
	FXPacker* p;

	p = pg[PAGE_STATUS];
	statusLabel = text(p, "", 44, 16, face);
	btnMigrate = new FXButton(p, "Windows-2000-Kompatib&ilität aufheben...", NULL, this, ID_MIGRATE, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK | LAYOUT_EXPLICIT, 44,70,250,23, 2,2,1,1);
	btnRemoveAD = new FXButton(p, "&Active Directory entfernen...", NULL, this, ID_REMOVE_AD, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK | LAYOUT_EXPLICIT, 44,101,250,23, 2,2,1,1);
	new FXButton(p, "SYSVOL verwalten...", NULL, this, ID_SYSVOL, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK | LAYOUT_EXPLICIT, 44,132,250,23, 2,2,1,1);
	new FXButton(p, "Ausgefallenen DC austragen...", NULL, this, ID_DEAD, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK | LAYOUT_EXPLICIT, 44,163,250,23, 2,2,1,1);

	p = pg[PAGE03_COMPAT];
	text(p, "Domänencontroller, auf denen Windows Server 2003 ausgeführt wird, implementieren\nSicherheitseinstellungen, die für die sicherere Kommunikation zwischen Clients und\nanderen Servern mit diesen Domänencontrollern erforderlich sind.", 44, 12, face);
	text(p, "Einige ältere Windows-Versionen, einschließlich Windows 95 und Windows NT 4.0 SP3\noder früher, entsprechen diesen Anforderungen nicht.", 44, 73, face);
	// Eigener Hinweis: gilt für die hier verwendete Samba-Einrichtung.
	text(p, "Das gilt hier auch für Windows 2000 (SMB1, NTLMv1): Sollen solche Clients der\nDomäne beitreten, stellen Sie in /etc/ice2k/edition vor der Installation \"tools=2k\"\nein und wählen \"Windows-2000-kompatibel\".", 44, 121, face);

	p = pg[PAGE03_DCTYPE];
	text(p, "Soll dieser Server zu einem Domänencontroller für eine neue Domäne oder zu einem\nzusätzlichen Domänencontroller für eine bestehende Domäne werden?", 44, 12, face);
	rbType[0] = radio(p, "D&omänencontroller für eine neue Domäne", 45, 44, true, true);
	text(p, "Wählen Sie diese Option, um eine neue untergeordnete Domäne, eine neue\nDomänenstruktur oder eine neue Domänengesamtstruktur zu erstellen. Dieser Server\nwird der primäre Domänencontroller der neuen Domäne werden.", 62, 64, face);
	rbType[1] = radio(p, "&Zusätzlicher Domänencontroller für eine bestehende Domäne", 45, 118, false, true);
	text(p, "Dieser Server kopiert Active Directory von einem vorhandenen Domänencontroller.\nLokale Linux-Benutzer bleiben bestehen, Freigaben werden nicht übernommen.", 62, 138, face);

	p = pg[PAGE03_DOMAINTYPE];
	text(p, "Folgenden Domänentyp erstellen:", 44, 12, face);
	radio(p, "Domäne in einer &neuen Gesamtstruktur", 45, 33, true, true);
	text(p, "Wählen Sie diese Option, wenn dies die erste Domäne in der Organisation ist, oder\nwenn die neue Domänenstruktur vollkommen unabhängig sein soll.", 62, 52, face);
	radio(p, "&Untergeordnete Domäne in einer bestehenden Domänenstruktur", 45, 90, false, false);
	radio(p, "Domänenstruktur in einer &bestehenden Gesamtstruktur", 45, 117, false, false);
	text(p, "Die beiden unteren Optionen unterstützt Samba nicht (nur eine Domäne je\nGesamtstruktur).", 62, 143, face);

	p = pg[PAGE03_DNSNAME];
	text(p, "Geben Sie den vollständigen DNS-Namen der neuen Domäne ein\n (z. B. hauptsitz.beispiel.microsoft.com).", 44, 12, face);
	text(p, "&Vollständiger DNS-Name für die neue Domäne:", 44, 49, face);
	dnsNameField = field(p, 44, 64, 413, ID_DNSNAME_CHANGED);

	p = pg[PAGE03_NETBIOS];
	text(p, "Dieser Name wird von Benutzern von früheren Windows-Versionen verwendet, um die\nneue Domäne zu identifizieren. Klicken Sie auf \"Weiter\", um den angezeigten Namen\nzu übernehmen, oder geben Sie einen neuen Namen ein.", 44, 12, face);
	text(p, "&NetBIOS-Domänenname:", 44, 65, face);
	netbiosField = field(p, 200, 59, 257, ID_NETBIOS_CHANGED);

	// Samba legt die Ordner selbst fest -- anzeigen, aber nicht ändern lassen.
	p = pg[PAGE03_FOLDERS];
	text(p, "Samba speichert die Active Directory-Datenbank an festen Orten auf diesem Server.", 44, 13, face);
	text(p, "Wo wird die Datenbank von Active Directory gespeichert?", 44, 51, face);
	text(p, "Datenbankordner:", 44, 75, face);
	pathFields[0] = field(p, 44, 90, 329);
	text(p, "Wo wird die Protokolldatei von Active Directory gespeichert?", 44, 130, face);
	text(p, "Protokollordner:", 44, 155, face);
	pathFields[1] = field(p, 44, 170, 329);
	pathFields[0]->setText("/var/lib/samba/private");
	pathFields[1]->setText("/var/log/samba");

	p = pg[PAGE03_SYSVOL];
	text(p, "Im Ordner \"SYSVOL\" wird die Kopie des Servers von den öffentlichen Dateien der\nDomäne gespeichert (Gruppenrichtlinien, Anmeldeskripts).", 44, 12, face);
	text(p, "Der Ordner \"SYSVOL\" muss sich auf einem Dateisystem mit erweiterten Attributen\nund ACLs befinden (ext4, XFS, Btrfs).", 44, 49, face);
	text(p, "Pfad:", 44, 111, face);
	pathFields[2] = field(p, 44, 126, 329);
	pathFields[2]->setText("/var/lib/samba/sysvol");
	for (auto f : pathFields) { f->setEditable(FALSE); f->setBackColor(face); }

	p = pg[PAGE03_DNSDIAG];
	{
		FXPacker* f = new FXPacker(p, FRAME_SUNKEN | LAYOUT_EXPLICIT, 44, 11, 413, 150, 0,0,0,0);
		diagText = new FXText(f, NULL, 0, TEXT_READONLY | TEXT_WORDWRAP | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		diagText->setBackColor(face);
	}
	rbDiag[0] = radio(p, "Der &Fehler wurde behoben; DNS-Diagnosetest erneut ausführen", 45, 168, false, true);
	rbDiag[1] = radio(p, "Den &DNS-Server auf diesem Computer installieren und konfigurieren und diesen\nDNS-Server als den bevorzugten DNS-Server auf diesem Computer verwenden", 45, 190, true, true);
	rbDiag[2] = radio(p, "Den F&ehler später durch manuelle DNS-Konfiguration beheben (Erweitert)", 45, 224, false, false);

	p = pg[PAGE03_PERMISSIONS];
	text(p, "Einige Serverprogramme, wie z. B. Windows NT-RAS, lesen Informationen, die auf\nDomänencontrollern gespeichert sind.", 44, 12, face);
	radio(p, "&Mit Prä-Windows 2000-Serverbetriebssystemen kompatible Berechtigungen", 45, 49, false, false);
	text(p, "Anonyme Benutzer könnten Informationen auf dieser Domäne lesen. Diese Option\nwird hier nicht angeboten.", 62, 69, face);
	radio(p, "N&ur mit Windows 2000- oder Windows Server 2003-Betriebssystemen kompatible\nBerechtigungen", 45, 106, true, true);
	text(p, "Nur authentifizierte Benutzer können Informationen auf dieser Domäne lesen.", 62, 138, face);

	p = pg[PAGE03_PASSWORD];
	text(p, "Geben Sie das Kennwort ein, das dem Administratorkonto der neuen Domäne zugewiesen\nwird. Es muss mindestens 7 Zeichen lang sein und drei von vier Zeichenarten enthalten\n(Klein-, Großbuchstaben, Ziffern, Sonderzeichen).", 44, 12, face);
	text(p, "&Kennwort:", 44, 84, face);
	adminPwField = field(p, 195, 79, 222, 0, TEXTFIELD_PASSWD);
	text(p, "Kennwort &bestätigen:", 44, 114, face);
	adminPwConfirmField = field(p, 195, 109, 222, 0, TEXTFIELD_PASSWD);
	text(p, "Einen Modus \"Verzeichnisdienste wiederherstellen\" mit eigenem Kennwort gibt es bei\nSamba nicht; zum Sichern dient \"samba-tool domain backup\".", 44, 153, face);

	p = pg[PAGE_SUMMARY];
	text(p, "Folgendes wurde gewählt:", 44, 12, face);
	{
		FXPacker* f = new FXPacker(p, FRAME_SUNKEN | LAYOUT_EXPLICIT, 44, 27, 413, 182, 0,0,0,0);
		summaryText = new FXText(f, NULL, 0, TEXT_READONLY | TEXT_WORDWRAP | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		summaryText->setBackColor(face);
	}
	text(p, "Klicken Sie auf \"Zurück\", um eine Option zu ändern, oder auf \"Weiter\", um den\nVorgang zu starten.", 44, 213, face);

	p = pg[PAGE_RUNNING];
	{
		FXPacker* f = new FXPacker(p, FRAME_SUNKEN | FRAME_THICK | LAYOUT_EXPLICIT, 12, 12, W - 24, BODY - 24, 0,0,0,0);
		logText = new FXText(f, NULL, 0, TEXT_READONLY | TEXT_WORDWRAP | LAYOUT_FILL_X | LAYOUT_FILL_Y);
	}
	finishLabel = text(pg[PAGE_FINISH], "", 44, 16, face);

	// Unsichtbar: ab 2003 gibt es nur die Integration über BIND9-DLZ.
	rbWin2k = new FXRadioButton(pg[PAGE_DNSCHOICE], "");
	rbModern = new FXRadioButton(pg[PAGE_DNSCHOICE], "");
	rbModern->setCheck(TRUE);

	new FXHorizontalSeparator(main, SEPARATOR_GROOVE | LAYOUT_FILL_X);
	FXPacker* foot = new FXPacker(main, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,W,47, 0,0,0,0);
	auto btn = [&](const char* t, FXSelector sel, int x, FXuint o = 0) {
		return new FXButton(foot, t, NULL, this, sel, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK | LAYOUT_EXPLICIT | o, x, 12, 75, 23, 2,2,1,1);
	};
	btnBack = btn("< &Zurück", ID_BACK, 254);
	btnNext = btn("&Weiter >", ID_NEXT, 329, BUTTON_DEFAULT | BUTTON_INITIAL);
	btnCancel = btn("Abbrechen", ID_CANCEL, 414);
	btnFinish = btn("&Schließen", ID_FINISH, 414);
	setWidth(getDefaultWidth());
	setHeight(getDefaultHeight());
}

// Nur die drei Diagnose-Optionen sind umschaltbar; auf den anderen Seiten
// ist genau eine Option möglich und bleibt gewählt.
long DcPromoWizard::onFixedChoice(FXObject* sender, FXSelector, void*) {
	bool diag = false;
	for (auto r : rbDiag) if (r == sender) diag = true;
	if (sender == rbType[0] || sender == rbType[1]) { for (auto r : rbType) r->setCheck(r == sender); return 1; }
	if (diag) for (auto r : rbDiag) r->setCheck(r == sender);
	else ((FXRadioButton*)sender)->setCheck(TRUE);
	return 1;
}

// Wohin zeigt /etc/resolv.conf, und kennt dieser Server die Domäne schon?
void DcPromoWizard::runDiagnosis() {
	diagRuns++;
	std::string servers;
	std::istringstream in(readFile("/etc/resolv.conf"));
	std::string w;
	bool self = false;
	while (in >> w) if (w == "nameserver" && in >> w) {
		servers += (servers.empty() ? "" : ", ") + w;
		if (w.compare(0, 4, "127.") == 0 || w == "::1") self = true;
	}
	const FXString dom = dnsNameField->getText();
	FXString t = "Die Registrierungsdiagnose wurde " + FXString(std::to_string(diagRuns).c_str()) + " Mal ausgeführt.\n\n";
	t += servers.empty() ? FXString("In /etc/resolv.conf ist kein DNS-Server eingetragen.") : FXString("Eingetragener DNS-Server: ") + servers.c_str();
	t += self ? " (dieser Computer).\n\n" : "\n\n";
	t += "Für \"" + dom + "\" ist auf diesem Computer noch kein DNS-Server für Active Directory eingerichtet. Domänencontrollerfunktionen, "
	     "wie das Beitreten zu einer Domäne und das Anmelden an einer Domäne, sind erst verfügbar, wenn DNS richtig konfiguriert ist.\n\n"
	     "Der Assistent richtet BIND für die neue Domäne ein und trägt diesen Computer als bevorzugten DNS-Server ein. "
	     "Die bisherigen DNS-Server werden als Weiterleitungen übernommen.";
	diagText->setText(t);
}

void DcPromoWizard::gotoPage(int page) {
	if (V03) {
		FXString t, sub;
		header03(page, t, sub);
		header->set(t, sub);
		headSwitcher->setCurrent(page == PAGE_WELCOME ? 0 : 1);
	}
	switcher->setCurrent(page);

	// Standard-Sichtbarkeit: Zurueck/Weiter/Abbrechen an, Schliessen aus.
	btnBack->show(); btnNext->show(); btnCancel->show(); btnFinish->hide();
	btnBack->enable(); btnNext->enable();

	if (page == PAGE_STATUS) {
		FXString txt = "Domäne: " + domainState.realm + "  (NetBIOS: " + domainState.workgroup + ")\n"
			+ FXString("DNS-Modus: ") + (domainState.win2kCompatible ? FXString("Windows-2000-kompatibel (Sambas eigener DNS-Server)")
			                                                          : FXString("Moderne AD-Integration (BIND9-DLZ)"));
		txt += FXString("\nDC-Typ: ") + (domainState.dcRole==ice2kdc::ReadOnly?"RODC (schreibgeschützt)":domainState.dcRole==ice2kdc::Writable?"Schreibbar":"Unbekannt (Änderungen gesperrt)");
		statusLabel->setText(txt);
		btnMigrate->show();
		if (!domainState.win2kCompatible || domainState.dcRole!=ice2kdc::Writable) btnMigrate->disable(); else btnMigrate->enable();
		btnRemoveAD->show();
		if (domainState.dcRole==ice2kdc::Writable) btnRemoveAD->enable(); else btnRemoveAD->disable();
		btnBack->hide(); btnNext->hide(); btnCancel->hide();
		btnFinish->show();
		if (g_haveRoot && !ipChecked && domainState.dcRole==ice2kdc::Writable) { ipChecked = true; getApp()->addTimeout(this, ID_CHECKIP, 300); }
	} else if (page == PAGE_WELCOME) {
		btnBack->disable();
	} else if (page == PAGE03_DNSNAME) {
		if (dnsNameField->getText().empty()) btnNext->disable();
		dnsNameField->setFocus();
	} else if (page == PAGE03_NETBIOS) {
		netbiosField->setFocus();
		netbiosField->selectAll();
	} else if (page == PAGE03_PASSWORD) {
		adminPwField->setFocus();
	} else if (page == PAGE_RUNNING) {
		btnBack->disable();
		btnCancel->hide();
		btnNext->disable(); // wird von onPollTimer wieder aktiviert, sobald der Hintergrund-Thread fertig ist
	} else if (page == PAGE_FINISH) {
		if (!g_workerResult) {
			finishLabel->setText("Vorgang fehlgeschlagen oder nur teilweise abgeschlossen.\n"
				"Details und Hinweise stehen im Protokoll auf der vorigen Seite.");
		} else if (wasDead) {
			finishLabel->setText(demotionCheck ?
				"Vorprüfung abgeschlossen. Es wurde nichts geändert.\n\n"
				"Das Protokoll nennt die Rollen des ausgefallenen Servers und den\n"
				"letzten Abgleich. Zum Austragen den Assistenten erneut öffnen." :
				"Der ausgefallene Domänencontroller ist ausgetragen.\n\n"
				"Schalten Sie ihn nicht wieder ein: Er hielte sich weiter für einen\n"
				"Domänencontroller. Setzen Sie ihn neu auf, bevor er wieder beitritt.\n\n"
				"Tragen Sie ihn bei den Clients und im DHCP als DNS-Server aus.\n"
				"Hinweise zu SYSVOL stehen im Protokoll auf der vorigen Seite.");
		} else if (wasDemotion) {
			finishLabel->setText(demotionCheck ?
				"Die Herabstufung ist möglich. Es wurde nichts geändert.\n\n"
				"Zum Herabstufen starten Sie den Assistenten erneut." :
				"Active Directory wurde von diesem Server entfernt. Die Domäne besteht weiter.\n\n"
				"Samba und DNS sind auf diesem Server abgeschaltet. Die alten Daten liegen unter\n"
				"/var/lib/samba/ice2k-demotion und dürfen nicht wieder in Betrieb gehen.");
		} else if (wasJoin) {
			finishLabel->setText("Dieser Server ist jetzt Domänencontroller.\n\n"
				"Richten Sie als Nächstes die SYSVOL-Replikation ein. Starten Sie dazu den Assistenten\n"
				"erneut, und wählen Sie \"SYSVOL verwalten...\". Bis dahin fehlen hier Gruppenrichtlinien\n"
				"und Anmeldeskripts.");
		} else if (wasRemoval) {
			finishLabel->setText(
				"Active Directory wurde entfernt.\n\n"
				"Der Server ist wieder ein eigenständiger Server -- die lokale\n"
				"Benutzerverwaltung (Computerverwaltung) funktioniert wieder wie zuvor.\n"
				"samba-ad-dc wurde beendet und ausgeschaltet; bind9 sowie die Dateifreigabe-\n"
				"Dienste smbd, nmbd und winbind laufen wieder. Ein Neustart ist nicht nötig.\n\n"
				"Klicken Sie auf \"Schließen\", um den Assistenten zu beenden.");
		} else if (g_servicesRunning && g_servicesEnabled) {
			finishLabel->setText(
				"Active Directory wurde konfiguriert.\n\n"
				"Die Dienste bind9 und samba-ad-dc wurden neu gestartet und laufen.\n"
				"Sie starten auch nach einem Neustart des Systems automatisch --\n"
				"ein Neustart ist nicht nötig.\n\n"
				"Bereits geöffnete Verwaltungsprogramme (z.B. \"Active Directory-Benutzer\n"
				"und -Computer\") sollten Sie neu öffnen, damit sie die neue Domäne sehen.\n\n"
				"Klicken Sie auf \"Schließen\", um den Assistenten zu beenden.");
		} else {
			finishLabel->setText(
				"Active Directory wurde konfiguriert, aber nicht alle Dienste sind bereit.\n\n"
				+ FXString(g_servicesRunning ? "" : "bind9 oder samba-ad-dc läuft nicht.\n")
				+ FXString(g_servicesEnabled ? "" : "bind9 oder samba-ad-dc ist nicht für den Systemstart aktiviert.\n")
				+ "\nDetails stehen im Protokoll auf der vorigen Seite; prüfen Sie außerdem\n"
				  "    systemctl status bind9 samba-ad-dc\n\n"
				  "Klicken Sie auf \"Schließen\", um den Assistenten zu beenden.");
		}
		btnBack->hide(); btnNext->hide(); btnCancel->hide();
		btnFinish->show();
	}

	// Nach jedem Seitenwechsel Layout und Darstellung explizit erneuern --
	// ohne das kam es vor, dass eine neu eingeblendete Schaltflaeche (z.B.
	// "Schliessen" auf der Fertigstellen-Seite) unsichtbar blieb, obwohl
	// sie laut FOX-Objektmodell bereits sichtbar war.
	recalc();
	layout();
	getApp()->forceRefresh();
	getApp()->repaint();
	getApp()->flush(true);
}

long DcPromoWizard::onDnsNameChanged(FXObject*, FXSelector, void*) {
	if (V03) { if (dnsNameField->getText().empty()) btnNext->disable(); else btnNext->enable(); }
	if (!netbiosAutoFilled) return 1;
	FXString dns = dnsNameField->getText();
	int dot = dns.find('.');
	FXString first = (dot >= 0) ? dns.left(dot) : dns;
	first.upper();
	netbiosField->setText(first);
	return 1;
}

long DcPromoWizard::onNetbiosChanged(FXObject*, FXSelector, void*) {
	netbiosAutoFilled = false; // Benutzer hat selbst eingegriffen -- nicht mehr automatisch ueberschreiben
	return 1;
}

long DcPromoWizard::onDnsChoice(FXObject* sender, FXSelector, void*) {
	bool win2k = (sender == rbWin2k);
	rbWin2k->setCheck(win2k);
	rbModern->setCheck(!win2k);
	return 1;
}

long DcPromoWizard::onBack(FXObject*, FXSelector, void*) {
	int cur = switcher->getCurrent();
	if (V03) {
		for (size_t i = 1; i < sizeof(ORDER03) / sizeof(ORDER03[0]); i++)
			if (ORDER03[i] == cur) { gotoPage(ORDER03[i - 1]); break; }
		return 1;
	}
	if (cur > PAGE_WELCOME) gotoPage(cur - 1);
	return 1;
}

bool DcPromoWizard::checkHostName() {
	// Ein Domaenencontroller braucht einen Computernamen, der als
	// NetBIOS-Name taugt (hoechstens 15 Zeichen). Laenger kuerzt Samba
	// ihn stillschweigend -- aus "debian13-win2k-lightdm" wird
	// "DEBIAN13-WIN2K-", und unter genau diesem Namen (samt ungueltigem
	// Bindestrich am Ende) traegt sich der DC dann im DNS und in AD ein.
	// Einmal provisioniert, laesst sich das nicht mehr sauber aendern.
	char host[256] = "";
	gethostname(host, sizeof(host) - 1);
	std::string h = host;
	size_t dot = h.find('.');
	if (dot != std::string::npos) h = h.substr(0, dot);
	if (h.length() > 15 || h.empty() || h.back() == '-') {
		ice2kui::error(this, MBOX_OK, "Computername ungeeignet",
			"Der Computername \"%s\" ist für einen Domänencontroller zu lang\n"
			"(höchstens 15 Zeichen, NetBIOS). Samba würde ihn auf \"%s\" kürzen\n"
			"und den Domänencontroller unter diesem Namen im DNS eintragen.\n\n"
			"Bitte zuerst den Computernamen ändern, z.B.:\n"
			"    sudo hostnamectl set-hostname dc01\n"
			"und den Namen in /etc/hosts (Zeile 127.0.1.1) anpassen,\n"
			"dann neu starten und den Assistenten erneut ausführen.",
			h.c_str(), h.substr(0, 15).c_str());
		return false;
	}
	return true;
}

bool DcPromoWizard::checkDnsName() {
	if (dnsNameField->getText().trim().empty()) {
		ice2kui::error(this, MBOX_OK, "Angaben fehlen", "Bitte den DNS-Namen der Domäne angeben.");
		return false;
	}
	// Vor dem Provisionieren pruefen, was samba-tool sonst erst nach
	// Paketinstallation ablehnt -- z.B. "guess_names: Realm
	// 'ZWIEBELCHEN' must not be equal to short domain name": Ein
	// einteiliger DNS-Name ergibt als Realm denselben Namen wie die
	// NetBIOS-Domaene.
	std::string dns = dnsNameField->getText().trim().lower().text();
	while (!dns.empty() && dns.back() == '.') dns.pop_back();
	if (dns.find('.') == std::string::npos) {
		ice2kui::error(this, MBOX_OK, "Ungültiger DNS-Name",
			"\"%s\" ist ein einteiliger Name. Active Directory braucht einen\n"
			"vollständigen DNS-Namen aus mindestens zwei Teilen, z.B.\n"
			"    ad.%s.de  oder  %s.lan\n\n"
			"Am besten eignet sich eine Unterdomäne einer Domäne, die Ihnen\n"
			"gehört (z.B. ad.beispiel.de). Vermeiden Sie \".local\" -- das ist\n"
			"für Multicast-DNS (Avahi/Bonjour) reserviert.",
			dns.c_str(), dns.c_str(), dns.c_str());
		return false;
	}
	// Teile: 1-63 Zeichen, nur a-z, 0-9 und "-", nicht am Rand
	size_t start = 0;
	while (start <= dns.size()) {
		size_t end = dns.find('.', start);
		if (end == std::string::npos) end = dns.size();
		std::string label = dns.substr(start, end - start);
		bool ok = !label.empty() && label.size() <= 63 && label.front() != '-' && label.back() != '-';
		for (char c : label) if (!(isalnum((unsigned char)c) || c == '-')) ok = false;
		if (!ok) {
			ice2kui::error(this, MBOX_OK, "Ungültiger DNS-Name",
				"Der DNS-Name \"%s\" ist ungültig.\n\n"
				"Jeder Teil darf nur Buchstaben (a-z), Ziffern und Bindestriche\n"
				"enthalten, höchstens 63 Zeichen lang sein und nicht mit einem\n"
				"Bindestrich beginnen oder enden.", dns.c_str());
			return false;
		}
		start = end + 1;
	}
	// Bereinigt zurückschreiben (Kleinschreibung, ohne Schlusspunkt)
	dnsNameField->setText(dns.c_str());
	return true;
}

bool DcPromoWizard::checkNetbios() {
	std::string dns = dnsNameField->getText().trim().lower().text();
	std::string nb = netbiosField->getText().trim().upper().text();
	if (nb.empty()) {
		ice2kui::error(this, MBOX_OK, "Angaben fehlen", "Bitte den NetBIOS-Namen der Domäne angeben.");
		return false;
	}
	bool nbOk = nb.size() <= 15 && nb.find('.') == std::string::npos;
	for (char c : nb) if (!(isalnum((unsigned char)c) || c == '-' || c == '_')) nbOk = false;
	if (!nbOk) {
		ice2kui::error(this, MBOX_OK, "Ungültiger NetBIOS-Name",
			"Der NetBIOS-Domänenname \"%s\" ist ungültig.\n\n"
			"Er darf höchstens 15 Zeichen lang sein und nur Buchstaben,\n"
			"Ziffern, \"-\" und \"_\" enthalten (keine Punkte).", nb.c_str());
		return false;
	}
	std::string realmUp = dns;
	for (auto& c : realmUp) c = toupper((unsigned char)c);
	if (realmUp == nb) {
		ice2kui::error(this, MBOX_OK, "Ungültiger NetBIOS-Name",
			"Der NetBIOS-Domänenname darf nicht dem gesamten DNS-Namen entsprechen.");
		return false;
	}
	// samba-tool: "Domain ... must not be equal to short host name"
	char host[256] = "";
	gethostname(host, sizeof(host) - 1);
	std::string h = host;
	if (h.find('.') != std::string::npos) h = h.substr(0, h.find('.'));
	for (auto& c : h) c = toupper((unsigned char)c);
	if (h == nb) {
		ice2kui::error(this, MBOX_OK, "Ungültiger NetBIOS-Name",
			"Der NetBIOS-Domänenname \"%s\" ist gleich dem Namen dieses Computers.\n\n"
			"Domäne und Computer brauchen unterschiedliche Namen. Wählen Sie\n"
			"einen anderen Domänennamen oder benennen Sie den Computer um\n"
			"(z.B. sudo hostnamectl set-hostname dc01).", nb.c_str());
		return false;
	}
	netbiosField->setText(nb.c_str());
	return true;
}

bool DcPromoWizard::checkPassword() {
	if (adminPwField->getText().empty()) {
		ice2kui::error(this, MBOX_OK, "Kennwort fehlt", "Bitte ein Administrator-Kennwort angeben.");
		return false;
	}
	if (adminPwField->getText() != adminPwConfirmField->getText()) {
		ice2kui::error(this, MBOX_OK, "Kennwörter stimmen nicht überein", "Die beiden eingegebenen Kennwörter sind unterschiedlich.");
		return false;
	}
	{
		// Samba lehnt zu kurze/zu einfache Administrator-Kennwoerter beim
		// Provisionieren ab ("does not meet the default minimum password
		// length requirement") -- lieber vorher pruefen als das erst nach
		// Paketinstallation+Provisionierungsversuch scheitern zu lassen.
		FXString pw = adminPwField->getText();
		bool hasLower = false, hasUpper = false, hasDigit = false, hasSpecial = false;
		for (FXint i = 0; i < pw.length(); ++i) {
			FXchar c = pw[i];
			if (islower((unsigned char)c)) hasLower = true;
			else if (isupper((unsigned char)c)) hasUpper = true;
			else if (isdigit((unsigned char)c)) hasDigit = true;
			else hasSpecial = true;
		}
		int classes = (hasLower ? 1 : 0) + (hasUpper ? 1 : 0) + (hasDigit ? 1 : 0) + (hasSpecial ? 1 : 0);
		if (pw.length() < 7 || classes < 3) {
			ice2kui::error(this, MBOX_OK, "Kennwort zu einfach",
				"Das Administrator-Kennwort muss mindestens 7 Zeichen lang sein und\n"
				"mindestens 3 der 4 folgenden Kategorien enthalten: Kleinbuchstaben,\n"
				"Großbuchstaben, Ziffern, Sonderzeichen.\n\n"
				"(Das verlangt Samba selbst beim Provisionieren -- ohne diese Prüfung\n"
				"würde der Assistent erst nach der Paketinstallation scheitern.)");
			return false;
		}
	}
	return true;
}

void DcPromoWizard::showSummary() {
	if (V03) {
		summaryText->setText(
			"Dieser Server wird als primärer Domänencontroller in einer neuen Gesamtstruktur von Domänenstrukturen konfiguriert.\n\n"
			"Der neue Domänenname ist \"" + dnsNameField->getText() + "\". Dies ist auch der Name der neuen Gesamtstruktur.\n\n"
			"Der NetBIOS-Name der Domäne ist \"" + netbiosField->getText() + "\".\n\n"
			"Datenbankordner: " + pathFields[0]->getText() + "\n"
			"Protokolldateiordner: " + pathFields[1]->getText() + "\n"
			"Ordner \"SYSVOL\": " + pathFields[2]->getText() + "\n\n"
			"Der DNS-Dienst wird auf diesem Computer installiert und konfiguriert. Dieser Computer wird diesen DNS-Server als bevorzugten DNS-Server verwenden.\n\n"
			"Funktionsebene der Domäne und der Gesamtstruktur: Windows Server 2003");
		return;
	}
	FXString mode = rbWin2k->getCheck() ? FXString("Windows-2000-kompatibel (Funktionsebene 2000, Sambas eigener DNS-Server)")
	                                     : FXString("Moderne AD-Integration (Funktionsebene 2003, BIND9-DLZ)");
	FXString summary =
		"Folgendes wurde gewählt:\n\n"
		"Dieser Server wird als erster Domänencontroller in einer neuen\n"
		"Gesamtstruktur von Domänenstrukturen konfiguriert.\n\n"
		"Der neue Domänenname ist \"" + dnsNameField->getText() + "\".\n"
		"Dies ist auch der Name der neuen Gesamtstruktur.\n\n"
		"Der NetBIOS-Name der Domäne ist \"" + netbiosField->getText() + "\".\n\n"
		"DNS-Integration: " + mode + "\n\n"
		"Klicken Sie auf \"Weiter\", um den Assistenten die Konfiguration\n"
		"jetzt durchführen zu lassen.";
	summaryText->setText(summary);
}

// Ab Server 2003: nach Prüfung der Seite weiter in der Reihenfolge ORDER03.
long DcPromoWizard::onNext03() {
	const int cur = switcher->getCurrent();
	if (cur == PAGE_WELCOME && !checkHostName()) return 1;
	if (cur == PAGE03_DCTYPE && rbType[1]->getCheck()) return onJoin(NULL, 0, NULL);
	if (cur == PAGE03_DNSNAME && !checkDnsName()) return 1;
	if (cur == PAGE03_NETBIOS && !checkNetbios()) return 1;
	if (cur == PAGE03_PASSWORD && !checkPassword()) return 1;
	if (cur == PAGE03_DNSDIAG && rbDiag[0]->getCheck()) {
		runDiagnosis();
		rbDiag[0]->setCheck(FALSE);
		rbDiag[1]->setCheck(TRUE);
		return 1;
	}
	for (size_t i = 0; i + 1 < sizeof(ORDER03) / sizeof(ORDER03[0]); i++) {
		if (ORDER03[i] != cur) continue;
		const int next = ORDER03[i + 1];
		if (next == PAGE03_DNSDIAG) runDiagnosis();
		if (next == PAGE_SUMMARY) showSummary();
		gotoPage(next);
		break;
	}
	return 1;
}

long DcPromoWizard::onNext(FXObject*, FXSelector, void*) {
	int cur = switcher->getCurrent();
	if (V03 && cur != PAGE_SUMMARY && cur != PAGE_RUNNING) return onNext03();

	if (cur == PAGE_WELCOME) {
		if (checkHostName()) gotoPage(PAGE_DOMAINDATA);

	} else if (cur == PAGE_DOMAINDATA) {
		if (checkDnsName() && checkNetbios() && checkPassword()) gotoPage(PAGE_DNSCHOICE);

	} else if (cur == PAGE_DNSCHOICE) {
		showSummary();
		gotoPage(PAGE_SUMMARY);

	} else if (cur == PAGE_SUMMARY) {
		if (!g_haveRoot) {
			ice2kui::error(this, MBOX_OK, "Keine Root-Rechte", "Ohne Root-Rechte kann Active Directory nicht installiert werden.");
			return 1;
		}
		std::vector<FXString> missing = findMissingPackages();
		if (!missing.empty()) {
			FXString list;
			for (auto& p : missing) list += p + "\n";
			if (ice2kui::question(this, MBOX_YES_NO, "Fehlende Pakete",
			        "Für Active Directory werden folgende Pakete benötigt, sind aber\n"
			        "nicht installiert:\n\n%s\n"
			        "Jetzt per apt installieren?", list.text()) != MBOX_CLICKED_YES) {
				return 1; // bleibt auf der Zusammenfassung, nichts wurde veraendert
			}
		}
		migrating = false;
		wasRemoval = false;
		gotoPage(PAGE_RUNNING);

		worker = new ProvisionWorker();
		worker->dnsName = dnsNameField->getText().trim();
		worker->netbios = netbiosField->getText().trim();
		worker->adminPw = adminPwField->getText();
		worker->win2kCompatible = rbWin2k->getCheck();
		worker->missingPkgs = missing;
		worker->isMigration = false;
		g_workerDone = false;
		runStartTime = time(NULL);
		logSet("Wird ausgeführt -- das kann je nach System mehrere Minuten dauern.\n"
		       "Das Fenster bleibt währenddessen bedienbar.\n\nVerstrichene Zeit: 0 s");
		worker->start();
		getApp()->addTimeout(this, ID_POLLTIMER, 300);

	} else if (cur == PAGE_RUNNING) {
		gotoPage(PAGE_FINISH);
	}
	return 1;
}

long DcPromoWizard::onCancelBtn(FXObject*, FXSelector, void*) {
	if (worker) return 1;
	if (g_workerDone) { getApp()->exit(0); return 1; }
	if (ice2kui::question(this, MBOX_YES_NO, "Abbrechen",
	        "Assistent wirklich abbrechen? Bisher wurde noch nichts verändert.") == MBOX_CLICKED_YES) {
		getApp()->exit(0);
	}
	return 1;
}

long DcPromoWizard::onFinish(FXObject*, FXSelector, void*) {
	getApp()->exit(0);
	return 1;
}

long DcPromoWizard::onWindowClose(FXObject*, FXSelector, void*) {
	if (worker) return 1; // do not terminate a join/provision/demotion mid-flight
	return onCancelBtn(nullptr,0,nullptr);
}

long DcPromoWizard::onJoin(FXObject*, FXSelector, void*) {
	if (domainState.isProvisioned || worker) return 1;
	if (!g_haveRoot) { ice2kui::error(this,MBOX_OK,"Zusätzlicher Domänencontroller","Ohne Root-Rechte kann nichts eingerichtet werden."); return 1; }
	if (!checkHostName()) return 1;
	using namespace ice2kui;
	// Seiten und Texte nach dem Assistenten aus Windows Server 2003 und 2008
	const bool has08 = ice2kedition::tools() >= ice2kedition::Srv08;
	Wizard w(this, getTitle(), resico_srv03_mark, resico_srv03_head);
	w.pending = true;
	auto line = [](FXComposite* p, const char* t, const char* v, FXuint o = 0) {
		FXHorizontalFrame* r = row(p);
		label(r, t, 150);
		FXTextField* f = field(r, v, 34);
		if (o) f->setTextStyle(f->getTextStyle() | o);
		return f;
	};
	FXVerticalFrame* p = w.inner("Netzwerkanmeldeinformationen", "Geben Sie einen Netzwerkbenutzernamen und ein Kennwort an.");
	text(p, "Geben Sie den Benutzernamen, das Kennwort und die Benutzerdomäne des\nNetzwerkkontos ein, das Sie für diesen Vorgang verwenden möchten.");
	FXTextField* account = line(p, "&Benutzername:", "Administrator");
	FXTextField* password = line(p, "&Kennwort:", "", TEXTFIELD_PASSWD);
	FXTextField* domain = line(p, "&Domäne:", "");
	text(p, "Das Konto muss Mitglied der Domänen-Admins sein. Geben Sie den DNS-Namen der\nDomäne ein, zum Beispiel firma.example.");
	w.leave([&] {
		if (!ice2kad::validAccount(account->getText().trim().text()) || !ice2kad::validSecret(password->getText().text())) return w.fail("Geben Sie Benutzername und Kennwort eines Domänenadministrators ein.");
		if (domain->getText().trim().find('.') < 0) return w.fail("Geben Sie den vollständigen DNS-Namen der Domäne ein, zum Beispiel firma.example.");
		return true;
	}, password);

	p = w.inner("Zusätzlicher Domänencontroller", "Geben Sie an, von welchem Domänencontroller die Daten kommen.");
	text(p, "Dieser Server kopiert Active Directory von einem vorhandenen Domänencontroller.\nEr muss ihn über DNS finden: Tragen Sie dessen Adresse vorher als DNS-Server ein.");
	FXTextField* source = line(p, "&Quelldomänencontroller:", "");
	FXTextField* site = has08 ? line(p, "&Standort:", "") : nullptr;
	text(p, has08 ? "Lassen Sie den Standort leer, wenn die Domäne nur einen hat." : " ");
	w.entering([&] {
		// Vorschlag: der erste Domänencontroller aus dem SRV-Eintrag
		if (!source->getText().empty()) return;
		std::string out;
		getApp()->beginWaitCursor();
		runAsRootCaptured({ "timeout", "8", "host", "-t", "SRV", FXString("_ldap._tcp.dc._msdcs.") + domain->getText().trim() }, out);
		getApp()->endWaitCursor();
		std::istringstream in(out);
		for (std::string l; std::getline(in, l); ) if (l.find("has SRV record") != std::string::npos) { std::string h = l.substr(l.rfind(' ') + 1); if (!h.empty() && h.back() == '.') h.pop_back(); source->setText(h.c_str()); break; }
	});
	w.leave([&] {
		if (!ice2kjoin::validTarget(domain->getText().trim().lower().text(), source->getText().trim().lower().text(), shortHostName())) return w.fail("Geben Sie den vollständigen Namen eines Domänencontrollers dieser Domäne ein, zum Beispiel dc1.firma.example. Dieser Server muss anders heißen.");
		if (site && !ice2kjoin::validSite(site->getText().trim().text())) return w.fail("Der Standortname ist ungültig.");
		return true;
	}, source);

	FXCheckButton* rodc = nullptr;
	if (has08) {
		p = w.inner("Weitere Optionen für den Domänencontroller", "Wählen Sie weitere Optionen für diesen Domänencontroller.");
		for (const char* t : { "DNS-Server", "Globaler Katalog" }) { FXCheckButton* c = new FXCheckButton(p, t); c->setCheck(TRUE); c->disable(); }
		rodc = new FXCheckButton(p, "&Schreibgeschützter Domänencontroller (RODC)");
		text(p, "Ein RODC eignet sich für Standorte, an denen der Server nicht sicher steht. Er nimmt\nkeine Änderungen an und speichert nur die Kennwörter, die Sie zulassen. Die\nFunktionsebenen müssen mindestens Windows Server 2008 sein.\n\n"
		        "DNS-Server und globaler Katalog gehören bei Samba immer dazu.");
	}

	p = w.inner("Zusammenfassung", "Stellen Sie sicher, dass die gewählten Optionen richtig sind.");
	FXLabel* sum = text(p, " ");
	w.entering([&] {
		sum->setText(FXString("Dieser Server wird als ") + (rodc && rodc->getCheck() ? "schreibgeschützter" : "zusätzlicher") + " Domänencontroller für die Domäne\n\"" + domain->getText().trim().lower() + "\" konfiguriert.\n\n"
			"Quelldomänencontroller: " + source->getText().trim().lower() + (site && !site->getText().trim().empty() ? "\nStandort: " + site->getText().trim() : FXString("")) + "\n\n"
			"Freigaben, die es auf diesem Server schon gibt, werden nicht übernommen.\n"
			"Gruppenrichtlinien und Anmeldeskripts (SYSVOL) richten Sie danach mit\n\"SYSVOL verwalten...\" ein.\n\n"
			"Klicken Sie auf \"Fertig stellen\", um den Vorgang zu starten.");
	});
	hide();
	const bool go = w.execute(PLACEMENT_SCREEN);
	show(PLACEMENT_SCREEN);
	if (!go) return 1;
	FXString dom = domain->getText().trim().lower(), dc = source->getText().trim().lower(), user = account->getText().trim(), pw = password->getText();
	password->setText("");
	const bool readOnly = rodc && rodc->getCheck();
	const FXString adSite = site ? site->getText().trim() : FXString("");
	std::vector<FXString> missing=findMissingPackages();
	if (!missing.empty()) {
		FXString list; for (const auto& pkg:missing) list+=pkg+"\n";
		if (ice2kui::question(this,MBOX_YES_NO,"Fehlende Pakete","Jetzt per apt installieren?\n%s",list.text())!=MBOX_CLICKED_YES) return 1;
	}
	migrating=false; wasRemoval=false; wasJoin=true;
	worker=new ProvisionWorker();
	worker->isJoin=true; worker->joinRodc=readOnly; worker->joinSite=adSite; worker->dnsName=dom; worker->sourceDc=dc; worker->joinAccount=user;
	worker->adminPw=pw; pw.clear(); worker->missingPkgs=missing;
	g_workerDone=false; g_servicesRunning=false; g_servicesEnabled=false;
	gotoPage(PAGE_RUNNING);
	runStartTime=time(NULL);
	logSet("Beitritt und AD-Replikation laufen im Hintergrund.");
	worker->start();
	getApp()->addTimeout(this,ID_POLLTIMER,300);
	return 1;
}

long DcPromoWizard::onMigrate(FXObject*, FXSelector, void*) {
	if (!g_haveRoot) {
		ice2kui::error(this, MBOX_OK, "Keine Root-Rechte", "Ohne Root-Rechte kann die Migration nicht durchgeführt werden.");
		return 1;
	}
	{
		std::vector<std::pair<std::string,std::string>> dcs;
		std::string out;
		if (!listOtherDcs(dcs, out) || !dcs.empty()) {
			ice2kui::error(this, MBOX_OK, "Windows-2000-Kompatibilität aufheben", "%s", dcs.empty()
				? ("Die Domänencontroller konnten nicht gelesen werden:\n\n" + out).c_str()
				: "Die Domäne hat weitere Domänencontroller. Sie arbeiten mit dem bisherigen DNS\n"
				  "weiter und würden nach der Umstellung keine Namen mehr auflösen.\n\n"
				  "Stufen Sie sie zuerst herab, stellen Sie die Domäne um und nehmen Sie sie\ndanach wieder auf.");
			return 1;
		}
	}
	if (ice2kui::question(this, MBOX_YES_NO, "Windows-2000-Kompatibilität aufheben",
	        "Die Domäne \"%s\" wird dauerhaft auf die moderne AD-Integration (BIND9-DLZ,\n"
	        "Funktionsebene 2003) umgestellt. Dieser Schritt lässt sich nicht rückgängig\n"
	        "machen. Fortfahren?", domainState.realm.text()) != MBOX_CLICKED_YES) {
		return 1;
	}
	std::vector<FXString> missing = findMissingPackages();
	if (!missing.empty()) {
		FXString list;
		for (auto& p : missing) list += p + "\n";
		if (ice2kui::question(this, MBOX_YES_NO, "Fehlende Pakete",
		        "Für die Migration werden folgende Pakete benötigt, sind aber\n"
		        "nicht installiert:\n\n%s\n"
		        "Jetzt per apt installieren?", list.text()) != MBOX_CLICKED_YES) {
			return 1;
		}
	}
	migrating = true;
	wasRemoval = false;
	gotoPage(PAGE_RUNNING);

	worker = new ProvisionWorker();
	worker->realm = domainState.realm;
	worker->missingPkgs = missing;
	worker->isMigration = true;
	g_workerDone = false;
	runStartTime = time(NULL);
	logSet("Wird ausgeführt -- das kann je nach System mehrere Minuten dauern.\n"
	       "Das Fenster bleibt währenddessen bedienbar.\n\nVerstrichene Zeit: 0 s");
	worker->start();
	getApp()->addTimeout(this, ID_POLLTIMER, 300);
	return 1;
}

// Der letzte Domänencontroller: die Domäne wird gelöscht
long DcPromoWizard::removeLast() {
	if (!singleDcRemovalAllowed()) {
		ice2kui::error(this, MBOX_OK, "Active Directory entfernen", "Es ließ sich nicht sicher feststellen, ob es weitere Domänencontroller gibt. Es wurde nichts geändert.");
		return 1;
	}
	migrating = false; // steuert nur den Beschreibungstext auf der Zusammenfassungs-/Protokollseite
	wasRemoval = true;
	gotoPage(PAGE_RUNNING);

	worker = new ProvisionWorker();
	worker->isRemoval = true;
	g_workerDone = false;
	runStartTime = time(NULL);
	logSet("Wird ausgeführt -- das kann je nach System mehrere Minuten dauern.\n"
	       "Das Fenster bleibt währenddessen bedienbar.\n\nVerstrichene Zeit: 0 s");
	worker->start();
	getApp()->addTimeout(this, ID_POLLTIMER, 300);
	return 1;
}

long DcPromoWizard::onDead(FXObject*, FXSelector, void*) {
	const char* T = "Ausgefallenen Domänencontroller austragen";
	if (!domainState.isProvisioned || worker) return 1;
	if (!g_haveRoot) { ice2kui::error(this, MBOX_OK, T, "Ohne Root-Rechte kann nichts geändert werden."); return 1; }
	if (localDcRole() != ice2kdc::Writable) { ice2kui::error(this, MBOX_OK, T, "Das geht nur auf einem schreibbaren Domänencontroller."); return 1; }
	std::vector<std::pair<std::string,std::string>> dcs;
	std::string out;
	getApp()->beginWaitCursor();
	const bool listed = listOtherDcs(dcs, out);
	getApp()->endWaitCursor();
	if (!listed) { ice2kui::error(this, MBOX_OK, T, "Die Domänencontroller konnten nicht gelesen werden:\n\n%s", out.c_str()); return 1; }
	if (dcs.empty()) { ice2kui::information(this, MBOX_OK, T, "Dieser Server ist der einzige Domänencontroller der Domäne."); return 1; }
	FXDialogBox dialog(this, T, DECOR_TITLE|DECOR_BORDER|DECOR_CLOSE, 0,0,600,0);
	FXVerticalFrame* body = new FXVerticalFrame(&dialog, LAYOUT_FILL_X|LAYOUT_FILL_Y, 0,0,0,0, 16,16,16,16, 0,8);
	new FXLabel(body, "Nur für einen Domänencontroller, der nicht mehr zu retten ist. Läuft er noch,\n"
		"stufen Sie ihn stattdessen dort regulär herab.\n\n"
		"Seine Einträge in Verzeichnis und DNS werden entfernt, seine Betriebsmaster-\n"
		"rollen übernimmt dieser Server. Er darf danach nur neu aufgesetzt zurückkehren.", nullptr, JUSTIFY_LEFT);
	FXMatrix* fields = new FXMatrix(body, 2, MATRIX_BY_COLUMNS|LAYOUT_FILL_X);
	new FXLabel(fields, "Ausgefallener DC:", nullptr, JUSTIFY_LEFT);
	FXListBox* which = new FXListBox(fields, nullptr, 0, FRAME_SUNKEN|FRAME_THICK|LAYOUT_FILL_X|LISTBOX_NORMAL);
	for (auto& d : dcs) which->appendItem((d.first + (d.second.empty() ? "" : d.second == "rodc" ? "   (schreibgeschützt)" : "   (hält Betriebsmasterrollen)")).c_str());
	which->setNumVisible(std::min<FXint>(8, dcs.size()));
	new FXLabel(fields, "Name zur Bestätigung (nur Austragen):", nullptr, JUSTIFY_LEFT);
	FXTextField* confirm = new FXTextField(fields, 36, nullptr, 0, FRAME_SUNKEN|FRAME_THICK|LAYOUT_FILL_X);
	FXCheckButton* preview = new FXCheckButton(body, "Nur prüfen – nichts ändern", nullptr, 0, CHECKBUTTON_NORMAL|JUSTIFY_LEFT);
	preview->setCheck(TRUE);
	FXCheckButton* attest = new FXCheckButton(body, "Eine geprüfte Sicherung der Domäne ist vorhanden", nullptr, 0, CHECKBUTTON_NORMAL|JUSTIFY_LEFT);
	FXHorizontalFrame* buttons = new FXHorizontalFrame(body, LAYOUT_FILL_X|PACK_UNIFORM_WIDTH);
	new FXFrame(buttons, LAYOUT_FILL_X);
	new FXButton(buttons, "Weiter", nullptr, &dialog, FXDialogBox::ID_ACCEPT, BUTTON_NORMAL|BUTTON_DEFAULT|FRAME_RAISED|FRAME_THICK, 0,0,0,0, 14,14,3,3);
	new FXButton(buttons, "Abbrechen", nullptr, &dialog, FXDialogBox::ID_CANCEL, BUTTON_NORMAL|FRAME_RAISED|FRAME_THICK, 0,0,0,0, 14,14,3,3);
	if (!dialog.execute(PLACEMENT_OWNER)) return 1;
	const std::string host = dcs[which->getCurrentItem()].first;
	const FXString typed = confirm->getText().trim().lower();
	const bool checkOnly = preview->getCheck();
	if (!checkOnly) {
		if (!attest->getCheck() || host != typed.text()) {
			ice2kui::error(this, MBOX_OK, T, "Geben Sie den vollständigen Namen des ausgefallenen Servers ein (%s)\nund bestätigen Sie die Sicherung.", host.c_str());
			return 1;
		}
		if (ice2kui::question(this, MBOX_YES_NO, T, "%s wird endgültig aus der Domäne ausgetragen.\n"
		        "Änderungen, die nur er kannte, sind verloren. Das lässt sich nicht rückgängig machen.\n\nFortfahren?", host.c_str()) != MBOX_CLICKED_YES) return 1;
	}
	wasDead = true; demotionCheck = checkOnly; wasDemotion = wasRemoval = wasJoin = migrating = false;
	worker = new ProvisionWorker();
	worker->isDead = true; worker->demotionCheck = checkOnly; worker->sourceDc = host.c_str(); worker->confirmHost = typed;
	g_workerDone = false;
	gotoPage(PAGE_RUNNING); runStartTime = time(NULL);
	logSet(checkOnly ? "Prüfe, ob der Server wirklich ausgefallen ist..." : "Trage den ausgefallenen Domänencontroller aus...");
	worker->start(); getApp()->addTimeout(this, ID_POLLTIMER, 300);
	return 1;
}

long DcPromoWizard::onDemote(FXObject*, FXSelector, void*) {
	using namespace ice2kui;
	const char* T = "Active Directory entfernen";
	if (!domainState.isProvisioned || worker) return 1;
	if (!g_haveRoot) { ice2kui::error(this, MBOX_OK, T, "Ohne Root-Rechte kann Active Directory nicht entfernt werden."); return 1; }
	if (localDcRole() != ice2kdc::Writable) {
		ice2kui::error(this, MBOX_OK, T, "Dieser Server ist ein schreibgeschützter Domänencontroller (RODC). Der Assistent kann ihn nicht herabstufen.\n\n"
			"Schalten Sie ihn ab, und tragen Sie ihn auf einem anderen Domänencontroller mit \"Ausgefallenen DC austragen...\" aus."); return 1;
	}
	if (runAsRoot({"test","!","-e",DEMOTE_MARKER}) != 0) {
		ice2kui::error(this, MBOX_OK, T, "Eine frühere Herabstufung wurde nicht abgeschlossen. Einzelheiten stehen in %s.", DEMOTE_MARKER);
		return 1;
	}
	std::vector<std::pair<std::string,std::string>> dcs;
	std::string listing;
	getApp()->beginWaitCursor();
	const bool listed = listOtherDcs(dcs, listing);
	getApp()->endWaitCursor();
	if (!listed) { ice2kui::error(this, MBOX_OK, T, "Die Domänencontroller ließen sich nicht lesen:\n\n%s", listing.c_str()); return 1; }
	// Ein RODC kann die Domäne nicht weiterführen
	std::string readOnly;
	for (size_t i = dcs.size(); i-- > 0; ) if ((dcs[i].second + ",").find("rodc,") != std::string::npos) { readOnly = dcs[i].first; dcs.erase(dcs.begin() + i); }
	if (dcs.empty() && !readOnly.empty()) {
		ice2kui::error(this, MBOX_OK, T, "Außer diesem Server gibt es nur noch schreibgeschützte Domänencontroller (%s). Sie können die Domäne nicht weiterführen.\n\nRichten Sie zuerst einen weiteren schreibbaren Domänencontroller ein. Soll die Domäne enden, tragen Sie vorher die schreibgeschützten aus.", readOnly.c_str());
		return 1;
	}

	const FXString dom = domainState.realm.lower();
	const std::string own = ice2kjoin::lower(shortHostName()) + "." + std::string(dom.text());
	Wizard w(this, getTitle(), resico_srv03_mark, resico_srv03_head);
	w.pending = true;
	w.outer("Willkommen", "Dieser Computer ist bereits ein Domänencontroller. Mit\ndiesem Assistenten entfernen Sie Active Directory von\ndiesem Server.\n\nKlicken Sie auf \"Weiter\", um den Vorgang fortzusetzen.");

	FXVerticalFrame* p = w.inner(T, "Geben Sie an, ob dieser Server der letzte Domänencontroller in der Domäne ist.");
	FXCheckButton* last = new FXCheckButton(p, "&Dieser Server ist der letzte Domänencontroller in der Domäne");
	last->setCheck(dcs.empty());
	last->disable();                 // steht im Verzeichnis, nicht zur Wahl
	if (dcs.empty()) text(p, "Mit dem letzten Domänencontroller hört die Domäne auf zu existieren:\n\n"
		"- Alle Benutzer-, Gruppen- und Computerkonten werden gelöscht.\n- Kein Computer kann sich mehr an der Domäne anmelden.\n- Verschlüsselte Dateien sollten vorher entschlüsselt werden.\n\n"
		"Dieser Server wird danach ein eigenständiger Server mit lokalen Benutzern.");
	else {
		std::string names;
		for (auto& d : dcs) names += "\n   " + d.first;
		text(p, ("Die Domäne bleibt bestehen. Ihre Aufgaben übernehmen:" + names + "\n\nVorher müssen erledigt sein:\n"
			"- Betriebsmasterrollen dieses Servers übertragen (domadmin, dsadmin)\n- Clients und DHCP auf einen anderen DNS-Server umstellen\n- SYSVOL-Replikation auf diesem Server beenden (sysvolmgr)").c_str());
	}
	FXListBox* partner = nullptr;
	FXTextField *account = nullptr, *password = nullptr;
	if (!dcs.empty()) {
		p = w.inner("Netzwerkanmeldeinformationen", "Geben Sie einen Netzwerkbenutzernamen und ein Kennwort an.");
		text(p, "Geben Sie ein Konto mit Domänenadministratorrechten ein.");
		FXHorizontalFrame* r = row(p); label(r, "&Benutzername:", 150); account = field(r, "Administrator", 34);
		r = row(p); label(r, "&Kennwort:", 150); password = field(r, "", 34); password->setTextStyle(password->getTextStyle() | TEXTFIELD_PASSWD);
		r = row(p); label(r, "&Domänencontroller:", 150);
		partner = new FXListBox(r, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_FILL_X);
		for (auto& d : dcs) partner->appendItem(d.first.c_str());
		partner->setNumVisible(std::min<FXint>(8, dcs.size()));
		text(p, "Über diesen Domänencontroller werden die letzten Änderungen übertragen und die\nEinträge dieses Servers entfernt.");
		w.leave([&] { return ice2kad::validAccount(account->getText().trim().text()) && ice2kad::validSecret(password->getText().text()) ? true : w.fail("Geben Sie Benutzername und Kennwort eines Domänenadministrators ein."); }, password);
	}
	p = w.inner("Zusammenfassung", "Stellen Sie sicher, dass die gewählten Optionen richtig sind.");
	text(p, dcs.empty() ? "Active Directory wird von diesem Server entfernt.\nDie Domäne \"" + dom + "\" wird gelöscht." :
		"Active Directory wird von diesem Server entfernt.\nDie Domäne \"" + dom + "\" bleibt bestehen.\n\nSamba und DNS bleiben auf diesem Server danach abgeschaltet.");
	FXCheckButton* preview = dcs.empty() ? nullptr : new FXCheckButton(p, "&Nur prüfen, ob die Herabstufung möglich ist");
	FXCheckButton* attest = new FXCheckButton(p, "&Eine Sicherung der Domäne ist vorhanden und getestet");
	text(p, "Klicken Sie auf \"Fertig stellen\", um den Vorgang zu starten.");
	w.leave([&] {
		if (preview && preview->getCheck()) return true;
		if (!attest->getCheck()) return w.fail("Bestätigen Sie, dass eine Sicherung vorhanden ist.");
		return ice2kui::question(&w, MBOX_YES_NO, T, dcs.empty() ? "Alle Konten der Domäne \"%s\" werden gelöscht. Das lässt sich nicht rückgängig machen.\n\nMöchten Sie die Domäne löschen?"
			: "Dieser Server ist danach kein Domänencontroller der Domäne \"%s\" mehr.\n\nMöchten Sie Active Directory entfernen?", dom.text()) == MBOX_CLICKED_YES;
	});
	hide();
	const bool go = w.execute(PLACEMENT_SCREEN);
	show(PLACEMENT_SCREEN);
	if (!go) return 1;
	if (dcs.empty()) return removeLast();
	const FXString dc = dcs[partner->getCurrentItem()].first.c_str(), user = account->getText().trim();
	FXString pw = password->getText();
	password->setText("");
	const bool checkOnly = preview->getCheck();
	const FXString typed = own.c_str();
	wasDemotion=true; demotionCheck=checkOnly; wasRemoval=false; wasJoin=false; wasDead=false; migrating=false;
	worker=new ProvisionWorker();
	worker->isDemotion=true; worker->demotionCheck=checkOnly; worker->sourceDc=dc;
	worker->joinAccount=user; worker->adminPw=pw; pw.clear(); worker->confirmHost=typed;
	g_workerDone=false;
	gotoPage(PAGE_RUNNING); runStartTime=time(NULL);
	logSet(checkOnly?"Prüfe Replikation, Rollen, DNS und lokale Konfiguration...":"Reguläre Herabstufung läuft im Hintergrund...");
	worker->start(); getApp()->addTimeout(this,ID_POLLTIMER,300);
	return 1;
}

void DcPromoWizard::logSet(const FXString& text) {
	logText->setText(text);
	logText->makePositionVisible(logText->getLength());
	getApp()->repaint();
	getApp()->flush();
}

void DcPromoWizard::logAppend(const FXString& text) {
	logText->appendText(text);
	logText->makePositionVisible(logText->getLength());
	getApp()->repaint();
	getApp()->flush();
}

long DcPromoWizard::onCheckIp(FXObject*, FXSelector, void*) {
	const std::string interfaces = missingAdInterfaces();
	if (interfaces.empty()) return 1;
	const char* T = "DNS-Adresse";
	if (ice2kui::question(this, MBOX_YES_NO, T,
	        "Dieser Server hat virtuelle Netzwerkkarten (etwa virbr0 mit 192.168.122.1).\n"
	        "Samba trägt deren Adressen als Adressen des Domänencontrollers ins DNS ein.\n"
	        "Clients und weitere Domänencontroller erreichen ihn dort nicht.\n\n"
	        "Berichtigen? Verwendet wird dann nur noch: %s\n"
	        "Der Dienst samba-ad-dc wird dabei kurz neu gestartet.", interfaces.c_str()) != MBOX_CLICKED_YES) return 1;
	std::string log;
	getApp()->beginWaitCursor();
	const bool ok = repairAdAddresses(domainState.realm, interfaces, log);
	getApp()->endWaitCursor();
	if (ok) ice2kui::information(this, MBOX_OK, T, "Im DNS stehen jetzt nur noch die erreichbaren Adressen dieses Servers.");
	else ice2kui::error(this, MBOX_OK, T, "Die Berichtigung ist nicht vollständig gelungen:\n\n%s", log.c_str());
	return 1;
}

long DcPromoWizard::onPollTimer(FXObject*, FXSelector, void*) {
	if (!g_workerDone) {
		long elapsed = (long)(time(NULL) - runStartTime);
		logSet(FXString("Wird ausgeführt -- das kann je nach System mehrere Minuten dauern.\n"
		                 "Das Fenster bleibt währenddessen bedienbar.\n\nVerstrichene Zeit: ")
		       + FXString(std::to_string(elapsed).c_str()) + " s");
		getApp()->addTimeout(this, ID_POLLTIMER, 300);
		return 1;
	}

	worker->join();
	delete worker;
	worker = NULL;

	logSet(g_workerLog.c_str());
	if (!g_workerResult) {
		logAppend(("\nFEHLER: " + std::string(g_workerErrorMsg.text()) + "\n").c_str());
		ice2kui::error(this, MBOX_OK, "Fehler", "%s", g_workerErrorMsg.text());
	} else {
		logAppend("\nErfolgreich abgeschlossen.\n");
		domainState = detectDomainState(); // aktualisiert sich nach Migration UND nach Entfernen
	}
	btnNext->enable();
	return 1;
}

void DcPromoWizard::create() {
	FXMainWindow::create();
	show(PLACEMENT_SCREEN);
	gotoPage(initialPage);
}

long DcPromoWizard::onSysvol(FXObject*, FXSelector, void*) {
	if (access("/usr/bin/sysvolmgr", X_OK) != 0 && access("/usr/local/bin/sysvolmgr", X_OK) != 0) {
		ice2kui::error(this, MBOX_OK, "SYSVOL", "Bitte ice2k-sysvol installieren.");
		return 1;
	}
	const char* command = access("/usr/bin/sysvolmgr", X_OK) == 0 ? "/usr/bin/sysvolmgr" : "/usr/local/bin/sysvolmgr";
	pid_t pid = fork();
	if (pid == 0) {
		pid_t child = fork();
		if (child < 0) _exit(1);
		if (child == 0) { setsid(); execl(command, command, (char*)NULL); _exit(127); }
		_exit(0);
	}
	int status = 0;
	if (pid < 0 || waitpid(pid, &status, 0) < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0)
		ice2kui::error(this, MBOX_OK, "SYSVOL", "SYSVOL-Verwaltung konnte nicht gestartet werden.");
	return 1;
}

int main(int argc, char* argv[]) {
	FXApp application("DcPromo", "Ice2KProj");
	app = &application;
	application.init(argc, argv);

	g_haveRoot = (runAsRoot({ FXString("true") }) == 0);

	DcPromoWizard* win = new DcPromoWizard(&application);
	application.create();
	win->show(PLACEMENT_SCREEN);

	if (g_haveRoot && runAsRoot({"test","-e",DEMOTE_MARKER})==0) {
		ice2kui::warning(win,MBOX_OK,"Herabstufungsmarker","Eine Herabstufung wurde begonnen oder abgeschlossen.\nBitte Status unter /var/lib/samba/ice2k-demotion und Handbuch prüfen.\nKeine alte AD-Datenbank starten; erneute Provisionierung ist gesperrt.");
	}
	if (!g_haveRoot) {
		ice2kui::warning(win, MBOX_OK, "Keine Root-Rechte",
			"Es wurden keine Root-Rechte erlangt.\n\n"
			"Der Assistent kann den aktuellen Status anzeigen, aber keine\n"
			"Änderungen vornehmen.");
	}

	return application.run();
}
