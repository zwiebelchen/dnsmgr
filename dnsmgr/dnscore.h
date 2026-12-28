// dnscore.h -- Kern des DNS-Managers ohne Oberfläche
//
// Liest und schreibt BIND9 (named.conf.local, named.conf.options,
// Zonendateien) und die Active Directory-Zonen von Samba (samba-tool
// dns). Kennt weder FOX noch i2ksudo: alles, was root braucht, läuft über
// den übergebenen Runner. So lässt sich der Kern mit Dateien in einem
// Testordner prüfen (test_dnscore.cpp) und von mehreren Oberflächen
// benutzen.
#pragma once
#include <functional>
#include <string>
#include <vector>

namespace dns {

// Führt ein Kommando als root aus, liefert Ausgabe und Rückgabewert
// (dieselbe Form wie svcprobe::Runner). 127 = Kommando nicht gefunden.
typedef std::function<int(const std::vector<std::string>&, std::string&)> Runner;

struct Paths {
	std::string confLocal   = "/etc/bind/named.conf.local";
	std::string confOptions = "/etc/bind/named.conf.options";
	std::string confMain    = "/etc/bind/named.conf";
	std::string zoneDir     = "/etc/bind";
	std::string cacheDir    = "/var/cache/bind";   // "directory" in options, für Kopien fremder Zonen
	std::string smbConf     = "/etc/samba/smb.conf";
};

enum class ZoneType { Primary, Secondary, Stub, Forward, Other };

// Bereich, in den eine AD-Zone repliziert wird (seit Server 2003)
enum class Scope { None, Forest, Domain, Legacy, Custom };

struct Zone {
	std::string name;
	std::string file;                    // absoluter Pfad, leer bei AD und Weiterleitung
	ZoneType type = ZoneType::Primary;
	std::vector<std::string> masters;    // Sekundär/Stub: Master; Forward: Weiterleitungen
	bool forwardOnly = false;            // Forward: keine eigene Rekursion versuchen
	bool isReverse = false;
	bool adIntegrated = false;
	Scope scope = Scope::None;           // nur AD-Zonen
	std::string partition;               // AD: Verzeichnispartition, z.B. DomainDnsZones.firma.local

	bool editable() const { return adIntegrated || (type == ZoneType::Primary && !file.empty()); }
};

struct Record {
	std::string name;       // Anzeige, "@" -> "(identisch mit übergeordnetem Ordnerobjekt)"
	std::string rawName;    // relativ zur Zone, "@" = Zone selbst
	std::string type;       // Anzeige: "Host", "Namenserver" ...
	std::string rawType;    // A, NS ...
	std::string data;       // Anzeige
	std::string rawData;    // Datei: Datenteil wie geschrieben; AD: Schreibweise von samba-tool
	bool isFolder = false;  // AD: Unterdomäne
};

struct Soa { long serial = 0, refresh = 0, retry = 0, expire = 0, minimum = 0; std::string mname, rname; };

// Alterung einer AD-Zone (Stunden)
struct Aging { bool on = false; long noRefresh = 168, refresh = 168; };

struct NameServer { std::string name, address; };

struct Forwarders {
	std::vector<std::string> servers;
	bool only = false;      // "Keine Rekursion verwenden"
};

// ---- reine Textfunktionen (ohne Dateizugriff) ------------------------

std::string displayType(const std::string& keyword);

std::vector<Zone> parseZones(const std::string& conf, const Paths& p);
std::string removeZone(const std::string& conf, const std::string& name);
std::string appendZone(const std::string& conf, const Zone& z, const Paths& p);
std::string replaceZone(const std::string& conf, const Zone& z, const Paths& p);

// Anweisungen im options-Block. value ohne Semikolon, leer = entfernen.
std::vector<std::string> optionTokens(const std::string& conf, const std::string& key);
std::string setOption(const std::string& conf, const std::string& key, const std::string& value);

std::vector<Record> parseZoneText(const std::string& text, const std::string& zone);
// Was der Knoten path ("" = Zone selbst) direkt enthält: seine Datensätze und
// die Unterdomänen und Delegierungen als Ordner.
std::vector<Record> level(const std::vector<Record>& all, const std::string& path);
// Zeile, deren Name relativ zu path ist, relativ zur Zone schreiben.
std::string lineInPath(const std::string& line, const std::string& path);
bool parseSoa(const std::string& text, const std::string& zone, Soa& soa);
std::string bumpSerial(const std::string& text);
std::string addLine(const std::string& text, const std::string& zone, const std::string& line);
// Ersetzt genau den Datensatz rec (Name, Typ und Daten); newLine leer = löschen.
bool replaceRecord(std::string& text, const std::string& zone, const Record& rec, const std::string& newLine);

std::vector<Record> parseSambaQuery(const std::string& output, const std::string& path);
std::vector<Zone> parseSambaZones(const std::string& output);
// Zonendatei-Zeile ("name IN TYP daten") in Name, Typ, Daten für samba-tool
bool lineToSamba(const std::string& line, std::string& name, std::string& type, std::string& data, std::string& err);

bool validZoneName(const std::string& s);
bool validLabel(const std::string& s);          // ein Namensteil, auch "_tcp" und "*"
bool validAddress(const std::string& s);        // IPv4 oder IPv6
std::string reverseZoneFor(const std::string& ip, std::string& lastOctet);  // /24, leer bei IPv6

// ---- Server ------------------------------------------------------------

class Server {
public:
	Server(Runner root, const Paths& p = Paths()) : run(root), paths(p) {}

