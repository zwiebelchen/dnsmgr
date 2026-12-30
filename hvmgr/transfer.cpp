// transfer.cpp -- siehe transfer.h
#include "transfer.h"
#include "../common/remote/remote.h"

#include <algorithm>
#include <boost/json.hpp>
#include <cmath>
#include <cstring>
#include <map>
#include <sstream>
#include <unistd.h>

namespace hv {

static std::string trim(const std::string& s) { const size_t a = s.find_first_not_of(" \t\r\n"); return a == std::string::npos ? "" : s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1); }
static std::vector<std::string> split(const std::string& s) { std::vector<std::string> v; std::istringstream i(s); for (std::string l; std::getline(i, l); ) v.push_back(l); return v; }

static bool cmd(Side& s, const Args& a, std::string& o, std::string& e, const std::string* in = NULL) {
	std::string x;
	o.clear();
	if (s.backend->run(a, o, x, in) == 0) return true;
	e = trim(x.empty() ? o : x);
	if (e.empty()) e = "Der Befehl " + a[0] + " ist auf " + s.name + " fehlgeschlagen.";
	return false;
}
static bool cmd(Side& s, const Args& a, std::string& e) { std::string o; return cmd(s, a, o, e); }
static bool sh(Side& s, const std::string& script, Args a, std::string& o, std::string& e, const std::string* in = NULL) { a.insert(a.begin(), { "sh", "-c", script, "sh" }); return cmd(s, a, o, e, in); }
static Args virsh(Args a) { a.insert(a.begin(), { "virsh", "-q", "-c", "qemu:///system" }); return a; }

int percentIn(const std::string& log) {
	int v = -1;
	for (size_t p = log.find('%'); p != std::string::npos; p = log.find('%', p + 1)) {
		size_t a = p;
		while (a > 0 && log[a - 1] == ' ') a--;
		// qemu-img: "(12.34/100%)", virsh: "[ 12 %]"
		if (a >= 4 && log.compare(a - 4, 4, "/100") == 0) a -= 4;
		size_t b = a;
		while (b > 0 && (isdigit((unsigned char)log[b - 1]) || log[b - 1] == '.')) b--;
		if (b < a) v = std::min(100, (int)atof(log.substr(b, a - b).c_str()));
	}
	return v;
}

// ---------------------------------------------------------------------
// Aufgaben, die auf dem Server laufen, während wir nachsehen
// ---------------------------------------------------------------------
class Job {
	Side& s;
	std::string dir;
public:
	Job(Side& x) : s(x) {}
	~Job() { std::string o, e; if (!dir.empty()) sh(s, "p=$(cat \"$1/pid\" 2>/dev/null); [ -e \"$1/rc\" ] || [ -z \"$p\" ] || kill -- -\"$p\" 2>/dev/null; rm -rf -- \"$1\"", { dir }, o, e); }
	bool start(const std::string& script, Args a, std::string& e) {
		std::string o;
		a.insert(a.begin(), script);
		if (!sh(s, "umask 077; d=$(mktemp -d /run/ice2k-job.XXXXXX) || exit 1; x=$1; shift; printf '%s' \"$x\" > \"$d/run\"\n"
		           "setsid sh -c 'd=$1; shift; echo $$ > \"$d/pid\"; sh \"$d/run\" \"$@\" > \"$d/log\" 2>&1; echo $? > \"$d/rc.neu\"; mv \"$d/rc.neu\" \"$d/rc\"' sh \"$d\" \"$@\" > /dev/null 2>&1 < /dev/null &\necho \"$d\"", a, o, e)) return false;
		dir = trim(o);
		return true;
	}
	// Wartet bis zum Ende; Fortschritt aus dem Protokoll
	bool wait(Progress& p, const std::string& what, std::string& e, std::function<void()> cancel = nullptr) {
		int bad = 0;
		for (bool asked = false;; usleep(700000)) {
			std::string o, x;
			if (!sh(s, "tail -c 1500 \"$1/log\" 2>/dev/null; echo; echo \"@@$(cat \"$1/rc\" 2>/dev/null)\"", { dir }, o, x)) { if (++bad > 20) { e = "Die Verbindung mit " + s.name + " ist abgerissen: " + x; return false; } continue; }
			bad = 0;
			const size_t q = o.rfind("@@");
			const std::string rc = q == std::string::npos ? "" : trim(o.substr(q + 2)), log = o.substr(0, q);
			if (rc == "0") return true;
			if (!rc.empty()) {
				e.clear();
				std::string t = log;
				for (char& c : t) if (c == '\r') c = '\n';
				for (auto& l : split(t)) if (!trim(l).empty() && l.find("/100%)") == std::string::npos && l.find(" %]") == std::string::npos) e += (e.empty() ? "" : "\n") + trim(l);
				if (p.stop) e = "Der Vorgang wurde abgebrochen.";
				if (e.empty()) e = "Der Vorgang auf " + s.name + " ist fehlgeschlagen (Code " + rc + ").";
				return false;
			}
			if (p.stop && !asked) { asked = true; if (cancel) cancel(); else { e = "Der Vorgang wurde abgebrochen."; return false; } }
			p.show(what, percentIn(log));
		}
	}
};

// ---------------------------------------------------------------------
// Ein Socket von einem Server zum anderen, durch dieses Programm hindurch
// ---------------------------------------------------------------------
class Relay {
	Side &a, &b;
	std::string local, forwardL, forwardR, dirB;
	static remote::Target target(const Side& s) { remote::Target t; std::string e; remote::parse(s.ssh, t, e); return t; }
	static bool control(const Side& s, const char* what, const char* flag, const std::string& f, std::string& e) {
		const remote::Target t = target(s);
		remote::Args x = remote::sshArgs(t);
		std::string o;
		x.insert(x.end(), { "-O", what, flag, f, "--", t.host });
		return remote::run(x, o, &e, true) == 0;
	}
public:
	std::string path;                      // so heißt er auf b
	Relay(Side& from, Side& to) : a(from), b(to) {}
	~Relay() {
		std::string e, o;
		if (!forwardR.empty()) control(b, "cancel", "-R", forwardR, e);
		if (!forwardL.empty()) control(a, "cancel", "-L", forwardL, e);
		if (!local.empty()) unlink(local.c_str());
		if (!dirB.empty()) sh(b, "rm -rf -- \"$1\"", { dirB }, o, e);
	}
	bool open(const std::string& on, std::string& e) {
		static std::atomic<int> n{ 0 };
		std::string l = on;
		if (!a.ssh.empty()) {
			local = l = remote::socketDir() + "/x" + std::to_string(getpid()) + "-" + std::to_string(++n);
			unlink(l.c_str());
			forwardL = l + ":" + on;
			if (!control(a, "forward", "-L", forwardL, e)) { forwardL.clear(); e = "Der Tunnel zu " + a.name + " kam nicht zustande. " + e; return false; }
		}
		path = l;
		if (b.ssh.empty()) return true;
		std::string o;
		if (!sh(b, "umask 077; d=$(mktemp -d /run/ice2k-weg.XXXXXX) && chown \"${SUDO_UID:-0}\" \"$d\" && echo \"$d\"", {}, o, e)) return false;
		dirB = trim(o);
		path = dirB + "/s";
		forwardR = path + ":" + l;
		if (!control(b, "forward", "-R", forwardR, e)) { forwardR.clear(); e = "Der Tunnel zu " + b.name + " kam nicht zustande. " + e; return false; }
		return true;
	}
};
// Wem ein Socket auf diesem Server gehören muss, damit der Tunnel ihn öffnen darf
static std::string owner(const Side& s) { return s.ssh.empty() ? std::to_string(getuid()) : ""; }

class NbdExport {
	Side& s;
	std::string dir;
public:
	std::string socket;
	NbdExport(Side& x) : s(x) {}
	~NbdExport() { std::string o, e; if (!dir.empty()) sh(s, "kill \"$(cat \"$1/pid\" 2>/dev/null)\" 2>/dev/null; rm -rf -- \"$1\"", { dir }, o, e); }
	bool open(const SourceDisk& d, std::string& e) {
		std::string o;
		if (!sh(s, "command -v qemu-nbd > /dev/null || { echo 'qemu-nbd fehlt (Paket qemu-utils).' >&2; exit 1; }\n"
		           "umask 077; u=${1:-${SUDO_UID:-0}}; d=$(mktemp -d /run/ice2k-nbd.XXXXXX) || exit 1\n"
		           "qemu-nbd --fork --pid-file=\"$d/pid\" --read-only --socket=\"$d/s\" --format=\"$2\" -- \"$3\" > \"$d/log\" 2>&1 || { cat \"$d/log\" >&2; rm -rf \"$d\"; exit 1; }\n"
		           "chown \"$u\" \"$d\" \"$d/s\"; echo \"$d\"", { owner(s), d.format, d.path }, o, e)) return false;
		dir = trim(o);
		socket = dir + "/s";
		return true;
	}
};

