// shrink.cpp -- virtuelle Festplatten verkleinern
//
// qemu-img, LVM und ZFS schneiden das Ende einfach ab. Ob dort noch eine
// Partition liegt, prüft niemand; deshalb liest dieses Programm vorher die
// Partitionstabelle. Bei GPT steht außerdem am Ende der Platte eine Kopie der
// Tabelle, die an das neue Ende umziehen muss.
#include "hvcore.h"
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <zlib.h>

namespace hv {

static const size_t S = 512;
static uint64_t le(const std::string& d, size_t at, int n) { uint64_t v = 0; for (int i = n - 1; i >= 0; i--) v = v << 8 | (unsigned char)d[at + i]; return v; }
static void put(std::string& d, size_t at, int n, uint64_t v) { for (int i = 0; i < n; i++, v >>= 8) d[at + i] = (char)(v & 255); }
static uint32_t crc(const std::string& d, size_t at, size_t n) { return (uint32_t)crc32(0, (const Bytef*)d.data() + at, (uInt)n); }

DiskLayout readLayout(const std::string& head, double size) {
	DiskLayout l;
	l.size = size;
	if (head.size() < 34 * S) return l;                       // kind UNKNOWN
	if (head.find_first_not_of('\0') == std::string::npos) { l.kind = DiskLayout::EMPTY; return l; }
	if (head.compare(510, 2, "\x55\xaa") != 0) return l;
	uint64_t end = 0;
	bool any = false, gpt = false;
	for (int i = 0; i < 4; i++) {
		const size_t p = 446 + 16 * i;
		const unsigned char boot = head[p], type = head[p + 4];
		if (boot != 0 && boot != 0x80) return l;              // Startsektor eines Dateisystems, keine Tabelle
		if (!type) continue;
		any = true;
		gpt = gpt || type == 0xee;
		end = std::max(end, le(head, p + 8, 4) + le(head, p + 12, 4));
	}
	if (!any) return l;
	if (!gpt) { l.kind = DiskLayout::MBR; l.end = end * (double)S; return l; }
	if (head.compare(S, 8, "EFI PART") != 0) return l;
	const uint64_t hs = le(head, S + 12, 4), at = le(head, S + 72, 8), n = le(head, S + 80, 4), es = le(head, S + 84, 4);
	if (hs < 92 || hs > S || es < 128 || es > 4096 || n < 1 || n > 4096 || at < 2 || at > 64 || at * S + n * es > head.size()) return l;
	std::string h = head.substr(S, hs);
	put(h, 16, 4, 0);
	if (crc(h, 0, hs) != le(head, S + 16, 4) || crc(head, at * S, n * es) != le(head, S + 88, 4)) return l;
	end = 0;
	for (uint64_t i = 0; i < n; i++) {
		const size_t p = at * S + i * es;
		if (head.compare(p, 16, std::string(16, '\0')) != 0) end = std::max(end, le(head, p + 40, 8) + 1);
	}
	l.kind = DiskLayout::GPT;
	l.end = end * (double)S;
	l.tail = ((n * es + S - 1) / S + 1) * (double)S;
	return l;
}

bool moveGpt(const std::string& head, double bytes, std::string& primary, std::string& backup) {
	const DiskLayout l = readLayout(head, bytes);
	if (l.kind != DiskLayout::GPT || l.end + l.tail > bytes) return false;
	const uint64_t hs = le(head, S + 12, 4), at = le(head, S + 72, 8), len = le(head, S + 80, 4) * le(head, S + 84, 4);
	const uint64_t last = (uint64_t)(bytes / S) - 1, sect = (len + S - 1) / S;
	auto sign = [&](std::string& h) { put(h, 16, 4, 0); put(h, 16, 4, crc(h, 0, hs)); };
	primary = head.substr(S, S);
	put(primary, 32, 8, last);                                // wo die Kopie steht
	put(primary, 48, 8, last - sect - 1);                     // letzter Platz für Partitionen
	std::string copy = primary;
	sign(primary);
	put(copy, 24, 8, last);
	put(copy, 32, 8, 1);
	put(copy, 72, 8, last - sect);
	sign(copy);
	// Davor der Schutzeintrag für alte Programme; auch er nennt die Größe der Platte
	std::string mbr = head.substr(0, S);
	if ((unsigned char)mbr[450] == 0xee && le(mbr, 454, 4) == 1) put(mbr, 458, 4, std::min<uint64_t>(last, 0xffffffffu));
	primary = mbr + primary;
	std::string e = head.substr(at * S, len);
	e.resize(sect * S, '\0');
	backup = e + copy;
	return true;
}

// $1 Pfad, $2 Format. Erste Zeile: Größe und Art (file, lvm, zfs), danach das
// erste MB. Ein LV, das wir dafür erst einschalten, geht danach wieder aus.
static const char READ[] =
	"p=$1; f=$2; off=; case $p in /dev/zvol/*) k=zfs;; /dev/*) k=lvm;; /*) k=file;; *) echo \"Auf diesem Speicher kann ice2k nicht verkleinern ($p).\" >&2; exit 1;; esac; "
	"d=$(mktemp -d) || exit 1; trap 'rm -rf \"$d\"; [ -z \"$off\" ] || lvchange -an \"$p\" >/dev/null 2>&1' EXIT; "
	"if [ $k = lvm ] && [ ! -e \"$p\" ]; then lvchange -ay \"$p\" >/dev/null || exit 1; off=1; udevadm settle 2>/dev/null; fi; "
	"n=$(LC_ALL=C qemu-img info -f \"$f\" --output json -- \"$p\" | sed -n 's/^    \"virtual-size\": *\\([0-9]*\\).*/\\1/p' | head -n 1); [ -n \"$n\" ] || { echo \"Die Größe von $p ist nicht lesbar.\" >&2; exit 1; }; "
	"qemu-img dd -f \"$f\" -O raw bs=65536 count=16 if=\"$p\" of=\"$d/h\" >&2 || exit 1; echo \"$n $k\"; cat \"$d/h\"";
// $1 Pfad, $2 Format, $3 neue Größe, $4 und $5 Länge der beiden Teile der GPT
// (Eingabe). Erst die Tabelle, dann abschneiden: Bricht es dazwischen ab, ist
// die Platte noch vollständig und die Tabelle gültig.
static const char CUT[] =
	"p=$1; f=$2; n=$3; a=$4; b=$5; off=; d=$(mktemp -d) || exit 1; trap 'rm -rf \"$d\"; [ -z \"$off\" ] || lvchange -an \"$p\" >/dev/null 2>&1' EXIT; "
	"cat >\"$d/in\"; [ \"$(stat -c %s \"$d/in\")\" = $((a+b)) ] || { echo 'Die Partitionstabelle kam unvollständig an.' >&2; exit 1; }; "
	"case $p in /dev/zvol/*) ;; /dev/*) if [ ! -e \"$p\" ]; then lvchange -ay \"$p\" >/dev/null || exit 1; off=1; udevadm settle 2>/dev/null; fi;; esac; "
	"if [ \"$a\" -gt 0 ]; then head -c \"$a\" \"$d/in\" >\"$d/a\"; tail -c \"$b\" \"$d/in\" >\"$d/b\"; "
	"if [ \"$f\" = raw ]; then dd if=\"$d/b\" of=\"$p\" bs=512 seek=$(((n-b)/512)) conv=notrunc,fsync status=none && dd if=\"$d/a\" of=\"$p\" bs=512 conv=notrunc,fsync status=none || exit 1; "
	"else command -v qemu-io >/dev/null || { echo 'qemu-io fehlt. Wandeln Sie die Festplatte zuerst in das Format raw um.' >&2; exit 1; }; "
	"qemu-io -f \"$f\" -c \"write -s $d/b $((n-b)) $b\" -c \"write -s $d/a 0 $a\" -c flush \"$p\" >\"$d/o\" 2>&1 || { cat \"$d/o\" >&2; exit 1; }; [ \"$(grep -c '^wrote ' \"$d/o\")\" = 2 ] || { cat \"$d/o\" >&2; exit 1; }; fi; fi; "
	"case $p in /dev/zvol/*) zfs set volsize=$n \"${p#/dev/zvol/}\";; "
	"/dev/*) lvreduce -y -f --fs ignore -L ${n}b \"$p\" >/dev/null 2>&1 || lvreduce -y -f -L ${n}b \"$p\" >/dev/null;; "
	"*) qemu-img resize -q --shrink -f \"$f\" -- \"$p\" \"$n\";; esac";

Args shrinkReadArgs(const std::string& path, const std::string& format) { return { "sh", "-c", READ, "sh", path, format }; }
Args shrinkCutArgs(const std::string& path, const std::string& format, double bytes, size_t a, size_t b) { return { "sh", "-c", CUT, "sh", path, format, std::to_string((long long)bytes), std::to_string(a), std::to_string(b) }; }
bool parseShrinkRead(const std::string& out, DiskLayout& l, std::string& e) {
	const size_t n = out.find('\n');
	if (n == std::string::npos || atof(out.c_str()) <= 0) { e = "Die Festplatte ist nicht lesbar."; return false; }
	l = readLayout(out.substr(n + 1), atof(out.c_str()));
	l.head = out.substr(n + 1);
	return true;
}
std::string shrinkProblem(const DiskLayout& l, long gb) {
	const double want = gb * 1073741824.0;
	if (gb < 1 || want >= l.size) return "Die neue Größe muss zwischen 1 GB und der bisherigen Größe (" + sizeText(l.size) + ") liegen.";
	if (l.end + l.tail <= want) return "";
	// Der Gast soll auf ganze GB kommen; 1 MB Abstand reicht für die Tabelle am Ende
	return "Die Partitionen auf der Festplatte reichen bis " + sizeText(l.end) + ". Bei " + std::to_string(gb) + " GB ginge ihr Ende verloren.\n\n"
		"Verkleinern Sie zuerst im Gast die letzte Partition, sodass sie vor " + std::to_string(gb) + " GB endet:\n"
		"- Windows: Datenträgerverwaltung, Rechtsklick auf das Volume, \"Volume verkleinern...\"\n"
		"- ice2k: Computerverwaltung, Datenträgerverwaltung\n"
		"- sonst: den Computer von einer GParted-CD starten\n\n"
		"Fahren Sie den Gast danach herunter, und versuchen Sie es noch einmal.";
}

bool Proxmox::shrinkInfo(const Vm& vm, const std::string& key, DiskLayout& l, std::string& e) {
	PveConf c;
	std::string path, o;
	Args a;
	if (!conf(vm, c, e)) return false;
	const PveProp d(c[key]);
	const std::string v = d.get(""), f = v.size() > 6 && v.compare(v.size() - 6, 6, ".qcow2") == 0 ? "qcow2" : "raw";
	if (isShared(d)) { e = "Eine gemeinsame Festplatte lässt sich nicht verkleinern. Das Clusterdateisystem OCFS2 kann nur wachsen."; return false; }
	if (v.size() > 5 && v.compare(v.size() - 5, 5, ".vmdk") == 0) { e = "Festplatten im Format vmdk lassen sich nicht verkleinern."; return false; }
	if (c.count("parent")) { e = "Der virtuelle Computer hat Snapshots, die noch die bisherige Größe brauchen. Löschen Sie sie zuerst."; return false; }
	// Der Stand in der Liste kann alt sein
	if (!onNode(vm.node, { "sh", "-c", "s=$(LC_ALL=C qm status \"$1\") || exit 1; [ \"$s\" = 'status: stopped' ] || { echo 'Der virtuelle Computer ist nicht ausgeschaltet.' >&2; exit 1; }", "sh", vm.id.substr(vm.id.find('/') + 1) }, a, e) || !command(a, o, e)) return false;
	if (!volumePath(vm.node, v, path, e)) return false;
	o.clear();
	if (!onNode(vm.node, shrinkReadArgs(path, f), a, e) || !command(a, o, e) || !parseShrinkRead(o, l, e)) return false;
	l.path = path;
	l.format = f;
	return true;
}
bool Proxmox::shrink(const Vm& vm, const DiskLayout& l, long gb, std::string& e) {
	e = shrinkProblem(l, gb);
	if (!e.empty()) return false;
	const double bytes = gb * 1073741824.0;
	std::string p, b, o;
	Args a;
	if (l.kind == DiskLayout::GPT && !moveGpt(l.head, bytes, p, b)) { e = "Die Partitionstabelle ist beschädigt."; return false; }
	const std::string in = p + b;
	if (!onNode(vm.node, shrinkCutArgs(l.path, l.format, bytes, p.size(), b.size()), a, e) || !command(a, o, e, &in)) return false;
	// Die neue Größe in die Einstellungen übernehmen
	return onNode(vm.node, { "sh", "-c", "qm disk rescan --vmid \"$1\" || qm rescan --vmid \"$1\"", "sh", vm.id.substr(vm.id.find('/') + 1) }, a, e) && command(a, o, e);
}

bool Libvirt::shrinkInfo(const std::string& path, DiskLayout& l, std::string& e) {
	ImageInfo i;
	std::string o;
	if (!imageInfo(path, i, e)) return false;
	if (i.format != "qcow2" && i.format != "raw") { e = "Verkleinern geht nur bei qcow2 und raw. Konvertieren Sie die Festplatte zuerst."; return false; }
	if (i.snapshots) { e = "Die Festplatte enthält Snapshots, die noch die bisherige Größe brauchen. Löschen Sie sie zuerst."; return false; }
	if (!command(shrinkReadArgs(path, i.format), o, e) || !parseShrinkRead(o, l, e)) return false;
	l.path = path;
	l.format = i.format;
	return true;
}
bool Libvirt::shrink(const DiskLayout& l, long gb, std::string& e) {
	e = shrinkProblem(l, gb);
	if (!e.empty()) return false;
	const double bytes = gb * 1073741824.0;
	std::string p, b, o;
	if (l.kind == DiskLayout::GPT && !moveGpt(l.head, bytes, p, b)) { e = "Die Partitionstabelle ist beschädigt."; return false; }
	const std::string in = p + b;
	return command(shrinkCutArgs(l.path, l.format, bytes, p.size(), b.size()), o, e, &in);
}

} // namespace hv
