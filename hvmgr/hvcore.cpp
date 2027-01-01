// hvcore.cpp -- siehe hvcore.h
#include "hvcore.h"

#include <zlib.h>
#include <algorithm>
#include <arpa/inet.h>
#include <boost/json.hpp>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <map>
#include <sstream>
#include <sys/random.h>

namespace hv {

static const char* const URI = "qemu:///system";

static std::string trim(const std::string& s) {
	const size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
	return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}
static std::vector<std::string> lines(const std::string& s) { std::vector<std::string> v; std::istringstream i(s); for (std::string l; std::getline(i, l); ) v.push_back(l); return v; }
static bool starts(const std::string& s, const char* p) { return s.compare(0, strlen(p), p) == 0; }

static Args virsh(Args a) { a.insert(a.begin(), { "env", "LC_ALL=C.UTF-8", "virsh", "-q", "-c", URI }); return a; }

bool Backend::command(const Args& a, std::string& out, std::string& error, const std::string* input) {
	std::string err;
	const int rc = run(a, out, err, input);
	if (rc == 0) return true;
	error.clear();
	for (auto& l : lines(err.empty() ? out : err)) {
		std::string t = trim(l);
		if (starts(t, "error: ")) t = t.substr(7);
		if (!t.empty()) error += (error.empty() ? "" : "\n") + t;
	}
	// Die häufigsten Meldungen auf Deutsch
	auto has = [&](const char* s) { return error.find(s) != std::string::npos; };
	if (has("unsupported for storage type raw")) error = "Eine der Festplatten hat das Format \"raw\". Das kann keine Snapshots speichern.\nWandeln Sie sie unter \"Datenträger bearbeiten\" in qcow2 um.";
	else if (has("Failed to get \"write\" lock") || has("Failed to get shared \"write\" lock")) error = "Die Datei wird gerade von einem anderen Programm oder virtuellen Computer benutzt.";
	else if (has("No space left")) error = "Auf dem Datenträger ist nicht genügend Speicherplatz frei.";
	else if (has("Cannot allocate memory") || has("cannot set up guest memory")) error = "Auf dem Server ist nicht genügend Arbeitsspeicher frei.\n\n" + error;
	else if (has("already exists with uuid")) error = "Es gibt bereits einen virtuellen Computer oder ein Netzwerk mit diesem Namen.";
	if (error.empty()) error = "Der Befehl wurde mit Fehler " + std::to_string(rc) + " beendet.";
	return false;
}

Found probe(const Runner& run) {
	std::string o, e;
	run({ "sh", "-c", "if command -v pvesh >/dev/null && [ -d /etc/pve ]; then echo pve; elif command -v virsh >/dev/null && ls /usr/bin/qemu-system-* >/dev/null 2>&1; then env LC_ALL=C virsh -q -c qemu:///system version >/dev/null 2>&1 && echo virt || echo stopped; else echo none; fi" }, o, e, NULL);
	o = trim(o);
	return o == "pve" ? PROXMOX : o == "virt" ? LIBVIRT : o == "stopped" ? LIBVIRT_STOPPED : NOTHING;
}

// ---------------------------------------------------------------------
// Texte und Prüfungen
// ---------------------------------------------------------------------
std::string phaseText(Phase p) {
	switch (p) {
	case OFF: return "Aus";
	case RUNNING: return "Wird ausgeführt";
	case PAUSED: return "Angehalten";
	case SAVED: return "Gespeichert";
	default: return "Unbekannt";
	}
}
std::string uptimeText(long s) {
	if (s < 0) return "";
	char b[64];
	if (s >= 86400) snprintf(b, sizeof b, "%ld.%02ld:%02ld:%02ld", s / 86400, s / 3600 % 24, s / 60 % 60, s % 60);
	else snprintf(b, sizeof b, "%02ld:%02ld:%02ld", s / 3600, s / 60 % 60, s % 60);
	return b;
}
std::string sizeText(double b) {
	char t[64];
	if (b >= 1099511627776.0) snprintf(t, sizeof t, "%.1f TB", b / 1099511627776.0);
	else if (b >= 1073741824.0) snprintf(t, sizeof t, "%.1f GB", b / 1073741824.0);
	else if (b >= 1048576.0) snprintf(t, sizeof t, "%.0f MB", b / 1048576.0);
	else snprintf(t, sizeof t, "%.0f KB", b / 1024.0);
	for (char* p = t; *p; p++) if (*p == '.') *p = ',';
	return t;
}
std::string randomPassword() {
	static const char C[] = "abcdefghijkmnpqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789";   // 56 Zeichen
	std::string s;
	while (s.size() < 8) { unsigned char b; if (getrandom(&b, 1, 0) == 1 && b < 224) s += C[b % 56]; }   // VNC wertet 8 Zeichen aus
	return s;
}
std::string checkName(const std::string& n) {
	if (trim(n).empty()) return "Geben Sie einen Namen ein.";
	if (n.size() > 100) return "Der Name ist zu lang.";
	if (n[0] == '-' || n[0] == '.') return "Der Name darf nicht mit einem Strich oder Punkt beginnen.";
	for (unsigned char c : n) if (c < 32 || c == 127 || strchr("/\\<>\"'&|*?:", c)) return "Der Name darf keines dieser Zeichen enthalten: / \\ < > \" ' & | * ? :";
	return "";
}
std::string checkPath(const std::string& p) {
	if (p.empty() || p[0] != '/') return "Geben Sie einen vollständigen Pfad ein, der mit / beginnt.";
	if (p.back() == '/') return "Im Pfad fehlt der Dateiname.";
	for (unsigned char c : p) if (c < 32 || c == ',') return "Der Pfad enthält ein ungültiges Zeichen.";
	return "";
}
std::string check(const Config& c, long host) {
	if (c.memory < 16) return "Der Arbeitsspeicher muss mindestens 16 MB betragen.";
	if (host > 0 && c.memory > host) return "Der Server hat nur " + std::to_string(host) + " MB Arbeitsspeicher.";
	if (c.dynamic) {
		if (c.minMemory < 16 || c.minMemory > c.memory) return "Das Minimum muss zwischen 16 MB und dem Arbeitsspeicher beim Start liegen.";
		if (c.maxMemory < c.memory) return "Das Maximum darf nicht kleiner sein als der Arbeitsspeicher beim Start.";
		if (host > 0 && c.maxMemory > host) return "Der Server hat nur " + std::to_string(host) + " MB Arbeitsspeicher.";
		if (c.buffer < 5 || c.buffer > 200) return "Der Puffer muss zwischen 5 und 200 Prozent liegen.";
	}
	for (auto& p : c.com) {
		if (p.type == Com::PIPE && !checkPath(p.target).empty()) return "Geben Sie für den COM-Anschluss den vollständigen Pfad einer Socket-Datei an.";
		if (p.type == Com::TCP) { const size_t k = p.target.rfind(':'); const int n = k == std::string::npos ? 0 : atoi(p.target.c_str() + k + 1); in_addr i; if (n < 1 || n > 65535 || inet_pton(AF_INET, p.target.substr(0, k).c_str(), &i) != 1) return "Geben Sie für den COM-Anschluss Adresse und Port an, zum Beispiel 127.0.0.1:4555."; }
	}
	for (auto& n : c.nics) if (n.vlan < 0 || n.vlan > 4094) return "Die VLAN-ID muss zwischen 1 und 4094 liegen.";
	if (c.generation == 2) for (auto& d : c.disks) if (d.bus == "ide" || d.bus == "fdc") return "Computer der 2. Generation haben nur SCSI-Laufwerke.";
	if (c.cpus < 1 || c.cpus > 240) return "Die Anzahl der Prozessoren ist ungültig.";
	for (auto& d : c.disks) {
		if (d.kind == Disk::HARD && d.path.empty()) return "Für eine Festplatte fehlt die Datei.";
		if (!d.path.empty()) { const std::string e = checkPath(d.path); if (!e.empty()) return e; }
		for (auto& x : c.disks) if (&x != &d && d.kind == Disk::HARD && x.path == d.path) return "Die Datei \"" + d.path + "\" ist zweimal angeschlossen.";
	}
	return "";
}

bool cidr(const std::string& t, unsigned& a, int& bits) {
	const size_t s = t.find('/');
	in_addr i;
	if (s == std::string::npos || inet_pton(AF_INET, t.substr(0, s).c_str(), &i) != 1) return false;
	const std::string b = t.substr(s + 1);
	if (b.empty() || b.size() > 2 || b.find_first_not_of("0123456789") != std::string::npos) return false;
	bits = atoi(b.c_str());
	a = ntohl(i.s_addr);
	return bits >= 8 && bits <= 30;
}
std::string dotted(unsigned a) { return std::to_string(a >> 24) + "." + std::to_string(a >> 16 & 255) + "." + std::to_string(a >> 8 & 255) + "." + std::to_string(a & 255); }

std::string check(const Network& n) {
	const std::string e = checkName(n.name);
	if (!e.empty()) return e;
	if (n.type == Network::EXTERNAL && n.device.empty()) return "Wählen Sie die Netzwerkkarte, an die das Netzwerk angeschlossen wird.";
	if (n.type == Network::INTERNAL || n.type == Network::NAT) {
		unsigned a; int b;
		if (!cidr(n.address, a, b)) return "Geben Sie die Adresse des Servers in diesem Netz mit Netzlänge ein,\nzum Beispiel 192.168.100.1/24.";
		const unsigned mask = ~0u << (32 - b);
		if ((a & ~mask) == 0 || (a & ~mask) == ~mask) return "Diese Adresse ist die Netz- oder Rundsendeadresse. Nehmen Sie zum Beispiel " + dotted((a & mask) + 1) + "/" + std::to_string(b) + ".";
	}
	return "";
}

// ---------------------------------------------------------------------
// Beschreibung eines virtuellen Computers lesen und schreiben
// ---------------------------------------------------------------------
static bool readDom(const xml::Node& d, Config& c) {
	if (d.name != "domain") return false;
	c.id = d.value("uuid");
	c.name = d.value("title").empty() ? d.value("name") : d.value("title");
	c.notes = d.value("description");
	const std::string unit = d.attr("memory", "unit");
	const double m = atof(d.value("memory").c_str());
	c.memory = (long)(unit == "MiB" ? m : unit == "GiB" ? m * 1024 : unit == "b" || unit == "bytes" ? m / 1048576 : m / 1024);
	c.maxMemory = c.minMemory = c.memory;
	if (const xml::Node* os = d.find("os")) {
		const xml::Node* l = os->find("loader");
		if (os->attr("firmware") == "efi" || (l && l->attr("type") == "pflash")) c.generation = 2;
		if (l && l->attr("secure") == "yes") c.secureBoot = true;
		// Mit Startschlüsseln von Microsoft, sonst prüft Secure Boot nichts
		if (const xml::Node* f = os->find("firmware")) for (auto& x : f->kids) if (x.attr("name") == "enrolled-keys") c.secureBoot = x.attr("enabled") == "yes";
	}
	if (const xml::Node* md = d.find("metadata")) if (const xml::Node* i = md->find("ice2k:hvmgr")) {
		const std::string st = i->attr("stop"), mn = i->attr("min");
		c.stop = st == "save" ? Config::STOP_SAVE : st == "off" ? Config::STOP_OFF : st == "shutdown" ? Config::STOP_SHUTDOWN : Config::STOP_DEFAULT;
		if (!mn.empty()) {	// <memory> ist die Obergrenze, der Startwert steht bei uns: libvirt ändert <currentMemory> im Betrieb
			c.dynamic = true;
			c.minMemory = atol(mn.c_str());
			c.memory = std::max(16L, atol(i->attr("start").c_str()));
			c.buffer = atoi(i->attr("buffer").c_str());
		}
	}
	c.cpus = atoi(d.value("vcpu").c_str());
	if (const xml::Node* os = d.find("os")) c.nvram = os->value("nvram");
	c.display.clear();
	c.localtime = d.attr("clock", "offset") == "localtime";
	const xml::Node* dev = d.find("devices");
	if (!dev) return true;
	std::vector<std::pair<int, std::string> > order;
	int n = 0, nn = 0;
	auto ordered = [&](const xml::Node& x, const char* what) { const std::string o = x.attr("boot", "order"); if (!o.empty()) order.emplace_back(atoi(o.c_str()), what); };
	for (auto& x : dev->kids) {
		if (x.name == "disk") {
			Disk k;
			k.node = n++;
			const std::string t = x.attr("device");
			k.kind = t == "cdrom" ? Disk::DVD : t == "floppy" ? Disk::FLOPPY : Disk::HARD;
			k.bus = x.attr("target", "bus");
			k.dev = x.attr("target", "dev");
			if (const xml::Node* s = x.find("source")) for (const char* a : { "file", "dev", "dir", "volume", "name" }) if (k.path.empty()) k.path = s->attr(a);
			k.shared = x.find("shareable") != NULL;
			k.serial = x.value("serial");
			c.disks.push_back(k);
			ordered(x, k.kind == Disk::DVD ? "cdrom" : k.kind == Disk::FLOPPY ? "fd" : "hd");
		} else if (x.name == "interface") {
			Nic i;
			i.node = nn++;
			i.model = x.attr("model", "type");
			i.mac = x.attr("mac", "address");
			if (const xml::Node* s = x.find("source")) { i.network = s->attr("network"); i.bridge = s->attr(x.attr("type") == "direct" ? "dev" : "bridge"); }
			// Kabel gezogen: Das Netzwerk bleibt eingetragen, zählt hier aber nicht
			if (x.attr("link", "state") == "down") i.network = i.bridge = "";
			if (const xml::Node* v = x.find("vlan")) i.vlan = atoi(v->attr("tag", "id").c_str());
			c.nics.push_back(i);
			ordered(x, "network");
		} else if (x.name == "channel" && x.attr("target", "name") == "org.qemu.guest_agent.0") c.agent = true;
		else if (x.name == "tpm") c.tpm = true;
		else if (x.name == "graphics" && (c.display.empty() || x.attr("type") == "vnc")) c.display = x.attr("type");
		else if (x.name == "sound") c.sound = true;
		else if (x.name == "serial") {
			const int p = atoi(x.attr("target", "port").c_str());
			if (p < 0 || p > 1) continue;
			const std::string t = x.attr("type");
			c.com[p].type = t == "unix" ? Com::PIPE : t == "tcp" ? Com::TCP : Com::OTHER;
			c.com[p].target = t == "unix" ? x.attr("source", "path") : t == "tcp" ? x.attr("source", "host") + ":" + x.attr("source", "service") : t;
		}
	}
	if (const xml::Node* os = d.find("os")) for (auto& b : os->kids) if (b.name == "boot") c.boot.push_back(b.attr("dev"));
	std::stable_sort(order.begin(), order.end(), [](const std::pair<int, std::string>& a, const std::pair<int, std::string>& b) { return a.first < b.first; });
	if (c.boot.empty()) for (auto& o : order) if (std::find(c.boot.begin(), c.boot.end(), o.second) == c.boot.end()) c.boot.push_back(o.second);
	for (const char* b : { "cdrom", "hd", "network", "fd" }) if (std::find(c.boot.begin(), c.boot.end(), b) == c.boot.end()) c.boot.push_back(b);
	return true;
}

bool readConfig(const std::string& text, Config& c) {
	xml::Node d;
	if (!xml::parse(text, d)) return false;
	c = Config();
	c.xml = text;
	return readDom(d, c);
}

static void writeDisk(xml::Node& x, const Disk& k, const std::string& format) {
	const bool block = starts(k.path, "/dev/");
	const std::string was = x.attr("source", "file").empty() ? x.attr("source", "dev") : x.attr("source", "file");
	x.set("device", k.kind == Disk::DVD ? "cdrom" : k.kind == Disk::FLOPPY ? "floppy" : "disk");
	if (was != k.path || x.attr("type").empty()) {
		x.set("type", block ? "block" : "file");
		x.drop("source");
		x.drop("backingStore");
		if (!k.path.empty()) x.add("source").set(block ? "dev" : "file", k.path);
		xml::Node& d = x.get("driver");
		d.set("name", "qemu");
		d.set("type", k.kind == Disk::HARD && !format.empty() ? format : "raw");
	}
	xml::Node& t = x.get("target");
	if (t.attr("dev") != k.dev || t.attr("bus") != k.bus) { x.drop("address"); t.set("dev", k.dev); t.set("bus", k.bus); }
	if (k.kind == Disk::DVD && !x.find("readonly")) x.add("readonly");
	// Ohne Zwischenspeicher, sonst sieht ein Computer nicht, was der andere schreibt
	if (k.shared && !x.find("shareable")) { x.add("shareable"); x.get("driver").set("cache", "none"); x.get("driver").set("type", "raw"); }
	if (!k.serial.empty() && x.value("serial") != k.serial) x.get("serial").setText(k.serial);
}

static void writeNic(xml::Node& x, const Nic& n) {
	const bool down = x.attr("link", "state") == "down";
	const std::string net = x.attr("source", "network"), dev = x.attr("type") == "direct" ? x.attr("source", "dev") : x.attr("source", "bridge");
	if (n.network.empty() && n.bridge.empty()) {
		// Nicht verbunden: Die Karte bleibt eingebaut, das Kabel ist gezogen. Das
		// alte Netzwerk bleibt stehen, sonst ginge der Wechsel nicht im Betrieb.
		if (x.attr("type").empty()) x.set("type", "user");
		if (!down) { x.drop("link"); x.add("link").set("state", "down"); }
	} else {
		if (down) x.drop("link");
		if (net != n.network || dev != n.bridge || x.attr("type").empty()) {
			x.drop("source");
			x.drop("target");
			if (!n.network.empty()) { x.set("type", "network"); x.add("source").set("network", n.network); }
			else { x.set("type", "bridge"); x.add("source").set("bridge", n.bridge); }
		}
	}
	const int was = x.find("vlan") ? atoi(x.find("vlan")->attr("tag", "id").c_str()) : 0;
	if (was != n.vlan) { x.drop("vlan"); if (n.vlan) x.add("vlan").add("tag").set("id", std::to_string(n.vlan)); }
	if (!n.mac.empty()) x.get("mac").set("address", n.mac);
	if (x.attr("model", "type") != n.model) { x.drop("address"); x.get("model").set("type", n.model); }
}

static std::string formatOf(const std::string& p) {
	auto ends = [&](const char* e) { return p.size() > strlen(e) && p.compare(p.size() - strlen(e), std::string::npos, e) == 0; };
	return ends(".qcow2") ? "qcow2" : ends(".vhdx") ? "vhdx" : ends(".vhd") ? "vpc" : ends(".vmdk") ? "vmdk" : ends(".vdi") ? "vdi" : "raw";
}

// Die Firmware sucht libvirt selbst aus; hier steht nur, was sie können soll.
// Der Variablenspeicher gehört zur alten Firmware und wird neu angelegt.
static void firmware(xml::Node& d, bool secure) {
	xml::Node& os = d.get("os");
	for (const char* k : { "loader", "nvram", "firmware" }) os.drop(k);
	os.set("firmware", "efi");
	xml::Node& f = os.add("firmware");
	for (const char* n : { "secure-boot", "enrolled-keys" }) { xml::Node& x = f.add("feature"); x.set("enabled", secure ? "yes" : "no"); x.set("name", n); }
	if (secure) d.get("features").get("smm").set("state", "on");
	else d.get("features").drop("smm");
}

std::string writeConfig(const Config& c) {
	xml::Node d;
	Config was;
	if (!xml::parse(c.xml, d) || !readDom(d, was)) return "";
	if (c.name != was.name) { if (c.name == d.value("name")) d.drop("title"); else d.get("title").setText(c.name); }
	if (c.notes != was.notes) { if (c.notes.empty()) d.drop("description"); else d.get("description").setText(c.notes); }
	if (c.memory != was.memory || c.dynamic != was.dynamic || (c.dynamic && c.maxMemory != was.maxMemory)) {
		d.drop("currentMemory");
		xml::Node& m = d.get("memory");
		m.set("unit", "MiB");
		m.setText(std::to_string(c.dynamic ? c.maxMemory : c.memory));
		if (c.dynamic) { xml::Node& n = d.get("currentMemory"); n.set("unit", "MiB"); n.setText(std::to_string(c.memory)); }
	}
	if (c.dynamic != was.dynamic || c.stop != was.stop || (c.dynamic && (c.memory != was.memory || c.minMemory != was.minMemory || c.buffer != was.buffer))) {
		xml::Node& md = d.get("metadata");
		md.drop("ice2k:hvmgr");
		if (c.dynamic || c.stop != Config::STOP_DEFAULT) {
			xml::Node& i = md.add("ice2k:hvmgr");
			i.set("xmlns:ice2k", "https://github.com/zwiebelchen/dnsmgr/hvmgr");
			if (c.stop != Config::STOP_DEFAULT) i.set("stop", c.stop == Config::STOP_SAVE ? "save" : c.stop == Config::STOP_OFF ? "off" : "shutdown");
			if (c.dynamic) { i.set("min", std::to_string(c.minMemory)); i.set("start", std::to_string(c.memory)); i.set("buffer", std::to_string(c.buffer)); }
		}
	}
	if (c.generation == 2 && c.secureBoot != was.secureBoot) firmware(d, c.secureBoot);
	if (c.generation == 2 && !c.nvram.empty() && c.nvram != was.nvram && c.secureBoot == was.secureBoot) d.get("os").get("nvram").setText(c.nvram);
	if (c.cpus != was.cpus) {
		d.get("vcpu").setText(std::to_string(c.cpus));
		d.get("vcpu").unset("current");
		// Eine feste Aufteilung in Sockel und Kerne passt nicht mehr
		if (xml::Node* cpu = d.find("cpu")) cpu->drop("topology");
	}
	if (c.localtime != was.localtime) d.get("clock").set("offset", c.localtime ? "localtime" : "utc");
	if (c.boot != was.boot) {
		xml::Node& os = d.get("os");
		os.drop("boot");
		for (auto& b : c.boot) os.add("boot").set("dev", b);
		for (auto& x : d.get("devices").kids) x.drop("boot");      // beides zugleich lehnt libvirt ab
	}
	xml::Node& dev = d.get("devices");
	std::vector<xml::Node> keep;
	int n = 0, nn = 0;
	for (auto& x : dev.kids) {
		if (x.name == "disk") {
			const int i = n++;
			auto k = std::find_if(c.disks.begin(), c.disks.end(), [&](const Disk& k) { return k.node == i; });
			if (k == c.disks.end()) continue;
			writeDisk(x, *k, formatOf(k->path));
		} else if (x.name == "interface") {
			const int i = nn++;
			auto k = std::find_if(c.nics.begin(), c.nics.end(), [&](const Nic& k) { return k.node == i; });
			if (k == c.nics.end()) continue;
			writeNic(x, *k);
		} else if (!c.agent && was.agent && x.name == "channel" && x.attr("target", "name") == "org.qemu.guest_agent.0") continue;
		keep.push_back(x);
	}
	dev.kids = keep;
	for (int p = 0; p < 2; p++) if (!(c.com[p] == was.com[p])) {
		for (auto x = dev.kids.begin(); x != dev.kids.end(); ) {
			// <console type='pty'> ist nur ein zweiter Name für COM 1
			const bool mine = (x->name == "serial" && atoi(x->attr("target", "port").c_str()) == p) || (p == 0 && x->name == "console" && x->attr("target", "type") != "virtio");
			if (mine) x = dev.kids.erase(x); else ++x;
		}
		if (c.com[p].type != Com::PIPE && c.com[p].type != Com::TCP) continue;
		xml::Node& x = dev.add("serial");
		xml::Node& o = x.add("source");
		o.set("mode", "bind");
		if (c.com[p].type == Com::PIPE) { x.set("type", "unix"); o.set("path", c.com[p].target); }
		else {
			const size_t k = c.com[p].target.rfind(':');
			x.set("type", "tcp");
			o.set("host", c.com[p].target.substr(0, k));
			o.set("service", c.com[p].target.substr(k + 1));
			x.add("protocol").set("type", "telnet");
		}
		x.add("target").set("port", std::to_string(p));
	}
	if (c.display != was.display && (c.display == "vnc" || c.display == "spice")) {
		std::string pw;
		for (auto& x : dev.kids) if (x.name == "graphics") pw = x.attr("passwd");
		dev.drop("graphics");
		xml::Node& g = dev.add("graphics");
		g.set("type", c.display); g.set("port", "-1"); g.set("autoport", "yes"); g.set("listen", "127.0.0.1");
		g.set("passwd", pw.empty() ? randomPassword() : pw);
		if (c.display == "spice") { g.add("image").set("compression", "off"); }
	}
	if (c.sound != was.sound || (c.sound && c.display != was.display)) {
		dev.drop("sound");
		dev.drop("audio");
		if (c.sound) {
			dev.add("sound").set("model", "ich9");
			// Zu hören ist der Ton nur über SPICE; sonst bleibt die Karte stumm
			xml::Node& a = dev.add("audio");
			a.set("id", "1"); a.set("type", c.display == "spice" ? "spice" : "none");
		}
	}
	if (c.tpm && !was.tpm) {
		xml::Node& t = dev.add("tpm");
		t.set("model", "tpm-crb");
		xml::Node& b = t.add("backend");
		b.set("type", "emulator");
		b.set("version", "2.0");
	} else if (!c.tpm && was.tpm) dev.drop("tpm");
	bool scsi = false;
	for (auto& k : c.disks) {
		scsi = scsi || k.bus == "scsi";
		if (k.node < 0) writeDisk(dev.add("disk"), k, formatOf(k.path));
	}
	for (auto& k : c.nics) if (k.node < 0) writeNic(dev.add("interface"), k);
	bool have = false;
	for (auto& x : dev.kids) if (x.name == "controller" && x.attr("type") == "scsi") have = true;
	if (scsi && !have) { xml::Node& s = dev.add("controller"); s.set("type", "scsi"); s.set("model", "virtio-scsi"); }
	if (c.agent && !was.agent) {
		xml::Node& a = dev.add("channel");
		a.set("type", "unix");
		xml::Node& t = a.add("target");
		t.set("type", "virtio");
		t.set("name", "org.qemu.guest_agent.0");
	}
	return xml::dump(d);
}

// Bauart wie die der ersten Generation bei Hyper-V: BIOS und IDE, dazu
// virtio für alles, was dort "synthetisch" heißt.
std::string newDomain(const Config& c, bool kvm, const std::string& pw) {
	const std::string base = std::string("<domain type='") + (kvm ? "kvm" : "qemu") + "'><name>" + xml::escape(c.name) + "</name>"
		"<memory unit='MiB'>16</memory><vcpu>0</vcpu>"
		"<os" + (c.generation == 2 ? " firmware='efi'" : "") + "><type arch='x86_64' machine='" + (c.generation == 2 ? "q35" : "pc") + "'>hvm</type></os><features><acpi/><apic/></features>" +
		(kvm ? "<cpu mode='host-model'/>" : "") +
		"<clock offset='utc'/><on_poweroff>destroy</on_poweroff><on_reboot>restart</on_reboot><on_crash>destroy</on_crash>"
		"<devices><input type='tablet' bus='usb'/>"
		// Nur über den Server selbst erreichbar; das Kennwort hält dort andere Benutzer fern
		"<graphics type='vnc' port='-1' autoport='yes' listen='127.0.0.1' passwd='" + xml::escape(pw) + "'/>"
		"<video><model type='vga'/></video><memballoon model='virtio'/></devices></domain>";
	Config n = c;
	n.xml = base;
	if (n.generation == 2) {
		xml::Node d;
		xml::parse(n.xml, d);
		firmware(d, n.secureBoot);
		n.xml = xml::dump(d);
	}
	if (n.boot.empty()) n.boot = { "cdrom", "hd", "network", "fd" };
	std::string x = writeConfig(n);
	// Die Startreihenfolge entspricht der Vorgabe und stünde sonst nicht da
	if (x.find("<boot ") == std::string::npos) {
		xml::Node d;
		xml::parse(x, d);
		for (auto& b : n.boot) d.get("os").add("boot").set("dev", b);
		x = xml::dump(d);
	}
	return x;
}

// Alles, was zwei Computer nicht gemeinsam haben dürfen, wird neu; der Rest bleibt
std::string cloneXml(const std::string& text, const std::string& name, const std::string& uuid, const std::map<std::string, std::string>& files, const std::string& nvram, std::vector<std::string>& w) {
	xml::Node d;
	if (!xml::parse(text, d) || d.name != "domain") return "";
	d.unset("id");
	for (const char* k : { "title", "hwuuid" }) d.drop(k);
	d.get("name").setText(name);
	d.get("uuid").setText(uuid);
	if (xml::Node* g = d.find("genid")) g->setText("");      // libvirt würfelt; Windows erkennt daran die Kopie
	if (xml::Node* s = d.find("sysinfo")) if (xml::Node* y = s->find("system")) for (auto& x : y->kids) if (x.name == "entry" && x.attr("name") == "uuid") x.setText(uuid);
	xml::Node* os = d.find("os");
	if (xml::Node* n = os ? os->find("nvram") : NULL) {
		if (nvram.empty()) os->drop("nvram");
		else if (xml::Node* s = n->find("source")) s->set("file", nvram);
		else n->setText(nvram);
	}
	xml::Node& dev = d.get("devices");
	bool shared = false, passed = false, port = false;
	for (auto& x : dev.kids) {
		if (x.name == "disk") {
			if (x.attr("device") == "floppy") { x.drop("source"); continue; }       // beschreibbar, geht nur einmal
			const auto f = files.find(x.attr("target", "dev"));
			if (f == files.end()) { shared = shared || x.find("shareable"); continue; }
			x.set("type", "file");
			for (const char* k : { "source", "backingStore", "mirror" }) x.drop(k);
			x.add("source").set("file", f->second);
			x.get("driver").set("name", "qemu");
			x.get("driver").set("type", "qcow2");
		} else if (x.name == "interface") { x.drop("mac"); x.drop("target"); }
		else if (x.name == "graphics") {
			if (!x.attr("passwd").empty()) x.set("passwd", randomPassword());
			if (x.attr("autoport") == "no" || (x.attr("autoport").empty() && atoi(x.attr("port").c_str()) > 0)) {
				x.set("port", "-1"); x.set("autoport", "yes"); x.unset("tlsPort");
				port = true;
			}
		} else if (x.name == "channel") {
			if (xml::Node* s = x.find("source")) if (s->attr("path").find("/channel/target/") != std::string::npos) x.drop("source");
		} else if (x.name == "hostdev") passed = true;
	}
	for (int p = 0; p < 2; p++) for (auto x = dev.kids.begin(); x != dev.kids.end(); ++x) {
		const std::string t = x->attr("type");
		if (x->name != "serial" || atoi(x->attr("target", "port").c_str()) != p || (t != "unix" && t != "tcp")) continue;
		w.push_back("COM " + std::to_string(p + 1) + " ist bei der Kopie nicht verbunden, weil das Original den Anschluss benutzt.");
		dev.kids.erase(x);
		// Zu COM 1 gehört ein gleichartiges <console>, das sonst denselben Socket öffnet
		for (auto y = dev.kids.begin(); p == 0 && y != dev.kids.end(); ) {
			if (y->name == "console" && y->attr("target", "type") != "virtio") y = dev.kids.erase(y); else ++y;
		}
		break;
	}
	if (shared) w.push_back("Gemeinsam benutzte Festplatten werden nicht kopiert. Original und Kopie greifen auf dieselbe zu.");
	if (passed) w.push_back("Durchgereichte Geräte (USB, PCI) stehen auch bei der Kopie. Beide zugleich können sie nicht benutzen.");
	if (port) w.push_back("Der feste Anschluss für den Bildschirm wird bei der Kopie automatisch vergeben.");
	return xml::dump(d);
}

// Plätze: IDE 0 = hda, hdb; IDE 1 = hdc, hdd; SCSI = sda ...
std::string freeDev(const Config& c, const std::string& bus, int controller) {
	auto used = [&](const std::string& d) { for (auto& k : c.disks) if (k.dev == d) return true; return false; };
	const std::string pre = bus == "ide" ? "hd" : bus == "fdc" ? "fd" : bus == "virtio" ? "vd" : "sd";
	const int first = bus == "ide" ? controller * 2 : 0, last = bus == "ide" ? first + 2 : bus == "fdc" ? 1 : 26;
	for (int i = first; i < last; i++) { const std::string d = pre + (char)('a' + i); if (!used(d)) return d; }
	return "";
}

// ---------------------------------------------------------------------
// libvirt: Computer
// ---------------------------------------------------------------------
bool Libvirt::list(std::vector<Vm>& out, std::string& error) {
	static const char* const SCRIPT =
		"export LC_ALL=C.UTF-8; v='virsh -q -c qemu:///system'\n"
		"$v list --all --uuid --name || exit 1\n"
		"echo '@@saved'; $v list --all --with-managed-save --name\n"
		"echo '@@stats'; $v domstats --state --cpu-total --balloon\n"
		"echo '@@up'; for p in /run/libvirt/qemu/*.pid; do n=${p##*/}; n=${n%.pid}; [ \"$n\" = driver ] && continue; i=$(cat \"$p\" 2>/dev/null) && echo \"$(ps -o etimes= -p \"$i\" 2>/dev/null) $n\"; done\n"
		"echo '@@title'; grep -H -m1 '^  <title>' /etc/libvirt/qemu/*.xml 2>/dev/null\n"
		"echo '@@host'; nproc; sed -n 's/^MemTotal: *\\([0-9]*\\).*/\\1/p' /proc/meminfo; [ -e /dev/kvm ] && echo kvm\n"
		"exit 0";
	std::string o;
	out.clear();
	if (!command({ "sh", "-c", SCRIPT }, o, error)) return false;
	std::string part, cur;
	std::vector<Vm> v;
	std::map<std::string, double> cpu;
	std::vector<std::string> names;      // so heißt der Computer bei libvirt
	auto at = [&](const std::string& n) -> Vm* { for (size_t i = 0; i < names.size(); i++) if (names[i] == n) return &v[i]; return NULL; };
	int h = 0;
	for (auto& raw : lines(o)) {
		const std::string l = trim(raw);
		if (starts(l, "@@")) { part = l.substr(2); continue; }
		if (l.empty()) continue;
		if (part.empty()) {
			if (l.size() < 38) continue;
			Vm m;
			m.id = l.substr(0, 36);
			m.name = trim(l.substr(36));
			v.push_back(m);
			names.push_back(m.name);
		} else if (part == "saved") { if (Vm* m = at(l)) m->phase = SAVED; }
		else if (part == "stats") {
			if (starts(l, "Domain: '")) { cur = l.substr(9, l.size() - 10); continue; }
			Vm* m = at(cur);
			const size_t e = l.find('=');
			if (!m || e == std::string::npos) continue;
			const std::string k = l.substr(0, e), x = l.substr(e + 1);
			if (k == "state.state") {
				const int s = atoi(x.c_str());         // virDomainState
				if (s == 1 || s == 2 || s == 4) m->phase = RUNNING;
				else if (s == 3 || s == 7) m->phase = PAUSED;
				else if (s == 6) m->phase = OTHER;
			} else if (k == "cpu.time") cpu[m->id] = atof(x.c_str()) / 1e9;
			else if (k == "balloon.current") m->memory = atol(x.c_str()) / 1024;
		} else if (part == "up") {
			const size_t e = l.find(' ');
			if (e != std::string::npos) if (Vm* m = at(l.substr(e + 1))) m->uptime = atol(l.c_str());
		} else if (part == "title") {
			const size_t a = l.find(".xml:"), b = l.find("<title>"), c = l.find("</title>"), s = l.rfind('/', a);
			if (a != std::string::npos && b != std::string::npos && c != std::string::npos && s != std::string::npos)
				if (Vm* m = at(l.substr(s + 1, a - s - 1))) m->name = xml::unescape(l.substr(b + 7, c - b - 7));
		} else if (part == "host") {
			if (l == "kvm") kvm = true;
			else if (h++ == 0) hostCpus = std::max(1, atoi(l.c_str()));
			else hostMemory = atol(l.c_str()) / 1024;
		}
	}
	const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
	std::vector<Sample> next;
	for (auto& m : v) {
		if (m.phase != RUNNING && m.phase != PAUSED) { m.memory = 0; m.uptime = -1; continue; }
		for (auto& s : samples) if (s.id == m.id && now > s.at && cpu[m.id] >= s.cpu) m.cpu = std::min(100, (int)std::lround((cpu[m.id] - s.cpu) / (now - s.at) / hostCpus * 100));
		next.push_back(Sample{ m.id, cpu[m.id], now });
	}
	samples = next;
	std::sort(v.begin(), v.end(), [](const Vm& a, const Vm& b) { return strcasecmp(a.name.c_str(), b.name.c_str()) < 0; });
	out = v;
	return true;
}

bool Libvirt::power(const Vm& vm, Action a, std::string& e) {
	static const char* const V[] = { "start", "shutdown", "destroy", "managedsave", "suspend", "resume", "reset", "managedsave-remove", "reboot" };
	if (a == START && !startNetworks(vm.id, e)) return false;
	return command(virsh({ V[a], vm.id }), e);
}

// Ein Computer startet nicht, solange eines seiner Netzwerke steht ("network
// 'default' is not active"). Debian legt "default" an, startet es aber nicht.
bool Libvirt::startNetworks(const std::string& id, std::string& e) {
	dhcpBusy.clear();
	Config c;
	std::vector<Network> all;
	if (!config(id, c, e) || !networks(all, e)) return false;
	for (auto& k : c.nics) for (auto& n : all) if (n.name == k.network && !k.network.empty()) {
		bool up = n.active || command(virsh({ "net-start", n.uuid }), e);
		if (!up && e.find("DHCP server socket") != std::string::npos) {
			std::string x;
			if (dropDhcp(n.name, x) && command(virsh({ "net-start", n.uuid }), x)) {
				if (ownDhcp(n, true, x)) up = true;
				else {                                  // wie vorher, der Aufrufer fragt
					std::string i, o2;
					command(virsh({ "net-destroy", n.uuid }), i);
					Network b = n;
					b.dhcp = true;
					const std::string t = networkXml(b);
					command(virsh({ "net-define", "/dev/stdin" }), o2, i, &t);
				}
			}
		}
		if (!up) {
			std::string why = "Das virtuelle Netzwerk \"" + n.name + "\" konnte nicht gestartet werden.\n\n" + trim(e);
			if (e.find("DHCP server socket") != std::string::npos) {
				dhcpBusy = n.name;
				why += "\n\nAuf dem Server läuft schon ein DHCP-Server (z.B. Kea aus der DHCP-Verwaltung). Schalten Sie im Manager für virtuelle Netzwerke bei diesem Netzwerk die Adressvergabe über DHCP ab.";
			}
			else if (e.find("Cannot check dnsmasq") != std::string::npos || e.find("cannot execute") != std::string::npos) why += "\n\nEs fehlt vermutlich das Programm dnsmasq: sudo apt install dnsmasq-base";
			else if (e.find("already in use") != std::string::npos) why += "\n\nDer Adressbereich ist schon vergeben. Ändern Sie ihn im Manager für virtuelle Netzwerke.";
			e = why;
			return false;
		}
		// auch nach einem Neustart des Servers, sonst scheitert dort der
		// automatische Start des Computers
		std::string ignored;
		if (!n.autostart) command(virsh({ "net-autostart", n.uuid }), ignored);
		n.active = n.autostart = true;
	}
	return true;
}

bool Libvirt::dropDhcp(const std::string& network, std::string& e) {
	return command({ "sh", "-c", "export LC_ALL=C.UTF-8; v='virsh -q -c qemu:///system'; x=$($v net-dumpxml --inactive \"$1\") && printf '%s\\n' \"$x\" | sed '/<dhcp>/,/<\\/dhcp>/d' | $v net-define /dev/stdin", "sh", network }, e);
}

bool Libvirt::config(const std::string& id, Config& c, std::string& e) {
	std::string o, a;
	if (!command(virsh({ "dumpxml", "--inactive", "--security-info", id }), o, e)) return false;
	if (!readConfig(o, c)) { e = "Die Beschreibung des virtuellen Computers ist nicht lesbar."; return false; }
	if (!command(virsh({ "dominfo", id }), a, e)) return false;
	for (auto& l : lines(a)) if (starts(l, "Autostart:")) c.autostart = l.find("enable") != std::string::npos;
	return true;
}

bool Libvirt::save(const Config& old, const Config& now, bool running, std::string& e) {
	std::string o;
	Config c = now;
	c.xml = old.xml;
	// Nicht der Dateiname zählt, sondern was die Datei wirklich ist
	xml::Node d;
	const std::string t = writeConfig(c);
	if (t.empty() || !xml::parse(t, d)) { e = "Die Änderungen passen nicht zur Beschreibung des virtuellen Computers."; return false; }
	xml::Node was;
	xml::parse(old.xml, was);
	std::vector<std::string> known;
	if (const xml::Node* dv = was.find("devices")) for (auto& x : dv->kids) if (x.name == "disk") known.push_back(x.attr("source", "file"));
	for (auto& x : d.get("devices").kids) if (x.name == "disk" && x.attr("device") == "disk" && !x.attr("source", "file").empty()) {
		if (std::find(known.begin(), known.end(), x.attr("source", "file")) != known.end()) continue;
		ImageInfo i;
		if (!imageInfo(x.attr("source", "file"), i, e)) return false;
		x.get("driver").set("type", i.format);
	}
	const std::string text = xml::dump(d);
	if (!command(virsh({ "define", "/dev/stdin" }), o, e, &text)) return false;
	if (!hostService(now, e)) return false;
	if (now.autostart && !old.autostart && !startNetworks(now.id, e)) return false;
	if (old.autostart != now.autostart) { Args a = virsh({ "autostart", now.id }); if (!now.autostart) a.push_back("--disable"); if (!command(a, e)) return false; }
	if (running) for (auto& k : now.disks) if (k.kind != Disk::HARD) for (auto& w : old.disks) if (w.node == k.node && w.path != k.path) {
		Args a = virsh({ "change-media", now.id, k.dev, "--live", "--force" });
		if (k.path.empty()) a.push_back("--eject"); else { a.push_back("--update"); a.push_back("--source"); a.push_back(k.path); }
		if (!command(a, e)) return false;
	}
	if (running) for (auto& k : now.nics) for (auto& w : old.nics) if (w.node == k.node && k.node >= 0 && (w.network != k.network || w.bridge != k.bridge || w.vlan != k.vlan)) {
		int i = 0;
		for (auto& x : d.get("devices").kids) if (x.name == "interface" && i++ == k.node) {
			// Adresse und Alias der laufenden Karte kennt nur libvirt
			xml::Node y = x;
			y.drop("address");
			const std::string text2 = xml::dump(y);
			o.clear();
			if (command(virsh({ "update-device", now.id, "/dev/stdin", "--live" }), o, e, &text2)) break;
			e = "Die Einstellung ist gespeichert, lässt sich im Betrieb aber nicht umstellen. Sie gilt nach dem nächsten Ausschalten und Starten.\n\n" + e;
			return false;
		}
	}
	return true;
}

// Dynamischer Arbeitsspeicher und automatische Stoppaktion je Computer: Beides
// kann libvirt nicht. Der Dienst läuft auf dem Server, auch ohne dieses Programm.
static const char HVHOST[] = R"PY(#!/usr/bin/python3
# ice2k-hvhost -- Zusatzdienst des Hyper-V-Managers von ice2k
# Von ice2k (hvmgr) angelegt; Aenderungen gehen beim naechsten Speichern verloren.
import re, subprocess, sys, time
import xml.etree.ElementTree as ET

NS = "{https://github.com/zwiebelchen/dnsmgr/hvmgr}hvmgr"


def virsh(*a):
    p = subprocess.run(("virsh", "-q", "-c", "qemu:///system") + a, capture_output=True, text=True, errors="replace", env={"LC_ALL": "C", "PATH": "/usr/sbin:/usr/bin:/sbin:/bin"})
    return p.stdout if p.returncode == 0 else None


def computers():
    for u in (virsh("list", "--uuid") or "").split():
        x = virsh("dumpxml", u)
        if x:
            d = ET.fromstring(x)
            i = d.find("metadata/" + NS)
            if i is not None:
                yield u, d, i


def host_free():
    m = re.search(r"MemAvailable:\s+(\d+)", open("/proc/meminfo").read())
    return int(m.group(1)) if m else 0


def target(stats, lo, hi, buffer, free):
    """Neue Groesse in KiB oder None; stats: dommemstat, alles in KiB"""
    actual, avail = stats.get("actual"), stats.get("available")
    usable = stats.get("usable", stats.get("unused"))
    if not actual or not avail or usable is None:
        return None                              # Gast ohne Balloon-Treiber
    used = max(0, avail - usable)
    want = int(used * (1 + buffer / 100.0)) + max(0, actual - avail)
    want = min(hi, max(lo, want))
    if want < actual:
        want = max(want, int(actual * 0.9))      # langsam abgeben, sofort zuteilen
    else:
        want = min(want, actual + max(0, free - 512 * 1024))
    return want if abs(want - actual) > actual * 0.03 or want in (lo, hi) and want != actual else None


def balance(asked):
    for u, d, i in computers():
        if not i.get("min"):
            continue
        if u not in asked:
            virsh("dommemstat", u, "--period", "5", "--live")
            asked.add(u)
        st = {k: int(v) for k, v in re.findall(r"^(\w+) (\d+)$", virsh("dommemstat", u) or "", re.M)}
        m = d.find("memory")
        hi = int(m.text) * {"KiB": 1, "MiB": 1024, "GiB": 1048576}.get(m.get("unit", "KiB"), 1)
        t = target(st, int(i.get("min")) * 1024, hi, int(i.get("buffer", "20")), host_free())
        if t:
            virsh("setmem", u, str(t), "--live")


def stop():
    s = subprocess.run(["systemctl", "is-system-running"], capture_output=True, text=True).stdout.strip()
    if s != "stopping" and "--force" not in sys.argv:
        return                                   # nur der Dienst endet, nicht der Server
    wait = []
    for u, d, i in list(computers()):
        a = i.get("stop")
        if a == "save":
            virsh("managedsave", u)
        elif a == "off":
            virsh("destroy", u)
        elif a == "shutdown":
            virsh("shutdown", u)
            wait.append(u)
    end = time.time() + 120
    while wait and time.time() < end:
        time.sleep(2)
        on = (virsh("list", "--uuid") or "").split()
        wait = [u for u in wait if u in on]
    for u in wait:
        virsh("managedsave", u)                  # reagiert nicht: lieber speichern als ausschalten


if __name__ == "__main__":
    if sys.argv[1:2] == ["stop"]:
        stop()
    else:
        asked = set()
        while True:
            balance(asked)
            time.sleep(10)
)PY";
static const char HVHOST_INSTALL[] = R"SH(set -e
f=/usr/local/lib/ice2k/ice2k-hvhost; u=/etc/systemd/system/ice2k-hvhost.service
mkdir -p /usr/local/lib/ice2k
cat > "$f.neu"
if [ -e "$u" ] && cmp -s "$f.neu" "$f"; then rm -f "$f.neu"; exit 0; fi
chmod 755 "$f.neu"; mv "$f.neu" "$f"
cat > "$u" <<END
# Von ice2k (hvmgr) angelegt
[Unit]
Description=Hyper-V-Manager: dynamischer Arbeitsspeicher und Stoppaktion
# Beim Herunterfahren vor diesen beiden an der Reihe
After=libvirtd.service libvirt-guests.service

