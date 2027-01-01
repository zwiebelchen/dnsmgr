// diskops.h -- Änderungen an Basisdatenträgern.
//
// Jede Aktion wird als Liste von Befehlen geplant, bevor irgendetwas
// passiert. Die Oberfläche zeigt diese Liste zur Bestätigung an und führt
// sie erst dann aus. Die Prüfungen, was überhaupt erlaubt ist (keine
// eingehängte oder Systempartition löschen usw.), stecken hier und nicht
// in der Oberfläche, damit sie für jede Oberfläche gelten.
#pragma once

#include "diskcore.h"
#include <string>
#include <vector>

namespace disk {

// Ein Schritt: Befehl samt Argumenten (ohne Shell) oder eine eingebaute
// Aktion für die fstab.
struct Step {
	std::vector<std::string> argv;   // leer bei fstab-Schritten
	std::string description;         // was der Schritt tut, für die Anzeige
	// fstab: Eintrag für device (UUID wird zur Laufzeit ermittelt) setzen
	// bzw. entfernen.
	enum Kind { COMMAND, FSTAB_SET, FSTAB_REMOVE, FSTAB_COMPRESS, WAIT_DEVICE } kind = COMMAND;
	std::string device, mountpoint, fstype;
	std::string disk;                // WAIT_DEVICE: Platte, auf der partx nachschaut
	std::string options;             // fstab: zusätzliche Mount-Optionen (bei FSTAB_COMPRESS: Komprimierung)
	std::string display;             // lesbare Form für die Vorschau (statt "sh -c ...")
};

struct Plan {
	std::vector<Step> steps;
	std::string error;               // gesetzt, wenn die Aktion nicht erlaubt ist
	std::string warning;             // Warntext des Originals
	bool ok() const { return error.empty(); }
	std::string preview() const;     // Befehle als Text für die Bestätigung
};

// Dateisysteme, die sich anlegen lassen -- dieselbe Auswahl wie bei
// gparted. Ist das Werkzeug (mkfs.*) nicht installiert, plant das
// Formatieren vorher die Installation des Pakets ein.
struct FsType {
	const char* id;       // ext4, fat32, linux-swap ...
	const char* name;     // Anzeige
	const char* tool;     // mkfs-Programm
	const char* package;  // Debian-Paket mit dem Programm
};
const std::vector<FsType>& filesystemTypes();
const FsType* filesystemType(const std::string& id);
// Alle Kennungen in Anzeigereihenfolge.
std::vector<std::string> availableFilesystems(Runner run);
// Davon die, deren Werkzeug vorhanden ist.
std::vector<std::string> installedFilesystems(Runner run);
// Kennung der Auswahl zu einem vorhandenen Dateisystem (blkid-Typ).
std::string filesystemIdFor(const std::string& blkidType);

// "Signatur schreiben": leere Platte mit Partitionstabelle versehen.
// "Festplatte leeren" (im Original nur als diskpart clean): alle Partitionen und
// die Partitionstabelle entfernen. Nicht, solange etwas davon benutzt wird.
Plan planCleanDisk(const Disk& d);
Plan planCreateTable(const Disk& d, const std::string& table /* msdos|gpt */);

enum PartType { PART_PRIMARY, PART_EXTENDED, PART_LOGICAL };
struct NewPartition {
	PartType type = PART_PRIMARY;
	uint64_t start = 0, size = 0;    // Bytes; start ist der Anfang der Lücke
	bool format = true;
	std::string fstype = "ext4", label;
	bool quick = true;
	std::string mountpoint;          // leer = keinen Pfad zuweisen
	std::string options;             // zusätzliche Mount-Optionen, z. B. compress-force=zstd:3
};
Plan planCreatePartition(const Disk& d, const Segment& gap, const NewPartition& p);

Plan planDeletePartition(const Disk& d, const Segment& s);
Plan planFormat(const Disk& d, const Segment& s, const std::string& fstype, const std::string& label, bool quick);
Plan planSetMountpoint(const Segment& s, const std::string& newMountpoint, const std::string& options = "");
// Komprimierung eines eingehängten btrfs umstellen, sofort und in der fstab.
// existing: auch vorhandene Dateien neu schreiben (läuft im Hintergrund).
Plan planSetCompression(const Segment& s, const std::string& compression, bool existing);
Plan planSetActive(const Disk& d, const Segment& s);

// ---- Partition erweitern / verkleinern ----
// Grenzen für die Größenänderung einer Partition oder eines logischen
// Laufwerks. Erweitert wird in den direkt folgenden freien Bereich; ein
// logisches Laufwerk am Ende der erweiterten Partition nimmt dabei die
// erweiterte Partition mit. Verschieben (Platz davor) gibt es nicht.
struct ResizeInfo {
	uint64_t current = 0;           // Bytes
	uint64_t maxSize = 0;           // größtmögliche neue Größe
	uint64_t minSize = 0;           // kleinstmögliche neue Größe
	bool canGrow = false, canShrink = false;
	std::string growNote, shrinkNote;   // Grund, wenn nicht möglich
};
// Ohne Runner nur die Lage auf der Platte (für das Kontextmenü); mit
// Runner zusätzlich die Mindestgröße des Dateisystems.
ResizeInfo resizeInfo(const Disk& d, const Segment& s, Runner run);
Plan planResizePartition(const Disk& d, const Segment& s, uint64_t newSize);

// ---- Dynamische Datenträger (LVM) ----

// "In dynamische Festplatte umwandeln": leere Platte wird LVM-PV und kommt
// in eine vorhandene oder neue Volumegruppe.
Plan planConvertToDynamic(const Disk& d, const std::string& vg, bool newVg);
// "In eine Basisfestplatte zurückkonvertieren": nur ohne Datenträger darauf.
Plan planRevertToBasic(const Disk& d, const Snapshot& snap);

struct NewVolume {
	SegmentKind kind = SEG_SIMPLE;           // SEG_SIMPLE ... SEG_RAID5
	std::string vg, name;
	std::vector<std::string> pvs;            // ausgewählte Festplatten
	uint64_t sizePerDisk = 0;                // Bytes je Festplatte, wie im Original
	bool format = true;
	std::string fstype = "ext4", label;
	bool quick = true;
	std::string mountpoint, options;
};
Plan planCreateVolume(const NewVolume& v);
// Nutzbare Größe des neuen Datenträgers (für die Anzeige im Assistenten).
uint64_t volumeCapacity(const NewVolume& v);

// "Datenträger erweitern": nur einfache und übergreifende, wie im Original.
Plan planExtendVolume(const Segment& lv, SegmentKind kind, const std::vector<std::string>& pvs, uint64_t addPerDisk);
Plan planDeleteVolume(const Segment& lv);

// ---- Spiegelungen und Reparatur ----
// PVs, auf denen ein Datenträger liegt.
std::vector<std::string> pvsOfVolume(const Snapshot& snap, const std::string& vg, const std::string& lv);

Plan planAddMirror(const Segment& lv, SegmentKind kind, const std::string& pv);
Plan planRemoveMirror(const Segment& lv, SegmentKind kind, const std::string& pvToRemove);
Plan planSplitMirror(const Segment& lv, SegmentKind kind, const std::string& newName);
Plan planRepairVolume(const Segment& lv, SegmentKind kind, const std::string& replacementPv);
// "Spiegelung erneut synchronisieren" bzw. "Parität erneut erzeugen"
Plan planResync(const Segment& lv, SegmentKind kind);

// ---- Eigenschaften ----
// Bezeichnung des Dateisystems ändern (e2label, fatlabel, xfs_admin ...).
Plan planSetLabel(const Segment& s, const std::string& label);
// "Fehlerüberprüfung": eingehängt nur lesend prüfen, sonst auf Wunsch
// reparieren.
Plan planCheckFilesystem(const Segment& s, bool repair);

// Führt die Schritte nacheinander aus und bricht beim ersten Fehler ab.
// log bekommt Befehle und Ausgaben.
bool execute(const Plan& plan, Runner run, std::string& log);

} // namespace disk
