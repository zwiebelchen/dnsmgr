// shadowcore.h -- Schattenkopien freigegebener Ordner (ab Server 2003)
//
// Ohne FOX. Die Arbeit auf dem Server erledigt shadowscript.h; hier stehen
// die Auswertung, der Zeitplan und die Änderung der smb.conf: Samba zeigt die
// Kopien über das Modul shadow_copy2 als "Vorherige Versionen" an.
#pragma once

#include <ctime>
#include <functional>
#include <string>
#include <vector>

namespace shadow {

// Ein Zeitplaneintrag: Wochentage (Bit 0 = Montag) und Uhrzeit
struct Schedule {
	int days = 0x1f;
	int hour = 7, minute = 0;
	std::string calendar() const;                       // "Mon,Tue *-*-* 07:00:00"
	std::string text() const;                           // "Mo-Fr 07:00"
	static bool parse(const std::string& calendar, Schedule& out);
};
std::vector<Schedule> defaultSchedule();                // Mo-Fr 7:00 und 12:00 wie im Original
time_t nextRun(const std::vector<Schedule>& s, time_t now);   // 0 = nie

struct Volume {
	std::string mount, fstype;
	std::string kind;                                   // "btrfs", "thin"; leer = nicht möglich
	std::string why;                                    // Kennung des Grundes
	std::string dir;                                    // Ordner der Schattenkopien
	bool enabled = false;
	unsigned long long size = 0, avail = 0;
	int maxCopies = 64, minFree = 10;
	std::vector<Schedule> schedule;
	std::vector<std::string> copies;                    // "@GMT-...", neueste zuerst
	std::vector<std::string> shares;                    // Freigaben darauf
	bool possible() const { return !kind.empty(); }
	std::string reason() const;                         // Grund in Worten
};
std::vector<Volume> parseProbe(const std::string& out);
time_t copyTime(const std::string& name);               // "@GMT-..." -> Zeit, 0 = ungültig

// ---- Dateiversionen: jede gespeicherte Änderung (versionscript.h) ----
struct Versions {
	bool on = false, active = false;                    // eingeschaltet; Dienst läuft
	int days = 14, copies = 64, gb = 10;                // 0 = keine Grenze
	bool all = false;                                   // erst löschen, wenn alle Grenzen überschritten sind
	int maxMb = 500;                                    // größere Dateien nicht; 0 = alle
	std::string skip = "~$*;~*;*.tmp;.~lock*;Thumbs.db;desktop.ini";
	long long files = 0, count = 0, bytes = 0;          // Belegung
};
Versions parseVersions(const std::string& status);

// ---- smb.conf ----
struct Share { std::string name, path; };
// Freigaben, die Schattenkopien bekommen können. Nicht dabei: [global],
// [homes], Drucker, sysvol/netlogon, DFS-Stämme und Pfade mit Platzhaltern.
std::vector<Share> sharesOf(const std::string& smbConf);

struct Target { std::string share, mount, dir; };
// Trägt shadow_copy2 bei genau diesen Freigaben ein und bei allen anderen
// wieder aus. Fremde Einstellungen von shadow_copy2 bleiben unangetastet.
// defaultVfs: "vfs objects", das ohne eigene Angabe gilt -- eine Freigabe mit
// eigener Zeile verliert es sonst (auf einem DC: dfs_samba4 acl_xattr).
std::string applyShares(const std::string& smbConf, const std::vector<Target>& targets, const std::string& defaultVfs);
bool ownDir(const std::string& snapdir);                // von ice2k angelegter Ordner?

// ---- Aktionen auf dem Server ----
typedef std::vector<std::string> Args;
// Als root ausführen; input für die Standardeingabe
typedef std::function<int(const Args&, const std::string& input, std::string& out, std::string& err)> Runner;

bool load(const Runner& run, std::vector<Volume>& out, std::string& error);
bool enable(const Runner& run, const Volume& v, std::string& error);       // auch zum Ändern
bool disable(const Runner& run, const Volume& v, std::string& error);
bool create(const Runner& run, const Volume& v, std::string& error);
bool remove(const Runner& run, const Volume& v, const std::string& copy, std::string& error);
bool loadVersions(const Runner& run, const Volume& v, Versions& out, std::string& error);
bool updateVersions(const Runner& run, const std::string& mount, std::string& error);   // Dienst einer älteren Fassung ersetzen
bool setVersions(const Runner& run, const Volume& v, const Versions& s, std::string& error);   // s.on = false löscht alle
// Archivierte Dateien und ihre Stände
struct VersionedFile {
	std::string path;                                   // ab dem Volume: "vertrieb/angebot.docx"
	int count = 0;
	time_t last = 0;
	std::string owner;
	bool exists = false;                                // sonst inzwischen gelöscht oder umbenannt
	long long bytes = 0;
	std::vector<std::string> savers;                    // wer gespeichert hat, soweit bekannt
};
struct FileVersion {
	bool snapshot = false;                              // steckt in einer Schattenkopie, einzeln nicht löschbar
	std::string label;                                  // "@GMT-..."
	long long bytes = 0;
	time_t saved = 0;
	std::string owner, saver;
	bool current = false;                               // gleicht der jetzigen Datei
};
std::vector<VersionedFile> parseFiles(const std::string& out);
std::vector<FileVersion> parseFileVersions(const std::string& out);
bool listFiles(const Runner& run, const std::string& mount, const std::string& folder, std::vector<VersionedFile>& out, std::string& error);
bool listVersions(const Runner& run, const std::string& mount, const std::string& file, std::vector<FileVersion>& out, std::string& error);
// openBy: Wer die Datei offen hat; dann ist nichts geschehen, außer mit force
bool restoreVersion(const Runner& run, const std::string& mount, const std::string& label, const std::string& file, bool force, std::string& openBy, std::string& error);
bool deleteVersions(const Runner& run, const std::string& mount, const std::vector<std::pair<std::string, std::string> >& labelAndFile, std::string& error);
// smb.conf an die eingeschalteten Volumes anpassen; except gilt als ausgeschaltet
bool syncShares(const Runner& run, std::string& error, const std::string& except = "");

// Separate Windows remote VSS (FSRVP) via Samba vfs_snapper.
struct VssShare {
	std::string name, path, config, backend, status;
	bool active = false, managed = false, available = false;
};
std::vector<std::pair<std::string,std::string>> parseSnapperConfigs(const std::string& csv);
bool planVss(const std::string& conf, const std::string& share, const std::string& defaultVfs,
             bool enable, std::string& result, std::string& error);
bool loadVss(const Runner& run, std::vector<VssShare>& shares, std::string& error);
bool prepareVss(const Runner& run, const VssShare& share, const std::string& config, std::string& error);
bool setVss(const Runner& run, const VssShare& share, bool enable, std::string& error);

} // namespace shadow