[Service]
ExecStart=/usr/bin/python3 $f run
ExecStop=/usr/bin/python3 $f stop
TimeoutStopSec=10min
Restart=on-failure
RestartSec=30

[Install]
WantedBy=multi-user.target
END
[ -d /run/systemd/system ] || exit 0
systemctl daemon-reload
systemctl enable -q ice2k-hvhost.service
systemctl restart ice2k-hvhost.service
)SH";
bool Libvirt::hostService(const Config& c, std::string& e) {
	if (!c.dynamic && c.stop == Config::STOP_DEFAULT) return true;
	std::string o;
	const std::string t = HVHOST;
	return command({ "sh", "-c", HVHOST_INSTALL }, o, e, &t);
}

bool Libvirt::insert(const std::string& id, const std::string& dev, const std::string& path, std::string& e) {
	Config c;
	if (!config(id, c, e)) return false;
	Config n = c;
	for (auto& k : n.disks) if (k.dev == dev) k.path = path;
	std::string o;
	run(virsh({ "domstate", id }), o, e, NULL);
	return save(c, n, trim(o) == "running" || trim(o) == "paused", e);
}

bool Libvirt::create(Config& c, std::string& e) {
	std::string o;
	xml::Node d;
	const std::string t = newDomain(c, kvm, randomPassword());
	if (!xml::parse(t, d)) { e = "Die Beschreibung des virtuellen Computers ist nicht lesbar."; return false; }
	for (auto& x : d.get("devices").kids) if (x.name == "disk" && x.attr("device") == "disk") {
		ImageInfo i;
		if (!imageInfo(x.attr("source", "file"), i, e)) return false;
		x.get("driver").set("type", i.format);
	}
	const std::string text = xml::dump(d);
	// Ein vorhandener Computer gleichen Namens darf nicht überschrieben werden:
	// define tut das nur mit gleicher UUID, die hier nicht vorkommt.
	if (!command(virsh({ "define", "/dev/stdin" }), o, e, &text)) return false;
	o.clear();
	if (!command(virsh({ "domuuid", "--domain", c.name }), o, e)) return false;
	c.id = trim(o);
	if (!hostService(c, e)) return false;
	if (c.autostart) return startNetworks(c.id, e) && command(virsh({ "autostart", c.id }), e);
	return true;
}