// fresh: legt die Zieldatei an; sonst ist das Ziel schon da (Datenträger bei Proxmox)
static bool copyDisk(Side& from, const SourceDisk& d, Side& to, const std::string& path, const std::string& format, bool fresh, bool zero, Progress& p, const std::string& what, std::string& e) {
	NbdExport x(from);
	Relay r(from, to);
	if (!x.open(d, e) || !r.open(x.socket, e)) return false;
	Job j(to);
	const std::string s = fresh ? "umask 077; set -C; : > \"$3\" || exit 1; set +C\nqemu-img convert -p -f raw -O \"$2\" \"$1\" \"$3\" && exit 0\nrm -f -- \"$3\"; exit 1\n"
	                            : "exec qemu-img convert -p -n " + std::string(zero ? "--target-is-zero " : "") + "-f raw -O \"$2\" \"$1\" \"$3\"\n";
	if (!j.start(s, { "nbd+unix:///?socket=" + r.path, format, path }, e)) return false;
	if (j.wait(p, what, e)) return true;
	if (fresh) { std::string o, x2; if (p.stop) sh(to, "sleep 1; rm -f -- \"$1\"", { path }, o, x2); }
	return false;
}

// ---------------------------------------------------------------------
// Beschreibung des Computers lesen
// ---------------------------------------------------------------------
static const char VOLUME[] = "use PVE::Storage; my $v=shift; my $c=PVE::Storage::config(); PVE::Storage::activate_volumes($c,[$v]); my $p=PVE::Storage::path($c,$v); my ($s,$f)=PVE::Storage::volume_size_info($c,$v,15); print \"$f\\n$s\\n$p\\n\";";
static bool volume(Side& s, const std::string& id, SourceDisk& d, std::string& e) {
	std::string o;
	if (!cmd(s, { "perl", "-e", VOLUME, id }, o, e)) return false;
	const std::vector<std::string> l = split(o);
	if (l.size() < 3 || l[2].empty()) { e = "Der Datenträger " + id + " ist nicht erreichbar."; return false; }
	d.format = l[0]; d.size = atof(l[1].c_str()); d.path = l[2];
	if (d.format == "subvol") { e = "Der Datenträger " + id + " gehört zu einem Container."; return false; }
	return true;
}
bool ownNode(Side& s, std::string& n, std::string& e) { std::string o; if (!cmd(s, { "hostname", "-s" }, o, e)) return false; n = trim(o); return !n.empty(); }
std::string ownAddress(Side& s) {
	std::string o, e;
	if (!s.ssh.empty()) { remote::Target t; if (remote::parse(s.ssh, t, e) && t.host.find_first_not_of("0123456789.") == std::string::npos) return t.host; }
	cmd(s, { "hostname", "-I" }, o, e);
	return trim(o.substr(0, o.find(' ')));
}

static bool readPve(Side& from, const Vm& vm, Config& c, std::vector<SourceDisk>& disks, std::vector<std::string>& w, PveConf& p, std::string& e) {
	Proxmox* px = from.pve();
	std::string n;
	if (!ownNode(from, n, e)) return false;
	if (n != vm.node) { e = "Der virtuelle Computer liegt auf dem Knoten " + vm.node + ", verbunden sind Sie mit " + n + ".\n\nVerbinden Sie den Hyper-V-Manager mit " + vm.node + ", oder verschieben Sie den Computer erst innerhalb des Clusters."; return false; }
	if (!px->conf(vm, p, e)) return false;
	fromPve(p, c);
	const std::string hw = p.count("scsihw") ? p["scsihw"] : "lsi";
	const bool virtio = hw.compare(0, 6, "virtio") == 0;
	int sd = 0, vd = 0, hd = 0;
	bool other = false;
	for (auto& x : p) {
		if (isDisk(x.first)) {
			const PveProp d(x.second);
			std::string bus = x.first.substr(0, x.first.find_first_of("0123456789"));
			Disk k;
			k.kind = d.get("media") == "cdrom" ? Disk::DVD : Disk::HARD;
			if (k.kind == Disk::DVD && d.get("").find("cloudinit") != std::string::npos) { w.push_back("Das Cloud-Init-Laufwerk " + x.first + " wird nicht übernommen."); continue; }
			if (bus == "ide" && c.generation == 2) bus = "sata";       // q35 hat bei libvirt kein IDE
			if (bus == "scsi" && !virtio) { bus = "sata"; w.push_back("Die Festplatte " + x.first + " hängt an einem Controller \"" + hw + "\", den es am Ziel nicht gibt. Sie kommt an SATA."); }
			k.bus = bus;
			if (bus == "ide" && hd > 3) bus = k.bus = "sata";
			k.dev = bus == "virtio" ? std::string("vd") + (char)('a' + vd++) : bus == "ide" ? std::string("hd") + (char)('a' + hd++) : std::string("sd") + (char)('a' + sd++);
			if (k.kind == Disk::HARD) {
				SourceDisk s;
				const std::string v = d.get("");
				if (v.empty() || v[0] == '/') { s.path = v; s.format = "raw"; std::string o; if (!cmd(from, { "blockdev", "--getsize64", v }, o, e)) return false; s.size = atof(o.c_str()); }
				else if (!volume(from, v, s, e)) return false;
				k.path = v;
				disks.push_back(s);
			}
			c.disks.push_back(k);
		} else if (x.first.compare(0, 3, "net") == 0) {
			const PveProp n(x.second);
			Nic k;
			for (auto& y : n.parts) for (const char* m : { "virtio", "e1000", "e1000e", "rtl8139", "vmxnet3", "ne2k_pci" }) if (y.first == m) { k.model = m; k.mac = y.second; for (char& ch : k.mac) ch = (char)tolower(ch); }
			if (k.model.empty()) { k.model = n.get("model").empty() ? "virtio" : n.get("model"); k.mac = n.get("macaddr"); }
			k.vlan = atoi(n.get("tag").c_str());
			c.nics.push_back(k);
		} else if (x.first.compare(0, 7, "hostpci") == 0 || x.first.compare(0, 3, "usb") == 0 || x.first == "args") other = true;
	}
	if (other) w.push_back("Durchgereichte Geräte (USB, PCI) und eigene QEMU-Optionen werden nicht übernommen.");
	if (c.tpm) w.push_back("Der Inhalt des TPM wird nicht übernommen, es ist am Ziel leer. Halten Sie den Wiederherstellungsschlüssel von BitLocker bereit.");
	return true;
}

bool readMachine(Side& from, const Vm& vm, Config& c, std::vector<SourceDisk>& disks, std::vector<std::string>& w, std::string& e) {
	disks.clear();
	w.clear();
	if (from.pve()) { PveConf p; return readPve(from, vm, c, disks, w, p, e); }
	if (!from.virt()->config(vm.id, c, e)) return false;
	for (auto& d : c.disks) if (d.kind == Disk::HARD) {
		ImageInfo i;
		if (d.path.empty()) { e = "Die Festplatte " + d.dev + " liegt nicht in einer Datei oder auf einem Gerät. Das lässt sich hier nicht verschieben."; return false; }
		if (!from.virt()->imageInfo(d.path, i, e)) return false;
		SourceDisk s;
		s.path = d.path; s.format = i.format; s.size = i.size;
		disks.push_back(s);
		if (i.snapshots) w.push_back(d.dev + ": Snapshots werden nicht übernommen, nur der jetzige Stand.");
	}
	if (c.xml.find("<hostdev") != std::string::npos) w.push_back("Durchgereichte Geräte (USB, PCI) gibt es am Ziel nicht.");
	return true;
}

