// diskops.cpp -- siehe diskops.h
#include "diskops.h"
#include "btrfsopts.h"
#include "../remote/remote.h"

#include <algorithm>
#include <cstdio>
#include <sstream>
#include <unistd.h>

namespace disk {

static std::string trim(const std::string& s) {
	size_t a = s.find_first_not_of(" \t\r\n");
	if (a == std::string::npos) return "";
	size_t b = s.find_last_not_of(" \t\r\n");
	return s.substr(a, b - a + 1);
}

std::string Plan::preview() const {
	std::string out;
	for (auto& s : steps) {
		if (s.kind == Step::FSTAB_SET) out += "# /etc/fstab: " + s.mountpoint + " für " + s.device + " eintragen" + (s.options.empty() ? "" : ", Optionen: " + s.options) + "\n";
		else if (s.kind == Step::FSTAB_COMPRESS) out += "# /etc/fstab: " + s.device + (s.options.empty() ? " ohne Komprimierung" : " mit " + s.options) + "\n";
		else if (s.kind == Step::FSTAB_REMOVE) out += "# /etc/fstab: Einträge für " + s.device + " entfernen\n";
		else if (s.kind == Step::WAIT_DEVICE) out += "# warten, bis " + s.device + " vorhanden ist\n";
		else if (!s.display.empty()) out += s.display + "\n";
		else {
			std::string line;
			for (auto& a : s.argv) line += (line.empty() ? "" : " ") + (a.find(' ') != std::string::npos ? "'" + a + "'" : a);
			out += line + "\n";
		}
	}
	return out;
}

// Auswahl wie bei gparted ("Neue Partition erstellen" -> Dateisystem),
// ohne die Exoten, die Debian 13 nicht mehr mitbringt (bcachefs, reiser4).
const std::vector<FsType>& filesystemTypes() {
	static const std::vector<FsType> t = {
		{ "ext4",       "ext4",        "mkfs.ext4",     "e2fsprogs" },
		{ "ext3",       "ext3",        "mkfs.ext3",     "e2fsprogs" },
		{ "ext2",       "ext2",        "mkfs.ext2",     "e2fsprogs" },
		{ "xfs",        "xfs",         "mkfs.xfs",      "xfsprogs" },
		{ "btrfs",      "btrfs",       "mkfs.btrfs",    "btrfs-progs" },
		{ "f2fs",       "f2fs",        "mkfs.f2fs",     "f2fs-tools" },
		{ "jfs",        "jfs",         "mkfs.jfs",      "jfsutils" },
		{ "nilfs2",     "nilfs2",      "mkfs.nilfs2",   "nilfs-tools" },
		{ "reiserfs",   "reiserfs",    "mkfs.reiserfs", "reiserfsprogs" },
		{ "fat32",      "FAT32",       "mkfs.vfat",     "dosfstools" },
		{ "fat16",      "FAT16",       "mkfs.vfat",     "dosfstools" },
		{ "exfat",      "exFAT",       "mkfs.exfat",    "exfatprogs" },
		{ "ntfs",       "NTFS",        "mkfs.ntfs",     "ntfs-3g" },
		{ "hfsplus",    "hfs+",        "mkfs.hfsplus",  "hfsprogs" },
		{ "hfs",        "hfs",         "mkfs.hfs",      "hfsprogs" },
		{ "udf",        "udf",         "mkfs.udf",      "udftools" },
		{ "minix",      "minix",       "mkfs.minix",    "util-linux" },
		{ "linux-swap", "linux-swap",  "mkswap",        "util-linux" },
	};
	return t;
}

const FsType* filesystemType(const std::string& idIn) {
	std::string id = idIn == "vfat" ? "fat32" : idIn == "swap" ? "linux-swap" : idIn;
	for (auto& f : filesystemTypes()) if (id == f.id) return &f;
	return nullptr;
}

std::string filesystemIdFor(const std::string& t) {
	if (t == "vfat") return "fat32";
	if (t == "swap") return "linux-swap";
	return filesystemType(t) ? t : "";
}

std::vector<std::string> availableFilesystems(Runner) {
	std::vector<std::string> out;
	for (auto& f : filesystemTypes()) out.push_back(f.id);
	return out;
}

std::vector<std::string> installedFilesystems(Runner run) {
	std::string script;
	for (auto& f : filesystemTypes()) script += std::string("command -v ") + f.tool + " >/dev/null && echo " + f.id + "; ";
	std::string o;
	run({ "sh", "-c", script }, o);
	std::vector<std::string> out;
	std::istringstream in(o);
	std::string line;
	while (std::getline(in, line)) if (!trim(line).empty()) out.push_back(trim(line));
	return out;
}

static bool isSwap(const std::string& fs) { return fs == "linux-swap" || fs == "swap"; }

// Fehlt das mkfs-Programm, wird das Paket vorher installiert -- als
// eigener Schritt, damit es in der Befehlsvorschau sichtbar ist.
static void addInstallStep(Plan& p, const std::string& fs) {
	const FsType* t = filesystemType(fs);
	if (!t || std::string(t->package) == "util-linux" || std::string(t->package) == "e2fsprogs") return;
	Step st = { { "sh", "-c", std::string("command -v ") + t->tool +
	              " >/dev/null || DEBIAN_FRONTEND=noninteractive apt-get install -y " + t->package },
	            std::string("Paket ") + t->package + " installieren, falls nötig" };
	st.display = std::string("apt-get install ") + t->package + "   # nur falls " + t->tool + " fehlt";
	p.steps.push_back(st);
}

// Mit dem Dateisystem passender mkfs-Aufruf.
static std::vector<std::string> mkfsArgs(const std::string& fsIn, const std::string& label, bool quick, const std::string& dev) {
	std::string fs = fsIn == "vfat" ? "fat32" : fsIn == "swap" ? "linux-swap" : fsIn;
	const FsType* t = filesystemType(fs);
	std::vector<std::string> a = { t ? t->tool : "mkfs." + fs };
	auto lbl = [&](const char* opt, size_t max) { if (!label.empty()) { a.push_back(opt); a.push_back(label.substr(0, max)); } };
	if (fs == "fat32" || fs == "fat16") { a.push_back("-F"); a.push_back(fs == "fat32" ? "32" : "16"); lbl("-n", 11); }
	else if (fs == "ntfs") { if (quick) a.push_back("-Q"); lbl("-L", 128); }
	else if (fs == "xfs") { a.push_back("-f"); lbl("-L", 12); }
	else if (fs == "btrfs") { a.push_back("-f"); lbl("-L", 255); }
	else if (fs == "f2fs") { a.push_back("-f"); lbl("-l", 512); }
	else if (fs == "jfs") { a.push_back("-q"); lbl("-L", 16); }
	else if (fs == "nilfs2") { a.push_back("-f"); lbl("-L", 80); }
	else if (fs == "reiserfs") { a.push_back("-f"); a.push_back("-f"); lbl("-l", 16); }
	else if (fs == "exfat") { lbl("-L", 11); }
	else if (fs == "hfs" || fs == "hfsplus") { lbl("-v", 27); }
	else if (fs == "udf") { if (!label.empty()) a.push_back("--label=" + label.substr(0, 30)); }
	else if (fs == "minix") { a.push_back("-3"); }
	else if (fs == "linux-swap") { lbl("-L", 16); }
	else { a.push_back("-F"); lbl("-L", 16); }   // ext2/3/4
	a.push_back(dev);
	return a;
}

// Dateisystemkennung für "parted mkpart", damit der Partitionstyp passt
// (82 für Swap, 07 für NTFS/exFAT, 0c für FAT32 ...).
static std::string partedFsType(const std::string& fs) {
	if (fs == "exfat") return "ntfs";
	if (fs == "hfsplus") return "hfs+";
	for (const char* k : { "ext4", "ext3", "ext2", "xfs", "btrfs", "jfs", "reiserfs", "nilfs2",
	                       "fat32", "fat16", "ntfs", "hfs", "udf", "linux-swap" })
		if (fs == k) return fs;
	return "";
}

static std::string partitionPath(const std::string& disk, int number) {
	char last = disk.empty() ? 'x' : disk.back();
	return disk + (isdigit((unsigned char)last) ? "p" : "") + std::to_string(number);
}

// Eine Partition, die gerade in Gebrauch ist, darf weder gelöscht noch
// formatiert werden -- im Original die Meldungen 53481/53483.
static std::string refuseInUse(const Segment& s) {
	if (s.mountpoint == "/")
		return "Die Partition, die das System enthält, kann nicht gelöscht oder formatiert werden.";
	if (!s.mountpoint.empty())
		return "Die Partition ist unter " + s.mountpoint + " eingehängt.\n\n"
		       "Hängen Sie sie zuerst aus: \"Laufwerkbuchstaben und -pfad ändern...\" und dort\n"
		       "\"Keinen Laufwerkbuchstaben oder -pfad zuweisen\".";
	if (s.isPv)
		return "Die Partition gehört zu einer LVM-Volumegruppe (dynamische Festplatte)\n"
		       "und lässt sich hier nicht löschen oder formatieren.";
	return "";
}

Plan planCleanDisk(const Disk& d) {
	Plan p;
	if (d.cdrom || d.unreadable) { p.error = "Dieser Datenträger kann nicht geleert werden."; return p; }
	if (d.dynamic) {
		p.error = "Die Festplatte ist eine dynamische Festplatte (LVM).\n\n"
		          "Löschen Sie zuerst ihre Datenträger und konvertieren Sie sie in eine\nBasisfestplatte zurück.";
		return p;
	}
	std::string list;
	for (auto& s : d.segments) {
		if (s.kind == SEG_UNALLOCATED || s.kind == SEG_FREE) continue;
		p.error = refuseInUse(s);
		if (!p.ok()) { p.error = s.device + ": " + p.error; return p; }
		if (s.kind == SEG_EXTENDED || s.device.empty()) continue;
		list += "\n    " + s.device + ", " + formatSize(s.size) + (s.fstype.empty() ? "" : ", " + s.fstype) + (s.label.empty() ? "" : ", \"" + s.label + "\"");
		if (s.device != d.path) p.steps.push_back({ { "wipefs", "-a", s.device }, "Dateisystem auf " + s.device + " entfernen" });
	}
	p.warning = list.empty() ? "Die leere Partitionstabelle auf " + d.path + " (" + formatSize(d.size) + ") wird entfernt."
	                         : "ALLE DATEN auf " + d.path + " (" + formatSize(d.size) + ") gehen verloren:\n" + list + "\n\nDas lässt sich nicht rückgängig machen.";
	p.steps.push_back({ { "wipefs", "-a", d.path }, "Partitionstabelle entfernen" });
	p.steps.push_back({ { "blockdev", "--rereadpt", d.path }, "Festplatte neu einlesen" });
	return p;
}

Plan planCreateTable(const Disk& d, const std::string& table) {
	Plan p;
	if (d.cdrom || d.unreadable) { p.error = "Auf diesen Datenträger kann keine Signatur geschrieben werden."; return p; }
	if (!d.table.empty()) {
		p.error = std::string("Die Festplatte hat bereits eine Signatur (Partitionstabelle ") +
		          (d.table == "msdos" ? "MBR" : d.table == "gpt" ? "GPT" : d.table) + ").";
		return p;
	}
	for (auto& s : d.segments)
		if (s.kind != SEG_UNALLOCATED) {
			p.error = "Der Datenträger enthält bereits Partitionen oder Daten.\n\n"
			          "Eine Signatur lässt sich nur auf eine leere Festplatte schreiben.";
			return p;
		}
	if (d.dynamic) { p.error = "Der Datenträger wird von LVM verwendet (dynamische Festplatte)."; return p; }
	p.steps.push_back({ { "parted", "-s", d.path, "mklabel", table }, "Partitionstabelle anlegen" });
	return p;
}

// Formatieren und Einhängen eines neuen Datenträgers (LV oder Partition).
static void addFormatSteps(Plan& p, const std::string& dev, bool format, const std::string& fstype,
                           const std::string& label, bool quick, const std::string& mountpoint, const std::string& options) {
	if (!format) return;
	addInstallStep(p, fstype);
	p.steps.push_back({ mkfsArgs(fstype, label, quick, dev), "Formatieren" });
	if (isSwap(fstype)) {
		// Auslagerungsbereich: in die fstab und gleich aktivieren; ein
		// Pfad hat hier keine Bedeutung.
		Step fs;
		fs.kind = Step::FSTAB_SET;
		fs.device = dev;
		fs.mountpoint = "none";
		fs.fstype = "swap";
		fs.description = "Als Auslagerungsbereich in /etc/fstab eintragen";
		p.steps.push_back(fs);
		p.steps.push_back({ { "swapon", dev }, "Auslagerungsbereich aktivieren" });
		return;
	}
	if (mountpoint.empty()) return;
	p.steps.push_back({ { "mkdir", "-p", mountpoint }, "Ordner anlegen" });
	Step fs;
	fs.kind = Step::FSTAB_SET;
	fs.device = dev;
	fs.mountpoint = mountpoint;
	fs.fstype = fstype == "fat32" || fstype == "fat16" ? "vfat" : fstype;
	fs.options = options;
	fs.description = "In /etc/fstab eintragen";
	p.steps.push_back(fs);
	p.steps.push_back({ { "mount", mountpoint }, "Einhängen" });
}

Plan planCreatePartition(const Disk& d, const Segment& gap, const NewPartition& np) {
	Plan p;
	if (d.table.empty()) { p.error = "Der Datenträger hat keine Partitionstabelle.\n\nSchreiben Sie zuerst eine Signatur."; return p; }
	if (gap.kind != SEG_UNALLOCATED && gap.kind != SEG_FREE) { p.error = "Hier ist kein freier Bereich."; return p; }
	if (np.size == 0 || np.size > gap.size) { p.error = "Die Größe liegt außerhalb des verfügbaren Bereichs."; return p; }
	if (d.table == "msdos") {
		int primaries = 0;
		bool hasExtended = false;
		for (auto& s : d.segments) {
			if (s.kind == SEG_PRIMARY || s.kind == SEG_EXTENDED) primaries++;
			if (s.kind == SEG_EXTENDED) hasExtended = true;
		}
		if (np.type == PART_LOGICAL && gap.kind != SEG_FREE) { p.error = "Logische Laufwerke entstehen im freien Speicherplatz einer erweiterten Partition."; return p; }
		if (np.type != PART_LOGICAL && gap.kind == SEG_FREE) { p.error = "Im freien Speicherplatz einer erweiterten Partition entstehen nur logische Laufwerke."; return p; }
		if (np.type != PART_LOGICAL && primaries >= 4) { p.error = "Eine MBR-Festplatte kann höchstens vier primäre bzw. erweiterte Partitionen haben."; return p; }
		if (np.type == PART_EXTENDED && hasExtended) { p.error = "Es gibt bereits eine erweiterte Partition auf dieser Festplatte."; return p; }
	} else if (np.type != PART_PRIMARY) {
		p.error = "GPT kennt keine erweiterten Partitionen oder logischen Laufwerke; alle Partitionen sind primär.";
		return p;
	}

	// Anfang auf 1 MiB ausrichten; parted richtet selbst noch einmal aus.
	const uint64_t mib = 1024 * 1024;
	uint64_t start = ((gap.start + mib - 1) / mib) * mib;
	if (start < mib) start = mib;
	if (np.type == PART_LOGICAL) start += mib;    // Platz für den EBR
	uint64_t end = std::min(gap.start + gap.size, start + np.size) - 1;
	if (end <= start) { p.error = "Der Bereich ist zu klein."; return p; }

	const char* kind = np.type == PART_PRIMARY ? "primary" : np.type == PART_EXTENDED ? "extended" : "logical";
	std::vector<std::string> mk = { "parted", "-s", "-a", "optimal", d.path, "unit", "B", "mkpart" };
	if (d.table == "gpt") mk.push_back("ice2k");   // GPT: Name statt Typ
	else mk.push_back(kind);
	if (np.type != PART_EXTENDED && np.format && !partedFsType(np.fstype).empty()) mk.push_back(partedFsType(np.fstype));
	mk.push_back(std::to_string(start) + "B");
	mk.push_back(std::to_string(end) + "B");
	p.steps.push_back({ mk, "Partition anlegen" });
	// Ohne udev entstehen die Geräteknoten erst durch partx.
	p.steps.push_back({ { "partx", "-u", d.path }, "Kernel über die neue Partition informieren" });

	if (np.type == PART_EXTENDED) return p;   // wird nicht formatiert

	// Nummer der neuen Partition: bei logischen die nächste ab 5, sonst die
	// erste freie ab 1.
	int number = 0;
	std::vector<int> used;
	for (auto& s : d.segments) if (s.number > 0) used.push_back(s.number);
	if (np.type == PART_LOGICAL) { number = 5; while (std::find(used.begin(), used.end(), number) != used.end()) number++; }
	else { number = 1; while (std::find(used.begin(), used.end(), number) != used.end()) number++; }
	std::string dev = partitionPath(d.path, number);
	Step wait;
	wait.kind = Step::WAIT_DEVICE;
	wait.device = dev;
	wait.disk = d.path;
	wait.description = "auf " + dev + " warten";
	p.steps.push_back(wait);

	addFormatSteps(p, dev, np.format, np.fstype, np.label, np.quick, np.mountpoint, np.fstype == "btrfs" ? np.options : "");
	return p;
}

Plan planDeletePartition(const Disk& d, const Segment& s) {
	Plan p;
	if (s.kind == SEG_EXTENDED) {
		for (auto& o : d.segments)
			if (o.kind == SEG_LOGICAL) { p.error = "Die erweiterte Partition enthält noch logische Laufwerke.\n\nLöschen Sie diese zuerst."; return p; }
	} else {
		std::string refuse = refuseInUse(s);
		if (!refuse.empty()) { p.error = refuse; return p; }
	}
	if (s.number <= 0) { p.error = "Das ist keine Partition."; return p; }
	std::string name = s.label.empty() ? s.device : s.label + " (" + s.device + ")";
	// Text 40010 aus dmdskres.dll
	p.warning = "Alle Daten auf \"" + name + "\" werden verloren gehen.\n\n"
	            "Sind Sie sicher, dass \"" + name + "\" gelöscht werden soll?";
	if (s.bootFlag)
		// Text 53482
		p.warning = "Dies ist eine aktive Partition auf dieser Festplatte. Alle Daten auf der Partition\n"
		            "werden verloren gehen. Sind Sie sicher, dass die aktive Partition gelöscht werden soll?";
	Step rm;
	rm.kind = Step::FSTAB_REMOVE;
	rm.device = s.device;
	rm.description = "fstab-Einträge entfernen";
	p.steps.push_back(rm);
	p.steps.push_back({ { "parted", "-s", d.path, "rm", std::to_string(s.number) }, "Partition löschen" });
	p.steps.push_back({ { "partx", "-u", d.path }, "Kernel informieren" });
	return p;
}

Plan planFormat(const Disk&, const Segment& s, const std::string& fstype, const std::string& label, bool quick) {
	Plan p;
	std::string refuse = refuseInUse(s);
	if (!refuse.empty()) { p.error = refuse; return p; }
	if (s.device.empty()) { p.error = "Das ist keine Partition."; return p; }
	// Text 40008
	p.warning = "WARNUNG: Alle Daten auf diesem Datenträger werden durch die Formatierung gelöscht.\n"
	            "Klicken Sie auf \"Ja\", um den Datenträger zu formatieren.";
	// Die UUID ändert sich durch mkfs: einen alten fstab-Eintrag vorher
	// entfernen (er verweist sonst ins Leere).
	Step rm;
	rm.kind = Step::FSTAB_REMOVE;
	rm.device = s.device;
	rm.description = "alten fstab-Eintrag entfernen";
	p.steps.push_back(rm);
	addInstallStep(p, fstype);
	p.steps.push_back({ mkfsArgs(fstype, label, quick, s.device), "Formatieren" });
	return p;
}

Plan planSetMountpoint(const Segment& s, const std::string& mp, const std::string& options) {
	Plan p;
	if (s.device.empty() || s.fstype.empty() || s.isPv) { p.error = "Der Datenträger ist nicht formatiert."; return p; }
	if (s.mountpoint == "/") { p.error = "Der Pfad der Systempartition lässt sich nicht ändern."; return p; }
	if (!mp.empty() && mp[0] != '/') { p.error = "Geben Sie einen absoluten Pfad an, z.B. /srv/daten."; return p; }
	if (!s.mountpoint.empty()) p.steps.push_back({ { "umount", s.mountpoint }, "Aushängen" });
	Step rm;
	rm.kind = Step::FSTAB_REMOVE;
	rm.device = s.device;
	rm.description = "alten fstab-Eintrag entfernen";
	p.steps.push_back(rm);
	if (!mp.empty()) {
		p.steps.push_back({ { "mkdir", "-p", mp }, "Ordner anlegen" });
		Step fs;
		fs.kind = Step::FSTAB_SET;
		fs.device = s.device;
		fs.mountpoint = mp;
		fs.fstype = s.fstype;
		if (s.fstype == "btrfs") fs.options = options;
		fs.description = "In /etc/fstab eintragen";
		p.steps.push_back(fs);
		p.steps.push_back({ { "mount", mp }, "Einhängen" });
	}
	return p;
}

Plan planSetCompression(const Segment& s, const std::string& compression, bool existing) {
	Plan p;
	if (s.fstype != "btrfs") { p.error = "Nur btrfs kann Dateien selbst komprimieren."; return p; }
	if (s.mountpoint.empty() || s.mountpoint[0] != '/') { p.error = "Der Datenträger ist nicht eingehängt.\n\nWeisen Sie ihm zuerst mit \"Laufwerkbuchstaben und -pfad ändern...\" einen Ordner zu."; return p; }
	Step fs;
	fs.kind = Step::FSTAB_COMPRESS;
	fs.device = s.device;
	fs.options = compression;
	fs.description = "In /etc/fstab eintragen";
	p.steps.push_back({ { "mount", "-o", "remount," + (compression.empty() ? std::string("compress=no") : compression), s.mountpoint }, "Sofort übernehmen" });
	p.steps.push_back(fs);
	if (existing && !compression.empty()) {
		Step d;
		d.argv = { "sh", "-c", "if [ -d /run/systemd/system ]; then exec systemd-run -q --collect --unit=ice2k-komprimieren --nice=19 --property=IOSchedulingClass=idle btrfs filesystem defragment -r -czstd -- \"$1\"; fi; "
		                       "setsid btrfs filesystem defragment -r -czstd -- \"$1\" </dev/null >/dev/null 2>&1 &", "sh", s.mountpoint };
		d.display = "btrfs filesystem defragment -r -czstd " + s.mountpoint + "   # im Hintergrund";
		d.description = "Vorhandene Dateien komprimieren";
		p.steps.push_back(d);
	}
	return p;
}

Plan planSetActive(const Disk& d, const Segment& s) {
	Plan p;
	if (d.table != "msdos") { p.error = "Nur MBR-Festplatten kennen eine aktive Partition."; return p; }
	if (s.kind != SEG_PRIMARY) { p.error = "Nur primäre Partitionen lassen sich als aktiv markieren."; return p; }
	for (auto& o : d.segments)
		if (o.bootFlag && o.number != s.number)
			p.steps.push_back({ { "parted", "-s", d.path, "set", std::to_string(o.number), "boot", "off" }, "Bisher aktive Partition zurücksetzen" });
	p.steps.push_back({ { "parted", "-s", d.path, "set", std::to_string(s.number), "boot", "on" }, "Als aktiv markieren" });
	return p;
}

// ---------------------------------------------------------------------
// Dynamische Datenträger (LVM)
// ---------------------------------------------------------------------
static bool validName(const std::string& n) {
	if (n.empty() || n.size() > 60 || n[0] == '-') return false;
	for (char c : n) if (!isalnum((unsigned char)c) && c != '_' && c != '-' && c != '.' && c != '+') return false;
	return true;
}

Plan planConvertToDynamic(const Disk& d, const std::string& vg, bool newVg) {
	Plan p;
	if (d.cdrom || d.unreadable || d.removable) { p.error = "Dieser Datenträger kann nicht umgewandelt werden."; return p; }
	if (d.dynamic) { p.error = "Die Festplatte ist bereits eine dynamische Festplatte."; return p; }
	for (auto& s : d.segments)
		if (s.kind != SEG_UNALLOCATED) {
			// Windows wandelt auch Platten mit Partitionen um; LVM kann das
			// nicht, ohne die Daten zu verschieben -- deshalb nur leere.
			p.error = "Die Festplatte enthält Partitionen.\n\n"
			          "Nur leere Basisfestplatten lassen sich hier in dynamische Festplatten umwandeln.";
			return p;
		}
	if (!validName(vg)) { p.error = "Der Name der Volumegruppe darf nur Buchstaben, Ziffern, _ - . + enthalten."; return p; }
	p.warning = "Die Festplatte " + d.path + " wird zu einer dynamischen Festplatte (LVM-PV)\n"
	            "in der Volumegruppe \"" + vg + "\". Eine vorhandene, leere Partitionstabelle wird entfernt.";
	if (!d.table.empty()) p.steps.push_back({ { "wipefs", "-a", d.path }, "Leere Partitionstabelle entfernen" });
	p.steps.push_back({ { "pvcreate", "-y", d.path }, "Physisches Volume anlegen" });
	if (newVg) p.steps.push_back({ { "vgcreate", vg, d.path }, "Volumegruppe anlegen" });
	else p.steps.push_back({ { "vgextend", vg, d.path }, "Zur Volumegruppe hinzufügen" });
	return p;
}

Plan planRevertToBasic(const Disk& d, const Snapshot& snap) {
	Plan p;
	if (!d.dynamic) { p.error = "Die Festplatte ist keine dynamische Festplatte."; return p; }
	for (auto& s : d.segments)
		if (s.kind != SEG_UNALLOCATED) {
			p.error = "Auf der Festplatte befinden sich noch Datenträger.\n\n"
			          "Nur leere dynamische Festplatten lassen sich zurückkonvertieren.";
			return p;
		}
	std::string vg;
	int pvsInVg = 0;
	for (auto& pv : snap.pvs) if (pv.name == d.path) vg = pv.vg;
	for (auto& pv : snap.pvs) if (!vg.empty() && pv.vg == vg) pvsInVg++;
	// Text 53329 aus dmdskres.dll, sinngemäß
	p.warning = "Wenn Sie diese Festplatte wieder zu einer Basisfestplatte zurückkonvertieren,\n"
	            "wird sie aus der Volumegruppe \"" + vg + "\" entfernt.";
	if (!vg.empty()) {
		if (pvsInVg > 1) p.steps.push_back({ { "vgreduce", vg, d.path }, "Aus der Volumegruppe entfernen" });
		else p.steps.push_back({ { "vgremove", "-y", vg }, "Leere Volumegruppe entfernen" });
	}
	p.steps.push_back({ { "pvremove", "-y", d.path }, "Physisches Volume entfernen" });
	return p;
}

uint64_t volumeCapacity(const NewVolume& v) {
	uint64_t n = v.pvs.size();
	switch (v.kind) {
		case SEG_MIRRORED: return v.sizePerDisk;
		case SEG_RAID5: return n >= 3 ? v.sizePerDisk * (n - 1) : 0;
		default: return v.sizePerDisk * n;
	}
}

Plan planCreateVolume(const NewVolume& v) {
	Plan p;
	size_t n = v.pvs.size();
	if (!validName(v.name)) { p.error = "Der Name des Datenträgers darf nur Buchstaben, Ziffern, _ - . + enthalten."; return p; }
	if (!validName(v.vg)) { p.error = "Keine gültige Volumegruppe."; return p; }
	if (v.sizePerDisk < (4ull << 20)) { p.error = "Der Datenträger ist zu klein."; return p; }
	// Mindestzahl der Festplatten wie im Original
	if (v.kind == SEG_SIMPLE && n != 1) { p.error = "Ein einfacher Datenträger liegt auf genau einer Festplatte."; return p; }
	if (v.kind == SEG_SPANNED && n < 2) { p.error = "Ein übergreifender Datenträger braucht mindestens zwei Festplatten."; return p; }
	if (v.kind == SEG_STRIPED && n < 2) { p.error = "Ein Stripesetdatenträger braucht mindestens zwei Festplatten."; return p; }
	if (v.kind == SEG_MIRRORED && n != 2) { p.error = "Ein gespiegelter Datenträger braucht genau zwei Festplatten."; return p; }
	if (v.kind == SEG_RAID5 && n < 3) { p.error = "Ein RAID-5-Datenträger braucht mindestens drei Festplatten."; return p; }

	// LVM erwartet die nutzbare Größe; wir rechnen aus "je Festplatte" um.
	uint64_t mib = 1024 * 1024;
	uint64_t size = volumeCapacity(v) / mib * mib;
	std::vector<std::string> a = { "lvcreate", "-y", "-n", v.name };
	switch (v.kind) {
		case SEG_STRIPED: a.push_back("-i"); a.push_back(std::to_string(n)); break;
		case SEG_MIRRORED: a.push_back("--type"); a.push_back("raid1"); a.push_back("-m"); a.push_back("1"); break;
		case SEG_RAID5: a.push_back("--type"); a.push_back("raid5"); a.push_back("-i"); a.push_back(std::to_string(n - 1)); break;
		default: break;
	}
	a.push_back("-L");
	a.push_back(std::to_string(size / mib) + "m");
	a.push_back(v.vg);
	for (auto& pv : v.pvs) a.push_back(pv);
	p.steps.push_back({ a, "Datenträger anlegen" });
	std::string dev = "/dev/" + v.vg + "/" + v.name;
	Step wait;
	wait.kind = Step::WAIT_DEVICE;
	wait.device = dev;
	wait.description = "auf " + dev + " warten";
	p.steps.push_back(wait);
	addFormatSteps(p, dev, v.format, v.fstype, v.label, v.quick, v.mountpoint, v.fstype == "btrfs" ? v.options : "");
	return p;
}

Plan planExtendVolume(const Segment& lv, SegmentKind kind, const std::vector<std::string>& pvs, uint64_t addPerDisk) {
	Plan p;
	if (lv.lvName.empty()) { p.error = "Das ist kein dynamischer Datenträger."; return p; }
	if (kind != SEG_SIMPLE && kind != SEG_SPANNED) {
		// Text der Beschreibung 384: nur einfache und übergreifende
		p.error = "Nur einfache und übergreifende Datenträger lassen sich erweitern.";
		return p;
	}
	if (pvs.empty() || addPerDisk < (4ull << 20)) { p.error = "Wählen Sie Festplatten und eine Größe."; return p; }
	uint64_t mib = 1024 * 1024;
	uint64_t add = addPerDisk * pvs.size() / mib;
	// -r vergrößert das Dateisystem gleich mit (ext4, xfs, btrfs).
	std::vector<std::string> a = { "lvextend", "-r", "-L", "+" + std::to_string(add) + "m", lv.vgName + "/" + lv.lvName };
	for (auto& pv : pvs) a.push_back(pv);
	p.steps.push_back({ a, "Datenträger erweitern" });
	return p;
}

Plan planDeleteVolume(const Segment& lv) {
	Plan p;
	if (lv.lvName.empty()) { p.error = "Das ist kein dynamischer Datenträger."; return p; }
	if (lv.mountpoint == "/") { p.error = "Der Systemdatenträger kann nicht gelöscht werden."; return p; }   // Text 53483
	if (!lv.mountpoint.empty()) {
		p.error = "Der Datenträger ist unter " + lv.mountpoint + " eingehängt.\n\n"
		          "Hängen Sie ihn zuerst aus: \"Laufwerkbuchstaben und -pfad ändern...\" und dort\n"
		          "\"Keinen Laufwerkbuchstaben oder -pfad zuweisen\".";
		return p;
	}
	std::string name = lv.label.empty() ? lv.lvName : lv.label + " (" + lv.lvName + ")";
	// Text 40010
	p.warning = "Alle Daten auf \"" + name + "\" werden verloren gehen.\n\n"
	            "Sind Sie sicher, dass \"" + name + "\" gelöscht werden soll?";
	Step rm;
	rm.kind = Step::FSTAB_REMOVE;
	rm.device = lv.device;
	rm.description = "fstab-Einträge entfernen";
	p.steps.push_back(rm);
	p.steps.push_back({ { "lvremove", "-y", lv.vgName + "/" + lv.lvName }, "Datenträger löschen" });
	return p;
}

// ---------------------------------------------------------------------
// Spiegelungen und Reparatur
// ---------------------------------------------------------------------
std::vector<std::string> pvsOfVolume(const Snapshot& snap, const std::string& vg, const std::string& lv) {
	std::vector<std::string> out;
	for (auto& s : snap.pvsegs)
		if (s.vg == vg && s.lv == lv && std::find(out.begin(), out.end(), s.pv) == out.end()) out.push_back(s.pv);
	return out;
}

static std::string lvRef(const Segment& lv) { return lv.vgName + "/" + lv.lvName; }

Plan planAddMirror(const Segment& lv, SegmentKind kind, const std::string& pv) {
	Plan p;
	if (lv.lvName.empty()) { p.error = "Das ist kein dynamischer Datenträger."; return p; }
	if (kind != SEG_SIMPLE) { p.error = "Nur einfache Datenträger lassen sich spiegeln."; return p; }
	if (pv.empty()) { p.error = "Wählen Sie eine Festplatte für die Spiegelung."; return p; }
	// Text 4001
	p.warning = "Das Hinzufügen eines Spiegels zu einem vorhandenen Datenträger führt zu Datenredundanz,\n"
	            "da mehrfache Kopien der Datenträgerdaten gespeichert werden.";
	p.steps.push_back({ { "lvconvert", "-y", "--type", "raid1", "-m", "1", lvRef(lv), pv }, "Spiegelung hinzufügen" });
	return p;
}

Plan planRemoveMirror(const Segment& lv, SegmentKind kind, const std::string& pvToRemove) {
	Plan p;
	if (kind != SEG_MIRRORED) { p.error = "Der Datenträger ist nicht gespiegelt."; return p; }
	if (pvToRemove.empty()) { p.error = "Wählen Sie die Festplatte, deren Spiegel entfernt werden soll."; return p; }
	// Text 4007
	p.warning = "Das Entfernen eines Spiegels dieses Datenträgers entfernt eine Kopie der Daten dieses\n"
	            "Datenträgers. Der Datenträger wird nicht länger zusätzliche Daten enthalten.";
	p.steps.push_back({ { "lvconvert", "-y", "-m", "0", lvRef(lv), pvToRemove }, "Spiegelung entfernen" });
	return p;
}

Plan planSplitMirror(const Segment& lv, SegmentKind kind, const std::string& newName) {
	Plan p;
	if (kind != SEG_MIRRORED) { p.error = "Der Datenträger ist nicht gespiegelt."; return p; }
	if (!validName(newName)) { p.error = "Der Name des neuen Datenträgers darf nur Buchstaben, Ziffern, _ - . + enthalten."; return p; }
	// Text 53402
	p.warning = "Wenn Sie die Spiegelung aufteilen, werden die Daten nicht mehr fehlertolerant sein.\n\n"
	            "Sind Sie sicher, dass Sie die Spiegelung aufteilen möchten?\n\n"
	            "Aus der zweiten Kopie entsteht der einfache Datenträger \"" + newName + "\".";
	p.steps.push_back({ { "lvconvert", "-y", "--splitmirrors", "1", "--name", newName, lvRef(lv) }, "Spiegelung aufteilen" });
	return p;
}

Plan planRepairVolume(const Segment& lv, SegmentKind kind, const std::string& replacementPv) {
	Plan p;
	if (kind != SEG_MIRRORED && kind != SEG_RAID5) { p.error = "Nur gespiegelte und RAID-5-Datenträger lassen sich reparieren."; return p; }
	if (replacementPv.empty()) { p.error = "Wählen Sie eine Festplatte als Ersatz."; return p; }
	std::vector<std::string> a = { "lvconvert", "-y", "--repair", lvRef(lv), replacementPv };
	p.steps.push_back({ a, "Datenträger reparieren" });
	return p;
}

Plan planResync(const Segment& lv, SegmentKind kind) {
	Plan p;
	if (kind != SEG_MIRRORED && kind != SEG_RAID5) { p.error = "Nur gespiegelte und RAID-5-Datenträger lassen sich neu synchronisieren."; return p; }
	p.steps.push_back({ { "lvchange", "--syncaction", "repair", lvRef(lv) },
	                    kind == SEG_RAID5 ? "Parität erneut erzeugen" : "Spiegelung erneut synchronisieren" });
	return p;
}

// ---------------------------------------------------------------------
// Eigenschaften
// ---------------------------------------------------------------------
Plan planSetLabel(const Segment& s, const std::string& label) {
	Plan p;
	if (s.device.empty() || s.fstype.empty()) { p.error = "Der Datenträger ist nicht formatiert."; return p; }
	const std::string& fs = s.fstype;
	std::vector<std::string> a;
	if (fs == "ext2" || fs == "ext3" || fs == "ext4") a = { "e2label", s.device, label.substr(0, 16) };
	else if (fs == "vfat") a = { "fatlabel", s.device, label.substr(0, 11) };
	else if (fs == "ntfs") a = { "ntfslabel", s.device, label };
	else if (fs == "btrfs") a = { "btrfs", "filesystem", "label", s.mountpoint.empty() ? s.device : s.mountpoint, label };
	else if (fs == "xfs") {
		// xfs_admin geht nur ausgehängt
		if (!s.mountpoint.empty()) { p.error = "Die Bezeichnung eines XFS-Dateisystems lässt sich nur ausgehängt ändern."; return p; }
		a = { "xfs_admin", "-L", label.empty() ? "--" : label, s.device };
	} else { p.error = "Für das Dateisystem " + fs + " lässt sich die Bezeichnung hier nicht ändern."; return p; }
	p.steps.push_back({ a, "Bezeichnung ändern" });
	return p;
}

Plan planCheckFilesystem(const Segment& s, bool repair) {
	Plan p;
	if (s.device.empty() || s.fstype.empty()) { p.error = "Der Datenträger ist nicht formatiert."; return p; }
	if (!s.mountpoint.empty() || !repair) {
		// Eingehängt nur lesend prüfen -- wie das Original, das die
		// Reparatur auf den nächsten Neustart verschiebt.
		if (repair)
			p.warning = "Der Datenträger ist unter " + s.mountpoint + " eingehängt. Er wird nur geprüft, nicht repariert.\n"
			            "Für eine Reparatur hängen Sie ihn zuerst aus.";
		if (s.fstype == "xfs") p.steps.push_back({ { "xfs_repair", "-n", s.device }, "Prüfen (nur lesend)" });
		else if (s.fstype == "btrfs") p.steps.push_back({ { "btrfs", "check", "--readonly", s.device }, "Prüfen (nur lesend)" });
		else p.steps.push_back({ { "fsck", "-n", s.device }, "Prüfen (nur lesend)" });
		return p;
	}
	if (s.fstype == "xfs") p.steps.push_back({ { "xfs_repair", s.device }, "Prüfen und reparieren" });
	else if (s.fstype == "btrfs") p.steps.push_back({ { "btrfs", "check", "--repair", s.device }, "Prüfen und reparieren" });
	else p.steps.push_back({ { "fsck", "-y", s.device }, "Prüfen und reparieren" });
	return p;
}

// ---------------------------------------------------------------------
// Partition erweitern / verkleinern
// ---------------------------------------------------------------------
static const uint64_t MiB = 1024ull * 1024;
// Abstand, um den das Dateisystem beim Verkleinern zunächst kleiner als die
// neue Partition gemacht wird -- falls sfdisk das Ende der Partition beim
// Ausrichten etwas nach vorn legt. Danach wird es wieder bis zum Ende der
// Partition vergrößert.
static const uint64_t SHRINK_MARGIN = 16 * MiB;
static const char* TMP_MOUNT = "/run/ice2k-resize";

static bool isExt(const std::string& fs) { return fs == "ext2" || fs == "ext3" || fs == "ext4"; }
static bool isActiveSwap(const Segment& s) { return s.mountpoint == "[SWAP]"; }

// Wohin die Partition wachsen kann; bei einem logischen Laufwerk ggf. mit
// neuem Ende der erweiterten Partition.
struct GrowSpace { uint64_t limit = 0; const Segment* extended = nullptr; };

static GrowSpace growSpace(const Disk& d, const Segment& s) {
	GrowSpace g;
	uint64_t end = s.start + s.size;
	g.limit = end;
	auto gapAt = [&](uint64_t pos, SegmentKind kind) -> const Segment* {
		for (auto& o : d.segments)
			if (o.kind == kind && o.start >= pos && o.start <= pos + MiB) return &o;
		return nullptr;
	};
	auto diskEnd = [&](uint64_t e) {
		// GPT: hinten liegt die Sicherungskopie der Tabelle.
		if (d.table == "gpt" && e + MiB > d.size) return d.size > MiB ? d.size - MiB : 0;
		return e;
	};
	if (s.kind == SEG_PRIMARY) {
		if (const Segment* gap = gapAt(end, SEG_UNALLOCATED)) g.limit = diskEnd(gap->start + gap->size);
	} else if (s.kind == SEG_LOGICAL) {
		const Segment* ext = nullptr;
		for (auto& o : d.segments) if (o.kind == SEG_EXTENDED) ext = &o;
		if (!ext) return g;
		uint64_t extEnd = ext->start + ext->size;
		uint64_t inner = end;
		if (const Segment* gap = gapAt(end, SEG_FREE)) inner = gap->start + gap->size;
		g.limit = inner;
		// Reicht das logische Laufwerk (samt Lücke) bis ans Ende der
		// erweiterten Partition, kann diese mitwachsen.
		if (inner + MiB >= extEnd)
			if (const Segment* gap = gapAt(extEnd, SEG_UNALLOCATED)) {
				g.limit = diskEnd(gap->start + gap->size);
				g.extended = ext;
			}
		if (!g.extended) g.limit = std::min(g.limit, extEnd);
	}
	return g;
}

static uint64_t parseFirstNumberAfter(const std::string& text, const std::string& key) {
	size_t p = text.find(key);
	if (p == std::string::npos) return 0;
	p += key.size();
	while (p < text.size() && !isdigit((unsigned char)text[p])) p++;
	return strtoull(text.c_str() + p, NULL, 10);
}

// Platzbedarf des Dateisystems (Bytes), 0 = unbekannt.
static uint64_t filesystemMinimum(const Segment& s, Runner run) {
	std::string o;
	if (isExt(s.fstype)) {
		run({ "resize2fs", "-P", s.device }, o);
		uint64_t blocks = parseFirstNumberAfter(o, "minimum size of the filesystem:");
		std::string h;
		run({ "dumpe2fs", "-h", s.device }, h);
		uint64_t bs = parseFirstNumberAfter(h, "Block size:");
		return blocks && bs ? blocks * bs : 0;
	}
	if (s.fstype == "ntfs") {
		run({ "ntfsresize", "-i", "-f", s.device }, o);
		return parseFirstNumberAfter(o, "You might resize at");
	}
	if (s.fstype == "btrfs" && !s.mountpoint.empty()) {
		run({ "btrfs", "inspect-internal", "min-dev-size", s.mountpoint }, o);
		return strtoull(trim(o).c_str(), NULL, 10);
	}
	return 0;
}

ResizeInfo resizeInfo(const Disk& d, const Segment& s, Runner run) {
	ResizeInfo r;
	r.current = s.size;
	r.maxSize = r.minSize = s.size;
	if ((s.kind != SEG_PRIMARY && s.kind != SEG_LOGICAL) || s.number <= 0) {
		r.growNote = r.shrinkNote = "Nur Partitionen und logische Laufwerke lassen sich hier in der Größe ändern.";
		return r;
	}
	const std::string& fs = s.fstype;
	bool known = fs.empty() || isExt(fs) || fs == "xfs" || fs == "btrfs" || fs == "ntfs" || fs == "f2fs" ||
	             fs == "swap" || s.isPv;
	// Erweitern
	GrowSpace g = growSpace(d, s);
	uint64_t maxSize = g.limit > s.start ? (g.limit - s.start) / MiB * MiB : 0;
	if (!known) r.growNote = "Für das Dateisystem " + fs + " ist eine Größenänderung hier nicht möglich.";
	else if (fs == "ntfs" && !s.mountpoint.empty()) r.growNote = "Ein NTFS-Dateisystem lässt sich nur ausgehängt erweitern.";
	else if (fs == "f2fs" && !s.mountpoint.empty()) r.growNote = "Ein F2FS-Dateisystem lässt sich nur ausgehängt erweitern.";
	else if (maxSize < s.size + MiB)
		r.growNote = "Direkt hinter der Partition ist kein nicht zugeordneter Speicherplatz.\n\n"
		             "Erweitert wird immer in den freien Bereich, der unmittelbar folgt.";
	else { r.canGrow = true; r.maxSize = maxSize; }

	// Verkleinern
	if (fs.empty())
		// Kein erkanntes Dateisystem heißt nicht sicher "leer" -- blkid kann
		// das Gerät auch nur nicht gelesen haben. Lieber nicht verkleinern.
		r.shrinkNote = "Das Dateisystem der Partition wurde nicht erkannt; sie wird deshalb nicht verkleinert.\n\n"
		               "Eine leere Partition löschen Sie stattdessen und legen sie in der gewünschten Größe neu an.";
	else if (s.isPv) r.shrinkNote = "Die Partition gehört zu einer LVM-Volumegruppe und lässt sich hier nicht verkleinern.";
	else if (!known) r.shrinkNote = "Für das Dateisystem " + fs + " ist eine Größenänderung hier nicht möglich.";
	else if (fs == "xfs") r.shrinkNote = "Ein XFS-Dateisystem kann nicht verkleinert werden.";
	else if (fs == "f2fs") r.shrinkNote = "Ein F2FS-Dateisystem kann hier nicht verkleinert werden.";
	else if (s.mountpoint == "/" && fs != "btrfs") r.shrinkNote = "Die Systempartition kann im laufenden Betrieb nicht verkleinert werden.";
	else if ((isExt(fs) || fs == "ntfs") && !s.mountpoint.empty())
		r.shrinkNote = "Die Partition ist unter " + s.mountpoint + " eingehängt.\n\n"
		               "Zum Verkleinern hängen Sie sie zuerst aus: \"Laufwerkbuchstaben und -pfad ändern...\" und dort\n"
		               "\"Keinen Laufwerkbuchstaben oder -pfad zuweisen\".";
	else if (fs == "btrfs" && s.mountpoint.empty())
		r.shrinkNote = "Ein btrfs-Dateisystem lässt sich nur eingehängt verkleinern.";
	else {
		uint64_t need = 0;
		if (fs == "swap") need = 8 * MiB;
		else if (run) need = filesystemMinimum(s, run);
		else need = MiB;   // nur für den Plan: das Dateisystem prüft selbst
		if (need == 0) r.shrinkNote = "Der Platzbedarf des Dateisystems konnte nicht ermittelt werden.";
		else {
			uint64_t min = (need + SHRINK_MARGIN + 2 * MiB + MiB - 1) / MiB * MiB;
			if (min + MiB > s.size) r.shrinkNote = "Auf der Partition ist kein Speicherplatz frei, um den sie verkleinert werden könnte.";
			else { r.canShrink = true; r.minSize = min; }
		}
	}
	return r;
}

// "sh -c SKRIPT _ ARG..." -- Argumente kommen als $1, $2 ... an, ohne dass
// sie im Skript gequotet werden müssen.
static std::vector<std::string> shArgs(const std::string& script, std::vector<std::string> args) {
	std::vector<std::string> a = { "sh", "-c", script, "sh" };
	for (auto& x : args) a.push_back(x);
	return a;
}

// Partition n auf newSize (MiB-genau) setzen; der Anfang bleibt.
static Step sfdiskResize(const std::string& diskPath, int number, uint64_t newSize, const std::string& what) {
	Step st = { shArgs("echo \",$3M\" | sfdisk --no-reread --force -N \"$2\" \"$1\"",
	                   { diskPath, std::to_string(number), std::to_string(newSize / MiB) }), what };
	st.display = "echo ," + std::to_string(newSize / MiB) + "M | sfdisk --no-reread --force -N " +
	             std::to_string(number) + " " + diskPath;
	return st;
}

static Step shStep(const std::string& script, std::vector<std::string> args, const std::string& what, const std::string& display) {
	Step st = { shArgs(script, args), what };
	st.display = display;
	return st;
}

Plan planResizePartition(const Disk& d, const Segment& s, uint64_t newSize) {
	Plan p;
	if ((s.kind != SEG_PRIMARY && s.kind != SEG_LOGICAL) || s.number <= 0) { p.error = "Das ist keine Partition."; return p; }
	newSize = newSize / MiB * MiB;
	if (newSize == s.size / MiB * MiB) { p.error = "Die Größe ändert sich nicht."; return p; }
	bool grow = newSize > s.size;
	ResizeInfo r = resizeInfo(d, s, nullptr);
	if (grow && !r.canGrow) { p.error = r.growNote; return p; }
	if (grow && newSize > r.maxSize) { p.error = "Die Größe liegt außerhalb des verfügbaren Bereichs."; return p; }
	// Die Mindestgröße kennt nur resizeInfo mit Runner; das Dateisystem
	// selbst weigert sich ohnehin, zu klein zu werden (resize2fs, ntfsresize).
	if (!grow && !r.canShrink) { p.error = r.shrinkNote; return p; }
	if (!grow && newSize < MiB) { p.error = "Die Partition wäre zu klein."; return p; }

	const std::string& fs = s.fstype;
	const std::string& dev = s.device;
	std::string name = s.label.empty() ? dev : s.label + " (" + dev + ")";
	std::string size = std::to_string(newSize / MiB) + " MB";
	if (grow)
		p.warning = "\"" + name + "\" wird auf " + size + " erweitert.\n\n"
		            "Legen Sie vor dem Ändern einer Partitionstabelle eine Sicherung der Daten an.";
	else
		p.warning = "\"" + name + "\" wird auf " + size + " verkleinert.\n\n"
		            "WARNUNG: Wird der Vorgang unterbrochen (z.B. durch einen Stromausfall),\n"
		            "können Daten verloren gehen. Legen Sie vorher eine Sicherung an.";

	// Wo das Dateisystem für xfs/btrfs ggf. vorübergehend eingehängt wird.
	bool tmpMount = (fs == "xfs" || fs == "btrfs") && s.mountpoint.empty();
	std::string mp = tmpMount ? TMP_MOUNT : s.mountpoint;
	uint64_t shrinkTo = newSize > SHRINK_MARGIN + MiB ? newSize - SHRINK_MARGIN : newSize;

	if (isActiveSwap(s)) p.steps.push_back({ { "swapoff", dev }, "Auslagerungsbereich abschalten" });
	if (tmpMount) {
		p.steps.push_back({ { "mkdir", "-p", mp }, "Hilfsordner anlegen" });
		p.steps.push_back({ { "mount", dev, mp }, "Vorübergehend einhängen" });
	}
	// 1. Verkleinern: erst das Dateisystem
	if (!grow) {
		if (isExt(fs)) {
			p.steps.push_back(shStep("e2fsck -f -y \"$1\"; [ $? -le 1 ]", { dev }, "Dateisystem prüfen", "e2fsck -f -y " + dev));
			p.steps.push_back({ { "resize2fs", dev, std::to_string(shrinkTo / 1024) + "K" }, "Dateisystem verkleinern" });
		} else if (fs == "ntfs") {
			p.steps.push_back(shStep("echo y | ntfsresize -f -s \"$2\" \"$1\"", { dev, std::to_string(shrinkTo) }, "Dateisystem verkleinern",
			                         "ntfsresize -f -s " + std::to_string(shrinkTo) + " " + dev));
		} else if (fs == "btrfs") {
			p.steps.push_back({ { "btrfs", "filesystem", "resize", std::to_string(shrinkTo), mp }, "Dateisystem verkleinern" });
		}
	}
	// 2. Partitionstabelle
	if (d.table == "gpt")
		p.steps.push_back({ { "sfdisk", "--no-reread", "--force", "--relocate", "gpt-bak-std", d.path },
		                    "Sicherungskopie der GPT ans Plattenende legen" });
	if (grow && s.kind == SEG_LOGICAL) {
		GrowSpace g = growSpace(d, s);
		uint64_t newEnd = s.start + newSize;
		if (g.extended && newEnd > g.extended->start + g.extended->size) {
			uint64_t extSize = (newEnd - g.extended->start + MiB - 1) / MiB * MiB;
			p.steps.push_back(sfdiskResize(d.path, g.extended->number, extSize, "Erweiterte Partition vergrößern"));
			p.steps.push_back({ { "partx", "-u", d.path }, "Kernel informieren" });
		}
	}
	p.steps.push_back(sfdiskResize(d.path, s.number, newSize, grow ? "Partition vergrößern" : "Partition verkleinern"));
	p.steps.push_back({ { "partx", "-u", d.path }, "Kernel über die neue Größe informieren" });
	{
		// partx -u entfernt ein logisches Laufwerk mitunter und legt es neu
		// an -- bis das Gerät wieder da ist, darf nichts darauf zugreifen.
		Step wait;
		wait.kind = Step::WAIT_DEVICE;
		wait.device = dev;
		wait.disk = d.path;
		wait.description = "auf " + dev + " warten";
		p.steps.push_back(wait);
	}
	// 3. Dateisystem auf die ganze Partition bringen
	if (isExt(fs)) {
		if (grow && s.mountpoint.empty())
			p.steps.push_back(shStep("e2fsck -f -y \"$1\"; [ $? -le 1 ]", { dev }, "Dateisystem prüfen", "e2fsck -f -y " + dev));
		p.steps.push_back({ { "resize2fs", dev }, "Dateisystem an die Partition anpassen" });
	} else if (fs == "xfs") {
		p.steps.push_back({ { "xfs_growfs", mp }, "Dateisystem vergrößern" });
	} else if (fs == "btrfs") {
		p.steps.push_back({ { "btrfs", "filesystem", "resize", "max", mp }, "Dateisystem an die Partition anpassen" });
	} else if (fs == "ntfs") {
		p.steps.push_back(shStep("echo y | ntfsresize -f \"$1\"", { dev }, "Dateisystem an die Partition anpassen", "ntfsresize -f " + dev));
	} else if (fs == "f2fs") {
		p.steps.push_back({ { "resize.f2fs", dev }, "Dateisystem vergrößern" });
	} else if (fs == "swap") {
		// mkswap mit derselben UUID und Bezeichnung -- die fstab bleibt gültig.
		p.steps.push_back(shStep("u=$(blkid -p -s UUID -o value \"$1\"); l=$(blkid -p -s LABEL -o value \"$1\"); "
		                         "mkswap ${u:+-U \"$u\"} ${l:+-L \"$l\"} \"$1\"", { dev },
		                         "Auslagerungsbereich neu anlegen (gleiche UUID)", "mkswap -U <bisherige UUID> " + dev));
	} else if (s.isPv) {
		p.steps.push_back({ { "pvresize", dev }, "Physisches Volume vergrößern" });
	}
	if (tmpMount) {
		p.steps.push_back({ { "umount", mp }, "Wieder aushängen" });
		p.steps.push_back({ { "rmdir", mp }, "Hilfsordner entfernen" });
	}
	if (isActiveSwap(s)) p.steps.push_back({ { "swapon", dev }, "Auslagerungsbereich wieder aktivieren" });
	// Falls der Kernel beim Aktualisieren andere Partitionen verloren hat.
	p.steps.push_back({ { "partx", "-a", d.path }, "Übrige Partitionen dem Kernel melden" });
	return p;
}

// ---------------------------------------------------------------------
// Ausführen
// ---------------------------------------------------------------------

// fstab lesen, Zeilen für ein Gerät (per Gerätename oder UUID) entfernen
// bzw. setzen, zurückschreiben -- alles als root über den Runner.
static bool editFstab(Runner run, const Step& s, std::string& log) {
	std::string fstab, uuid;
	run({ "cat", "/etc/fstab" }, fstab);
	run({ "blkid", "-p", "-s", "UUID", "-o", "value", s.device }, uuid);
	uuid = trim(uuid);
	std::string out;
	bool found = false;
	std::string keepMp;   // bisheriger Mountpunkt (für "nur UUID anpassen")
	std::istringstream in(fstab);
	std::string line;
	while (std::getline(in, line)) {
		std::istringstream f(line);
		std::string src, mp;
		f >> src >> mp;
		bool match = !src.empty() && src[0] != '#' &&
		             (src == s.device || (!uuid.empty() && src == "UUID=" + uuid));
		if (match && s.kind == Step::FSTAB_COMPRESS) {
			// Nur das Optionsfeld austauschen, der Rest der Zeile bleibt stehen
			size_t a = 0;
			for (int n = 0; n < 3; n++) { a = line.find_first_not_of(" \t", a); a = line.find_first_of(" \t", a); }
			a = a == std::string::npos ? a : line.find_first_not_of(" \t", a);
			if (a != std::string::npos) {
				const size_t b = line.find_first_of(" \t", a);
				line = line.substr(0, a) + btrfsopts::replace(line.substr(a, b == std::string::npos ? b : b - a), s.options) + (b == std::string::npos ? "" : line.substr(b));
			}
			out += line + "\n";
			found = true;
			continue;
		}
		if (match) { keepMp = mp; continue; }
		out += line + "\n";
	}
	if (s.kind == Step::FSTAB_COMPRESS && !found) { log += "In der /etc/fstab steht kein Eintrag für " + s.device + ". Die Einstellung gilt nur bis zum nächsten Neustart.\n"; return false; }
	if (s.kind == Step::FSTAB_SET) {
		std::string mp = s.mountpoint.empty() ? keepMp : s.mountpoint;
		if (!mp.empty()) {
			std::string src = uuid.empty() ? s.device : "UUID=" + uuid;
			if (s.fstype == "swap")
				out += src + "\tnone\tswap\tsw,nofail\t0\t0\t# ice2k Datenträgerverwaltung\n";
			else
				out += src + "\t" + mp + "\t" + (s.fstype == "ntfs" ? "ntfs-3g" : s.fstype) + "\tdefaults" + (s.options.empty() ? "" : "," + s.options) + ",nofail\t0\t2\t# ice2k Datenträgerverwaltung\n";
		}
	}
	// Über eine Temp-Datei als root zurückschreiben.
	if (remote::active()) {
		std::string err;
		const bool ok = remote::writeFile("/etc/fstab", out, err);
		log += std::string("# /etc/fstab angepasst") + (ok ? "\n" : " -- FEHLER\n");
		return ok;
	}
	char tmpl[] = "/tmp/ice2k-fstab-XXXXXX";
	int fd = mkstemp(tmpl);
	if (fd < 0) { log += "Temporäre Datei konnte nicht angelegt werden.\n"; return false; }
	if (write(fd, out.data(), out.size()) != (ssize_t)out.size()) { close(fd); unlink(tmpl); return false; }
	close(fd);
	std::string o;
	bool ok = run({ "cp", tmpl, "/etc/fstab" }, o) == 0;
	unlink(tmpl);
	log += std::string("# /etc/fstab angepasst") + (ok ? "\n" : " -- FEHLER\n");
	return ok;
}

bool execute(const Plan& plan, Runner run, std::string& log) {
	const auto protectedSan=sanProtection(run);
	if(!protectedSan.ok) { log+="SAN-Sicherheitsprüfung fehlgeschlagen: keine Datenträgeränderung.\n"; return false; }
	for(const auto& step:plan.steps) {
		if(sanProtected(protectedSan,step.device,run) || sanProtected(protectedSan,step.disk,run)) {
			log+="SAN-Datenträger werden nur angezeigt; Änderung gesperrt.\n";return false;
		}
		for(const auto& arg:step.argv) if(sanProtected(protectedSan,arg,run)) {
			log+="SAN-Datenträger oder beteiligte Volumegruppe: Änderung gesperrt.\n";return false;
		}
	}
	for (auto& s : plan.steps) {
		if (s.kind == Step::FSTAB_SET || s.kind == Step::FSTAB_REMOVE || s.kind == Step::FSTAB_COMPRESS) {
			if (!editFstab(run, s, log)) return false;
			continue;
		}
		if (s.kind == Step::WAIT_DEVICE) {
			std::string o;
			bool found = false;
			for (int i = 0; i < 30 && !found; i++) {
				if (run({ "test", "-b", s.device }, o) == 0) found = true;
				else { if (!s.disk.empty()) run({ "partx", "-a", s.disk }, o); usleep(200000); }
			}
			if (!found) { log += "Das Gerät " + s.device + " ist nicht erschienen.\n"; return false; }
			continue;
		}
		std::string line;
		for (auto& a : s.argv) line += (line.empty() ? "" : " ") + a;
		log += "$ " + line + "\n";
		std::string out;
		int rc = run(s.argv, out);
		if (!trim(out).empty()) log += trim(out) + "\n";
		// partx -u meldet einen Fehler, wenn es nichts zu tun gibt -- unschädlich.
		if (rc != 0 && s.argv[0] != "partx") return false;
	}
	return true;
}

} // namespace disk