bool Libvirt::remove(const Vm& vm, std::string& e) { return command(virsh({ "undefine", vm.id, "--managed-save", "--snapshots-metadata", "--checkpoints-metadata", "--nvram" }), e); }
bool Libvirt::rename(const Vm& vm, const std::string& name, std::string& e) {
	// Als Titel, denn der eigentliche Name lässt sich weder im Betrieb noch mit Snapshots ändern
	Args a = virsh({ "desc", vm.id, "--config", "--title", "--new-desc", name });
	return command(a, e);
}
bool Libvirt::notes(const Vm& vm, std::string& t) {
	std::string e;
	Config c;
	t.clear();
	std::string o;
	if (!command(virsh({ "dumpxml", "--inactive", vm.id }), o, e) || !readConfig(o, c)) return false;
	t = c.notes;
	return true;
}

bool Libvirt::screenshot(const std::string& id, std::string& image) {
	std::string e;
	image.clear();
	return command({ "sh", "-c", "d=$(mktemp -d) || exit 1; virsh -q -c qemu:///system screenshot \"$1\" \"$d/s\" >/dev/null 2>&1; r=$?; [ $r = 0 ] && cat \"$d/s\"; rm -rf \"$d\"; exit $r", "sh", id }, image, e);
}
bool Libvirt::addresses(const std::string& id, std::vector<std::string>& ips) {
	std::string o, e;
	ips.clear();
	command({ "sh", "-c", "for s in agent lease arp; do o=$(LC_ALL=C virsh -q -c qemu:///system domifaddr \"$1\" --source $s 2>/dev/null); [ -n \"$o\" ] && { echo \"$o\"; break; }; done; exit 0", "sh", id }, o, e);
	for (auto& l : lines(o)) {
		std::istringstream i(l);
		std::string w, last;
		while (i >> w) last = w;
		last = last.substr(0, last.find('/'));
		if (!last.empty() && last != "127.0.0.1" && last != "::1" && !starts(last, "fe80") && last.find_first_not_of("0123456789abcdef.:") == std::string::npos) ips.push_back(last);
	}
	return true;
}
bool Libvirt::console(const std::string& id, Console& c, std::string& e) {
	std::string o;
	xml::Node d;
	c = Console();
	if (!command(virsh({ "dumpxml", "--security-info", id }), o, e)) return false;
	if (!xml::parse(o, d)) return false;
	if (const xml::Node* dv = d.find("devices")) for (auto& x : dv->kids) if (x.name == "graphics") {
		if (!c.kind.empty() && x.attr("type") != "vnc") continue;
		c.kind = x.attr("type");
		c.port = atoi(x.attr("port").c_str());
		c.password = x.attr("passwd");
	}
	if (c.kind != "vnc" && c.kind != "spice") { e = c.kind.empty() ? "Dieser virtuelle Computer hat keinen Bildschirm." : "Der Bildschirm dieses virtuellen Computers wird über " + c.kind + " angeboten.\nDas Verbindungsfenster kennt VNC und SPICE."; return false; }
	return true;
}

