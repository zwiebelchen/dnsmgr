// ftpcore.h -- FTP-Sites des Internetdienste-Managers ohne Oberfläche.
//
// Die Einstellungen stehen in /etc/ice2k/ftp.conf; daraus entsteht
// /etc/proftpd/conf.d/ice2k-ftp.conf. Die proftpd.conf des Administrators
// bleibt unberührt.
#pragma once

#include <ctime>
#include <string>
#include <utility>
#include <vector>

namespace ftp {

typedef std::vector<std::string> Strings;

struct Vdir { std::string alias, path; bool read = true, write = false; };

struct Site {
	int id = 0;                    // Name der Protokoll- und Meldungsdateien
	std::string name;
	bool enabled = true;
	std::string ip = "*";
	int port = 21;
	int maxClients = 0;            // 0 = unbegrenzt
	int timeout = 900;
	bool log = true;
	// Sicherheitskonten
	bool anonymous = true, onlyAnonymous = false;
	// Meldungen (Banner erst ab 2003)
	std::string banner, welcome, goodbye, full;
	// Basisverzeichnis
	std::string root;
	bool read = true, write = false, logAccess = true;
	enum Isolation { NONE, USERS } isolation = NONE;      // ab 2003
	std::vector<Vdir> vdirs;
	// Verzeichnissicherheit
	bool grantByDefault = true;
	Strings ips;
	// Zusätze, die IIS 5 und 6 nicht kannten
	enum Tls { OFF, ALLOW, REQUIRE } tls = OFF;
	int sftpPort = 0;              // 0 = aus
	bool noShell = false;          // auch Konten ohne Anmeldeshell
	int passiveFrom = 0, passiveTo = 0;
	std::string external;          // Adresse hinter NAT
};

struct Config {
	bool replaceMain = false;      // Hauptserver aus proftpd.conf abschalten
	std::vector<Site> sites;
};

Config parse(const std::string& text);
std::string format(const Config& c);
std::string proftpd(const Config& c, bool ipv6);
// Meldungen als Dateien: Name -> Inhalt
std::vector<std::pair<std::string, std::string> > messages(const Config& c);

std::string check(const Site& s);
std::string checkVdir(const Vdir& v);
const Site* clash(const Config& c, const Site& s);      // laufende Site mit demselben Anschluss
struct Session { int pid = 0; std::string user, from; time_t since = 0; bool sftp = false; };
std::vector<Session> sessions(const std::string& json, const Site& s);   // aus "ftpwho -o json"
int nextId(const Config& c);
int mainPort(const std::string& proftpdConf);           // Anschluss des Hauptservers, 0 = aus

// $1 = Ordner mit den Dateien "conf", "proftpd", "msg/*". Rückgabe 1: ProFTPD
// lehnt die Konfiguration ab; der alte Stand gilt dann wieder.
extern const char* const APPLY;

} // namespace ftp