// ---------------------------------------------------------------------
// UEFI-Variablen und TPM: klein, gehen durch die Befehlsverbindung
// ---------------------------------------------------------------------
static const size_t VARS = 540672;       // Größe der Variablen bei der 4-MB-Firmware
static bool readVars(Side& s, const std::string& path, const std::string& format, std::string& b64, std::string& e) {
	return sh(s, "umask 077; t=$(mktemp) || exit 1; qemu-img convert -f \"$2\" -O raw -- \"$1\" \"$t\" || { rm -f \"$t\"; exit 1; }\nn=$(stat -c %s \"$t\"); [ \"$n\" -ge \"$3\" ] || { rm -f \"$t\"; echo 'Die UEFI-Variablen haben das alte Format (2 MB).' >&2; exit 1; }\nhead -c \"$3\" \"$t\" | base64 -w0; rm -f \"$t\"", { path, format, std::to_string(VARS) }, b64, e);
}
static bool imageFormat(Side& s, const std::string& path, std::string& f, std::string& e) {
	std::string o;
	if (!cmd(s, { "qemu-img", "info", "-U", "--output=json", "--", path }, o, e)) return false;
	boost::system::error_code ec;
	const boost::json::value v = boost::json::parse(o, ec);
	if (ec || !v.is_object() || !v.as_object().if_contains("format")) { e = "Das Format von " + path + " ist nicht erkennbar."; return false; }
	f = v.as_object().at("format").as_string().c_str();
	return true;
}
static std::string varsPath(const std::string& name) { std::string n; for (char c : name) n += c == '/' ? '_' : c; return "/var/lib/libvirt/qemu/nvram/" + n + "_VARS.fd"; }
static bool writeVirtVars(Side& s, const std::string& path, const std::string& b64, std::string& e) {
	std::string o;
	return sh(s, "umask 077; [ ! -e \"$1\" ] || { echo \"Die Datei $1 gibt es schon.\" >&2; exit 1; }; mkdir -p \"${1%/*}\"; base64 -d > \"$1\" && { chown --reference=\"${1%/*}\" \"$1\"; chmod 600 \"$1\"; }", { path }, o, e, &b64);
}

static bool nameFree(Side& s, const std::string& n, std::string& e) {
	std::vector<Vm> all;
	if (!s.backend->list(all, e)) return false;
	for (auto& v : all) if (v.name == n) { e = "Auf " + s.name + " gibt es schon einen virtuellen Computer namens \"" + n + "\"."; return false; }
	return true;
}
static bool stopSource(Side& from, const Vm& vm, bool& was, Progress& p, std::string& e) {
	was = vm.phase == RUNNING;
	if (vm.phase == OFF) return true;
	if (vm.phase != RUNNING) { e = "Der virtuelle Computer ist angehalten oder gespeichert. Setzen Sie ihn fort, oder schalten Sie ihn aus."; return false; }
	std::string x;
	bool sent = from.backend->power(vm, SHUTDOWN, x);
	for (int i = 0; i < 90; i++) {
		std::vector<Vm> all;
		if (from.backend->list(all, e)) for (auto& v : all) if (v.id == vm.id && v.phase == OFF) return true;
		if (p.stop) { e = "Das Verschieben wurde abgebrochen. Der virtuelle Computer wird noch heruntergefahren."; return false; }
		if (!sent) { e = "Der virtuelle Computer ließ sich nicht herunterfahren.\n" + x; return false; }
		p.show("Das Betriebssystem wird heruntergefahren...", -1);
		usleep(2000000);
	}
	e = "Das Betriebssystem hat drei Minuten lang nicht auf das Herunterfahren reagiert. Fahren Sie es selbst herunter, und versuchen Sie es dann erneut.";
	return false;
}

// ---------------------------------------------------------------------
// Ziel: Proxmox
// ---------------------------------------------------------------------
static bool intoPve(Side& from, Side& to, const Transfer& t, Config c, const std::vector<SourceDisk>& disks, Progress& p, std::string& id, std::vector<std::string>& w, std::string& e) {
	Proxmox* px = to.pve();
	std::string own, b64;
	if (!ownNode(to, own, e)) return false;
	if (own != t.node) { e = "Kopieren geht nur auf den Knoten, mit dem Sie verbunden sind (" + own + ")."; return false; }
	c.name = t.name;
	PveConf n = toPve(c);
	if (c.generation == 2) {
		std::string f, x;
		const std::string v = c.nvram.empty() ? varsPath(c.name) : c.nvram;
		if (from.pve() || !imageFormat(from, v, f, x) || !readVars(from, v, f, b64, x)) { b64.clear(); w.push_back("Die UEFI-Einträge konnten nicht übernommen werden (" + x + "). Das Betriebssystem wird am Ziel neu gesucht."); }
		n["efidisk0"] = t.place + ":1,efitype=4m,pre-enrolled-keys=" + (c.secureBoot ? "1" : "0");
	}
	if (c.tpm) { n["tpmstate0"] = t.place + ":1,version=v2.0"; w.push_back("Der Inhalt des TPM wird nicht übernommen, es ist am Ziel leer. Halten Sie den Wiederherstellungsschlüssel von BitLocker bereit."); }
	int k = 0;
	for (auto& x : c.nics) {
		if (k > 31) break;
		std::string m = x.model.empty() ? "virtio" : x.model;
		if (m != "virtio" && m != "e1000" && m != "e1000e" && m != "rtl8139" && m != "vmxnet3" && m != "ne2k_pci") { w.push_back("Die Netzwerkkarte \"" + m + "\" gibt es bei Proxmox nicht; sie wird zu e1000."); m = "e1000"; }
		std::string mac = x.mac;
		for (char& ch : mac) ch = (char)toupper(ch);
		n["net" + std::to_string(k++)] = m + (mac.empty() ? "" : "=" + mac) + (t.bridge.empty() ? "" : ",bridge=" + t.bridge) + (x.vlan && !t.bridge.empty() ? ",tag=" + std::to_string(x.vlan) : "");
	}
	p.show("Der virtuelle Computer wird auf " + to.name + " angelegt...", -1);
	if (!px->create(t.node, n, id, e)) return false;
	Vm made;
	made.id = id; made.node = t.node; made.name = n["name"];
	const std::string vmid = id.substr(id.find('/') + 1);
	auto undo = [&] { std::string x; if (!cmd(to, { "pvesh", "delete", "/nodes/" + t.node + "/qemu/" + vmid, "--purge", "1", "--destroy-unreferenced-disks", "1" }, x)) e += "\n\nDer unfertige Computer " + vmid + " auf " + to.name + " ließ sich nicht löschen: " + x; id.clear(); return false; };
	PveConf old, now;
	if (!px->conf(made, old, e)) return undo();
	now = old;
	if (!b64.empty()) {
		SourceDisk v;
		std::string o, x;
		if (!volume(to, PveProp(old["efidisk0"]).get(""), v, x) || !sh(to, "umask 077; f=$(mktemp) || exit 1; base64 -d > \"$f\" && qemu-img convert -n -f raw -O \"$2\" -- \"$f\" \"$1\"; r=$?; rm -f \"$f\"; exit $r", { v.path, v.format }, o, x, &b64)) w.push_back("Die UEFI-Einträge konnten nicht übernommen werden (" + x + ").");
	}
	std::string order;
	std::vector<std::string> cds, hds;
	int i = 0;
	for (auto& d : c.disks) {
		if (d.kind == Disk::FLOPPY) { w.push_back("Das Diskettenlaufwerk wird nicht übernommen."); continue; }
		std::string bus = d.bus == "virtio" || d.bus == "scsi" || d.bus == "sata" || d.bus == "ide" ? d.bus : "sata";
		if (bus == "ide" && c.generation == 2) bus = "sata";
		// Platz nach dem Buchstaben, damit z.B. hdc auch ide2 bleibt
		std::string key = d.dev.size() > 2 ? bus + std::to_string(d.dev.back() - 'a') : "";
		if (key.empty() || now.count(key) || (bus == "sata" && d.dev.back() > 'f')) key = freeKey(now, bus);
		if (key.empty()) { e = "Bei Proxmox ist kein Anschluss mehr für " + d.dev + " frei."; return undo(); }
		if (d.kind == Disk::DVD) { now[key] = "none,media=cdrom"; cds.push_back(key); continue; }
		const SourceDisk& s = disks[i++];
		std::string vol;
		SourceDisk z;
		if (!px->alloc(t.node, t.place, t.storageType, vmid, s.size, vol, e) || !volume(to, vol, z, e)) return undo();
		const bool zero = t.storageType != "lvm" && t.storageType != "iscsi" && t.storageType != "iscsidirect";
		if (!copyDisk(from, s, to, z.path, z.format, false, zero, p, "Festplatte " + std::to_string(i) + " von " + std::to_string(disks.size()) + " wird kopiert...", e)) return undo();
		now[key] = vol + (bus == "scsi" || bus == "virtio" ? ",iothread=1" : "");
		hds.push_back(key);
	}
	for (auto& b : c.boot) {
		if (b == "hd") for (auto& x : hds) order += (order.empty() ? "" : ";") + x;
		if (b == "cdrom") for (auto& x : cds) order += (order.empty() ? "" : ";") + x;
		if (b == "network" && now.count("net0")) order += (order.empty() ? "" : ";") + std::string("net0");
	}
	if (!order.empty()) now["boot"] = "order=" + order;
	for (int q = 0; q < 2; q++) if (c.com[q].type != Com::NONE) now["serial" + std::to_string(q)] = "socket";
	std::vector<std::string> wait;
	if (!px->apply(made, old, now, wait, e)) return undo();
	return true;
}