// ---------------------------------------------------------------------
// libvirt: Snapshots. Der sichtbare Name steht in der Beschreibung, denn der
// eigentliche liegt in den Festplattendateien und ist nicht änderbar.
// ---------------------------------------------------------------------
static const char NAME[] = "Name: ";
static std::string snapKey() { char b[64]; const time_t t = time(NULL); struct tm m; localtime_r(&t, &m); strftime(b, sizeof b, "ice2k-%Y%m%d-%H%M%S", &m); return b; }
static void splitNotes(Snapshot& s, const std::string& d) {
	s.name = s.key;
	s.notes = d;
	if (!starts(d, NAME)) return;
	const size_t n = d.find('\n');
	s.name = d.substr(strlen(NAME), n == std::string::npos ? n : n - strlen(NAME));
	s.notes = n == std::string::npos ? "" : d.substr(n + 1);
}

bool Libvirt::snapshots(const Vm& vm, std::vector<Snapshot>& out, std::string& e) {
	std::string o;
	out.clear();
	if (!command({ "sh", "-c", "export LC_ALL=C.UTF-8; v='virsh -q -c qemu:///system'\n$v snapshot-list \"$1\" --name | while IFS= read -r n; do [ -n \"$n\" ] && $v snapshot-dumpxml \"$1\" --snapshotname \"$n\"; done; echo '<!---->'; echo \"<current>$($v snapshot-current \"$1\" --name 2>/dev/null)</current>\"", "sh", vm.id }, o, e)) return false;
	xml::Parser p(o);
	xml::Node n;
	std::string cur;
	while (p.next(n)) {
		if (n.name == "current") { cur = trim(n.value()); break; }
		if (n.name != "domainsnapshot") continue;
		Snapshot s;
		s.key = n.value("name");
		s.time = atol(n.value("creationTime").c_str());
		if (const xml::Node* q = n.find("parent")) s.parent = q->value("name");
		splitNotes(s, n.value("description"));
		out.push_back(s);
	}
	for (auto& s : out) s.current = s.key == cur;
	std::stable_sort(out.begin(), out.end(), [](const Snapshot& a, const Snapshot& b) { return a.time < b.time; });
	return true;
}
bool Libvirt::takeSnapshot(const Vm& vm, const std::string& name, std::string& e) { return command(virsh({ "snapshot-create-as", vm.id, "--name", snapKey(), "--description", NAME + name }), e); }
bool Libvirt::applySnapshot(const Vm& vm, const Snapshot& s, std::string& e) { return command(virsh({ "snapshot-revert", vm.id, "--snapshotname", s.key }), e); }
bool Libvirt::removeSnapshot(const Vm& vm, const Snapshot& s, bool tree, std::string& e) { Args a = virsh({ "snapshot-delete", vm.id, "--snapshotname", s.key }); if (tree) a.push_back("--children"); return command(a, e); }
bool Libvirt::renameSnapshot(const Vm& vm, const Snapshot& s, const std::string& name, std::string& e) {
	std::string o, r;
	xml::Node n;
	if (!command(virsh({ "snapshot-dumpxml", vm.id, "--security-info", "--snapshotname", s.key }), o, e)) return false;
	if (!xml::parse(o, n)) { e = "Die Beschreibung ist nicht lesbar."; return false; }
	n.get("description").setText(NAME + name + (s.notes.empty() ? "" : "\n" + s.notes));
	const std::string t = xml::dump(n);
	Args a = virsh({ "snapshot-create", vm.id, "/dev/stdin", "--redefine" });
	if (s.current) a.push_back("--current");
	return command(a, r, e, &t);
}

// ---------------------------------------------------------------------
// libvirt: Export und Import
// ---------------------------------------------------------------------
bool Libvirt::exportTo(const Vm& vm, const std::string& dir, std::string& e) {
	Config c;
	if (!config(vm.id, c, e)) return false;
	e = checkName(vm.name);
	if (!e.empty()) return false;
	const std::string t = dir + "/" + vm.name;
	std::string o;
	if (!command({ "mkdir", "--", t }, e)) { e = "Der Ordner \"" + t + "\" konnte nicht angelegt werden. Vielleicht gibt es ihn schon.\n\n" + e; return false; }
	int n = 0;
	bool ok = true;
	Config x = c;
	for (auto& k : x.disks) {
		if (k.kind != Disk::HARD) { k.path.clear(); continue; }
		std::string base = k.path.substr(k.path.rfind('/') + 1);
		if (starts(k.path, "/dev/")) { e = "\"" + k.path + "\" ist keine Datei und lässt sich nicht exportieren."; ok = false; break; }
		const std::string to = t + "/" + std::to_string(++n) + "-" + base;
		// convert statt cp: So ist die Kopie eigenständig, auch bei Differenzierung.
		ImageInfo i;
		ok = imageInfo(k.path, i, e) && (i.backing.empty() ? command({ "cp", "--sparse=always", "--reflink=auto", "--", k.path, to }, o, e) : command({ "qemu-img", "convert", "-O", "qcow2", k.path, to }, o, e));
		if (!ok) break;
		k.path = to.substr(t.size() + 1);
	}
	const std::string text = ok ? writeConfig(x) : "";
	ok = ok && command({ "sh", "-c", "umask 077; cat > \"$1\"", "sh", t + "/config.xml" }, o, e, &text);
	if (!ok) { std::string i; command({ "rm", "-rf", "--", t }, i); }
	return ok;
}

bool Libvirt::importFrom(const std::string& dir, bool copyId, const std::string& diskDir, std::string& e) {
	std::string o;
	Config c;
	if (!command({ "cat", "--", dir + "/config.xml" }, o, e)) { e = "In \"" + dir + "\" liegt kein exportierter virtueller Computer (config.xml fehlt)."; return false; }
	if (!readConfig(o, c)) { e = "Die Datei config.xml ist nicht lesbar."; return false; }
	xml::Node d;
	std::vector<Vm> all;
	if (!list(all, e)) return false;
	std::string name = c.name;
	bool taken = false;
	for (int i = 1; ; i++) {
		taken = false;
		for (auto& v : all) if (v.name == name) taken = true;
		if (!taken) break;
		name = c.name + " - Kopie" + (i > 1 ? " " + std::to_string(i) : "");
	}
	if (!copyId) for (auto& v : all) if (v.id == c.id) { e = "Der virtuelle Computer \"" + v.name + "\" hat dieselbe Kennung. Lassen Sie eine neue Kennung erstellen."; return false; }
	std::vector<std::string> made;
	auto undo = [&] { for (auto& m : made) { std::string i; command({ "rm", "-f", "--", m }, i); } return false; };
	for (auto& k : c.disks) if (k.kind == Disk::HARD) {
		if (k.path.empty() || k.path.find('/') != std::string::npos) { e = "Die Datei config.xml verweist auf eine Festplatte außerhalb des Ordners."; return undo(); }
		const size_t dot = k.path.rfind('.');
		std::string to;
		for (int i = 0; ; i++) {
			to = diskDir + "/" + name + (made.empty() && !i ? "" : "-" + std::to_string(made.size() + i + 1)) + (dot == std::string::npos ? "" : k.path.substr(dot));
			std::string x;
			if (run({ "test", "-e", to }, x, x, NULL) != 0) break;
		}
		made.push_back(to);
		if (!command({ "cp", "--sparse=always", "--reflink=auto", "--", dir + "/" + k.path, to }, e)) return undo();
		k.path = to;
	}
	if (!xml::parse(writeConfig(c), d)) return undo();
	d.drop("title");
	d.get("name").setText(name);
	if (copyId) { d.drop("uuid"); for (auto& x : d.get("devices").kids) if (x.name == "interface") x.drop("mac"); }
	for (auto& x : d.get("devices").kids) {
		if (x.name == "graphics" && x.attr("type") == "vnc") x.set("passwd", randomPassword());
		if (x.name == "disk" && x.attr("device") == "disk") { ImageInfo i; if (!imageInfo(x.attr("source", "file"), i, e)) return undo(); x.get("driver").set("type", i.format); }
	}
	const std::string t = xml::dump(d);
	o.clear();
	return command(virsh({ "define", "/dev/stdin" }), o, e, &t) || undo();
}

// ---------------------------------------------------------------------
// libvirt: Netzwerke
// ---------------------------------------------------------------------
bool readNetwork(const xml::Node& n, Network& o) {
	if (n.name != "network") return false;
	o = Network();
	o.name = n.value("name");
	o.uuid = n.value("uuid");
	const xml::Node* f = n.find("forward");
	if (!f || f->attr("mode") != "bridge") o.bridge = n.attr("bridge", "name");
	const std::string mode = f ? (f->attr("mode").empty() ? "nat" : f->attr("mode")) : "";
	if (const xml::Node* ip = n.find("ip")) {
		int bits = atoi(ip->attr("prefix").c_str());
		in_addr m;
		if (inet_pton(AF_INET, ip->attr("netmask").c_str(), &m) == 1) bits = __builtin_popcount(m.s_addr);
		o.address = ip->attr("address") + "/" + std::to_string(bits);
		o.dhcp = ip->find("dhcp") != NULL;
	}
	if (mode == "bridge") { o.type = Network::EXTERNAL; o.device = f->attr("interface", "dev").empty() ? n.attr("bridge", "name") : f->attr("interface", "dev"); if (o.device.empty()) o.device = f->attr("dev"); }
	else if (mode == "nat") o.type = Network::NAT;
	else if (mode.empty()) o.type = o.address.empty() ? Network::PRIVATE : Network::INTERNAL;
	else { o.type = Network::OTHER_TYPE; o.device = f->attr("dev"); }
	return true;
}

// Der größere Teil des Netzes ober- oder unterhalb des Servers
static bool pool(unsigned net, unsigned mask, unsigned a, unsigned& lo, unsigned& hi) {
	lo = net + 1; hi = net + ~mask - 1;
	if (a - lo > hi - a) hi = a - 1; else lo = a + 1;
	return hi >= lo;
}