	// Domänencontroller?
	bool isDc();
	const std::string& realm() const { return adRealm; }   // nach isDc(), kleingeschrieben
	bool usesDlz();                                        // BIND bedient die AD-Zonen

	std::vector<Zone> fileZones();                         // samt Sekundär, Stub, Forward
	std::vector<Zone> adZones(std::string& err);
	std::vector<Record> records(const Zone& z, const std::string& path = "");
	bool soa(const Zone& z, Soa& s);

	bool createPrimary(const std::string& name, const std::string& host, std::string& err);
	bool createSecondary(const std::string& name, const std::vector<std::string>& masters, std::string& err);
	bool createStub(const std::string& name, const std::vector<std::string>& masters, std::string& err);
	bool createAd(const std::string& name, Scope scope, std::string& err);
	bool deleteZone(const Zone& z, std::string& err);
	bool setMasters(const Zone& z, const std::vector<std::string>& masters, std::string& err);
	bool retransfer(const Zone& z, std::string& err);
	bool flushCache(std::string& err);

	bool addRecord(const Zone& z, const std::string& path, const std::string& line, std::string& err);
	bool modifyRecord(const Zone& z, const Record& old, const std::string& line, std::string& err);
	bool deleteRecord(const Zone& z, const Record& rec, std::string& err);
	// Unterdomäne oder Delegierung mit allem, was darunter liegt.
	bool deleteDomain(const Zone& z, const std::string& path, std::string& err);
	bool createDelegation(const Zone& z, const std::string& path, const std::string& name,
	                      const std::vector<NameServer>& servers, std::string& err);

	bool reloadZone(const Zone& z, std::string& err);          // Datei neu einlesen
	bool writeDataFiles(const Zone* z, std::string& err);      // dynamische Änderungen in die Datei; NULL = alle

	static bool canAge(const Zone& z) { return z.adIntegrated && z.name.compare(0, 7, "_msdcs.") != 0; }   // Samba lehnt es für _msdcs ab
	bool aging(const Zone& z, Aging& a, std::string& err);
	bool setAging(const Zone& z, const Aging& a, std::string& err);
	// Samba räumt nur auf, wenn "dns zone scavenging" eingeschaltet ist.
	bool scavenging();
	bool setScavenging(bool on, std::string& err);

	Forwarders forwarders();
	bool setForwarders(const Forwarders& f, std::string& err);
	std::vector<Zone> conditionalForwarders();
	// Ersetzt alle bedingten Weiterleitungen auf einmal (wie "OK" im Dialog).
	bool setConditionalForwarders(const std::vector<Zone>& list, std::string& err);

	// Zone des Active Directory, die Sambas DNS-Server selbst beantwortet und
	// die eine Dateizone dieses Namens verdeckt; leer: keine
	std::string shadowedBy(const std::string& name);
	// Gespeichert, aber vom laufenden Dienst nicht übernommen: warum. Die
	// Oberfläche zeigt es an und leert es.
	std::string notice;

	std::string readFile(const std::string& path);
	bool writeFile(const std::string& path, const std::string& content);

private:
	Runner run;
	Paths paths;
	std::string adRealm;
	int oldStore = -1;           // Domäne im Windows-2000-Modus: Zonen unter CN=System; -1 = unbekannt
	void bind(const std::vector<std::string>& args);   // rndc; Fehler landen in notice

	int exec(const std::vector<std::string>& args) { std::string o; return run(args, o); }
	int samba(std::vector<std::string> args, std::string& out);
	// Schreibt beide Konfigurationsdateien, prüft mit named-checkconf und
	// stellt bei einem Fehler den alten Stand wieder her.
	bool commitConf(const std::string& local, const std::string* options, std::string& err);
	std::string exceptList(const std::string& options, const std::string& oldLocal, const std::string& newLocal);
	bool createCopy(ZoneType t, const std::string& name, const std::vector<std::string>& masters, std::string& err);
	bool nameFree(const std::string& name, std::string& err);
};

} // namespace dns
