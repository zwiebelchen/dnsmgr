// btrfsopts.h -- Komprimierung von btrfs: Auswahl für die Dialoge und die
// zugehörigen Mount-Optionen. Ohne FOX, gemeinsam für Datenträgerverwaltung
// und "Daten umziehen".
#pragma once

#include <sstream>
#include <string>

namespace btrfsopts {

struct Choice { const char* option; const char* text; };
// Die erste ist die Vorgabe. compress-force prüft jeden Block, compress gibt
// eine Datei ganz auf, sobald ihr Anfang sich nicht verkleinern lässt.
static const Choice CHOICES[] = {
	{ "compress-force=zstd:3", "zstd, Stufe 3, für alle Dateien (empfohlen)" },
	{ "compress-force=zstd:1", "zstd, Stufe 1, für alle Dateien (schneller)" },
	{ "compress-force=zstd:9", "zstd, Stufe 9, für alle Dateien (kleiner, langsamer)" },
	{ "compress=zstd:3",       "zstd, Stufe 3, btrfs wählt die Dateien aus" },
	{ "",                      "Keine Komprimierung" },
};
static const int COUNT = sizeof CHOICES / sizeof CHOICES[0];

inline bool isCompress(const std::string& o) { return o == "compress" || o == "compress-force" || o.compare(0, 9, "compress=") == 0 || o.compare(0, 15, "compress-force=") == 0; }

// Komprimierung aus "rw,relatime,compress-force=zstd:3,..."; leer: keine
inline std::string current(const std::string& options) {
	std::istringstream in(options);
	std::string found;
	for (std::string o; std::getline(in, o, ',');) {
		while (!o.empty() && (o.back() == '\n' || o.back() == ' ')) o.pop_back();
		if (isCompress(o)) found = o;
	}
	return found == "compress=no" || found == "compress=none" ? "" : found;
}

// Komprimierung in einer Optionsliste der fstab ersetzen
inline std::string replace(const std::string& options, const std::string& compression) {
	std::istringstream in(options);
	std::string out;
	for (std::string o; std::getline(in, o, ',');) if (!o.empty() && !isCompress(o)) out += (out.empty() ? "" : ",") + o;
	if (!compression.empty()) out += (out.empty() ? "" : ",") + compression;
	return out.empty() ? "defaults" : out;
}

} // namespace btrfsopts