// ---------------------------------------------------------------------
// Ziel: QEMU/KVM
// ---------------------------------------------------------------------
static bool intoVirt(Side& from, Side& to, const Transfer& t, Config c, const std::vector<SourceDisk>& disks, const PveConf& pve, Progress& p, std::string& id, std::vector<std::string>& w, std::string& e) {
	Libvirt* v = to.virt();
	std::string o, b64, tpm;
	const std::string oldId = c.id;
	std::vector<std::string> made;
	auto undo = [&] { std::string x, y; for (auto& f : made) sh(to, "rm -f -- \"$1\"", { f }, x, y); return false; };
	if (c.generation == 2) {
		std::string f, x;
		bool ok;
		if (from.pve()) { SourceDisk d; const auto k = pve.find("efidisk0"); ok = k != pve.end() && volume(from, PveProp(k->second).get(""), d, x) && readVars(from, d.path, d.format, b64, x); }
		else { const std::string n = c.nvram.empty() ? varsPath(c.name) : c.nvram; ok = imageFormat(from, n, f, x) && readVars(from, n, f, b64, x); }
		c.nvram = varsPath(t.name);
		if (ok) { if (!writeVirtVars(to, c.nvram, b64, e)) return false; made.push_back(c.nvram); }
		else { w.push_back("Die UEFI-Einträge konnten nicht übernommen werden (" + x + "). Das Betriebssystem wird am Ziel neu gesucht."); if (from.pve()) c.nvram.clear(); }
	}
	if (c.tpm && from.virt()) {
		std::string x;
		if (!sh(from, "[ -d \"/var/lib/libvirt/swtpm/$1\" ] && tar -C /var/lib/libvirt/swtpm -cz -- \"$1\" | base64 -w0", { oldId }, tpm, x) || !sh(to, "mkdir -p /var/lib/libvirt/swtpm && base64 -d | tar -C /var/lib/libvirt/swtpm -xz", {}, o, x, &tpm)) w.push_back("Der Inhalt des TPM konnte nicht übernommen werden, es ist am Ziel leer.");
	}
	int i = 0;
	std::string stem;
	for (char ch : t.name) stem += ch == '/' ? '_' : ch;
	for (auto& d : c.disks) {
		if (d.kind != Disk::HARD) { d.path.clear(); continue; }
		const SourceDisk& s = disks[i++];
		const std::string f = t.place + "/" + stem + (disks.size() > 1 ? "-" + std::to_string(i) : "") + ".qcow2";
		if (!copyDisk(from, s, to, f, "qcow2", true, false, p, "Festplatte " + std::to_string(i) + " von " + std::to_string(disks.size()) + " wird kopiert...", e)) return undo();
		made.push_back(f);
		d.path = f;
	}
	if (!t.keepNetwork) for (auto& n : c.nics) { n.network = t.network; n.bridge = t.bridge; if (t.bridge.empty() && n.vlan) { n.vlan = 0; w.push_back("Die VLAN-Kennung entfällt, weil das Ziel ein virtuelles Netzwerk ist."); } }
	c.name = t.name;
	const bool autostart = c.autostart;
	p.show("Der virtuelle Computer wird auf " + to.name + " angelegt...", -1);
	if (from.pve()) {
		c.autostart = false;
		if (!v->create(c, e)) return undo();
		id = c.id;
	} else {
		// Dieselbe Beschreibung mit neuen Pfaden; was wir nicht kennen, bleibt erhalten
		xml::Node d;
		const std::string x = writeConfig(c);
		if (x.empty() || !xml::parse(x, d)) { e = "Die Beschreibung des virtuellen Computers ist nicht lesbar."; return undo(); }
		xml::Node& dev = d.get("devices");
		dev.drop("emulator");
		for (auto& k : dev.kids) if (k.name == "disk" && k.attr("device") == "disk") { k.drop("backingStore"); k.get("driver").set("type", "qcow2"); }
		if (d.value("name") != t.name) { d.get("name").setText(t.name); d.drop("title"); }
		std::string text = xml::dump(d);
		if (!cmd(to, virsh({ "define", "/dev/stdin" }), o, e, &text)) {
			// Neuere Bauart, als der Zielserver kennt: die dortige Vorgabe nehmen
			xml::Node& ty = d.get("os").get("type");
			const std::string was = ty.attr("machine"), first = e;
			ty.set("machine", was.find("q35") != std::string::npos ? "q35" : "pc");
			text = xml::dump(d);
			if (!cmd(to, virsh({ "define", "/dev/stdin" }), o, e, &text)) { e = first; return undo(); }
			w.push_back("Die Bauart " + was + " kennt " + to.name + " nicht; verwendet wird die dortige Vorgabe. Windows verlangt danach womöglich eine neue Aktivierung.");
		}
		id = oldId;
		if (!v->hostService(c, e)) return false;
	}
	std::string x;
	if (autostart && (!v->startNetworks(id, x) || !cmd(to, virsh({ "autostart", id }), x))) w.push_back("Der automatische Start ließ sich nicht einschalten: " + x);
	return true;
}

// ---------------------------------------------------------------------
// Klonen auf demselben QEMU/KVM-Server
// ---------------------------------------------------------------------
// Laufender Computer: libvirt sichert alle Festplatten zum selben Zeitpunkt in
// neue Dateien, der Gast arbeitet weiter. Hat er den Agenten, schreibt er vorher
// seine Dateisysteme fertig. Bricht jemand ab, endet auch die Sicherung.
static const char BACKUP[] = R"SH(export LC_ALL=C
v() { virsh -q -c qemu:///system "$@"; }
printf '%s' "$2" > "$d/backup.xml"
fs=; v domfsfreeze "$1" > /dev/null 2>&1 && fs=1
v backup-begin "$1" "$d/backup.xml" --reuse-external > "$d/begin" 2>&1; r=$?
[ -z "$fs" ] || v domfsthaw "$1" > /dev/null 2>&1 || { sleep 1; v domfsthaw "$1"; }
[ $r = 0 ] || { sed 's/^error: //' "$d/begin"; exit 1; }
trap 'v domjobabort "$1" > /dev/null 2>&1; exit 1' TERM INT HUP
while j=$(v domjobinfo "$1" 2> /dev/null); do
	case "$j" in *Unbounded*|*Bounded*) ;; *) break ;; esac
	echo "$j" | awk '
		function b(x, u) { return x * (u == "TiB" ? 1048576 : u == "GiB" ? 1024 : u == "MiB" ? 1 : u == "KiB" ? 1 / 1024 : 1 / 1048576) }
		/^File processed:/ { a = b($3, $4) } /^File total:/ { t = b($3, $4) } END { if (t > 0) printf "[ %d %%]\n", 100 * a / t }'
	sleep 1
done
j=$(v domjobinfo "$1" --completed 2> /dev/null)
case "$j" in *Completed*) exit 0 ;; esac
m=$(echo "$j" | sed -n 's/^Error message: *//p')
echo "${m:-Die Sicherung der Festplatten ist gescheitert, oder der virtuelle Computer wurde ausgeschaltet.}"
exit 1
)SH";