std::string vmDhcpConfig(const Network& n) {
	unsigned a, lo, hi; int b;
	if (n.bridge.empty() || !cidr(n.address, a, b)) return "";
	const unsigned mask = ~0u << (32 - b), net = a & mask;
	if (!pool(net, mask, a, lo, hi)) return "";
	const std::string me = dotted(a), opt = "{ \"name\": \"domain-name-servers\", \"data\": \"" + me + "\" }" + (n.type == Network::NAT ? ", { \"name\": \"routers\", \"data\": \"" + me + "\" }" : "");
	// Der Name der Lease-Datei beginnt wie der von Kea selbst: Mehr lässt das
	// AppArmor-Profil von Debian nicht zu. Die Bridge hat erst Verbindung, wenn
	// ein Computer läuft; bis dahin versucht Kea es weiter.
	return "// Von ice2k (hvmgr): DHCP nur für das virtuelle Netzwerk an " + n.bridge + "\n"
	       "{ \"Dhcp4\": {\n"
	       "  \"interfaces-config\": { \"interfaces\": [ \"" + n.bridge + "\" ], \"service-sockets-max-retries\": 100000000, \"service-sockets-retry-wait-time\": 2000 },\n"
	       "  \"lease-database\": { \"type\": \"memfile\", \"name\": \"/var/lib/kea/kea-leases4.csv-ice2k-" + n.bridge + "\", \"lfc-interval\": 0 },\n"
	       "  \"valid-lifetime\": 43200,\n"
	       "  \"option-data\": [ " + opt + " ],\n"
	       "  \"subnet4\": [ { \"id\": 1, \"subnet\": \"" + dotted(net) + "/" + std::to_string(b) + "\", \"pools\": [ { \"pool\": \"" + dotted(lo) + " - " + dotted(hi) + "\" } ] } ]\n"
	       "} }\n";
}

// device mit vorangestelltem "bridge:" heißt: vorhandene Bridge
std::string networkXml(const Network& n) {
	std::string x = "<network><name>" + xml::escape(n.name) + "</name>";
	if (!n.uuid.empty()) x += "<uuid>" + xml::escape(n.uuid) + "</uuid>";
	if (n.type == Network::EXTERNAL) {
		if (starts(n.device, "bridge:")) return x + "<forward mode='bridge'/><bridge name='" + xml::escape(n.device.substr(7)) + "'/></network>";
		return x + "<forward mode='bridge'><interface dev='" + xml::escape(n.device) + "'/></forward></network>";
	}
	if (n.type == Network::NAT) x += "<forward mode='nat'/>";
	// ohne Namen vergibt libvirt bei jedem Speichern einen neuen
	x += "<bridge" + (n.bridge.empty() ? "" : " name='" + xml::escape(n.bridge) + "'") + " stp='on' delay='0'/>";
	unsigned a; int b;
	if (n.type != Network::PRIVATE && cidr(n.address, a, b)) {
		const unsigned mask = ~0u << (32 - b), net = a & mask;
		x += "<ip address='" + dotted(a) + "' prefix='" + std::to_string(b) + "'>";
		if (n.dhcp) {
			unsigned lo, hi;
			if (pool(net, mask, a, lo, hi)) x += "<dhcp><range start='" + dotted(lo) + "' end='" + dotted(hi) + "'/></dhcp>";
		}
		x += "</ip>";
	}
	return x + "</network>";
}

bool Libvirt::networks(std::vector<Network>& out, std::string& e) {
	std::string o;
	out.clear();
	if (!command({ "sh", "-c", "export LC_ALL=C.UTF-8; v='virsh -q -c qemu:///system'; $v net-list --all --uuid | while read -r u; do [ -n \"$u\" ] || continue; $v net-dumpxml --inactive \"$u\"; echo \"<info>$($v net-info \"$u\")</info>\"; done; for f in /etc/kea/ice2k-vm-*.conf; do [ ! -e \"$f\" ] || { f=${f#/etc/kea/ice2k-vm-}; echo \"<own>${f%.conf}</own>\"; }; done" }, o, e)) return false;
	xml::Parser p(o);
	xml::Node n;
	while (p.next(n)) {
		Network x;
		if (readNetwork(n, x)) out.push_back(x);
		else if (n.name == "own") { for (auto& y : out) if (y.bridge == trim(n.value())) y.dhcp = true; }
		else if (n.name == "info" && !out.empty()) for (auto& l : lines(n.value())) {
			if (starts(l, "Active:")) out.back().active = l.find("yes") != std::string::npos;
			if (starts(l, "Autostart:")) out.back().autostart = l.find("yes") != std::string::npos;
		}
	}
	std::sort(out.begin(), out.end(), [](const Network& a, const Network& b) { return a.name < b.name; });
	return true;
}
bool Libvirt::saveNetwork(const Network* old, const Network& now, std::string& e) {
	std::string o, i;
	Network n = now;
	n.uuid = old ? old->uuid : "";
	n.bridge = old && n.type != Network::EXTERNAL ? old->bridge : "";
	// Verteilt auf dem Server schon Kea Adressen, gleich den eigenen DHCP-Server
	// nehmen: Umgekehrt käme Kea nach einem Neustart nicht mehr hoch.
	bool own = n.dhcp && run({ "systemctl", "is-enabled", "-q", "kea-dhcp4-server" }, i, i, NULL) == 0;
	auto define = [&] {
		Network x = n;
		x.dhcp = n.dhcp && !own;
		const std::string t = networkXml(x);
		return command(virsh({ "net-define", "/dev/stdin" }), o, e, &t);
	};
	if (!define()) return false;
	if (old && old->active) run(virsh({ "net-destroy", old->uuid }), i, i, NULL);
	const std::string id = old ? old->uuid : n.name;
	bool up = command(virsh({ "net-start", id }), e);
	if (!up && n.dhcp && !own && e.find("DHCP server socket") != std::string::npos) { own = true; up = define() && command(virsh({ "net-start", id }), e); }
	if (up) {
		std::vector<Network> all;
		if ((up = networks(all, e))) for (auto& x : all) if (x.name == n.name) n.bridge = x.bridge;
		if (up && !n.bridge.empty()) up = ownDhcp(n, own, e);
		if (up && old && !old->bridge.empty() && old->bridge != n.bridge) up = ownDhcp(*old, false, e);
	}
	if (!up) {
		// Ein neues Netz, das nicht startet, nicht liegen lassen; ein geändertes zurücksetzen
		const std::string why = e;
		run(virsh({ "net-destroy", id }), i, i, NULL);
		if (!old) command(virsh({ "net-undefine", id }), e);
		else { n = *old; if (define()) { if (old->active) command(virsh({ "net-start", old->uuid }), e); ownDhcp(n, own && n.dhcp, e); } }
		e = why;
		return false;
	}
	return command(virsh({ "net-autostart", id }), e);
}
bool Libvirt::removeNetwork(const Network& n, std::string& e) {
	if (n.active && !command(virsh({ "net-destroy", n.uuid }), e)) return false;
	return command(virsh({ "net-undefine", n.uuid }), e) && (n.bridge.empty() || ownDhcp(n, false, e));
}

// Der Dienst hängt an der Bridge: systemd startet ihn, sobald sie da ist, und
// beendet ihn mit ihr. libvirt muss davon nichts wissen.
static const char VMDHCP[] = R"SH(set -e
b=$1; c=/etc/kea/ice2k-vm-$b.conf; s=ice2k-vmdhcp-$b.service; u=/etc/systemd/system/$s
case "$b" in ''|*[!A-Za-z0-9_.-]*) echo "Unbekannte Bridge $b" >&2; exit 1 ;; esac
sd() { [ ! -d /run/systemd/system ] || systemctl "$@"; }
if [ "$2" = 0 ]; then
	[ -e "$c" ] || [ -e "$u" ] || exit 0
	sd disable -q --now "$s" || true
	rm -f "$c" "$u" "/var/lib/kea/kea-leases4.csv-ice2k-$b"*
	sd daemon-reload
	exit 0
fi
[ -x /usr/sbin/kea-dhcp4 ] || { echo "Für einen eigenen DHCP-Server fehlt Kea: sudo apt install kea-dhcp4-server" >&2; exit 1; }
cat > "$c.neu"
chmod 644 "$c.neu"
mv "$c.neu" "$c"
d=$(systemd-escape -p --suffix=device "/sys/subsystem/net/devices/$b")
cat > "$u" <<END
# Von ice2k (hvmgr) angelegt
[Unit]
Description=DHCP für virtuelle Computer an $b
BindsTo=$d
After=$d

[Service]
User=_kea
AmbientCapabilities=CAP_NET_BIND_SERVICE CAP_NET_RAW
# Das Profil von Kea erlaubt nur eine Instanz; dafür hier die Grenzen von systemd
AppArmorProfile=-unconfined
ProtectSystem=strict
ProtectHome=yes
PrivateTmp=yes
RuntimeDirectory=ice2k-vmdhcp-$b
StateDirectory=kea
Environment=KEA_PIDFILE_DIR=/run/ice2k-vmdhcp-$b KEA_LOCKFILE_DIR=/run/ice2k-vmdhcp-$b
ExecStart=/usr/sbin/kea-dhcp4 -c $c
Restart=on-failure
RestartSec=5

[Install]
WantedBy=$d
END
sd daemon-reload
sd enable -q "$s"
sd restart "$s"
)SH";
bool Libvirt::ownDhcp(const Network& n, bool on, std::string& e) {
	std::string o;
	const std::string t = on ? vmDhcpConfig(n) : "";
	if (on && t.empty()) { e = "Für dieses Netzwerk lassen sich keine Adressen verteilen."; return false; }
	return command({ "sh", "-c", VMDHCP, "sh", n.bridge, on ? "1" : "0" }, o, e, &t);
}
bool Libvirt::interfaces(std::vector<Interface>& out) {
	std::string o, e;
	out.clear();
	if (!command({ "sh", "-c", "cd /sys/class/net || exit 1; for i in *; do case $i in lo|virbr*|vnet*|macvtap*) continue;; esac; if [ -d \"$i/bridge\" ]; then echo \"b $i\"; elif [ -e \"$i/device\" ] || [ -d \"$i/bonding\" ] || [ -e \"/proc/net/vlan/$i\" ]; then echo \"n $i\"; fi; done; exit 0" }, o, e)) return false;
	for (auto& l : lines(o)) if (l.size() > 2) { Interface i; i.bridge = l[0] == 'b'; i.name = l.substr(2); out.push_back(i); }
	return true;
}

// ---------------------------------------------------------------------
// Virtuelle Festplatten
// ---------------------------------------------------------------------
bool Libvirt::imageInfo(const std::string& path, ImageInfo& i, std::string& e) {
	std::string o;
	i = ImageInfo();
	if (!command({ "env", "LC_ALL=C.UTF-8", "qemu-img", "info", "-U", "--output=json", "--", path }, o, e)) return false;
	try {
		const boost::json::object j = boost::json::parse(o).as_object();
		auto num = [&](const char* k) { const auto* v = j.if_contains(k); return v ? v->to_number<double>() : 0; };
		i.format = j.at("format").as_string().c_str();
		i.size = num("virtual-size");
		i.used = num("actual-size");
		if (const auto* b = j.if_contains("full-backing-filename")) i.backing = b->as_string().c_str();
		else if (const auto* b = j.if_contains("backing-filename")) i.backing = b->as_string().c_str();
		if (const auto* s = j.if_contains("snapshots")) i.snapshots = (int)s->as_array().size();
		if (const auto* d = j.if_contains("dirty-flag")) i.dirty = d->as_bool();
	} catch (const std::exception&) { e = "Die Angaben zu \"" + path + "\" sind nicht lesbar."; return false; }
	return true;
}
bool Libvirt::createImage(const std::string& path, DiskType t, const std::string& gb, const std::string& parent, std::string& e) {
	e = checkPath(path);
	if (!e.empty()) return false;
	std::string o;
	// qemu-img überschreibt ohne Rückfrage
	if (run({ "test", "-e", path }, o, o, NULL) == 0) { e = "Die Datei \"" + path + "\" gibt es bereits."; return false; }
	Args a = { "sh", "-c", "umask 077; exec \"$@\"", "sh", "qemu-img", "create", "-q", "-f", path.size() > 4 && path.compare(path.size() - 4, 4, ".raw") == 0 ? "raw" : "qcow2" };
	if (t == FIXED) a.insert(a.end(), { "-o", "preallocation=falloc" });
	if (t == DIFFERENCING) {
		ImageInfo i;
		if (!imageInfo(parent, i, e)) return false;
		a.insert(a.end(), { "-F", i.format, "-b", parent });
	}
	a.push_back("--");
	a.push_back(path);
	if (t != DIFFERENCING) a.push_back(gb + "G");
	if (command(a, e)) return true;
	const std::string why = e;
	command({ "rm", "-f", "--", path }, e);     // halb angelegte Datei
	e = why;
	return false;
}
bool Libvirt::growImage(const std::string& path, long gb, std::string& e) {
	ImageInfo i;
	if (!imageInfo(path, i, e)) return false;
	if (gb * 1073741824.0 <= i.size) { e = "Die neue Größe muss über der bisherigen liegen (" + sizeText(i.size) + ")."; return false; }
	return command({ "qemu-img", "resize", "-q", "-f", i.format, "--", path, std::to_string(gb) + "G" }, e);
}
bool Libvirt::convertImage(const std::string& path, const std::string& target, const std::string& f, std::string& e) {
	e = checkPath(target);
	if (!e.empty()) return false;
	std::string o;
	if (run({ "test", "-e", target }, o, o, NULL) == 0) { e = "Die Datei \"" + target + "\" gibt es bereits."; return false; }
	if (command({ "sh", "-c", "umask 077; exec qemu-img convert -O \"$1\" -- \"$2\" \"$3\"", "sh", f, path, target }, e)) return true;
	const std::string why = e;
	command({ "rm", "-f", "--", target }, e);
	e = why;
	return false;
}
bool Libvirt::compactImage(const std::string& path, std::string& e) {
	ImageInfo i;
	if (!imageInfo(path, i, e)) return false;
	if (i.format != "qcow2") { e = "Nur Festplatten im Format qcow2 lassen sich komprimieren."; return false; }
	if (i.snapshots) { e = "Die Festplatte enthält Snapshots. Löschen Sie sie zuerst, beim Komprimieren gingen sie verloren."; return false; }
	if (!i.backing.empty()) { e = "Eine differenzierende Festplatte lässt sich nicht komprimieren."; return false; }
	// Erst die Kopie, dann austauschen; Besitzer und Rechte bleiben
	return command({ "sh", "-c", "umask 077; t=$(mktemp -- \"$1.XXXXXX\") || exit 1; qemu-img convert -O qcow2 -- \"$1\" \"$t\" && chown --reference=\"$1\" -- \"$t\" && chmod --reference=\"$1\" -- \"$t\" && mv -f -- \"$t\" \"$1\" && exit 0; rm -f -- \"$t\"; exit 1", "sh", path }, e);
}

// ---------------------------------------------------------------------
// Proxmox: alles über pvesh, das im ganzen Cluster gilt
// ---------------------------------------------------------------------
static std::string vmPath(const Vm& v) { return "/nodes/" + v.node + "/qemu/" + v.id.substr(v.id.find('/') + 1); }
static std::string str(const boost::json::object& o, const char* k) {
	const auto* v = o.if_contains(k);
	if (!v) return "";
	if (v->is_string()) return v->as_string().c_str();
	return boost::json::serialize(*v);
}
static double num(const boost::json::object& o, const char* k) { return atof(str(o, k).c_str()); }
static bool json(const std::string& t, boost::json::value& v, std::string& e) {
	try { v = boost::json::parse(t); return true; } catch (const std::exception&) { e = "Die Antwort von Proxmox ist nicht lesbar."; return false; }
}

