// hvcore.h -- Virtualisierung hinter dem Hyper-V-Manager, ohne Oberfläche
//
// Backend ist die Schnittstelle; dahinter steht entweder libvirt (QEMU/KVM
// auf einem normalen Debian) oder ein Proxmox-Knoten. Befehle laufen über
// einen Runner, den das Programm stellt: So geht dasselbe lokal, auf einem
// anderen Server und im Test.
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>
#include "xml.h"

namespace hv {

typedef std::vector<std::string> Args;
// Führt einen Befehl als root aus: Ausgabe, Fehlerausgabe, optional Eingabe.
typedef std::function<int(const Args&, std::string&, std::string&, const std::string*)> Runner;

enum Phase { OFF, RUNNING, PAUSED, SAVED, OTHER };
enum Action { START, SHUTDOWN, TURN_OFF, SAVE, PAUSE, RESUME, RESET, DISCARD_SAVED };

struct Vm {
	std::string id, name;
	Phase phase = OFF;
	int cpu = 0;                 // Prozent der Rechenleistung des Servers
	long memory = 0;             // MB, 0 wenn aus
	long uptime = -1;            // Sekunden
	std::string node;            // Proxmox: Knoten
	bool operator==(const Vm& o) const { return id == o.id && name == o.name && phase == o.phase && cpu == o.cpu && memory == o.memory && uptime == o.uptime; }
};

struct Snapshot {
	std::string key, parent;     // Kennung im Backend
	std::string name, notes;     // für die Anzeige
	long time = 0;
	bool current = false;
};

struct Disk {
	enum Kind { HARD, DVD, FLOPPY } kind = HARD;
	std::string bus, dev;        // ide|scsi|virtio|sata|fdc, hda ...
	std::string path;            // leer: kein Medium
	int node = -1;               // Nummer des <disk> in der Vorlage, -1 = neu
};

struct Nic {
	std::string model;           // virtio, e1000, rtl8139 ...
	std::string network;         // libvirt-Netzwerk, sonst:
	std::string bridge;          // direkt an einer Bridge
	std::string mac;
	int node = -1;
	bool legacy() const { return model != "virtio"; }
};

struct Config {
	std::string id, name, notes;
	long memory = 512;           // MB
	int cpus = 1;
	std::vector<Disk> disks;
	std::vector<Nic> nics;
	std::vector<std::string> boot;   // cdrom, hd, network, fd
	bool autostart = false;
	bool localtime = false;      // Uhr in Ortszeit (Windows)
	bool agent = false;          // Kanal für den Gastagenten
	std::string xml;             // Stand, aus dem gelesen wurde
};

struct Network {
	enum Type { EXTERNAL, INTERNAL, PRIVATE, NAT, OTHER_TYPE } type = PRIVATE;
	std::string name, device;    // extern: Netzwerkkarte oder Bridge
	std::string address;         // intern/NAT: 192.168.100.1/24
	bool dhcp = false;
	bool active = false, autostart = false;
	std::string uuid;
	std::string bridge;          // virbr0; bei extern leer
};
struct Interface { std::string name; bool bridge = false; };

struct ImageInfo {
	std::string format, backing;
	double size = 0, used = 0;   // Bytes
	int snapshots = 0;
	bool dirty = false;
};

struct Console { std::string password; int port = 0; std::string kind; };   // kind: vnc, spice, ""

class Backend {
public:
	Runner run;
	explicit Backend(Runner r) : run(r) {}
	virtual ~Backend() {}
	virtual const char* product() const = 0;
	virtual bool full() const = 0;     // Einstellungen, Assistenten, Konsole vorhanden

	virtual bool list(std::vector<Vm>& out, std::string& error) = 0;
	virtual bool power(const Vm& vm, Action a, std::string& error) = 0;
	virtual bool snapshots(const Vm& vm, std::vector<Snapshot>& out, std::string& error) = 0;
	virtual bool takeSnapshot(const Vm& vm, const std::string& name, std::string& error) = 0;
	virtual bool applySnapshot(const Vm& vm, const Snapshot& s, std::string& error) = 0;
	virtual bool removeSnapshot(const Vm& vm, const Snapshot& s, bool tree, std::string& error) = 0;
	virtual bool renameSnapshot(const Vm& vm, const Snapshot& s, const std::string& name, std::string& error) = 0;
	virtual bool rename(const Vm& vm, const std::string& name, std::string& error) = 0;
	virtual bool notes(const Vm&, std::string& text) { text.clear(); return false; }
protected:
	bool command(const Args& a, std::string& out, std::string& error, const std::string* input = NULL);
	bool command(const Args& a, std::string& error) { std::string o; return command(a, o, error); }
};

class Libvirt : public Backend {
public:
	using Backend::Backend;
	virtual const char* product() const { return "QEMU/KVM"; }
	virtual bool full() const { return true; }
	virtual bool list(std::vector<Vm>& out, std::string& error);
	virtual bool power(const Vm& vm, Action a, std::string& error);
	bool startNetworks(const std::string& id, std::string& error);   // die der Computer braucht
	// Eigener DHCP-Server (zweite Kea-Instanz) nur für dieses Netzwerk. Nötig,
	// wenn auf dem Server schon einer läuft: libvirts dnsmasq will Anschluss 67
	// auf allen Adressen, Kea nur auf der des virtuellen Netzes.
	bool ownDhcp(const Network& n, bool on, std::string& error);
	// Nach einem gescheiterten Start: das Netzwerk, dessen DHCP-Dienst nicht
	// starten konnte, weil auf dem Server schon einer läuft (z.B. Kea)
	// -- und auch der eigene Server nicht eingerichtet werden konnte
	std::string dhcpBusy;
	bool dropDhcp(const std::string& network, std::string& error);
	virtual bool snapshots(const Vm& vm, std::vector<Snapshot>& out, std::string& error);
	virtual bool takeSnapshot(const Vm& vm, const std::string& name, std::string& error);
	virtual bool applySnapshot(const Vm& vm, const Snapshot& s, std::string& error);
	virtual bool removeSnapshot(const Vm& vm, const Snapshot& s, bool tree, std::string& error);
	virtual bool renameSnapshot(const Vm& vm, const Snapshot& s, const std::string& name, std::string& error);
	virtual bool rename(const Vm& vm, const std::string& name, std::string& error);
	virtual bool notes(const Vm& vm, std::string& text);