bool clone(Side& s, const Vm& vm, const std::string& name, const std::string& dir, Progress& p, std::string& id, std::vector<std::string>& w, std::string& e) {
	Libvirt* v = s.virt();
	Config c;
	std::string o, x;
	w.clear();
	p.show("Die Beschreibung wird gelesen...", -1);
	e = checkName(name);
	if (!e.empty()) return false;
	// Der Stand von eben: Inzwischen kann der Computer gestartet worden sein
	std::vector<Vm> all;
	Phase now = OTHER;
	if (!v->list(all, e)) return false;
	for (auto& k : all) if (k.id == vm.id) now = k.phase;
	if (now == SAVED) { e = "Der virtuelle Computer ist gespeichert. Setzen Sie ihn fort, oder löschen Sie den gespeicherten Zustand."; return false; }
	if (now == OTHER) { e = "Der virtuelle Computer ist in einem Zustand, in dem er sich nicht klonen lässt."; return false; }
	const bool live = now != OFF;
	// Angezeigt wird der Titel; auch der eigentliche Name muss frei sein
	if (!nameFree(s, name, e)) return false;
	if (cmd(s, virsh({ "domuuid", "--domain", name }), o, x)) { e = "Den Namen \"" + name + "\" benutzt libvirt schon für einen anderen virtuellen Computer. Wählen Sie einen anderen."; return false; }
	if (!cmd(s, { "test", "-d", dir }, x)) { e = "Den Ordner \"" + dir + "\" gibt es auf " + s.name + " nicht."; return false; }
	if (!v->config(vm.id, c, e)) return false;
	xml::Node d;
	if (!xml::parse(c.xml, d) || !cmd(s, { "cat", "/proc/sys/kernel/random/uuid" }, o, e)) return false;
	const std::string uuid = trim(o);

	struct Copy { std::string dev, from, format, to; double size; };
	std::vector<Copy> copies;
	double used = 0;
	for (auto& k : d.get("devices").kids) if (k.name == "disk" && (k.attr("device") == "disk" || k.attr("device").empty())) {
		if (k.find("shareable") || k.find("readonly")) continue;
		Copy y;
		y.dev = k.attr("target", "dev");
		y.from = k.attr("type") == "file" ? k.attr("source", "file") : k.attr("type") == "block" ? k.attr("source", "dev") : "";
		if (y.from.empty()) { e = "Die Festplatte " + y.dev + " liegt nicht in einer Datei oder auf einem Gerät. Das lässt sich hier nicht klonen."; return false; }
		const xml::Node* src = k.find("source");
		if (k.find("encryption") || src->find("encryption")) { e = "Die Festplatte " + y.dev + " ist verschlüsselt. Das lässt sich hier nicht klonen."; return false; }
		ImageInfo i;
		if (!v->imageInfo(y.from, i, e)) return false;
		y.format = k.attr("driver", "type").empty() ? i.format : k.attr("driver", "type");
		y.size = i.size;
		used += i.used;
		if (i.snapshots) w.push_back(y.dev + ": Snapshots werden nicht übernommen, nur der jetzige Stand.");
		copies.push_back(y);
	}
	if (cmd(s, { "df", "-B1", "--output=avail", "--", dir }, o, x)) {
		const size_t nl = o.find('\n');
		const double free = nl == std::string::npos ? 0 : atof(o.c_str() + nl);
		if (free > 0 && used > free) { e = "In \"" + dir + "\" sind nur " + sizeText(free) + " frei. Die Festplatten belegen " + sizeText(used) + "."; return false; }
	}

	std::vector<std::string> made;
	std::string tpm;
	auto undo = [&] {
		std::string a, b;
		if (!made.empty()) { Args r = { "rm", "-f", "--" }; r.insert(r.end(), made.begin(), made.end()); cmd(s, r, a, b); }
		if (!tpm.empty()) cmd(s, { "rm", "-rf", "--", tpm }, a, b);
		return false;
	};
	std::map<std::string, std::string> files;
	std::string stem;
	for (char ch : name) stem += ch == '/' ? '_' : ch;
	for (size_t i = 0; i < copies.size(); i++) {
		// Leer angelegt gehört der Name uns; eine vorhandene Datei bleibt unberührt
		const std::string base = dir + "/" + stem + (copies.size() > 1 ? "-" + std::to_string(i + 1) : "");
		if (!sh(s, "umask 077; set -C; n=1; f=$1.qcow2; while [ -e \"$f\" ] || [ -L \"$f\" ]; do n=$((n + 1)); [ $n -lt 1000 ] || exit 1; f=\"$1 ($n).qcow2\"; done; : > \"$f\" && printf '%s\\n' \"$f\"", { base }, o, e)) return undo();
		copies[i].to = files[copies[i].dev] = trim(o);
		made.push_back(copies[i].to);
	}

	if (live && !copies.empty()) {
		// Selbst angelegt, damit nur root und QEMU die Dateien lesen dürfen
		for (auto& k : copies) if (!cmd(s, { "qemu-img", "create", "-q", "-f", "qcow2", "--", k.to, std::to_string((long long)k.size) }, e)) return undo();
		std::string b = "<domainbackup mode='push'><disks>";
		for (auto& k : copies) b += "<disk name='" + xml::escape(k.dev) + "' backup='yes' type='file'><driver type='qcow2'/><target file='" + xml::escape(k.to) + "'/></disk>";
		b += "</disks></domainbackup>";
		bool ok;
		{
			Job j(s);
			ok = j.start(std::string("d=${0%/run}\n") + BACKUP, { vm.id, b }, e) && j.wait(p, copies.size() > 1 ? "Die Festplatten werden im laufenden Betrieb kopiert..." : "Die Festplatte wird im laufenden Betrieb kopiert...", e);
		}
		if (!ok) { sleep(2); return undo(); }                // erst wenn die Sicherung beendet ist
	} else for (size_t i = 0; i < copies.size(); i++) {
		bool ok;
		{
			Job j(s);
			ok = j.start("exec qemu-img convert -p -f \"$1\" -O qcow2 -- \"$2\" \"$3\"\n", { copies[i].format, copies[i].from, copies[i].to }, e) && j.wait(p, "Festplatte " + std::to_string(i + 1) + " von " + std::to_string(copies.size()) + " wird kopiert...", e);
		}
		if (!ok) { sleep(1); return undo(); }
	}
	p.show("Der neue virtuelle Computer wird angelegt...", -1);

	std::string vars;
	if (const xml::Node* os = d.find("os")) if (const xml::Node* n = os->find("nvram")) {
		const std::string was = n->attr("source", "file").empty() ? n->value() : n->attr("source", "file");
		vars = varsPath(name);
		if (cmd(s, { "test", "-e", vars }, x)) { e = "Die Datei " + vars + " gibt es schon. Wählen Sie einen anderen Namen."; return undo(); }
		// Noch nie gestartet: Dann legt libvirt sie beim ersten Start an
		if (!was.empty() && cmd(s, { "test", "-e", was }, x)) {
			made.push_back(vars);
			if (!cmd(s, { "cp", "-p", "--", was, vars }, e)) return undo();
		}
	}
	if (c.tpm) {
		const std::string base = "/var/lib/libvirt/swtpm/";
		if (cmd(s, { "test", "-d", base + vm.id }, x)) {
			tpm = base + uuid;
			if (!sh(s, "cp -a -- \"$1\" \"$2\" && find \"$2\" -name .lock -delete", { base + vm.id, tpm }, o, e)) return undo();
		}
	}
	const std::string text = cloneXml(c.xml, name, uuid, files, vars, w);
	if (text.empty()) { e = "Die Beschreibung des virtuellen Computers ist nicht lesbar."; return undo(); }
	if (!cmd(s, virsh({ "define", "/dev/stdin" }), o, e, &text)) return undo();
	id = uuid;
	if (!v->hostService(c, x)) w.push_back("Dynamischer Arbeitsspeicher und Stoppaktion ließen sich nicht einrichten: " + x);
	return true;
}

// ---------------------------------------------------------------------
// QEMU/KVM nach QEMU/KVM im laufenden Betrieb
// ---------------------------------------------------------------------
// Reicht den Steueranschluss von libvirt weiter: Er ist nur für root offen,
// der Tunnel läuft aber als der angemeldete Benutzer.
static const char PASS[] = R"PY(import os, socket, sys, threading
path, uid = sys.argv[1], int(sys.argv[2])
real = next(p for p in ('/run/libvirt/virtqemud-sock', '/run/libvirt/libvirt-sock') if os.path.exists(p))
s = socket.socket(socket.AF_UNIX); s.bind(path); os.chown(path, uid, -1); s.listen(4)
def pump(a, b):
    try:
        while True:
            d = a.recv(65536)
            if not d: break
            b.sendall(d)
    except OSError: pass
    for x in (a, b):
        try: x.shutdown(socket.SHUT_RDWR)
        except OSError: pass
while True:
    a, _ = s.accept()
    b = socket.socket(socket.AF_UNIX); b.connect(real)
    for p in ((a, b), (b, a)): threading.Thread(target=pump, args=p, daemon=True).start()
)PY";
class LibvirtSocket {
	Side& s;
	std::string dir;
public:
	std::string socket;
	LibvirtSocket(Side& x) : s(x) {}
	~LibvirtSocket() { std::string o, e; if (!dir.empty()) sh(s, "kill \"$(cat \"$1/pid\")\" 2>/dev/null; rm -rf -- \"$1\"", { dir }, o, e); }
	bool open(std::string& e) {
		std::string o;
		if (!sh(s, "umask 077; u=${1:-${SUDO_UID:-0}}; d=$(mktemp -d /run/ice2k-virt.XXXXXX) || exit 1; printf '%s' \"$2\" > \"$d/p\"\n"
		           "setsid python3 \"$d/p\" \"$d/s\" \"$u\" > \"$d/log\" 2>&1 < /dev/null & echo $! > \"$d/pid\"\n"
		           "for i in 1 2 3 4 5 6 7 8 9 10; do [ -S \"$d/s\" ] && break; sleep 0.3; done; [ -S \"$d/s\" ] || { cat \"$d/log\" >&2; exit 1; }\nchown \"$u\" \"$d\"; echo \"$d\"", { owner(s), PASS }, o, e)) return false;
		dir = trim(o);
		socket = dir + "/s";
		return true;
	}
};