bool Proxmox::list(std::vector<Vm>& out, std::string& e) {
	std::string o;
	boost::json::value j;
	out.clear();
	if (!command({ "pvesh", "get", "/cluster/resources", "--type", "vm", "--output-format", "json" }, o, e) || !json(o, j, e)) return false;
	if (!j.is_array()) return true;
	for (auto& x : j.as_array()) {
		if (!x.is_object()) continue;
		const boost::json::object& v = x.as_object();
		if (str(v, "type") != "qemu" || num(v, "template") != 0) continue;     // Container und Vorlagen nicht
		Vm m;
		m.node = str(v, "node");
		m.id = m.node + "/" + str(v, "vmid");
		m.name = str(v, "name").empty() ? "VM " + str(v, "vmid") : str(v, "name");
		const std::string s = str(v, "status"), q = str(v, "qmpstatus"), l = str(v, "lock");
		m.phase = q == "paused" || q == "suspended" || s == "paused" ? PAUSED : s == "running" ? RUNNING : l == "suspended" ? SAVED : s == "stopped" ? OFF : OTHER;
		if (m.phase == RUNNING || m.phase == PAUSED) {
			m.uptime = (long)num(v, "uptime");
			m.memory = (long)(num(v, "maxmem") / 1048576);
			m.cpu = (int)std::lround(num(v, "cpu") * 100);       // Anteil an den eigenen Prozessoren
		}
		out.push_back(m);
	}
	std::sort(out.begin(), out.end(), [](const Vm& a, const Vm& b) { return strcasecmp(a.name.c_str(), b.name.c_str()) < 0; });
	return true;
}
static std::string upidOf(const std::string& o) {
	const size_t p = o.rfind("UPID:");
	return p == std::string::npos ? "" : o.substr(p, o.find_first_of("\" \r\n", p) - p);
}
bool Proxmox::task(const Args& a, std::string& e) {
	std::string o;
	if (!command(a, o, e)) return false;
	const std::string u = upidOf(o);
	if (u.empty()) return true;
	const size_t n = u.find(':', 5);
	boost::json::value j;
	for (int i = 0; i < 600; i++) {
		std::string t;
		if (!command({ "pvesh", "get", "/nodes/" + u.substr(5, n - 5) + "/tasks/" + u + "/status", "--output-format", "json" }, t, e) || !json(t, j, e)) return false;
		if (!j.is_object()) return true;
		const std::string x = str(j.as_object(), "exitstatus");
		if (str(j.as_object(), "status") == "running") { sleep(1); continue; }
		if (x.empty() || x == "OK" || starts(x, "WARNINGS")) return true;
		e = "Proxmox meldet: " + x;
		return false;
	}
	return true;                                             // läuft noch, die Liste zeigt es
}
bool Proxmox::power(const Vm& vm, Action a, std::string& e) {
	static const char* const V[] = { "start", "shutdown", "stop", "suspend", "suspend", "resume", "reset", "", "reboot" };
	if (a == DISCARD_SAVED) { e = "Den gespeicherten Zustand kann nur Proxmox selbst verwerfen."; return false; }
	Args c = { "pvesh", "create", vmPath(vm) + "/status/" + V[a] };
	if (a == SAVE) c.insert(c.end(), { "--todisk", "1" });
	return task(c, e);
}
bool Proxmox::snapshots(const Vm& vm, std::vector<Snapshot>& out, std::string& e) {
	std::string o, cur;
	boost::json::value j;
	out.clear();
	if (!command({ "pvesh", "get", vmPath(vm) + "/snapshot", "--output-format", "json" }, o, e) || !json(o, j, e)) return false;
	if (!j.is_array()) return true;
	for (auto& x : j.as_array()) {
		if (!x.is_object()) continue;
		const boost::json::object& v = x.as_object();
		if (str(v, "name") == "current") { cur = str(v, "parent"); continue; }
		Snapshot s;
		s.key = str(v, "name");
		s.parent = str(v, "parent");
		s.time = (long)num(v, "snaptime");
		splitNotes(s, trim(str(v, "description")));
		out.push_back(s);
	}
	for (auto& s : out) s.current = s.key == cur;
	std::stable_sort(out.begin(), out.end(), [](const Snapshot& a, const Snapshot& b) { return a.time < b.time; });
	return true;
}
bool Proxmox::takeSnapshot(const Vm& vm, const std::string& name, std::string& e) {
	Args a = { "pvesh", "create", vmPath(vm) + "/snapshot", "--snapname", snapKey(), "--description", NAME + name };
	if (vm.phase == RUNNING || vm.phase == PAUSED) a.insert(a.end(), { "--vmstate", "1" });
	return task(a, e);
}
bool Proxmox::applySnapshot(const Vm& vm, const Snapshot& s, std::string& e) { return task({ "pvesh", "create", vmPath(vm) + "/snapshot/" + s.key + "/rollback" }, e); }
bool Proxmox::removeSnapshot(const Vm& vm, const Snapshot& s, bool tree, std::string& e) {
	if (tree) {
		std::vector<Snapshot> all;
		if (!snapshots(vm, all, e)) return false;
		for (auto& c : all) if (c.parent == s.key && c.key != s.key && !removeSnapshot(vm, c, true, e)) return false;
	}
	return task({ "pvesh", "delete", vmPath(vm) + "/snapshot/" + s.key }, e);
}
bool Proxmox::renameSnapshot(const Vm& vm, const Snapshot& s, const std::string& name, std::string& e) {
	return command({ "pvesh", "set", vmPath(vm) + "/snapshot/" + s.key + "/config", "--description", NAME + name + (s.notes.empty() ? "" : "\n" + s.notes) }, e);
}
bool Proxmox::rename(const Vm& vm, const std::string& name, std::string& e) {
	for (unsigned char c : name) if (!isalnum(c) && c != '-' && c != '.') { e = "Proxmox erlaubt in Namen nur Buchstaben ohne Umlaute, Ziffern, Punkt und Bindestrich."; return false; }
	return command({ "pvesh", "set", vmPath(vm) + "/config", "--name", name }, e);
}
bool Proxmox::notes(const Vm& vm, std::string& t) {
	std::string o, e;
	boost::json::value j;
	t.clear();
	if (!command({ "pvesh", "get", vmPath(vm) + "/config", "--output-format", "json" }, o, e) || !json(o, j, e) || !j.is_object()) return false;
	t = trim(str(j.as_object(), "description"));
	return true;
}

// ---------------------------------------------------------------------
// Verschieben
// ---------------------------------------------------------------------
static bool flag(const boost::json::object& o, const char* k) { const std::string v = str(o, k); return v == "1" || v == "true"; }
static std::string strings(const boost::json::object& o, const char* k) {
	std::string s;
	if (const auto* v = o.if_contains(k)) if (v->is_array()) for (auto& x : v->as_array()) {
		std::string t = x.is_string() ? std::string(x.as_string().c_str()) : x.is_object() ? str(x.as_object(), "sid") : boost::json::serialize(x);
		s += (s.empty() ? "" : ", ") + t;
	}
	return s;
}

bool Proxmox::moveInfo(const Vm& vm, MoveInfo& m, std::string& e) {
	std::string o;
	boost::json::value j, c, n;
	m = MoveInfo();
	if (!command({ "pvesh", "get", vmPath(vm) + "/config", "--output-format", "json" }, o, e) || !json(o, c, e)) return false;
	o.clear();
	if (!command({ "pvesh", "get", "/nodes", "--output-format", "json" }, o, e) || !json(o, n, e)) return false;
	o.clear();
	if (!command({ "pvesh", "get", vmPath(vm) + "/migrate", "--output-format", "json" }, o, e) || !json(o, j, e)) return false;
	if (!c.is_object() || !n.is_array() || !j.is_object()) { e = "Die Antwort von Proxmox ist nicht lesbar."; return false; }

	for (auto& x : c.as_object()) {
		const std::string k(x.key().data(), x.key().size()), v = str(c.as_object(), k.c_str());
		size_t d = k.find_first_of("0123456789");
		const std::string bus = k.substr(0, d);
		if (d == std::string::npos || k.find_first_not_of("0123456789", d) != std::string::npos) continue;
		if (bus != "scsi" && bus != "virtio" && bus != "sata" && bus != "ide" && bus != "efidisk" && bus != "tpmstate") continue;
		const std::string vol = v.substr(0, v.find(','));
		if (v.find("media=cdrom") != std::string::npos || vol.find(':') == std::string::npos || vol[0] == '/') continue;
		MoveDisk k2;
		k2.key = k; k2.volume = vol; k2.storage = vol.substr(0, vol.find(':'));
		const size_t z = v.find("size=");
		if (z != std::string::npos) {
			k2.size = atof(v.c_str() + z + 5);
			const char u = v[v.find_first_not_of("0123456789.", z + 5) == std::string::npos ? v.size() - 1 : v.find_first_not_of("0123456789.", z + 5)];
			k2.size *= u == 'T' ? 1099511627776.0 : u == 'G' ? 1073741824.0 : u == 'M' ? 1048576.0 : u == 'K' ? 1024.0 : 1.0;
		}
		m.disks.push_back(k2);
	}
	std::sort(m.disks.begin(), m.disks.end(), [](const MoveDisk& a, const MoveDisk& b) { return a.key < b.key; });

	const boost::json::object& p = j.as_object();
	if (const auto* v = p.if_contains("local_disks")) if (v->is_array()) for (auto& x : v->as_array()) if (x.is_object()) {
		const std::string vol = str(x.as_object(), "volid");
		if (flag(x.as_object(), "cdrom")) m.blockers.push_back("Im CD-Laufwerk liegt ein Abbild auf lokalem Speicher (" + vol + "). Nehmen Sie es heraus.");
		else m.local.push_back(vol);
	}
	const std::string res = strings(p, "local_resources");
	if (!res.empty()) m.blockers.push_back("Der virtuelle Computer verwendet Geräte dieses Knotens (" + res + ").");

	const boost::json::object* no = NULL;
	if (const auto* v = p.if_contains("not_allowed_nodes")) if (v->is_object()) no = &v->as_object();
	for (auto& x : n.as_array()) if (x.is_object()) {
		MoveTarget t;
		t.node = str(x.as_object(), "node");
		if (t.node == vm.node) continue;
		if (str(x.as_object(), "status") != "online") t.why = "nicht erreichbar";
		else if (const auto* w = no ? no->if_contains(t.node) : NULL) if (w->is_object()) {
			const boost::json::object& r = w->as_object();
			t.missing = strings(r, "unavailable_storages");
			const std::string dev = strings(r, "unavailable-resources"), ha = strings(r, "blocking-ha-resources");
			if (!dev.empty()) t.why = "Geräte dort nicht vorhanden: " + dev;
			else if (!ha.empty()) t.why = "durch Hochverfügbarkeitsregeln gesperrt: " + ha;
			else if (t.missing.empty() && !r.empty()) t.why = "von Proxmox abgelehnt: " + boost::json::serialize(r);
		}
		m.targets.push_back(t);
	}
	std::sort(m.targets.begin(), m.targets.end(), [](const MoveTarget& a, const MoveTarget& b) { return a.node < b.node; });
	return true;
}

bool Proxmox::storages(const std::string& node, std::vector<Storage>& out, std::string& e) {
	std::string o;
	boost::json::value j;
	out.clear();
	if (!command({ "pvesh", "get", "/nodes/" + node + "/storage", "--content", "images", "--enabled", "1", "--output-format", "json" }, o, e) || !json(o, j, e)) return false;
	if (j.is_array()) for (auto& x : j.as_array()) if (x.is_object()) {
		const boost::json::object& v = x.as_object();
		if (v.if_contains("active") && !flag(v, "active")) continue;
		Storage s;
		s.id = str(v, "storage"); s.type = str(v, "type"); s.free = num(v, "avail"); s.total = num(v, "total"); s.shared = flag(v, "shared");
		out.push_back(s);
	}
	std::sort(out.begin(), out.end(), [](const Storage& a, const Storage& b) { return a.id < b.id; });
	return true;
}

std::vector<Args> moveCommands(const Vm& vm, const Move& m) {
	std::vector<Args> v;
	if (!m.node.empty()) {
		Args a = { "pvesh", "create", vmPath(vm) + "/migrate", "--target", m.node };
		if (m.live) a.insert(a.end(), { "--online", "1" });
		if (m.live && m.localDisks) a.insert(a.end(), { "--with-local-disks", "1" });
		if (!m.storage.empty()) a.insert(a.end(), { "--targetstorage", m.storage });
		v.push_back(a);
	} else for (auto& d : m.disks) {
		Args a = { "pvesh", "create", vmPath(vm) + "/move_disk", "--disk", d, "--storage", m.storage };
		if (!m.keep) a.insert(a.end(), { "--delete", "1" });
		v.push_back(a);
	}
	return v;
}

std::vector<Args> cloneCommands(const Vm& vm, const std::string& number, const std::string& name, const std::string& storage, bool noStart) {
	Args a = { "pvesh", "create", vmPath(vm) + "/clone", "--newid", number, "--name", name, "--full", "1" };
	if (!storage.empty()) a.insert(a.end(), { "--storage", storage });
	std::vector<Args> v = { a };
	if (noStart) v.push_back({ "pvesh", "set", "/nodes/" + vm.node + "/qemu/" + number + "/config", "--onboot", "0" });
	return v;
}

// Startet die Befehle losgelöst; ihr Protokoll liest moveStatus
static const char MOVE[] = R"SH(umask 077
d=$(mktemp -d /run/ice2k-move.XXXXXX) || exit 1
cat > "$d/run"
setsid sh "$d/run" "$d" > "$d/log" 2>&1 < /dev/null &
echo "$d"
)SH";
static const char MOVE_RUN[] = R"SH(d=$1
t() {
	[ ! -e "$d/stop" ] || return 1
	"$@" > "$d/out" 2>&1 & p=$!
	tail -n +1 -f --pid=$p "$d/out"
	wait $p || return 1
	u=$(grep -o 'UPID:[^" ]*' "$d/out" | tail -n 1)
	[ -n "$u" ] || return 0
	n=$(echo "$u" | cut -d: -f2)
	while :; do
		s=$(pvesh get "/nodes/$n/tasks/$u/status" --output-format json) || return 1
		case "$s" in *'"status":"running"'*) sleep 2 ;; *) break ;; esac
	done
	x=$(printf '%s' "$s" | sed -n 's/.*"exitstatus":"\([^"]*\)".*/\1/p')
	case "$x" in ''|OK|WARNINGS*) return 0 ;; esac
	echo "ICE2K-GRUND $x"
	return 1
}
)SH";
bool Proxmox::startJob(const std::vector<Args>& commands, std::string& job, std::string& e) {
	auto quote = [](const std::string& s) { std::string r = "'"; for (char c : s) if (c == '\'') r += "'\\''"; else r += c; return r + "'"; };
	std::string s = MOVE_RUN, all;
	for (auto& c : commands) {
		all += all.empty() ? "t" : " && t";
		for (auto& a : c) all += " " + quote(a);
	}
	s += all + "\nif [ $? = 0 ]; then echo ICE2K-FERTIG; else echo ICE2K-FEHLER; fi\n";
	std::string o;
	if (!command({ "sh", "-c", MOVE }, o, e, &s)) return false;
	job = trim(o);
	return true;
}
bool Proxmox::startMove(const Vm& vm, const Move& m, std::string& job, std::string& e) {
	const std::vector<Args> c = moveCommands(vm, m);
	if (c.empty()) { e = "Es ist nichts zum Verschieben ausgewählt."; return false; }
	return startJob(c, job, e);
}
bool Proxmox::startClone(const Vm& vm, const std::string& number, const std::string& name, const std::string& storage, std::string& job, std::string& e) {
	PveConf c;
	return conf(vm, c, e) && startJob(cloneCommands(vm, number, name, storage, c.count("onboot") && c["onboot"] == "1"), job, e);
}

