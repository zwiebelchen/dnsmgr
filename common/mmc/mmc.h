// mmc.h -- der Rahmen der Management-Konsole, den alle Verwaltungsprogramme
// teilen.
//
//   mmc::List     Detailliste mit sortierbaren Spalten. Programme sprechen die
//                 Einträge über ihre DATENSATZNUMMER an (Reihenfolge des
//                 Einfügens), nie über die sichtbare Position -- sonst träfe
//                 "Löschen" nach dem Sortieren den falschen Eintrag.
//                 Die positionsbezogenen Aufrufe von FXIconList sind deshalb
//                 gesperrt und fallen schon beim Übersetzen auf.
//   mmc::Console  Menüs "Vorgang" und "Ansicht", Kontextmenüs,
//                 Standard-Werkzeugleiste, Verlauf (Zurück/Vor/Ebene nach
//                 oben), Tastatur, "Liste exportieren", "Neues Fenster".
//
// Die Programme liefern nur noch, was zum gewählten Knoten bzw. Eintrag
// gehört (treeMenu/listMenu). Daraus entstehen Kontextmenü UND "Vorgang"-Menü;
// Entf, F2, Alt+Eingabe und die Schaltflächen "Löschen" und "Eigenschaften"
// lösen den gleichnamigen Befehl dieses Menüs aus.
#pragma once

#include <fx.h>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace mmc {

// Menü, in dem der unterstrichene Buchstabe ohne Alt genügt.
FXMenuPane* newMenuPane(FXWindow* owner);

class List : public FXIconList {
public:
	enum ViewMode { BIG_ICONS, SMALL_ICONS, LIST, DETAILS };

	List(FXComposite* p, FXObject* tgt = NULL, FXSelector sel = 0, FXuint opts = 0);

	int rowAt(FXint x, FXint y) const;        // Datensatz unter der Maus, sonst -1
	int currentRow() const;                   // markierter Datensatz, sonst -1
	void setMultiSelect(bool on) { setListStyle((getListStyle() & ~ICONLIST_BROWSESELECT) | (on ? ICONLIST_EXTENDEDSELECT : ICONLIST_BROWSESELECT)); }
	std::vector<int> selectedRows() const;    // bei Mehrfachauswahl alle markierten
	void selectRow(int row);                  // markieren und sichtbar machen
	void markRow(int row);                    // zusätzlich markieren
	void setRowIcon(int row, FXIcon* icon);   // z.B. Kontrollkästchen
	void deselect();
	std::vector<int> displayedRows() const;   // Datensätze in der angezeigten Reihenfolge
	FXString rowText(int row) const;          // alle Spalten, mit Tabulatoren

	void sortBy(int column);                  // nochmals dieselbe Spalte: umkehren
	unsigned generation() const { return changes; }   // zählt jede Änderung am Inhalt
	int sortColumn() const;
	bool sortDescending() const;

	// Spalten nach der Nummer, unter der das Programm sie angelegt hat; der
	// Benutzer kann sie ausblenden und umordnen.
	int columnCount() const { return (int)baseText.size(); }
	FXString columnName(int column) const { return baseText[column]; }
	bool columnShown(int column) const;
	std::vector<int> shownColumns() const;                 // von links nach rechts
	void setShownColumns(const std::vector<int>& columns);  // fehlende werden ausgeblendet
	int columnAt(int position) const { return position < (int)order.size() ? order[position] : position; }
	void resetColumns();

	ViewMode viewMode() const { return mode; }
	void setViewMode(ViewMode m);

	// Sichtbare Spalten in der angezeigten Reihenfolge.
	std::string exportText(bool csv) const;

	virtual void layout();
	virtual long handle(FXObject* sender, FXSelector sel, void* ptr);
	// FOX meldet SEL_CHANGED, bevor die neue Zeile markiert ist: currentRow()
	// wäre im Empfänger dann -1. Hier kommt die Meldung danach.
	virtual void setCurrentItem(FXint index, FXbool notify = FALSE);

private:
	// Einstellungen je Spaltensatz: Dieselbe Liste zeigt je nach Knoten andere
	// Spalten, und die Programme bauen die Köpfe jedes Mal neu auf.
	struct View {
		std::vector<int> width;       // je Spalte, vom Benutzer verändert; sonst leer
		std::vector<int> order;       // Position -> Spalte; sonst leer
		int sortCol = -1;
		bool descending = false;
	};
	std::map<std::string, View> views;
	std::string viewKey;              // Spaltensatz des Programms
	std::string arranged;             // Köpfe, wie wir sie zuletzt gesetzt haben
	std::vector<FXString> baseText;   // Köpfe, wie das Programm sie angelegt hat
	std::vector<int> baseSize;
	std::vector<int> order;           // angezeigt: Position -> Spalte
	ViewMode mode = DETAILS;
	bool unsorted = false;            // seit dem Sortieren kamen Einträge dazu
	bool autoSelected = false;        // FOX markiert den ersten Eintrag von selbst
	bool applying = false;
	int nextRow = 0;
	unsigned changes = 0;

	std::string signature() const;
	View* view();
	const View* view() const;
	void rememberWidths();
	void captureHeaders();
	void applyView();
	int indexOf(int row) const;
	virtual FXIconItem* createItem(const FXString& text, FXIcon* big, FXIcon* mini, void* ptr);