static bool live(Side& from, Side& to, const Transfer& t, const Config& c, const std::vector<SourceDisk>& disks, Progress& p, std::string& id, std::vector<std::string>& w, std::string& e) {
	std::string o, x;
	// Alles, was am Ziel fehlt, auf einmal nennen
	std::vector<Network> nets;
	std::vector<Interface> ifs;
	std::string bad;
	if (!to.virt()->networks(nets, e)) return false;
	to.virt()->interfaces(ifs);
	for (auto& n : c.nics) {
		bool ok = n.network.empty() && n.bridge.empty();
		for (auto& k : nets) if (!n.network.empty() && k.name == n.network) { ok = true; if (!k.active && !cmd(to, virsh({ "net-start", k.name }), x)) bad += "\n- Das virtuelle Netzwerk \"" + k.name + "\" startet nicht: " + x; }
		for (auto& k : ifs) if (!n.bridge.empty() && k.bridge && k.name == n.bridge) ok = true;
		if (!ok) bad += "\n- Es fehlt " + (n.network.empty() ? "die Bridge \"" + n.bridge + "\"." : "das virtuelle Netzwerk \"" + n.network + "\".");
	}
	for (auto& d : c.disks) {
		if (d.kind != Disk::HARD) { if (!d.path.empty() && !cmd(to, { "test", "-e", d.path }, x)) bad += "\n- Das eingelegte Medium " + d.path + " gibt es dort nicht. Werfen Sie es aus."; continue; }
		const bool have = cmd(to, { "test", "-e", d.path }, x);
		if (t.shared && !have) bad += "\n- Die Festplatte " + d.path + " ist dort nicht erreichbar.";
		if (!t.shared && have) bad += "\n- Die Datei " + d.path + " gibt es dort schon.";
	}
	if (!bad.empty()) { e = "Auf " + to.name + " fehlen Voraussetzungen für die Livemigration:\n" + bad; return false; }
	std::vector<std::string> made;
	auto undo = [&] { for (auto& f : made) { std::string y; sh(to, "rm -f -- \"$1\"", { f }, o, y); } return false; };
	int i = 0;
	if (!t.shared) for (auto& d : c.disks) if (d.kind == Disk::HARD) {
		const SourceDisk& s = disks[i++];
		char size[40];
		snprintf(size, sizeof size, "%.0f", s.size);
		if (!sh(to, "umask 077; mkdir -p -- \"${1%/*}\" && qemu-img create -q -f \"$2\" -- \"$1\" \"$3\"", { d.path, s.format, size }, o, e)) return undo();
		made.push_back(d.path);
	}
	{
		LibvirtSocket sock(to);
		Relay r(to, from);
		if (!sock.open(e) || !r.open(sock.socket, e)) return undo();
		Args a = virsh({ "migrate", "--live", "--persistent", "--undefinesource", "--verbose", "--auto-converge", "--abort-on-error" });
		a.erase(std::find(a.begin(), a.end(), "-q"));
		if (!t.shared) a.push_back("--copy-storage-all");
		const std::string ip = t.address.find(':') != std::string::npos ? "[" + t.address + "]" : t.address;
		a.insert(a.end(), { t.vm.id, "qemu+unix:///system?socket=" + r.path, "--migrateuri", "tcp://" + ip });
		if (!t.shared) a.insert(a.end(), { "--disks-uri", "tcp://" + ip });
		Job j(from);
		// Die gespeicherte Beschreibung mitgeben: Sonst wird der gerade zugeteilte
		// Arbeitsspeicher am Ziel zum Startwert.
		a.insert(a.begin(), c.xml);
		if (!j.start("d=${0%/*}; umask 077; printf '%s' \"$1\" > \"$d/xml\"; shift; exec \"$@\" --persistent-xml \"$d/xml\"\n", a, e)) return undo();
		if (!j.wait(p, "Der laufende Computer wird übertragen...", e, [&] { std::string y; cmd(from, virsh({ "domjobabort", t.vm.id }), y); })) {
			if (!p.stop && (e.find("onnect") != std::string::npos || e.find("refused") != std::string::npos || e.find("No route") != std::string::npos || e.find("Cannot assign") != std::string::npos)) e += "\n\n" + from.name + " muss " + t.address + " direkt erreichen, TCP 49152 bis 49215.";
			// Läuft er wirklich noch hier? Dann ist das Kopierte am Ziel wertlos
			std::string st;
			if (cmd(from, virsh({ "domstate", t.vm.id }), st, x) && !cmd(to, virsh({ "domstate", t.vm.id }), st, x)) return undo();
			return false;
		}
	}
	id = t.vm.id;
	Config n;
	if (!to.virt()->config(id, n, x) || !to.virt()->hostService(n, x)) w.push_back("Der Zusatzdienst auf " + to.name + " ließ sich nicht einrichten: " + x);
	if (c.autostart && !cmd(to, virsh({ "autostart", id }), x)) w.push_back("Der automatische Start ließ sich nicht einschalten: " + x);
	return true;
}

// ---------------------------------------------------------------------
bool transfer(Side& from, Side& to, const Transfer& t, Progress& p, std::string& id, std::vector<std::string>& w, std::string& e) {
	Config c;
	PveConf pve;
	std::vector<SourceDisk> disks;
	bool was = false;
	w.clear();
	p.show("Die Beschreibung wird gelesen...", -1);
	if (from.pve() ? !readPve(from, t.vm, c, disks, w, pve, e) : !readMachine(from, t.vm, c, disks, w, e)) return false;
	if (!nameFree(to, t.name, e)) return false;
	const bool files = from.virt() && !(t.live && t.shared);
	if (t.live) {
		if (!live(from, to, t, c, disks, p, id, w, e)) return false;
		if (t.removeSource && files) for (auto& d : disks) { std::string x; if (!cmd(from, { "rm", "-f", "--", d.path }, x)) w.push_back("Die Datei " + d.path + " auf " + from.name + " ließ sich nicht löschen: " + x); }
		return true;
	}
	if (!stopSource(from, t.vm, was, p, e)) return false;
	const bool ok = to.pve() ? intoPve(from, to, t, c, disks, p, id, w, e) : intoVirt(from, to, t, c, disks, pve, p, id, w, e);
	Vm off = t.vm;
	off.phase = OFF;
	if (!ok) {
		std::string x;
		if (was && !from.backend->power(off, START, x)) e += "\n\nDer virtuelle Computer ließ sich auf " + from.name + " nicht wieder starten: " + x;
		else if (was) e += "\n\nDer virtuelle Computer läuft wieder auf " + from.name + ".";
		return false;
	}
	std::string x;
	bool runs = true;
	if (was) {
		p.show("Der virtuelle Computer wird auf " + to.name + " gestartet...", -1);
		Vm n;
		n.id = id; n.name = t.name; n.node = t.node;
		if (!(runs = to.backend->power(n, START, x))) w.push_back("Der virtuelle Computer ist kopiert, startet auf " + to.name + " aber nicht: " + x + " Das Original auf " + from.name + " wurde deshalb nicht angetastet.");
	}
	if (t.removeSource && runs) {
		if (from.pve() ? !from.pve()->remove(t.vm, x) : !from.virt()->remove(t.vm, x)) w.push_back("Das Original auf " + from.name + " ließ sich nicht löschen: " + x);
		else if (files) for (auto& d : disks) if (!cmd(from, { "rm", "-f", "--", d.path }, x)) w.push_back("Die Datei " + d.path + " auf " + from.name + " ließ sich nicht löschen: " + x);
	} else if (c.autostart && runs) {
		// Sonst liefen nach dem nächsten Neustart beide, mit derselben Adresse
		if (from.pve() ? !cmd(from, { "pvesh", "set", "/nodes/" + t.vm.node + "/qemu/" + t.vm.id.substr(t.vm.id.find('/') + 1) + "/config", "--onboot", "0" }, x) : !cmd(from, virsh({ "autostart", t.vm.id, "--disable" }), x)) w.push_back("Der automatische Start des Originals ließ sich nicht abschalten: " + x);
	}
	return true;
}

