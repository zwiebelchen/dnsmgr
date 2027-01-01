// hvcore.h -- Virtualisierung hinter dem Hyper-V-Manager, ohne Oberfläche
//
// Backend ist die Schnittstelle; dahinter steht entweder libvirt (QEMU/KVM
// auf einem normalen Debian) oder ein Proxmox-Knoten. Befehle laufen über
// einen Runner, den das Programm stellt: So geht dasselbe lokal, auf einem
// anderen Server und im Test.
#pragma once

#include <functional>
#include <memory>
#include <map>
#include <string>
#include <vector>
#include "xml.h"

namespace hv {

typedef std::vector<std::string> Args;
// Führt einen Befehl als root aus: Ausgabe, Fehlerausgabe, optional Eingabe.
typedef std::function<int(const Args&, std::string&, std::string&, const std::string*)> Runner;

enum Phase { OFF, RUNNING, PAUSED, SAVED, OTHER };
enum Action { START, SHUTDOWN, TURN_OFF, SAVE, PAUSE, RESUME, RESET, DISCARD_SAVED, REBOOT };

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
	bool shared = false;         // mehrere Computer schreiben zugleich darauf
	std::string serial;          // Seriennummer, die der Gast sieht
};

struct Nic {
	std::string model;           // virtio, e1000, rtl8139 ...
	std::string network;         // libvirt-Netzwerk, sonst:
	std::string bridge;          // direkt an einer Bridge
	std::string mac;
	int vlan = 0;                // 0: keine Kennung
	int node = -1;
	bool legacy() const { return model != "virtio"; }
};

struct Com {                     // COM 1 und 2
	enum Type { NONE, PIPE, TCP, OTHER } type = NONE;
	std::string target;          // Socket-Datei bzw. Adresse:Anschluss
	bool operator==(const Com& o) const { return type == o.type && target == o.target; }
};

struct Config {
	std::string id, name, notes;
	int generation = 1;          // 2: UEFI, nur SCSI
	bool secureBoot = false, tpm = false;
	long memory = 512;           // MB beim Start
	bool dynamic = false;        // dynamischer Arbeitsspeicher
	long minMemory = 512, maxMemory = 512;
	int buffer = 20;             // Prozent, die frei bleiben sollen
	enum Stop { STOP_DEFAULT, STOP_SAVE, STOP_OFF, STOP_SHUTDOWN } stop = STOP_DEFAULT;
	Com com[2];
	int cpus = 1;
	std::vector<Disk> disks;
	std::vector<Nic> nics;
	std::vector<std::string> boot;   // cdrom, hd, network, fd
	bool autostart = false;
	bool localtime = false;      // Uhr in Ortszeit (Windows)
	bool agent = false;          // Kanal für den Gastagenten
	std::string nvram;           // UEFI-Variablen (Datei), nur 2. Generation
	std::string display = "vnc"; // vnc, spice; sonst: anderes Programm
	bool sound = false;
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

// --- Gemeinsame Festplatten: eine Platte an mehreren Computern (Cluster) ---
struct Lun { std::string path, model; double size = 0; };      // ganze, unbenutzte Platte des Servers
struct SharedDisk {
	std::string volume;          // vorhandenes Volume oder Gerät; leer: neu anlegen
	std::string storage;         // Proxmox: Speicher, QEMU/KVM: Pfad der neuen Datei
	long gb = 0;
	std::string serial;          // gleich auf allen, daran erkennt sie der Cluster-Assistent
};
// --- Verkleinern (shrink.cpp) ---
struct DiskLayout {
	enum Kind { UNKNOWN, EMPTY, MBR, GPT } kind = UNKNOWN;    // UNKNOWN: Daten, aber keine lesbare Partitionstabelle
	double size = 0, end = 0;    // Bytes: ganze Platte, Ende der letzten Partition
	double tail = 0;             // so viel braucht GPT dahinter
	std::string head, path, format;
};
DiskLayout readLayout(const std::string& head, double size);   // head: das erste MB
bool moveGpt(const std::string& head, double bytes, std::string& primary, std::string& backup);   // für eine Platte mit bytes
Args shrinkReadArgs(const std::string& path, const std::string& format);
Args shrinkCutArgs(const std::string& path, const std::string& format, double bytes, size_t primary, size_t backup);
bool parseShrinkRead(const std::string& out, DiskLayout& l, std::string& error);
std::string shrinkProblem(const DiskLayout& l, long gb);       // leer: es geht
extern const char* const SHARED;                               // Anfang dieser Seriennummern
bool parseLuns(const std::string& text, std::vector<Lun>& out);
Args lunCommand();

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
	bool hostService(const Config& c, std::string& error);   // dynamischer Speicher, Stoppaktion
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
	bool luns(std::vector<Lun>& out, std::string& error);
	bool share(const std::vector<Vm>& vms, SharedDisk& d, std::vector<std::string>& done, std::string& error);