MoveStatus readMove(const std::string& log) {
	MoveStatus s;
	std::string t = log;
	for (char& c : t) if (c == '\r') c = '\n';
	std::string last, err, why;
	for (auto& l0 : lines(t)) {
		const std::string l = trim(l0);
		if (l.empty() || starts(l, "UPID:") || starts(l, "\"UPID:")) continue;
		if (l == "ICE2K-FERTIG") { s.done = s.ok = true; continue; }
		if (l == "ICE2K-FEHLER") { s.done = true; continue; }
		if (starts(l, "ICE2K-GRUND ")) { why = l.substr(12); continue; }
		if (starts(l, "TASK ERROR")) continue;
		if (l.find("ERROR") != std::string::npos || starts(l, "can't") || l.find(" failed") != std::string::npos) {
			// "2026-12-28 13:20:02 ERROR: ..." ohne den Zeitstempel, jede Zeile einmal
			const std::string x = l.size() > 20 && l[4] == '-' && l[13] == ':' ? l.substr(20) : l;
			if (err.find(x) == std::string::npos) err += (err.empty() ? "" : "\n") + x;
		}
		last = l;
		// "drive-scsi0: transferred 1.2 GiB of 32.0 GiB (3.75%) in 10s"
		const size_t p = l.find("%)");
		if (p != std::string::npos) { const size_t b = l.rfind('(', p); if (b != std::string::npos) s.percent = (int)atof(l.c_str() + b + 1); }
		else {	// "migration active, transferred 500.0 MiB of 4.0 GiB VM-state, 112 MiB/s"
			double a, z; char ua[8], uz[8];
			const size_t q = l.find("transferred ");
			auto mb = [](double v, const std::string& u) { return v * (u[0] == 'T' ? 1048576 : u[0] == 'G' ? 1024 : u[0] == 'M' ? 1 : 1.0 / 1024); };
			if (q != std::string::npos && sscanf(l.c_str() + q, "transferred %lf %7s of %lf %7s", &a, ua, &z, uz) == 4 && z > 0) s.percent = std::min(100, (int)(100 * mb(a, ua) / mb(z, uz)));
		}
	}
	s.line = last;
	if (!why.empty() && err.find(why) == std::string::npos) err += (err.empty() ? "" : "\n") + why;
	if (s.done && !s.ok) s.error = err.empty() ? last.empty() ? "Proxmox hat keinen Grund genannt." : last : err;
	if (s.ok) s.percent = 100;
	return s;
}
bool Proxmox::moveStatus(const std::string& job, MoveStatus& s, std::string& e) {
	std::string o;
	if (!command({ "tail", "-c", "6000", job + "/log" }, o, e)) return false;
	s = readMove(o);
	return true;
}
bool Proxmox::cancelMove(const Vm& vm, const std::string& job, std::string& e) {
	std::string o;
	boost::json::value j;
	if (!command({ "touch", job + "/stop" }, e)) return false;
	if (!command({ "pvesh", "get", "/nodes/" + vm.node + "/tasks", "--source", "active", "--vmid", vm.id.substr(vm.id.find('/') + 1), "--output-format", "json" }, o, e) || !json(o, j, e)) return false;
	if (j.is_array()) for (auto& x : j.as_array()) if (x.is_object()) {
		const std::string t = str(x.as_object(), "type"), u = str(x.as_object(), "upid");
		if ((t == "qmigrate" || t == "qmmove" || t == "qmclone") && !u.empty()) return command({ "pvesh", "delete", "/nodes/" + vm.node + "/tasks/" + u }, e);
	}
	return true;
}
void Proxmox::endMove(const std::string& job) {
	std::string e;
	if (starts(job, "/run/ice2k-move.") && job.find("..") == std::string::npos) command({ "rm", "-rf", "--", job }, e);
}

// ---------------------------------------------------------------------
// Proxmox: Einstellungen
// ---------------------------------------------------------------------
PveProp::PveProp(const std::string& s) {
	std::string cur;
	for (char ch : s + ",") {
		if (ch != ',') { cur += ch; continue; }
		if (cur.empty()) continue;
		const size_t e = cur.find('=');
		// "local:iso/a=b.iso" ist kein Schlüssel: Schlüssel haben keinen Doppelpunkt
		if (e == std::string::npos || (parts.empty() && cur.find(':') < e)) parts.emplace_back("", cur); else parts.emplace_back(cur.substr(0, e), cur.substr(e + 1));
		cur.clear();
	}
}
std::string PveProp::get(const std::string& k) const { for (auto& p : parts) if (p.first == k) return p.second; return ""; }
void PveProp::set(const std::string& k, const std::string& v) {
	for (size_t i = 0; i < parts.size(); i++) if (parts[i].first == k) { if (v.empty()) parts.erase(parts.begin() + i); else parts[i].second = v; return; }
	if (!v.empty()) { if (k.empty()) parts.insert(parts.begin(), { k, v }); else parts.emplace_back(k, v); }
}
std::string PveProp::str() const { std::string s; for (auto& p : parts) s += (s.empty() ? "" : ",") + (p.first.empty() ? p.second : p.first + "=" + p.second); return s; }

static bool numbered(const std::string& key, const char* bus, int* n = NULL) {
	const size_t l = strlen(bus);
	if (key.compare(0, l, bus) != 0 || key.size() == l || key.find_first_not_of("0123456789", l) != std::string::npos) return false;
	if (n) *n = atoi(key.c_str() + l);
	return true;
}
bool isDisk(const std::string& k) { return numbered(k, "scsi") || numbered(k, "virtio") || numbered(k, "sata") || numbered(k, "ide"); }
double pveSize(const std::string& t) {
	char* e = NULL;
	const double v = strtod(t.c_str(), &e);
	return v * (*e == 'T' ? 1099511627776.0 : *e == 'G' ? 1073741824.0 : *e == 'M' ? 1048576.0 : *e == 'K' ? 1024.0 : 1.0);
}
std::string freeKey(const PveConf& c, const std::string& bus) {
	const int max = bus == "ide" ? 4 : bus == "sata" ? 6 : bus == "virtio" ? 16 : bus == "scsi" ? 31 : bus == "serial" ? 4 : 32;
	for (int i = 0; i < max; i++) if (!c.count(bus + std::to_string(i))) return bus + std::to_string(i);
	return "";
}

bool Proxmox::conf(const Vm& vm, PveConf& c, std::string& e) {
	std::string o;
	boost::json::value j;
	c.clear();
	if (!command({ "pvesh", "get", vmPath(vm) + "/config", "--output-format", "json" }, o, e) || !json(o, j, e)) return false;
	if (!j.is_object()) { e = "Die Antwort von Proxmox ist nicht lesbar."; return false; }
	for (auto& x : j.as_object()) { const std::string k(x.key().data(), x.key().size()); c[k] = str(j.as_object(), k.c_str()); }
	return true;
}
bool Proxmox::apply(const Vm& vm, const PveConf& old, const PveConf& now, std::vector<std::string>& pending, std::string& e) {
	Args a = { "pvesh", "create", vmPath(vm) + "/config" };
	std::string gone;
	for (auto& x : now) if (x.first != "digest") { const auto i = old.find(x.first); if (i == old.end() || i->second != x.second) { a.push_back("--" + x.first); a.push_back(x.second); } }
	for (auto& x : old) if (x.first != "digest" && !now.count(x.first)) gone += (gone.empty() ? "" : ",") + x.first;
	if (!gone.empty()) { a.push_back("--delete"); a.push_back(gone); }
	pending.clear();
	if (a.size() == 3) return true;
	// Hat inzwischen jemand anders etwas geändert, lehnt Proxmox ab
	const auto d = old.find("digest");
	if (d != old.end()) { a.push_back("--digest"); a.push_back(d->second); }
	if (!task(a, e)) return false;
	std::string o, x;
	boost::json::value j;
	if (command({ "pvesh", "get", vmPath(vm) + "/pending", "--output-format", "json" }, o, x) && json(o, j, x) && j.is_array())
		for (auto& v : j.as_array()) if (v.is_object() && (v.as_object().if_contains("pending") || v.as_object().if_contains("delete"))) pending.push_back(str(v.as_object(), "key"));
	return true;
}
bool Proxmox::resize(const Vm& vm, const std::string& disk, long gb, std::string& e) { return task({ "pvesh", "set", vmPath(vm) + "/resize", "--disk", disk, "--size", std::to_string(gb) + "G" }, e); }

static bool names(Proxmox& p, std::function<bool(const Args&, std::string&, std::string&)> cmd, const Args& a, const char* key, std::vector<std::string>& out, std::string& e) {
	(void)p;
	std::string o;
	boost::json::value j;
	out.clear();
	if (!cmd(a, o, e) || !json(o, j, e)) return false;
	if (j.is_array()) for (auto& x : j.as_array()) if (x.is_object()) {
		if (x.as_object().if_contains("status") && str(x.as_object(), "status") == "offline") continue;
		out.push_back(str(x.as_object(), key));
	}
	std::sort(out.begin(), out.end());
	return true;
}
bool Proxmox::nodes(std::vector<std::string>& out, std::string& e) { return names(*this, [this](const Args& a, std::string& o, std::string& x) { return command(a, o, x); }, { "pvesh", "get", "/nodes", "--output-format", "json" }, "node", out, e); }
bool Proxmox::bridges(const std::string& node, std::vector<std::string>& out, std::string& e) { return names(*this, [this](const Args& a, std::string& o, std::string& x) { return command(a, o, x); }, { "pvesh", "get", "/nodes/" + node + "/network", "--type", "any_bridge", "--output-format", "json" }, "iface", out, e); }
bool Proxmox::isos(const std::string& node, std::vector<std::string>& out, std::string& e) {
	std::vector<std::string> st, v;
	auto cmd = [this](const Args& a, std::string& o, std::string& x) { return command(a, o, x); };
	out.clear();
	if (!names(*this, cmd, { "pvesh", "get", "/nodes/" + node + "/storage", "--content", "iso", "--enabled", "1", "--output-format", "json" }, "storage", st, e)) return false;
	for (auto& s : st) { std::string x; if (names(*this, cmd, { "pvesh", "get", "/nodes/" + node + "/storage/" + s + "/content", "--content", "iso", "--output-format", "json" }, "volid", v, x)) out.insert(out.end(), v.begin(), v.end()); }
	return true;
}
bool Proxmox::hostInfo(const std::string& node, long& memory, int& cpus, std::string& e) {
	std::string o;
	boost::json::value j;
	if (!command({ "pvesh", "get", "/nodes/" + node + "/status", "--output-format", "json" }, o, e) || !json(o, j, e) || !j.is_object()) return false;
	if (const auto* m = j.as_object().if_contains("memory")) if (m->is_object()) memory = (long)(num(m->as_object(), "total") / 1048576);
	if (const auto* m = j.as_object().if_contains("cpuinfo")) if (m->is_object()) cpus = (int)num(m->as_object(), "cpus");
	return true;
}
bool Proxmox::nextId(std::string& n, std::string& e) {
	std::string o;
	n.clear();
	if (!command({ "pvesh", "get", "/cluster/nextid", "--output-format", "json" }, o, e)) return false;
	for (char ch : o) if (isdigit((unsigned char)ch)) n += ch;
	if (n.empty()) e = "Proxmox hat keine freie Nummer genannt.";
	return !n.empty();
}
bool Proxmox::create(const std::string& node, const PveConf& c, std::string& id, std::string& e) {
	std::string n;
	if (!nextId(n, e)) return false;
	Args a = { "pvesh", "create", "/nodes/" + node + "/qemu", "--vmid", n };
	for (auto& x : c) if (x.first != "digest") { a.push_back("--" + x.first); a.push_back(x.second); }
	if (!task(a, e)) return false;
	id = node + "/" + n;
	return true;
}
bool Proxmox::remove(const Vm& vm, std::string& e) { return task({ "pvesh", "delete", vmPath(vm), "--purge", "1" }, e); }

bool Proxmox::onNode(const std::string& node, const Args& a, Args& out, std::string& e) {
	// Sind wir schon dort? Sonst über die Vertrauensstellung im Cluster, mit
	// denselben Optionen wie Proxmox selbst (PVE::SSHInfo).
	std::string o;
	if (!command({ "sh", "-c", "n=$(hostname -s); [ \"$n\" = \"$1\" ] && exit 0; ip=$(pvesh get /cluster/status --output-format json | grep -o '{[^}]*}' | grep \"\\\"name\\\":\\\"$1\\\"\" | sed -n 's/.*\"ip\":\"\\([^\"]*\\)\".*/\\1/p' | head -n 1); [ -n \"$ip\" ] || { echo \"Der Knoten $1 ist nicht erreichbar.\" >&2; exit 1; }; f=/etc/pve/nodes/$1/ssh_known_hosts; echo \"$ip\"; [ ! -f \"$f\" ] || echo \"$f\"", "sh", node }, o, e)) return false;
	const std::vector<std::string> l = lines(o);
	out.clear();
	if (l.empty() || trim(l[0]).empty()) { out = a; return true; }
	out = { "/usr/bin/ssh", "-e", "none", "-o", "BatchMode=yes", "-o", "HostKeyAlias=" + node };
	if (l.size() > 1 && !trim(l[1]).empty()) out.insert(out.end(), { "-o", "UserKnownHostsFile=" + trim(l[1]), "-o", "GlobalKnownHostsFile=none" });
	std::string c;
	for (auto& x : a) { c += c.empty() ? "'" : " '"; for (char ch : x) if (ch == '\'') c += "'\\''"; else c += ch; c += "'"; }
	out.insert(out.end(), { "root@" + trim(l[0]), "--", c });
	return true;
}
bool Proxmox::screenshot(const Vm& vm, std::string& image, std::string& e) {
	// Der Monitor von QEMU schreibt das Bild in eine Datei auf dem Knoten. PNG
	// kann er erst seit 7.1; ein PPM ist mehrere MB groß und wird gepackt.
	static const char S[] =
		"d=$(mktemp -d) || exit 1; trap 'rm -rf \"$d\"' EXIT; "
		"m() { pvesh create \"/nodes/$1/qemu/$2/monitor\" --command \"$3\" 2>&1; }; "
		"o=$(m \"$1\" \"$2\" \"screendump $d/s -f png\"); "
		"[ -s \"$d/s\" ] || o=$(m \"$1\" \"$2\" \"screendump $d/s\"); "
		"[ -s \"$d/s\" ] || { echo \"$o\" >&2; exit 1; }; "
		"if [ \"$(head -c 2 \"$d/s\")\" = P6 ]; then gzip -1 <\"$d/s\"; else cat \"$d/s\"; fi";
	Args a;
	image.clear();
	if (!onNode(vm.node, { "sh", "-c", S, "sh", vm.node, vm.id.substr(vm.id.find('/') + 1) }, a, e) || !command(a, image, e)) { image.clear(); return false; }
	if (image.size() > 2 && (unsigned char)image[0] == 0x1f && (unsigned char)image[1] == 0x8b) {
		std::string o;
		z_stream z = {};
		if (inflateInit2(&z, 15 + 32) != Z_OK) return false;
		z.next_in = (Bytef*)&image[0];
		z.avail_in = image.size();
		char b[65536];
		int r;
		do { z.next_out = (Bytef*)b; z.avail_out = sizeof b; r = inflate(&z, Z_NO_FLUSH); o.append(b, sizeof b - z.avail_out); } while (r == Z_OK && o.size() < (200u << 20));
		inflateEnd(&z);
		if (r != Z_STREAM_END) { image.clear(); e = "Das Bild kam unvollständig an."; return false; }
		image.swap(o);
	}
	return true;
}
bool Proxmox::volumePath(const std::string& node, const std::string& v, std::string& p, std::string& e) {
	Args a;
	std::string o;
	if (!onNode(node, { "pvesm", "path", v }, a, e) || !command(a, o, e)) return false;
	p = trim(o);
	return !p.empty();
}
bool Proxmox::alloc(const std::string& node, const std::string& storage, const std::string& type, const std::string& vmid, double bytes, std::string& volume, std::string& e) {
	const bool files = type == "dir" || type == "nfs" || type == "cifs" || type == "glusterfs" || type == "btrfs";
	Args a = { "pvesm", "alloc", storage, vmid, "", std::to_string((long long)std::ceil(bytes / 1024.0)) }, b;
	if (files && type != "btrfs") a.insert(a.end(), { "--format", "qcow2" });
	std::string o;
	if (!onNode(node, a, b, e) || !command(b, o, e)) return false;
	const size_t q = o.find("created '");
	if (q == std::string::npos) { e = "Proxmox hat den Speicherplatz nicht bestätigt: " + trim(o); return false; }
	volume = o.substr(q + 9, o.find('\'', q + 9) - q - 9);
	return true;
}
bool Proxmox::freeVolume(const std::string& node, const std::string& v, std::string& e) { Args a; return onNode(node, { "pvesm", "free", v }, a, e) && command(a, e); }

