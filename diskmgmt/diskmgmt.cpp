// diskmgmt.cpp
//
// "Datenträgerverwaltung" fuer ice2k -- Nachbau von diskmgmt.msc aus
// Windows 2000. Die eigentliche Ansicht steckt in common/disk
// (diskcore, diskpanel), damit die Computerverwaltung sie unter
// "Datenspeicher" genauso zeigen kann.
//
// Stand: nur Anzeige. Partitionieren, Formatieren und LVM folgen in
// eigenen Schritten.

#include <fx.h>
#include <FXGIFIcon.h>
#include "../common/ui/german.h"
#include "res/foxres.h"
#include "../common/disk/diskpanel.h"
#include "../common/ui/msgbox.h"
#include "../common/mmc/mmc.h"
#include "../common/remote/connect.h"
#include "../common/haops/launch.h"

class DiskMgmtWindow : public FXMainWindow {
	FXDECLARE(DiskMgmtWindow)
private:
	DiskPanel* panel = nullptr;
	FXLabel* statusbar = nullptr;
protected:
	DiskMgmtWindow() {}
public:
	enum { ID_REFRESH = FXMainWindow::ID_LAST, ID_ABOUT, ID_PANEL, ID_CONNECT };
	long onConnect(FXObject*, FXSelector, void*) { remote::switchComputer(this); return 1; }
	DiskMgmtWindow(FXApp* a) : FXMainWindow(a, "Datenträgerverwaltung", NULL, NULL, DECOR_ALL, 0,0, 980,620) {
		FXMenuBar* menubar = new FXMenuBar(this, LAYOUT_SIDE_TOP | LAYOUT_FILL_X);
		FXMenuPane* extras = new FXMenuPane(this);
		mmc::Console* console = new mmc::Console(this, ID_REFRESH, ID_ABOUT);
		new FXMenuTitle(menubar, "&Vorgang", NULL, console->actionMenu());
		new FXMenuTitle(menubar, "&Extras", NULL, extras);
		new FXMenuCommand(extras, "&Verbindung mit anderem Computer herstellen...", NULL, this, ID_CONNECT);
		if (remote::active()) setTitle(getTitle() + " auf " + remote::name().c_str());
		FXMenuPane* hilfe = new FXMenuPane(this);
		new FXMenuTitle(menubar, "&?", NULL, hilfe);
		new FXMenuCommand(hilfe, "&Info", NULL, this, ID_ABOUT);

		FXToolBar* toolbar = new FXToolBar(this, LAYOUT_SIDE_TOP | LAYOUT_FILL_X | FRAME_RAISED);
		console->toolbar(toolbar);
		new FXToolTip(getApp());

		statusbar = new FXLabel(this, " ", NULL, LABEL_NORMAL | FRAME_SUNKEN | LAYOUT_SIDE_BOTTOM | LAYOUT_FILL_X | JUSTIFY_LEFT, 0,0,0,0, 4,4,2,2);
		panel = new DiskPanel(this);
		panel->setTarget(this);
		console->treeMenu = [this](FXMenuPane* m) { panel->fillMenu(m); };
		panel->setSelector(ID_PANEL);
	}
	virtual void create() {
		FXMainWindow::create();
		show(PLACEMENT_SCREEN);
		reload();
	}
	void reload() {
		panel->reload();
		statusbar->setText(panel->statusText());
	}
	long onRefresh(FXObject*, FXSelector, void*) { reload(); return 1; }
	long onPanelChanged(FXObject*, FXSelector, void*) { statusbar->setText(panel->statusText()); return 1; }
	long onAbout(FXObject*, FXSelector, void*) {
		ice2kui::information(this, MBOX_OK, "Info",
			"Datenträgerverwaltung (ice2k)\n\n"
			"Datenträger, Partitionen und LVM. Basisdatenträger sind Platten mit\n"
			"klassischer Partitionstabelle; dynamische Datenträger sind LVM-Volumes.\n\n"
			"Partitionen und LVM lassen sich nach Befehlsvorschau ändern.\nDatenträger aus einem SAN werden nur angezeigt, nicht partitioniert.");
		return 1;
	}
	virtual ~DiskMgmtWindow() {}
};
FXDEFMAP(DiskMgmtWindow) DiskMgmtWindowMap[] = {
	FXMAPFUNC(SEL_COMMAND, DiskMgmtWindow::ID_REFRESH, DiskMgmtWindow::onRefresh),
	FXMAPFUNC(SEL_COMMAND, DiskMgmtWindow::ID_ABOUT, DiskMgmtWindow::onAbout),
	FXMAPFUNC(SEL_COMMAND, DiskMgmtWindow::ID_CONNECT, DiskMgmtWindow::onConnect),
	FXMAPFUNC(SEL_CHANGED, DiskMgmtWindow::ID_PANEL, DiskMgmtWindow::onPanelChanged),
};
FXIMPLEMENT(DiskMgmtWindow, FXMainWindow, DiskMgmtWindowMap, ARRAYNUMBER(DiskMgmtWindowMap))

int main(int argc, char* argv[]) {
	remote::start(argc, argv);
	if (int rc = haops::direct(argc, argv, haops::Dialog::Replica, "--storage-replica"); rc >= 0) return rc;
	FXApp application("DiskMgmt", "Ice2KProj");
	ice2kui::Session ice2kSession(application);
	application.init(argc, argv);
	new DiskMgmtWindow(&application);
	application.create();
	return application.run();
}