	bool imageInfo(const std::string& path, ImageInfo& i, std::string& error);
	enum DiskType { DYNAMIC, FIXED, DIFFERENCING };
	bool createImage(const std::string& path, DiskType t, const std::string& gb, const std::string& parent, std::string& error);
	bool shrinkInfo(const std::string& path, DiskLayout& l, std::string& error);
	bool shrink(const DiskLayout& l, long gb, std::string& error);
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

// --- Verschieben (Proxmox) ---
struct MoveTarget {
	std::string node;
	std::string why;             // warum es nicht geht; leer: möglich
	std::string missing;         // Speicher, die es dort nicht gibt: Zielspeicher nötig
};
struct MoveDisk { std::string key, volume, storage; double size = 0; };
struct MoveInfo {
	std::vector<MoveTarget> targets;
	std::vector<MoveDisk> disks;                 // Festplatten aus der Konfiguration
	std::vector<std::string> local;              // Datenträger auf lokalem Speicher
	std::vector<std::string> blockers;           // was erst behoben werden muss
};
struct Storage { std::string id, type; double free = 0, total = 0; bool shared = false; };
struct Move {
	std::string node, storage;                   // Zielknoten; leer: nur die Festplatten auf storage
	std::vector<std::string> disks;
	bool live = false, localDisks = false, keep = false;   // keep: Original als "unused" behalten
};
struct MoveStatus { bool done = false, ok = false; int percent = -1; std::string line, error; };

// Einstellungen eines Computers bei Proxmox: Schlüssel und Werte wie in der
// Datei /etc/pve/qemu-server/<Nummer>.conf
typedef std::map<std::string, std::string> PveConf;
// "local-lvm:vm-1-disk-0,size=32G": erster Wert ohne Namen steht unter ""
struct PveProp {
	std::vector<std::pair<std::string, std::string> > parts;
	explicit PveProp(const std::string& s = "");
	std::string get(const std::string& k) const;
	void set(const std::string& k, const std::string& v);      // leer: entfernen
	std::string str() const;
};
bool isDisk(const std::string& key);                           // scsi0, ide2 ... (auch CD)
double pveSize(const std::string& text);                       // "32G" in Bytes
std::string freeKey(const PveConf& c, const std::string& bus); // erster freier Platz
void fromPve(const PveConf& p, Config& c);                     // für den Umzug zu libvirt
PveConf toPve(const Config& c);                                // ohne Festplatten und Netzwerk
// Hängt ein Volume als gemeinsame Festplatte an key
PveConf sharePve(const PveConf& c, const std::string& key, const std::string& volume, const std::string& serial);
PveConf unsharePve(const PveConf& c, const std::string& key);   // gehört wieder nur diesem Computer
bool isShared(const PveProp& disk);
struct SharedUse { std::string number, node, key, prop; };      // wer eine gemeinsame Festplatte hat
bool parseShared(const std::string& text, std::vector<SharedUse>& out);
std::string owner(const std::string& volume);                  // "san:vm-101-disk-1" -> 101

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