	bool config(const std::string& id, Config& c, std::string& error);
	bool save(const Config& old, const Config& now, bool running, std::string& error);
	bool insert(const std::string& id, const std::string& dev, const std::string& path, std::string& error);   // DVD/Diskette, auch im Betrieb
	// Legt einen Computer nach unserer Vorlage an; id kommt zurück.
	bool create(Config& c, std::string& error);
	bool remove(const Vm& vm, std::string& error);       // Festplattendateien bleiben
	bool screenshot(const std::string& id, std::string& image);
	bool addresses(const std::string& id, std::vector<std::string>& ips);
	bool console(const std::string& id, Console& c, std::string& error);
	bool exportTo(const Vm& vm, const std::string& dir, std::string& error);
	bool importFrom(const std::string& dir, bool copyId, const std::string& diskDir, std::string& error);

	bool networks(std::vector<Network>& out, std::string& error);
	bool saveNetwork(const Network* old, const Network& now, std::string& error);
	bool removeNetwork(const Network& n, std::string& error);
	bool interfaces(std::vector<Interface>& out);

	bool imageInfo(const std::string& path, ImageInfo& i, std::string& error);
	enum DiskType { DYNAMIC, FIXED, DIFFERENCING };
	bool createImage(const std::string& path, DiskType t, const std::string& gb, const std::string& parent, std::string& error);
	bool growImage(const std::string& path, long gb, std::string& error);
	bool compactImage(const std::string& path, std::string& error);
	bool convertImage(const std::string& path, const std::string& target, const std::string& format, std::string& error);

	long hostMemory = 0;         // MB, nach list()
	int hostCpus = 1;
	bool kvm = false;
private:
	struct Sample { std::string id; double cpu, at; };
	std::vector<Sample> samples;
};

class Proxmox : public Backend {
public:
	using Backend::Backend;
	virtual const char* product() const { return "Proxmox VE"; }
	virtual bool full() const { return false; }
	virtual bool list(std::vector<Vm>& out, std::string& error);
	virtual bool power(const Vm& vm, Action a, std::string& error);
	virtual bool snapshots(const Vm& vm, std::vector<Snapshot>& out, std::string& error);
	virtual bool takeSnapshot(const Vm& vm, const std::string& name, std::string& error);
	virtual bool applySnapshot(const Vm& vm, const Snapshot& s, std::string& error);
	virtual bool removeSnapshot(const Vm& vm, const Snapshot& s, bool tree, std::string& error);
	virtual bool renameSnapshot(const Vm& vm, const Snapshot& s, const std::string& name, std::string& error);
	virtual bool rename(const Vm& vm, const std::string& name, std::string& error);
	virtual bool notes(const Vm& vm, std::string& text);
};

// Was läuft auf dem Server? Proxmox geht vor, dort gibt es kein libvirt.
enum Found { NOTHING, LIBVIRT, LIBVIRT_STOPPED, PROXMOX };
Found probe(const Runner& run);

// --- Teile, die der Test einzeln prüft ---
bool readConfig(const std::string& text, Config& c);
std::string writeConfig(const Config& c);                 // c.xml mit den Änderungen
std::string newDomain(const Config& c, bool kvm, const std::string& password);
std::string vmDhcpConfig(const Network& n);          // für Kea; leer, wenn es nichts zu verteilen gibt
std::string networkXml(const Network& n);
bool readNetwork(const xml::Node& n, Network& out);
bool cidr(const std::string& text, unsigned& address, int& bits);
std::string dotted(unsigned a);

std::string checkName(const std::string& name);           // "" = in Ordnung
std::string checkPath(const std::string& path);
std::string check(const Config& c, long hostMemory);
std::string check(const Network& n);
std::string freeDev(const Config& c, const std::string& bus, int controller);   // "" = belegt
std::string phaseText(Phase p);
std::string uptimeText(long s);                           // 1.02:03:04 wie im Original
std::string sizeText(double bytes);
std::string randomPassword();

} // namespace hv
