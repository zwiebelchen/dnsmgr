// evtpanel.h -- Ereignisliste als FOX-Widget.
//
// Zeigt ein Protokoll (Anwendung, Sicherheit, System) mit den Spalten des
// Originals, oeffnet die Ereigniseigenschaften und kennt den Filter.
// Wird von eventvwr (eigenes Fenster) und compmgmt (Zweig
// "Systemprogramme") verwendet. Ändert sich der Statustext, meldet das
// Panel SEL_CHANGED an sein Ziel.
#pragma once

#include <fx.h>
#include <FXPNGIcon.h>
#include <vector>
#include "../evt/evtcore.h"
#include "../mmc/mmc.h"

struct EventFilter {
	bool showInfo = true, showWarning = true, showError = true;
	std::string source;   // Teilstring der Quelle
	int maxEntries = 500;
};

class EvtPanel : public FXVerticalFrame {
	FXDECLARE(EvtPanel)
private:
	mmc::List* list;
	FXIcon *icoInfo, *icoWarning, *icoError;
	std::vector<evt::EventEntry> allEvents, shown;
	EventFilter filter;
	evt::Search search;
	bool newestFirst = true;
	evt::LogKind current;
	bool fromJournal;
	mmc::Console* console = NULL;
protected:
	EvtPanel() : list(NULL), icoInfo(NULL), icoWarning(NULL), icoError(NULL), current(evt::LOG_APPLICATION), fromJournal(true) {}
public:
	enum { ID_LIST = FXVerticalFrame::ID_LAST, ID_PROPERTIES, ID_FIND, ID_SAVE, ID_CLEAR, ID_ALL, ID_FILTER, ID_NEWEST, ID_OLDEST, ID_LAST };

	EvtPanel(FXComposite* p, FXuint opts = LAYOUT_FILL_X | LAYOUT_FILL_Y);
	long onListDouble(FXObject*, FXSelector, void*);

	void reload();                       // Ereignisse neu einlesen
	void showLog(evt::LogKind kind);     // Protokoll waehlen
	void openProperties();               // Eigenschaften des markierten Ereignisses
	bool editFilter(FXWindow* owner);    // Filterdialog; true = neu eingelesen
	void clearLog(FXWindow* owner);      // "Alle Ereignisse loeschen"
	FXString statusText() const;         // Text fuer die Statuszeile
	// Für den MMC-Rahmen des Hosts.
	mmc::List* listWidget() const { return list; }
	void setConsole(mmc::Console* c) { console = c; }
	void fillMenu(FXMenuPane* menu);      // Kontextmenü eines Ereignisses
	void fillTreeMenu(FXMenuPane* menu);  // Vorgang auf dem Protokoll
	void fillViewMenu(FXMenuPane* menu);  // Zusätze im Menü Ansicht
	bool filtered() const { return !filter.showInfo || !filter.showWarning || !filter.showError || !filter.source.empty(); }
	bool findNext(FXWindow* owner, const evt::Search& s);   // markiert den nächsten Treffer
	bool saveLog(FXWindow* owner);        // "Protokolldatei speichern unter"
	long onCommand(FXObject*, FXSelector, void*);
	long onUpdate(FXObject*, FXSelector, void*);
	FXString logName() const;
	long onListRight(FXObject*, FXSelector, void*);
	long onProperties(FXObject*, FXSelector, void*) { openProperties(); return 1; }
	bool journalUsed() const { return fromJournal; }
	virtual ~EvtPanel() {}
};
