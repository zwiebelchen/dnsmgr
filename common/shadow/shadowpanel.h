// shadowpanel.h -- Register "Schattenkopien" wie in Windows Server 2003
//
// Steht in den Eigenschaften eines Volumes (common/disk) und als eigener
// Dialog in der Computerverwaltung unter "Freigegebene Ordner".
#pragma once

#include "../ui/dlg.h"
#include "shadowcore.h"
#include <map>

namespace shadow {

class Panel : public FXVerticalFrame {
	std::vector<std::unique_ptr<ice2kui::Act> > acts;
	std::vector<Volume> vols;
	mmc::List *volumes, *copies;
	FXButton *onBtn, *offBtn, *setBtn, *newBtn, *delBtn, *moveBtn, *dropBtn, *verBtn, *browseBtn;
	std::map<std::string, std::string> old;   // Volume -> Größe der alten Daten nach einem Umzug
	FXLabel* note;
	std::string wanted;
	bool loaded = false;

	Volume* current();
	void fill();                    // Listen aus vols
	void showCopies();
	bool action(const char* title, std::function<bool(std::string&)> f);
	void moveData();
	void dropOld();
	void turnOn();
	void turnOff();
	void settings();
	void versions();
	void remoteVss();
	void create1();
	void delete1();
public:
	Panel(FXComposite* p, const std::string& mount = "", FXuint opts = LAYOUT_FILL_X | LAYOUT_FILL_Y);
	void reload();
	void loadOnce() { if (!loaded) reload(); }     // erst beim Öffnen des Registers
};

void configureDialog(FXWindow* owner);

// Archivierte Stände einzelner Dateien ansehen, zurückholen, löschen. path:
// Ordner oder Datei auf dem Server, die gleich gezeigt wird; leer: alles.
void versionsBrowser(FXWindow* owner, const std::string& path = "");

// Nach dem Anlegen oder Ändern einer Freigabe: auf einem Volume mit
// Schattenkopien bekommt sie "Vorherige Versionen" gleich mit.
bool sharesChanged(std::string& error);

} // namespace shadow