// ---------------------------------------------------------------------
// Replikat
// ---------------------------------------------------------------------
const char REPLICA[] = R"PY(#!/usr/bin/python3
# ice2k-replica -- haelt eine Kopie eines virtuellen Computers auf einem anderen Server
# Von ice2k (hvmgr) angelegt; Aenderungen gehen beim naechsten Einrichten verloren.
# Aufruf: ice2k-replica UUID [--failover]
import fcntl, json, os, shlex, subprocess, sys, time
import xml.etree.ElementTree as ET

ID = sys.argv[1]
FAILOVER = '--failover' in sys.argv[2:]
CONF, STATE, MARK = '/etc/ice2k/replica/', '/var/lib/ice2k/replica/', '.ice2k-replik'
c = dict(l.rstrip('\n').split('=', 1) for l in open(CONF + ID + '.conf') if '=' in l)
SSH = ['ssh', '-i', CONF + 'id_ed25519', '-o', 'IdentitiesOnly=yes', '-o', 'BatchMode=yes', '-o', 'ConnectTimeout=20', '-o', 'ServerAliveInterval=30',
       '-o', 'StrictHostKeyChecking=yes', '-o', 'UserKnownHostsFile=' + CONF + 'known_hosts', '-p', c['port']]
HOST = 'root@' + c['target']
DIR = c['dir'].rstrip('/') + '/' + ID

class Bad(Exception): pass
def run(a, **k):
    r = subprocess.run(a, capture_output=True, text=True, env=dict(os.environ, LC_ALL='C.UTF-8'), **k)
    if r.returncode: raise Bad((r.stderr or r.stdout or 'Fehler bei ' + a[0]).strip()[-1500:])
    return r.stdout
def virsh(*a, **k): return run(['virsh', '-q', '-c', 'qemu:///system'] + list(a), **k)
def there(*a, **k): return run(SSH + [HOST, ' '.join(shlex.quote(x) for x in a)], **k)
def far(*a, **k): return there('virsh', '-q', '-c', 'qemu:///system', *a, **k)
def copy(files, to):
    # Ohne --inplace: bis zum Ende bleibt am Ziel der letzte vollstaendige Stand
    h = '[' + HOST.replace('root@', '') + ']' if ':' in c['target'] else c['target']
    run(['rsync', '-aS', '--no-owner', '--no-group', '--chmod=F600', '--delay-updates', '-e', ' '.join(shlex.quote(x) for x in SSH)] + files + ['root@' + h + ':' + to])

def disks(x):
    d = []
    for k in x.iter('disk'):
        if k.get('device', 'disk') != 'disk' or k.find('readonly') is not None: continue
        s = k.find('source')
        if s is None or not s.get('file'): raise Bad('Die Festplatte %s liegt nicht in einer Datei. Replikate gibt es nur fuer Dateien.' % k.find('target').get('dev'))
        d.append((k.find('target').get('dev'), s.get('file')))
    return d
def pivot(dev, over):
    virsh('blockcommit', ID, dev, '--active', '--pivot', '--wait')
    if os.path.exists(over): os.unlink(over)
def state(): return virsh('domstate', ID).strip()
# Rest eines abgebrochenen Laufs: zuerst zurueckfuehren
def tidy():
    for dev, f in disks(ET.fromstring(virsh('dumpxml', ID))):
        if f.endswith(MARK):
            if state() not in ('running', 'paused'): raise Bad('Ein frueherer Durchgang wurde abgebrochen. Starten Sie den virtuellen Computer einmal, dann raeumt das naechste Replikat auf.')
            pivot(dev, f)

def replicate():
    try: st = far('domstate', ID).strip()
    except Bad as e:
        if 'failed to get domain' in str(e).lower() or 'domain not found' in str(e).lower(): st = 'neu'
        else: raise
    if st not in ('neu', 'shut off'): raise Bad('Das Replikat auf %s laeuft. Es wird nicht ueberschrieben.' % c['target'])
    tidy()
    x = ET.fromstring(virsh('dumpxml', ID, '--inactive', '--security-info'))
    d = disks(x)
    if not d: raise Bad('Der virtuelle Computer hat keine Festplatte.')
    if len(set(os.path.basename(f) for _, f in d)) != len(d): raise Bad('Zwei Festplattendateien heissen gleich.')
    there('mkdir', '-p', '-m', '711', DIR)
    if state() in ('running', 'paused'):
        a = ['snapshot-create-as', ID, 'ice2k-replik', '--disk-only', '--no-metadata', '--atomic']
        ours = dict(d)
        for k in x.iter('disk'):
            t = k.find('target').get('dev')
            a += ['--diskspec', '%s,snapshot=external,file=%s' % (t, ours[t] + MARK) if t in ours else t + ',snapshot=no']
        try: virsh('qemu-agent-command', ID, '{"execute":"guest-ping"}', '--timeout', '5'); quiet = True
        except Bad: quiet = False
        try: virsh(*(a + (['--quiesce'] if quiet else [])))
        except Bad:
            if not quiet: raise
            virsh(*a)
        try: copy([f for _, f in d], DIR + '/')
        finally:
            for dev, f in d: pivot(dev, f + MARK)
    else: copy([f for _, f in d], DIR + '/')
    n = x.find('os/nvram')
    if n is not None and n.text and os.path.exists(n.text):
        copy([n.text], DIR + '/')
        n.text = DIR + '/' + os.path.basename(n.text)
        n.attrib.pop('template', None)
    tpm = '/var/lib/libvirt/swtpm/' + ID
    if x.find('devices/tpm') is not None and os.path.isdir(tpm):
        run(['rsync', '-a', '-e', ' '.join(shlex.quote(y) for y in SSH), tpm, 'root@' + c['target'] + ':/var/lib/libvirt/swtpm/'])
    for k in x.iter('disk'):
        s = k.find('source')
        if s is None: continue
        if k.get('device', 'disk') != 'disk': k.remove(s); continue
        s.set('file', DIR + '/' + os.path.basename(s.get('file')))
        b = k.find('backingStore')
        if b is not None: k.remove(b)
    t = x.find('title')
    name = t.text if t is not None and t.text else x.find('name').text
    if t is None: t = ET.Element('title'); x.insert(1, t)
    t.text = name + ' (Replikat)'
    x.find('name').text += '-replik'
    e = x.find('devices/emulator')
    if e is not None: x.find('devices').remove(e)
    ET.register_namespace('ice2k', 'https://github.com/zwiebelchen/dnsmgr/hvmgr')
    far('define', '/dev/stdin', input=ET.tostring(x, encoding='unicode'))

def save(**k):
    os.makedirs(STATE, exist_ok=True)
    f = STATE + ID + '.json'
    try: s = json.load(open(f))
    except (OSError, ValueError): s = {}
    s.update(k)
    with open(f + '.neu', 'w') as o: json.dump(s, o)
    os.replace(f + '.neu', f)

lock = open('/run/ice2k-replica-' + ID, 'w')
try: fcntl.flock(lock, fcntl.LOCK_EX if FAILOVER else fcntl.LOCK_EX | fcntl.LOCK_NB)
except OSError: sys.exit('Ein Durchgang laeuft schon.')
began = time.time()
save(running=True)
try:
    if FAILOVER:
        if state() == 'running':
            virsh('shutdown', ID)
            end = time.time() + 180
            while state() != 'shut off':
                if time.time() > end: raise Bad('Das Betriebssystem hat drei Minuten lang nicht auf das Herunterfahren reagiert.')
                time.sleep(2)
        elif state() != 'shut off': raise Bad('Der virtuelle Computer ist angehalten.')
    replicate()
    if FAILOVER:
        subprocess.run(['systemctl', 'disable', '--now', 'ice2k-replica-' + ID + '.timer'], capture_output=True)
        virsh('autostart', ID, '--disable')
        far('start', ID)
    save(running=False, ok=True, last=int(began), seconds=int(time.time() - began), error='', failover=FAILOVER)
except Exception as e:
    save(running=False, ok=False, error=str(e))
    sys.exit(str(e))
)PY";

static std::string jsonStr(const boost::json::object& o, const char* k) { const auto* v = o.if_contains(k); return !v ? "" : v->is_string() ? std::string(v->as_string().c_str()) : boost::json::serialize(*v); }

