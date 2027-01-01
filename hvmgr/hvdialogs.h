// hvdialogs.h -- Dialoge und Assistenten des Hyper-V-Managers
#pragma once

#include <fx.h>
#include <functional>
#include <string>
#include "hvcore.h"

// Alles, was die Dialoge über den Server wissen müssen
struct Host {
	hv::Backend* backend = NULL;
	hv::Libvirt* virt = NULL;           // NULL bei Proxmox
	std::string server;                 // Anzeigename
	bool local = true;
	std::string ssh;                    // [benutzer@]rechner[:anschluss], lokal leer
	std::string disks = "/var/lib/libvirt/images";
};

extern const char* const TITLE;
std::string wordSnapshot(bool plural = false);      // Snapshot, ab 2012 R2 Prüfpunkt
std::string wordNetworks();                         // virtuelle Netzwerke, ab 2012 Switches

// Führt fn in einem eigenen Faden aus und zeigt solange einen Balken.
bool work(FXWindow* owner, const FXString& what, std::function<bool()> fn);
extern bool g_busy;
// Ändert den Status; startet dabei benötigte Netzwerke und fragt, wenn ihr
// DHCP-Dienst einem anderen auf dem Server in die Quere kommt.
bool changePower(FXWindow* owner, const FXString& what, hv::Backend* b, hv::Libvirt* virt, const hv::Vm& vm, hv::Action a, std::string& error);

bool newVmWizard(FXWindow* owner, Host& h, std::string& id);
bool newDiskWizard(FXWindow* owner, Host& h, std::string& path);
void editDiskWizard(FXWindow* owner, Host& h, const std::string& path = "");
void inspectDisk(FXWindow* owner, Host& h, std::string path = "");
bool vmSettings(FXWindow* owner, Host& h, const hv::Vm& vm);
// Proxmox: eigene Seiten, weil dort Speicher und Schlüssel statt Dateien und XML
// Fragt vor dem Verkleinern nach; der Text sagt, was auf der Platte liegt
bool askShrink(FXWindow* owner, const std::string& name, const hv::DiskLayout& l, long gb);
bool pveSettings(FXWindow* owner, Host& h, const hv::Vm& vm);
bool pveNewVm(FXWindow* owner, Host& h, std::string& id);
void pveDvd(FXWindow* owner, Host& h, const hv::Vm& vm, bool eject);
// Eine Festplatte an mehrere Computer hängen; vms: vorher ausgewählte. true: geändert
extern bool g_sharedWanted;      // in den Einstellungen gewählt: danach den Assistenten öffnen
bool sharedDiskWizard(FXWindow* owner, Host& h, const std::vector<hv::Vm>& all, const std::vector<hv::Vm>& vms);
void networkManager(FXWindow* owner, Host& h);
bool hostSettings(FXWindow* owner, Host& h);
bool exportDialog(FXWindow* owner, Host& h, const hv::Vm& vm);
bool importDialog(FXWindow* owner, Host& h);
// Auf einen anderen Knoten bzw. Speicher (Proxmox); id: Kennung danach
bool moveVm(FXWindow* owner, Host& h, const hv::Vm& vm, std::string& id);
// Auf einen anderen verbundenen Server; where und id: wo er danach ist
bool transferVm(FXWindow* owner, Host& h, const std::vector<Host*>& peers, const hv::Vm& vm, Host*& where, std::string& id);
// Vollständige Kopie auf demselben Server; id: Kennung der Kopie. false: nichts entstanden
bool cloneVm(FXWindow* owner, Host& h, const hv::Vm& vm, const std::vector<hv::Vm>& all, std::string& id);
bool watchClone(FXWindow* owner, hv::Proxmox* p, const hv::Vm& vm, const std::string& what, const std::string& job);   // Fortschritt bei Proxmox
bool replicaVm(FXWindow* owner, Host& h, const std::vector<Host*>& peers, const hv::Vm& vm);   // true: neu laden
bool browseFile(FXWindow* owner, const Host& h, FXTextField* f, const char* patterns);

// Fenster "Verbindung mit virtuellem Computer"
int vmConnect(FXApp& app, const std::string& id, const std::string& name = "");