// ---------------------------------------------------------------------
// Gemeinsame Festplatten
// ---------------------------------------------------------------------
const char* const SHARED = "shared-";
// Startet QEMU zwei Computer mit derselben Platte auf einem Server, lehnt es
// den zweiten ab ("Failed to get write lock"). share-rw erlaubt es. Als -global
// und nicht für die eine Platte (-set device.scsi1...): Sonst startet der
// Computer nicht mehr, sobald jemand die Platte entfernt.
static const char* const SHARE_RW = "-global scsi-hd.share-rw=on";

std::string owner(const std::string& volume) {
	const size_t c = volume.find(':');
	if (c == std::string::npos || starts(volume, "/")) return "";
	for (const char* pre : { "vm-", "base-" }) {
		for (size_t p = volume.find(pre, c); p != std::string::npos; p = volume.find(pre, p + 1)) {
			if (volume[p - 1] != ':' && volume[p - 1] != '/') continue;
			const size_t a = p + strlen(pre), b = volume.find('-', a);
			if (b != std::string::npos && b > a && volume.find_first_not_of("0123456789", a) == b) return volume.substr(a, b - a);
		}
	}
	return "";
}

PveConf sharePve(const PveConf& c, const std::string& key, const std::string& volume, const std::string& serial) {
	PveConf n = c;
	const auto i = c.find(key);
	PveProp p(i == c.end() ? "" : i->second);
	p.set("", volume);
	p.set("cache", "");                          // Vorgabe: kein Zwischenspeicher
	p.set("serial", serial);
	p.set("backup", "0");                        // eine laufend von zwei Seiten beschriebene Platte sichert man im Gast
	if (starts(volume, "/")) p.set("shared", "1");   // Gerät: auf allen Knoten dasselbe
	n[key] = p.str();
	const auto a = c.find("args");
	if (a == c.end() || a->second.find("share-rw=on") == std::string::npos) n["args"] = (a == c.end() || a->second.empty() ? "" : a->second + " ") + SHARE_RW;
	bool scsi = false;
	for (auto& x : c) scsi = scsi || numbered(x.first, "scsi");
	if (!scsi && !c.count("scsihw")) n["scsihw"] = "virtio-scsi-single";
	return n;
}

PveConf unsharePve(const PveConf& c, const std::string& key) {
	PveConf n = c;
	PveProp p(n[key]);
	p.set("serial", "");
	p.set("backup", "");
	n[key] = p.str();
	for (auto& x : n) if (isDisk(x.first) && isShared(PveProp(x.second))) return n;   // eine andere braucht es noch
	const auto a = n.find("args");
	if (a != n.end()) {
		const size_t at = a->second.find(SHARE_RW);
		if (at != std::string::npos) a->second.erase(at, strlen(SHARE_RW));
		a->second = trim(a->second);
		if (a->second.empty()) n.erase(a);
	}
	return n;
}
bool isShared(const PveProp& d) { return starts(d.get("serial"), SHARED); }

// Zeilen "/etc/pve/nodes/KNOTEN/qemu-server/NUMMER.conf|scsi1: speicher:platte,..."
bool parseShared(const std::string& text, std::vector<SharedUse>& out) {
	out.clear();
	for (auto& l : lines(text)) {
		const size_t a = l.find("/nodes/"), b = l.find("/qemu-server/"), c = l.find(".conf|"), d = l.find(": ", c == std::string::npos ? 0 : c);
		if (a == std::string::npos || b == std::string::npos || c == std::string::npos || d == std::string::npos) continue;
		SharedUse u;
		u.node = l.substr(a + 7, b - a - 7);
		u.number = l.substr(b + 13, c - b - 13);
		u.key = l.substr(c + 6, d - c - 6);
		u.prop = trim(l.substr(d + 2));
		if (isDisk(u.key) && isShared(PveProp(u.prop))) out.push_back(u);
	}
	return true;
}
bool Proxmox::sharedDisks(std::vector<SharedUse>& out, std::string& e) {
	// /etc/pve ist auf jedem Knoten dasselbe; nach "[" kommen nur noch Snapshots
	std::string o;
	return command({ "sh", "-c", "for f in /etc/pve/nodes/*/qemu-server/*.conf; do [ -f \"$f\" ] || continue; awk '/^\\[/ { exit } /serial=shared-/ { print FILENAME \"|\" $0 }' \"$f\"; done" }, o, e) && parseShared(o, out);
}
bool Proxmox::convert(const Vm& vm, const std::string& key, const std::string& format, std::string& e) {
	PveConf c;
	if (!conf(vm, c, e)) return false;
	const std::string v = PveProp(c[key]).get("");
	return task({ "pvesh", "create", vmPath(vm) + "/move_disk", "--disk", key, "--storage", v.substr(0, v.find(':')), "--format", format, "--delete", "1" }, e);
}

bool parseLuns(const std::string& text, std::vector<Lun>& out) {
	std::map<std::string, Lun> by;               // echtes Gerät -> Platte; der Multipath-Name steht zuerst
	out.clear();
	for (auto& l : lines(text)) {
		std::vector<std::string> f;
		std::string cur;
		for (char c : l + "|") if (c == '|') { f.push_back(trim(cur)); cur.clear(); } else cur += c;
		if (f.size() < 4 || !starts(f[0], "/dev/") || by.count(f[1])) continue;
		Lun u;
		u.path = f[0]; u.size = atof(f[2].c_str()); u.model = f[3];
		if (u.size <= 0) continue;
		by[f[1]] = u;
		out.push_back(u);
	}
	return true;
}
Args lunCommand() {
	// Nur ganze Platten ohne Partitionen und ohne Inhalt. OCFS2 ist erlaubt: So
	// kommt ein weiterer Server an einen vorhandenen Cluster.
	return { "sh", "-c", "for l in /dev/disk/by-id/dm-uuid-mpath-* /dev/disk/by-id/wwn-*; do [ -b \"$l\" ] || continue; case $l in *-part*) continue;; esac; "
		"[ \"$(lsblk -nro NAME \"$l\" | wc -l)\" = 1 ] || continue; f=$(lsblk -dnro FSTYPE \"$l\"); [ -z \"$f\" ] || [ \"$f\" = ocfs2 ] || continue; "
		"[ -z \"$(blkid -p -s PTTYPE -o value \"$l\" 2>/dev/null)\" ] || continue; "
		"echo \"$l|$(readlink -f \"$l\")|$(lsblk -dnbro SIZE \"$l\")|$(lsblk -dnro MODEL \"$l\" | sed 's/\\\\x20/ /g')\"; done" };
}
bool Proxmox::luns(const std::string& node, std::vector<Lun>& out, std::string& e) { Args a; std::string o; return onNode(node, lunCommand(), a, e) && command(a, o, e) && parseLuns(o, out); }
bool Libvirt::luns(std::vector<Lun>& out, std::string& e) { std::string o; return command(lunCommand(), o, e) && parseLuns(o, out); }

bool Proxmox::borrowers(const Vm& vm, std::vector<std::string>& names, std::string& e) {
	const std::string id = vm.id.substr(vm.id.find('/') + 1);
	std::vector<Vm> all;
	names.clear();
	if (!list(all, e)) return false;
	for (auto& v : all) if (v.id != vm.id) {
		PveConf c;
		if (!conf(v, c, e)) return false;
		for (auto& x : c) if ((isDisk(x.first) || numbered(x.first, "unused")) && owner(PveProp(x.second).get("")) == id) { names.push_back(v.name); break; }
	}
	return true;
}

bool Proxmox::share(const std::vector<Vm>& vms, SharedDisk& d, std::vector<std::string>& done, std::string& e) {
	std::vector<PveConf> c(vms.size());
	done.clear();
	for (size_t i = 0; i < vms.size(); i++) if (!conf(vms[i], c[i], e)) { e = vms[i].name + ": " + e; return false; }
	// Wer hat die Platte schon? Sonst derselbe Anschluss bei allen, das hilft beim Nachsehen
	std::vector<std::string> key(vms.size());
	if (!d.volume.empty()) for (size_t i = 0; i < vms.size(); i++) for (auto& x : c[i]) if (isDisk(x.first) && PveProp(x.second).get("") == d.volume) {
		if (!numbered(x.first, "scsi")) { e = vms[i].name + ": Die Festplatte hängt an " + x.first + ". Gemeinsame Festplatten müssen am SCSI-Anschluss hängen."; return false; }
		key[i] = x.first;
		const std::string s = PveProp(x.second).get("serial");
		if (!s.empty()) d.serial = s;            // schon vergeben: dabei bleiben
	}
	std::string same;
	for (int n = 1; n < 31 && same.empty(); n++) { bool ok = true; for (auto& x : c) ok = ok && !x.count("scsi" + std::to_string(n)); if (ok) same = "scsi" + std::to_string(n); }
	for (auto& k : key) if (!k.empty()) { bool ok = true; for (size_t i = 0; i < c.size(); i++) ok = ok && (!key[i].empty() || !c[i].count(k)); if (ok) same = k; break; }
	for (size_t i = 0; i < vms.size(); i++) if (key[i].empty()) {
		key[i] = same.empty() ? freeKey(c[i], "scsi") : same;
		if (key[i].empty()) { e = vms[i].name + ": Am SCSI-Anschluss ist kein Platz mehr frei."; return false; }
	}
	for (size_t i = 0; i < vms.size(); i++) {
		const bool fresh = d.volume.empty();
		PveConf n = sharePve(c[i], key[i], fresh ? d.storage + ":" + std::to_string(d.gb) : d.volume, d.serial);
		if (fresh) { PveProp p(n[key[i]]); p.set("format", "raw"); n[key[i]] = p.str(); }
		std::vector<std::string> wait;
		if (!apply(vms[i], c[i], n, wait, e)) { e = vms[i].name + ": " + e; return false; }
		done.push_back(vms[i].name);
		if (fresh) {
			PveConf now;
			if (!conf(vms[i], now, e)) return false;
			d.volume = PveProp(now[key[i]]).get("");
			if (owner(d.volume).empty()) { d.volume.clear(); e = "Proxmox hat die neue Festplatte nicht bestätigt (" + key[i] + ")."; return false; }
		}
	}
	return true;
}

bool Libvirt::share(const std::vector<Vm>& vms, SharedDisk& d, std::vector<std::string>& done, std::string& e) {
	std::vector<Config> c(vms.size());
	done.clear();
	for (size_t i = 0; i < vms.size(); i++) {
		if (!config(vms[i].id, c[i], e)) { e = vms[i].name + ": " + e; return false; }
		for (auto& k : c[i].disks) if (!d.volume.empty() && k.path == d.volume && !k.serial.empty()) d.serial = k.serial;
	}
	if (d.volume.empty()) {
		std::string o;
		e = checkPath(d.storage);
		if (!e.empty()) return false;
		if (run({ "test", "-e", d.storage }, o, o, NULL) == 0) { e = "Die Datei \"" + d.storage + "\" gibt es bereits."; return false; }
		if (!command({ "sh", "-c", "umask 077; exec \"$@\"", "sh", "qemu-img", "create", "-q", "-f", "raw", "-o", "preallocation=falloc", "--", d.storage, std::to_string(d.gb) + "G" }, e)) {
			std::string x;
			command({ "rm", "-f", "--", d.storage }, x);
			return false;
		}
		d.volume = d.storage;
	} else if (!starts(d.volume, "/dev/")) {
		ImageInfo i;
		if (!imageInfo(d.volume, i, e)) return false;
		if (i.format != "raw") { e = "Die Datei hat das Format " + i.format + ". Gemeinsam benutzen lässt sich nur das Format raw."; return false; }
	}
	for (size_t i = 0; i < vms.size(); i++) {
		Config n = c[i];
		Disk* k = NULL;
		for (auto& x : n.disks) if (x.path == d.volume) k = &x;
		if (!k) {
			Disk x;
			x.bus = "scsi"; x.path = d.volume; x.dev = freeDev(n, "scsi", 0);
			if (x.dev.empty()) { e = vms[i].name + ": Am SCSI-Anschluss ist kein Platz mehr frei."; return false; }
			n.disks.push_back(x);
			k = &n.disks.back();
		}
		k->shared = true;
		k->serial = d.serial;
		if (!save(c[i], n, false, e)) { e = vms[i].name + ": " + e; return false; }
		done.push_back(vms[i].name);
	}
	return true;
}

void fromPve(const PveConf& p, Config& c) {
	auto get = [&](const char* k) { const auto i = p.find(k); return i == p.end() ? std::string() : i->second; };
	c = Config();
	c.name = get("name");
	c.notes = trim(get("description"));
	const PveProp m(get("memory"));
	c.memory = atol((m.get("current").empty() ? m.get("") : m.get("current")).c_str());
	if (c.memory < 16) c.memory = 512;
	const long b = atol(get("balloon").c_str());
	if (b > 0 && b < c.memory) { c.dynamic = true; c.minMemory = b; c.maxMemory = c.memory; }
	c.cpus = std::max(1, atoi(get("cores").c_str())) * std::max(1, atoi(get("sockets").c_str()));
	c.autostart = get("onboot") == "1";
	const PveProp g(get("agent"));
	c.agent = g.get("") == "1" || g.get("enabled") == "1";
	c.localtime = get("localtime") == "1" || (get("localtime").empty() && get("ostype").compare(0, 1, "w") == 0);
	if (get("bios") == "ovmf") { c.generation = 2; c.secureBoot = PveProp(get("efidisk0")).get("pre-enrolled-keys") == "1"; }
	c.tpm = p.count("tpmstate0");
	c.boot.clear();
	std::string order = PveProp(get("boot")).get("order");
	std::istringstream in(order);
	auto kind = [&](const std::string& k) { return k.compare(0, 3, "net") == 0 ? "network" : PveProp(get(k.c_str())).get("media") == "cdrom" ? "cdrom" : "hd"; };
	for (std::string k; std::getline(in, k, ';'); ) if (std::find(c.boot.begin(), c.boot.end(), kind(k)) == c.boot.end()) c.boot.push_back(kind(k));
	for (const char* x : { "hd", "cdrom", "network", "fd" }) if (std::find(c.boot.begin(), c.boot.end(), x) == c.boot.end()) c.boot.push_back(x);
}
PveConf toPve(const Config& c) {
	PveConf p;
	std::string n;
	// Proxmox verlangt einen DNS-Namen
	for (unsigned char ch : c.name) if (isalnum(ch) || ch == '-' || ch == '.') n += ch; else if (ch < 128 && !n.empty() && n.back() != '-') n += '-';
	while (!n.empty() && (n.back() == '-' || n.back() == '.')) n.pop_back();
	while (!n.empty() && (n[0] == '-' || n[0] == '.')) n.erase(0, 1);
	p["name"] = n.empty() ? "vm" : n;
	std::string notes = c.notes;
	if (p["name"] != c.name) notes = c.name + (notes.empty() ? "" : "\n\n" + notes);
	if (!notes.empty()) p["description"] = notes;
	p["memory"] = std::to_string(c.dynamic ? c.maxMemory : c.memory);
	if (c.dynamic) p["balloon"] = std::to_string(c.minMemory);
	p["cores"] = std::to_string(c.cpus);
	p["scsihw"] = "virtio-scsi-single";
	p["ostype"] = c.localtime ? "win10" : "l26";
	if (c.localtime) p["localtime"] = "1";
	if (c.autostart) p["onboot"] = "1";
	if (c.agent) p["agent"] = "1";
	if (c.generation == 2) { p["bios"] = "ovmf"; p["machine"] = "q35"; }
	return p;
}

} // namespace hv