bool replicaRead(Side& s, const Vm& vm, ReplicaState& r, std::string& e) {
	std::string o;
	boost::system::error_code ec;
	r = ReplicaState();
	if (s.pve()) {
		const std::string id = vm.id.substr(vm.id.find('/') + 1);
		if (!cmd(s, { "pvesh", "get", "/cluster/replication", "--output-format", "json" }, o, e)) return false;
		boost::json::value v = boost::json::parse(o, ec);
		if (!ec && v.is_array()) for (auto& x : v.as_array()) if (x.is_object() && jsonStr(x.as_object(), "guest") == id) {
			r.on = true;
			r.job = jsonStr(x.as_object(), "id");
			r.r.target = jsonStr(x.as_object(), "target");
			const std::string t = jsonStr(x.as_object(), "schedule");
			r.r.minutes = t.empty() ? 15 : t.compare(0, 2, "*/") == 0 ? atoi(t.c_str() + 2) : 0;
		}
		if (!r.on) return true;
		if (!cmd(s, { "pvesh", "get", "/nodes/" + vm.node + "/replication", "--guest", id, "--output-format", "json" }, o, e)) return false;
		v = boost::json::parse(o, ec);
		if (!ec && v.is_array()) for (auto& x : v.as_array()) if (x.is_object() && jsonStr(x.as_object(), "id") == r.job) {
			const boost::json::object& j = x.as_object();
			r.last = (time_t)atol(jsonStr(j, "last_sync").c_str());
			r.next = (time_t)atol(jsonStr(j, "next_sync").c_str());
			r.seconds = atol(jsonStr(j, "duration").c_str());
			r.error = jsonStr(j, "error");
			r.running = !jsonStr(j, "pid").empty();
			r.ok = r.error.empty() && r.last > 0;
		}
		return true;
	}
	if (!sh(s, "f=/etc/ice2k/replica/$1.conf; [ -e \"$f\" ] || exit 0; cat \"$f\"; echo @@; cat \"/var/lib/ice2k/replica/$1.json\" 2>/dev/null; exit 0", { vm.id }, o, e)) return false;
	if (trim(o).empty()) return true;
	r.on = true;
	const size_t q = o.find("@@");
	for (auto& l : split(o.substr(0, q))) {
		const size_t p = l.find('=');
		if (p == std::string::npos) continue;
		const std::string k = l.substr(0, p), v = l.substr(p + 1);
		if (k == "target") r.r.target = v; else if (k == "port") r.r.port = atoi(v.c_str()); else if (k == "dir") r.r.dir = v; else if (k == "minutes") r.r.minutes = atoi(v.c_str());
	}
	const boost::json::value v = boost::json::parse(trim(o.substr(q + 2)).empty() ? "{}" : o.substr(q + 2), ec);
	if (!ec && v.is_object()) {
		const boost::json::object& j = v.as_object();
		r.last = (time_t)atol(jsonStr(j, "last").c_str());
		r.seconds = atol(jsonStr(j, "seconds").c_str());
		r.error = jsonStr(j, "error");
		r.running = jsonStr(j, "running") == "true";
		r.ok = jsonStr(j, "ok") == "true";
	}
	return true;
}

bool replicaEnable(Side& from, Side& to, const Vm& vm, const Replica& r, std::string& e) {
	std::string o;
	if (from.pve()) {
		const std::string id = vm.id.substr(vm.id.find('/') + 1);
		return cmd(from, { "pvesh", "create", "/cluster/replication", "--id", id + "-0", "--type", "local", "--target", r.target, "--schedule", "*/" + std::to_string(r.minutes) }, e);
	}
	for (Side* s : { &from, &to }) if (!sh(*s, "command -v rsync", {}, o, e)) { e = "Auf " + s->name + " fehlt das Paket rsync."; return false; }
	Config c;
	std::vector<SourceDisk> d;
	std::vector<std::string> w;
	if (!readMachine(from, vm, c, d, w, e)) return false;
	for (auto& x : d) if (!cmd(from, { "test", "-f", x.path }, e)) { e = "Die Festplatte " + x.path + " liegt nicht in einer Datei. Replikate gibt es nur für Dateien."; return false; }
	// Eigener Schlüssel nur für Replikate; den Hostschlüssel lesen wir über die bestehende Verbindung
	std::string pub, host, me;
	if (!sh(from, "umask 077; mkdir -p /etc/ice2k/replica && cd /etc/ice2k/replica || exit 1; [ -e id_ed25519 ] || ssh-keygen -q -t ed25519 -N '' -C \"ice2k-replik-$(hostname -s)\" -f id_ed25519 || exit 1; cat id_ed25519.pub", {}, pub, e)) return false;
	pub = trim(pub);
	if (!sh(to, "umask 077; h=~root; mkdir -p \"$h/.ssh\"; f=$h/.ssh/authorized_keys; touch \"$f\"; grep -qF -- \"$1\" \"$f\" || { [ -z \"$(tail -c1 \"$f\")\" ] || echo >> \"$f\"; echo \"restrict $1\" >> \"$f\"; }; cat /etc/ssh/ssh_host_*_key.pub; umask 022; mkdir -p -- \"$2\"", { pub, r.dir }, host, e)) return false;
	std::string known;
	const std::string h = r.port == 22 ? r.target : "[" + r.target + "]:" + std::to_string(r.port);
	for (auto& l : split(host)) { std::istringstream i(l); std::string a, b; if (i >> a >> b) known += h + " " + a + " " + b + "\n"; }
	if (!sh(from, "umask 077; cd /etc/ice2k/replica || exit 1; touch known_hosts; { awk -v h=\"$1\" '$1 != h' known_hosts; cat; } > k.neu && mv k.neu known_hosts", { h }, o, e, &known)) return false;
	if (!sh(from, "ssh -i /etc/ice2k/replica/id_ed25519 -o IdentitiesOnly=yes -o BatchMode=yes -o ConnectTimeout=15 -o StrictHostKeyChecking=yes -o UserKnownHostsFile=/etc/ice2k/replica/known_hosts -p \"$2\" \"root@$1\" virsh -q -c qemu:///system version", { r.target, std::to_string(r.port) }, o, e)) {
		e = from.name + " kommt nicht per SSH auf " + r.target + ":\n" + e + "\n\nDer Zielserver muss die Anmeldung von root mit einem Schlüssel erlauben (PermitRootLogin prohibit-password).";
		return false;
	}
	const std::string script = REPLICA;
	if (!sh(from, "umask 022; mkdir -p /usr/local/lib/ice2k; cat > /usr/local/lib/ice2k/ice2k-replica.neu && chmod 755 /usr/local/lib/ice2k/ice2k-replica.neu && mv /usr/local/lib/ice2k/ice2k-replica.neu /usr/local/lib/ice2k/ice2k-replica\n"
	              "printf 'target=%s\\nport=%s\\ndir=%s\\nminutes=%s\\n' \"$2\" \"$3\" \"$4\" \"$5\" > \"/etc/ice2k/replica/$1.conf\"\n"
	              "u=/etc/systemd/system/ice2k-replica-$1\n"
	              "printf '[Unit]\\nDescription=Replikat des virtuellen Computers %s\\nAfter=libvirtd.service network-online.target\\n[Service]\\nType=oneshot\\nNice=10\\nIOSchedulingClass=idle\\nExecStart=/usr/local/lib/ice2k/ice2k-replica %s\\n' \"$1\" \"$1\" > \"$u.service\"\n"
	              "printf '[Unit]\\nDescription=Replikat des virtuellen Computers %s\\n[Timer]\\nOnActiveSec=5s\\nOnBootSec=3min\\nOnUnitInactiveSec=%smin\\n[Install]\\nWantedBy=timers.target\\n' \"$1\" \"$5\" > \"$u.timer\"\n"
	              "systemctl daemon-reload && systemctl enable \"ice2k-replica-$1.timer\" && systemctl restart \"ice2k-replica-$1.timer\"", { vm.id, r.target, std::to_string(r.port), r.dir, std::to_string(r.minutes) }, o, e, &script)) return false;
	return true;
}
bool replicaNow(Side& s, const Vm& vm, const ReplicaState& st, std::string& e) {
	if (s.pve()) return cmd(s, { "pvesh", "create", "/nodes/" + vm.node + "/replication/" + st.job + "/schedule_now" }, e);
	return cmd(s, { "systemctl", "start", "--no-block", "ice2k-replica-" + vm.id + ".service" }, e);
}
bool replicaFailover(Side& s, const Vm& vm, std::string& e) { return cmd(s, { "/usr/local/lib/ice2k/ice2k-replica", vm.id, "--failover" }, e); }
bool replicaDisable(Side& s, const Vm& vm, const ReplicaState& st, std::string& e) {
	std::string o;
	if (s.pve()) return cmd(s, { "pvesh", "delete", "/cluster/replication/" + st.job }, e);
	return sh(s, "n=ice2k-replica-$1; systemctl disable --now \"$n.timer\" 2>/dev/null; rm -f \"/etc/systemd/system/$n.timer\" \"/etc/systemd/system/$n.service\" \"/etc/ice2k/replica/$1.conf\" \"/var/lib/ice2k/replica/$1.json\"; systemctl daemon-reload", { vm.id }, o, e);
}

} // namespace hv