	// Arbeiten mit der sichtbaren Position -- siehe oben.
	using FXIconList::getItemAt;
	using FXIconList::getCurrentItem;
	using FXIconList::setCurrentItem;
	using FXIconList::selectItem;
	using FXIconList::deselectItem;
	using FXIconList::isItemSelected;
	using FXIconList::isItemCurrent;
	using FXIconList::getItem;
	using FXIconList::getItemText;
	using FXIconList::setItemText;
	using FXIconList::getItemData;
	using FXIconList::makeItemVisible;
	using FXIconList::insertItem;
	using FXIconList::removeItem;
	using FXIconList::moveItem;
};

class Console : public FXObject {
public:
	typedef std::function<void(FXMenuPane*)> MenuBuilder;

	enum {
		ID_BACK = 1, ID_FORWARD, ID_UP, ID_TREE, ID_DELETE, ID_RENAME, ID_PROPERTIES,
		ID_REFRESH, ID_EXPORT, ID_ABOUT, ID_COLUMNS, ID_CUSTOMIZE, ID_NEWWINDOW,
		ID_NEWWINDOW_HERE, ID_CONTEXTMENU, ID_CONNECT,
		ID_VIEW_BIG, ID_VIEW_SMALL, ID_VIEW_LIST, ID_VIEW_DETAILS
	};

	// refreshSel/aboutSel: Befehle des Hauptfensters.
	Console(FXMainWindow* window, FXSelector refreshSel, FXSelector aboutSel);

	// Befehle für den gewählten Knoten bzw. Eintrag. Die Reihenfolge der
	// Standardbefehle (Löschen, Umbenennen, Aktualisieren, Eigenschaften, ...)
	// legt der Rahmen fest.
	// Nur Zustand der Auswahl übernehmen, nichts laden: Der Rahmen ruft das
	// auch auf, um "Löschen"/"Eigenschaften" ein- und auszugrauen.
	MenuBuilder treeMenu, listMenu;
	MenuBuilder viewMenu;                     // Zusätze in "Ansicht"
	std::function<List*()> activeList;        // falls die rechte Seite wechselt
	std::function<void(FXTreeItem*)> expandNode;   // Unterknoten anlegen, falls erst bei Bedarf geladen
	std::vector<FXString> deleteNames;        // weitere Namen für "Löschen"

	// --- Aufbau ---
	FXMenuPane* actionMenu() const { return action; }     // "Vorgang"
	FXMenuPane* viewPane() const { return viewp; }        // "Ansicht"
	void fillWindowMenu(FXMenuPane* pane);                // "Fenster"
	void toolbar(FXComposite* bar);
	void attach(FXTreeList* tree, FXWindow* treeFrame, List* list);
	void part(const char* name, FXWindow* w);             // für "Anpassen..."

	// Am obersten Knoten "Verbindung mit anderem Computer herstellen..."
	// anbieten (siehe ../remote/connect.h).
	bool canConnect = false;

	// Untermenü ("Neu", "Alle Aufgaben") aus treeMenu/listMenu heraus.
	FXMenuPane* submenu(FXMenuPane* parent, const char* label);

	// --- Ereignisse der Programme ---
	long treeRightClick(void* ptr);
	long listRightClick(void* ptr);
	bool openChild(const FXString& name);     // Unterknoten des gewählten Knotens öffnen

	// Pfad im Baum (Beschriftungen); überlebt das Neuladen des Baums.
	typedef std::vector<std::string> Path;
	Path currentPath() const;
	bool navigate(const Path& path);
	// Nach dem Neuaufbau des Baums: denselben Knoten wählen; gibt es ihn nicht
	// mehr, den nächsthöheren. Meldet dem Programm SEL_CHANGED.
	void restore(Path path);

	List* list() const;
	bool listSide();                          // gilt "Vorgang" der Liste?
	virtual long handle(FXObject* sender, FXSelector sel, void* ptr);
	virtual ~Console();

private:
	friend class DynamicPane;
	enum Kind { ACTION, VIEW };
	enum Verb { V_DELETE, V_RENAME, V_PROPERTIES, V_COUNT };
	struct Command { FXObject* target = NULL; FXSelector sel = 0; bool enabled = false; };
	struct State { Command verb[V_COUNT]; };

	FXMainWindow* win;
	FXSelector refreshSel, aboutSel;
	FXTreeList* tree = NULL;
	FXWindow* treeFrame = NULL;
	List* fixedList = NULL;
	FXMenuPane *action, *viewp;
	std::vector<std::pair<FXString, FXWindow*> > parts;
	std::vector<FXMenuPane*>* subs = NULL;    // Ziel für submenu()
	bool onList = false;
	bool started = false;

	std::vector<Path> history;
	int pos = -1;

	State cached;
	bool cacheValid = false;
	FXTreeItem* cacheItem = NULL;
	int cacheRow = -2;
	unsigned cacheGeneration = 0;
	FXint cacheCount = 0;
	const List* cacheList = NULL;

	void sync();                              // Fokus und Verlauf nachführen
	void build(Kind kind, FXMenuPane* pane, std::vector<FXMenuPane*>& subs);
	void buildAction(FXMenuPane* pane, bool forList);
	void fillView(FXMenuPane* pane);
	int verbOf(const FXString& label) const;
	const State& state();
	State readState();
	void popupAt(FXint x, FXint y);
	void newWindow(bool here);
	void connectComputer();
	void exportList();
	void columnsDialog();
	void customizeDialog();
};

} // namespace mmc
