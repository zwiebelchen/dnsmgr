// transfer.h -- Verschieben zwischen zwei Servern und Replikate, ohne Oberfläche
//
// Verschoben wird zwischen QEMU/KVM und Proxmox VE in jeder Richtung. Die
// Server müssen sich dafür nicht kennen: Die Daten laufen durch die beiden
// SSH-Verbindungen des Verwaltungsprogramms. Nur die Livemigration zwischen
// zwei QEMU/KVM-Servern überträgt direkt von Server zu Server.
#pragma once

#include <atomic>
#include <ctime>
#include "hvcore.h"

namespace hv {

struct Side {
	Backend* backend = NULL;
	std::string ssh;                 // [benutzer@]rechner[:anschluss]; leer: dieser Computer
	std::string name;                // Anzeigename
	Libvirt* virt() const { return dynamic_cast<Libvirt*>(backend); }
	Proxmox* pve() const { return dynamic_cast<Proxmox*>(backend); }
};
struct Progress {
	std::function<void(const std::string& line, int percent)> show;   // percent -1: unbestimmt
	std::atomic<bool> stop{ false };
};
struct Transfer {
	Vm vm;
	std::string name;                // am Ziel
	std::string place;               // Ordner (QEMU/KVM) bzw. Speicher (Proxmox)
	std::string storageType;         // Proxmox: Art des Speichers
	std::string node;                // Proxmox: Knoten
	std::string network, bridge;     // Anschluss am Ziel; beide leer: getrennt
	bool keepNetwork = false;        // QEMU/KVM -> QEMU/KVM: Anschlüsse unverändert
	bool live = false;               // nur QEMU/KVM -> QEMU/KVM
	bool shared = false;             // Festplatten liegen auf gemeinsamem Speicher
	std::string address;             // Zielserver aus Sicht der Quelle (Livemigration)
	bool removeSource = false;
};
struct SourceDisk { std::string path, format; double size = 0; };
// Was wird verschoben? Für die Anzeige im Assistenten; warnings: was dabei anders wird
bool readMachine(Side& from, const Vm& vm, Config& c, std::vector<SourceDisk>& disks, std::vector<std::string>& warnings, std::string& error);
// Liest Knotennamen des Proxmox-Servers, mit dem wir verbunden sind
bool ownNode(Side& s, std::string& node, std::string& error);
std::string ownAddress(Side& s);
bool transfer(Side& from, Side& to, const Transfer& t, Progress& p, std::string& id, std::vector<std::string>& warnings, std::string& error);
// Vollständige Kopie auf demselben Server (QEMU/KVM), auch von einem laufenden
// Computer; dir: Ordner für die Festplatten. Bei Proxmox: Proxmox::startClone
bool clone(Side& s, const Vm& vm, const std::string& name, const std::string& dir, Progress& p, std::string& id, std::vector<std::string>& warnings, std::string& error);
int percentIn(const std::string& log);     // letzte Prozentangabe, -1: keine

// --- Replikat ---
struct Replica {
	std::string target;              // rechner (QEMU/KVM) bzw. Knoten (Proxmox)
	int port = 22;                   // SSH
	std::string dir;                 // Ordner am Ziel
	int minutes = 15;
};
struct ReplicaState {
	bool on = false, running = false, ok = false;
	Replica r;
	time_t last = 0, next = 0;       // letzter erfolgreicher Durchgang
	long seconds = 0;
	std::string error, job;          // job: Kennung bei Proxmox
};
bool replicaRead(Side& s, const Vm& vm, ReplicaState& out, std::string& error);
bool replicaEnable(Side& from, Side& to, const Vm& vm, const Replica& r, std::string& error);   // to nur bei QEMU/KVM
bool replicaNow(Side& s, const Vm& vm, const ReplicaState& st, std::string& error);
bool replicaFailover(Side& s, const Vm& vm, std::string& error);   // geplant: herunterfahren, abgleichen, am Ziel starten
bool replicaDisable(Side& s, const Vm& vm, const ReplicaState& st, std::string& error);
extern const char REPLICA[];               // Skript auf dem Server

} // namespace hv
