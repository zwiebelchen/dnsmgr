// nfscore.h -- NFS-Freigaben ("Dienste für UNIX"), ohne FOX
//
// Grundlage sind /etc/exports und /etc/exports.d/*.exports. Geändert wird nur
// die Zeile der bearbeiteten Freigabe; Kommentare, andere Zeilen und
// Optionen, die dieses Programm nicht kennt, bleiben erhalten.
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace nfs {

extern const char* const EXPORTS;                       // /etc/exports

struct Client {
	std::string host = "*";                             // Name, Adresse, Netz, *.domäne, @netzgruppe
	std::vector<std::string> options;                   // wie in der Datei, z. B. rw, sync

	bool has(const std::string& o) const;
	std::string value(const std::string& key) const;    // "anonuid" -> "65534"; leer = nicht gesetzt
	void set(const std::string& key, const std::string& value);   // leer = entfernen
	void flag(const std::string& on, const std::string& off, bool v, bool standard);

	bool writable() const { return has("rw"); }
	bool rootAccess() const { return has("no_root_squash"); }
	bool allAnonymous() const { return has("all_squash"); }
	std::string security() const;                       // "sys", "krb5", "krb5:krb5i" ...
};

struct Export {
	std::string file, path;
	std::string was;                                    // Ordner in der Datei
	size_t line = 0, count = 0;                         // Zeilen in der Datei; count = 0: neu
	std::vector<Client> clients;
};

struct File { std::string name, text; };

std::vector<Export> parse(const std::string& file, const std::string& text);
std::string format(const Export& e);                    // Zeile für die Datei
// Zeile ersetzen, anhängen (count == 0) oder entfernen
std::string change(const std::string& text, const Export& e, bool remove = false);

// Leer, wenn die Angabe in Ordnung ist
std::string checkPath(const std::string& path);
std::string checkHost(const std::string& host);
std::string checkId(const std::string& id);             // UID/GID, leer erlaubt

struct Mounted { std::string address, name, version, state; };   // verbundene Clients
std::vector<Mounted> parseClients(const std::string& probe);

// Als root ausführen; input für die Standardeingabe, out samt Fehlerausgabe
typedef std::function<int(const std::vector<std::string>&, const std::string& input, std::string& out)> Runner;

bool load(const Runner& run, std::vector<Export>& out, std::string& error);
// Ordner nötigenfalls anlegen, Datei schreiben, exportfs -ra. Lehnt exportfs
// die Datei ab, kommt der vorherige Stand zurück.
bool store(const Runner& run, const Export& e, bool remove, std::string& error, std::string& warning);
std::vector<Mounted> clients(const Runner& run);

} // namespace nfs