	bool conf(const Vm& vm, PveConf& c, std::string& error);
	// Ändert nur, was sich unterscheidet; pending: gilt erst nach dem Neustart
	bool apply(const Vm& vm, const PveConf& old, const PveConf& now, std::vector<std::string>& pending, std::string& error);
	// Erst shrinkInfo, das prüft auch, ob es überhaupt geht; dann fragen, dann shrink
	bool shrinkInfo(const Vm& vm, const std::string& disk, DiskLayout& l, std::string& error);
	bool shrink(const Vm& vm, const DiskLayout& l, long gb, std::string& error);
	bool resize(const Vm& vm, const std::string& disk, long gb, std::string& error);
	bool nodes(std::vector<std::string>& out, std::string& error);              // erreichbare
	bool bridges(const std::string& node, std::vector<std::string>& out, std::string& error);
	bool isos(const std::string& node, std::vector<std::string>& out, std::string& error);
	bool create(const std::string& node, const PveConf& c, std::string& id, std::string& error);   // id: knoten/nummer
	bool remove(const Vm& vm, std::string& error);       // samt Festplatten
	bool volumePath(const std::string& node, const std::string& volume, std::string& path, std::string& error);
	bool alloc(const std::string& node, const std::string& storage, const std::string& type, const std::string& vmid, double bytes, std::string& volume, std::string& error);
	bool freeVolume(const std::string& node, const std::string& volume, std::string& error);
	// Befehl auf dem Knoten, auf dem der Computer liegt (sonst wie angegeben)
	bool onNode(const std::string& node, const Args& a, Args& out, std::string& error);
	// Bild des Gasts als PNG oder PPM; image bleibt leer, wenn er keinen Bildschirm hat
	bool screenshot(const Vm& vm, std::string& image, std::string& error);
	bool hostInfo(const std::string& node, long& memory, int& cpus, std::string& error);
	bool luns(const std::string& node, std::vector<Lun>& out, std::string& error);
	bool sharedDisks(std::vector<SharedUse>& out, std::string& error);           // im ganzen Cluster
	// Festplattendatei im selben Speicher umwandeln, auch im Betrieb; format: raw, qcow2
	bool convert(const Vm& vm, const std::string& key, const std::string& format, std::string& error);
	// done: Computer, die die Platte schon haben, auch wenn es danach scheitert
	bool share(const std::vector<Vm>& vms, SharedDisk& d, std::vector<std::string>& done, std::string& error);
	// Andere Computer, die Festplatten von vm mitbenutzen
	bool borrowers(const Vm& vm, std::vector<std::string>& names, std::string& error);

	bool moveInfo(const Vm& vm, MoveInfo& out, std::string& error);
	bool storages(const std::string& node, std::vector<Storage>& out, std::string& error);
	// Läuft auf dem Server weiter, auch wenn das Programm endet. job: Kennung
	bool startMove(const Vm& vm, const Move& m, std::string& job, std::string& error);
	bool startClone(const Vm& vm, const std::string& number, const std::string& name, const std::string& storage, std::string& job, std::string& error);
	bool nextId(std::string& number, std::string& error);
	bool moveStatus(const std::string& job, MoveStatus& out, std::string& error);
	bool cancelMove(const Vm& vm, const std::string& job, std::string& error);
	void endMove(const std::string& job);        // Protokoll wegräumen
private:
	// pvesh endet auch bei gescheiterten Aufgaben mit 0; erst der Status der
	// Aufgabe sagt, ob sie geklappt hat.
	bool task(const Args& a, std::string& error);
	bool startJob(const std::vector<Args>& commands, std::string& job, std::string& error);
};
std::vector<Args> moveCommands(const Vm& vm, const Move& m);
// Klonen: number ist die Nummer der Kopie, storage leer = wie das Original.
// noStart: Das Original startet automatisch, die Kopie soll das nicht erben.
std::vector<Args> cloneCommands(const Vm& vm, const std::string& number, const std::string& name, const std::string& storage, bool noStart);
MoveStatus readMove(const std::string& log);

// Was läuft auf dem Server? Proxmox geht vor, dort gibt es kein libvirt.
enum Found { NOTHING, LIBVIRT, LIBVIRT_STOPPED, PROXMOX };
Found probe(const Runner& run);

// --- Teile, die der Test einzeln prüft ---
bool readConfig(const std::string& text, Config& c);
std::string writeConfig(const Config& c);                 // c.xml mit den Änderungen
// Beschreibung für eine Kopie: eigene Kennung und Netzwerkadressen, Festplatten
// aus files (Anschluss -> neue Datei, qcow2). warnings: was die Kopie nicht erbt
std::string cloneXml(const std::string& xml, const std::string& name, const std::string& uuid, const std::map<std::string, std::string>& files, const std::string& nvram, std::vector<std::string>& warnings);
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
