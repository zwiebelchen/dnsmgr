// evtpanel.cpp -- siehe evtpanel.h
#include "evtpanel.h"

#include <algorithm>
#include <cstdlib>

using evt::EventEntry;
using evt::LogKind;

// Symbole fuer Fehler, Warnung und Informationen (eigene Nachbauten).
#include "evticons.h"
#include "../../common/ui/msgbox.h"
#include <fstream>
#include <cstring>
#include <cerrno>

static std::string trimStr(const std::string& x) {
	size_t a = x.find_first_not_of(" \t\r\n");
	if (a == std::string::npos) return "";
	size_t b = x.find_last_not_of(" \t\r\n");
	return x.substr(a, b - a + 1);
}

// ---------------------------------------------------------------------
// Dialog "Ereigniseigenschaften" -- Aufbau wie im Original, mit den
// Pfeiltasten zum Blaettern und "Kopieren".
// ---------------------------------------------------------------------
class EventPropertiesDialog : public FXDialogBox {
	FXDECLARE(EventPropertiesDialog)
private:
	const std::vector<evt::EventEntry>* events = nullptr;
	int index = 0;
	FXLabel *dateL = nullptr, *timeL = nullptr, *typeL = nullptr, *userL = nullptr,
	        *computerL = nullptr, *sourceL = nullptr, *catL = nullptr, *idL = nullptr;
	FXText* description = nullptr;
protected:
	EventPropertiesDialog() {}
public:
	enum { ID_PREV = FXDialogBox::ID_LAST, ID_NEXT, ID_COPY };
	EventPropertiesDialog(FXWindow* owner, const std::vector<evt::EventEntry>& events_, int index_)
		: FXDialogBox(owner, "Ereigniseigenschaften", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE | DECOR_RESIZE, 0,0,520,420),
		  events(&events_), index(index_) {
		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 12,12,12,12, 0,6);
		FXHorizontalFrame* top = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 20,0);
		FXMatrix* left = new FXMatrix(top, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 10,3);
		auto row = [&](FXComposite* p, const char* label) {
			new FXLabel(p, label, NULL, JUSTIFY_LEFT);
			return new FXLabel(p, "", NULL, JUSTIFY_LEFT);
		};
		dateL = row(left, "Datum:");
		timeL = row(left, "Zeit:");
		typeL = row(left, "Typ:");
		userL = row(left, "Benutzer:");
		computerL = row(left, "Computer:");
		FXMatrix* right = new FXMatrix(top, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 10,3);
		sourceL = row(right, "Quelle:");
		catL = row(right, "Kategorie:");
		idL = row(right, "Ereigniskennung:");

		// Rechts daneben die Pfeiltasten wie im Original.
		FXVerticalFrame* buttons = new FXVerticalFrame(top, LAYOUT_TOP, 0,0,0,0, 0,0,0,0, 0,2);
		new FXArrowButton(buttons, this, ID_PREV, ARROW_UP | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,26,22);
		new FXArrowButton(buttons, this, ID_NEXT, ARROW_DOWN | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,26,22);
		new FXButton(buttons, "&Kopieren", NULL, this, ID_COPY, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 6,6,3,3);

		new FXLabel(main, "&Beschreibung:", NULL, JUSTIFY_LEFT);
		FXPacker* df = new FXPacker(main, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
		description = new FXText(df, NULL, 0, TEXT_READONLY | TEXT_WORDWRAP | LAYOUT_FILL_X | LAYOUT_FILL_Y);

		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 6,0);
		new FXFrame(btnf, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
		new FXButton(btnf, "OK", NULL, this, FXDialogBox::ID_ACCEPT, BUTTON_NORMAL | BUTTON_DEFAULT | BUTTON_INITIAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH, 0,0,88,0, 4,4,3,3);
		show();
	}
	void show() {
		if (index < 0 || index >= (int)events->size()) return;
		const evt::EventEntry& e = (*events)[index];
		dateL->setText(evt::formatDate(e.when).c_str());
		timeL->setText(evt::formatTime(e.when).c_str());
		typeL->setText(evt::typeName(e.type));
		userL->setText(e.user.empty() ? "Nicht zutreffend" : FXString(e.user.c_str()));
		computerL->setText(e.computer.c_str());
		sourceL->setText(e.source.empty() ? "Unbekannt" : FXString(e.source.c_str()));
		catL->setText("Keine");
		idL->setText(e.eventId.empty() ? "-" : FXString(e.eventId.c_str()));
		description->setText(e.message.c_str());
	}
	long onPrev(FXObject*, FXSelector, void*) { if (index > 0) { index--; show(); } return 1; }
	long onNext(FXObject*, FXSelector, void*) { if (index + 1 < (int)events->size()) { index++; show(); } return 1; }
	long onCopy(FXObject*, FXSelector, void*) {
		const evt::EventEntry& e = (*events)[index];
		FXString text = FXString("Ereignistyp:\t") + evt::typeName(e.type) + "\nEreignisquelle:\t" + e.source.c_str() +
		                "\nDatum:\t\t" + FXString(evt::formatDate(e.when).c_str()) + "\nZeit:\t\t" + FXString(evt::formatTime(e.when).c_str()) +
		                "\nBenutzer:\t" + (e.user.empty() ? "Nicht zutreffend" : FXString(e.user.c_str())) +
		                "\nComputer:\t" + e.computer.c_str() + "\nBeschreibung:\n" + e.message.c_str() + "\n";
		FXDragType types[1] = { FXWindow::stringType };
		if (acquireClipboard(types, 1)) clipped = text;
		return 1;
	}
	long onClipboardRequest(FXObject* sender, FXSelector sel, void* ptr) {
		FXEvent* event = (FXEvent*)ptr;
		if (event->target == FXWindow::stringType) {
			setDNDData(FROM_CLIPBOARD, FXWindow::stringType, clipped);
			return 1;
		}
		return FXDialogBox::onClipboardRequest(sender, sel, ptr);
	}
	FXString clipped;
	virtual ~EventPropertiesDialog() {}
};
FXDEFMAP(EventPropertiesDialog) EventPropertiesDialogMap[] = {
	FXMAPFUNC(SEL_COMMAND, EventPropertiesDialog::ID_PREV, EventPropertiesDialog::onPrev),
	FXMAPFUNC(SEL_COMMAND, EventPropertiesDialog::ID_NEXT, EventPropertiesDialog::onNext),
	FXMAPFUNC(SEL_COMMAND, EventPropertiesDialog::ID_COPY, EventPropertiesDialog::onCopy),
	FXMAPFUNC(SEL_CLIPBOARD_REQUEST, 0, EventPropertiesDialog::onClipboardRequest),
};
FXIMPLEMENT(EventPropertiesDialog, FXDialogBox, EventPropertiesDialogMap, ARRAYNUMBER(EventPropertiesDialogMap))

// ---------------------------------------------------------------------
// Dialog "Filter" (im Original der Reiter "Filter" der
// Protokolleigenschaften).
// ---------------------------------------------------------------------
class FilterDialog : public FXDialogBox {
	FXDECLARE(FilterDialog)
private:
	FXCheckButton *info = nullptr, *warning = nullptr, *error = nullptr;
	FXTextField *source = nullptr, *maxEntries = nullptr;
protected:
	FilterDialog() {}
public:
	FilterDialog(FXWindow* owner, const EventFilter& f)
		: FXDialogBox(owner, "Filter", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,400,0) {
		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 12,12,12,12, 0,6);
		FXGroupBox* types = new FXGroupBox(main, "Ereignistypen", GROUPBOX_TITLE_LEFT | FRAME_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 10,10,6,8, 0,2);
		info = new FXCheckButton(types, "&Informationen");
		warning = new FXCheckButton(types, "&Warnung");
		error = new FXCheckButton(types, "&Fehler");
		info->setCheck(f.showInfo);
		warning->setCheck(f.showWarning);
		error->setCheck(f.showError);
		auto row = [&](const char* label, const char* value) {
			FXHorizontalFrame* r = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
			new FXLabel(r, label, NULL, LAYOUT_CENTER_Y | LAYOUT_FIX_WIDTH | JUSTIFY_LEFT, 0,0,150,0);
			FXTextField* tf = new FXTextField(r, 16, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
			tf->setText(value);
			return tf;
		};
		source = row("&Ereignisquelle:", f.source.c_str());
		maxEntries = row("&Anzahl der Ereignisse:", std::to_string(f.maxEntries).c_str());
		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,8,0, 6,0);
		new FXFrame(btnf, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
		new FXButton(btnf, "OK", NULL, this, FXDialogBox::ID_ACCEPT, BUTTON_NORMAL | BUTTON_DEFAULT | BUTTON_INITIAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH, 0,0,88,0, 4,4,3,3);
		new FXButton(btnf, "Abbrechen", NULL, this, FXDialogBox::ID_CANCEL, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH, 0,0,88,0, 4,4,3,3);
	}
	EventFilter filter() const {
		EventFilter f;
		f.showInfo = info->getCheck();
		f.showWarning = warning->getCheck();
		f.showError = error->getCheck();
		f.source = trimStr(source->getText().text());
		f.maxEntries = std::max(10, atoi(maxEntries->getText().text()));
		return f;
	}
	virtual ~FilterDialog() {}
};
FXIMPLEMENT(FilterDialog, FXDialogBox, NULL, 0)



// ---------------------------------------------------------------------
// "In lokalem ... suchen" (els.dll, Dialog 106). Bleibt offen und
// markiert die Treffer in der Liste dahinter.
// ---------------------------------------------------------------------
class FindDialog : public FXDialogBox {
	EvtPanel* panel;
	FXCheckButton *info, *warning, *error;
	FXTextField *source, *eventId, *user, *computer, *text;
	FXint down = 1;
	FXDataTarget dir;
	enum { ID_FINDNEXT = FXDialogBox::ID_LAST, ID_DEFAULTS };
	void load(const evt::Search& s) {
		info->setCheck(s.info); warning->setCheck(s.warning); error->setCheck(s.error);
		source->setText(s.source.c_str()); eventId->setText(s.eventId.c_str()); user->setText(s.user.c_str());
		computer->setText(s.computer.c_str()); text->setText(s.text.c_str());
		down = s.down;
	}
public:
	FindDialog(EvtPanel* p, FXWindow* owner, const evt::Search& s)
		: FXDialogBox(owner, "In lokalem " + (p->logName() == "System" ? p->logName() : p->logName().left(p->logName().length() - 1)) + " suchen", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,0,0, 12,12,12,12, 0,6), panel(p), dir(down) {
		FXGroupBox* types = new FXGroupBox(this, "Ereignistyp", GROUPBOX_TITLE_LEFT | FRAME_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 10,10,6,8, 0,2);
		info = new FXCheckButton(types, "&Informationen");
		warning = new FXCheckButton(types, "&Warnung");
		error = new FXCheckButton(types, "&Fehler");
		FXMatrix* m = new FXMatrix(this, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 10,4);
		auto row = [&](const char* label) {
			new FXLabel(m, label, NULL, JUSTIFY_LEFT | LAYOUT_CENTER_Y);
			return new FXTextField(m, 34, this, ID_FINDNEXT, TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_COLUMN);
		};
		source = row("Ereignisque&lle:");
		eventId = row("E&reigniskennung:");
		user = row("Be&nutzer:");
		computer = row("Co&mputer:");
		text = row("Besc&hreibung:");
		FXGroupBox* g = new FXGroupBox(this, "Suchrichtung", GROUPBOX_TITLE_LEFT | FRAME_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 10,10,4,8);
		FXHorizontalFrame* r = new FXHorizontalFrame(g, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 16,0);
		new FXRadioButton(r, "Nach &oben", &dir, FXDataTarget::ID_OPTION + 0, RADIOBUTTON_NORMAL | LAYOUT_CENTER_Y);
		new FXRadioButton(r, "Nach &unten", &dir, FXDataTarget::ID_OPTION + 1, RADIOBUTTON_NORMAL | LAYOUT_CENTER_Y);
		new FXButton(r, "Wei&tersuchen", NULL, this, ID_FINDNEXT, BUTTON_NORMAL | BUTTON_DEFAULT | BUTTON_INITIAL | FRAME_RAISED | FRAME_THICK | LAYOUT_RIGHT, 0,0,0,0, 14,14,3,3);
		FXHorizontalFrame* b = new FXHorizontalFrame(this, LAYOUT_RIGHT, 0,0,0,0, 0,0,2,0, 6,0);
		new FXButton(b, "&Standard wiederherstellen", NULL, this, ID_DEFAULTS, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
		new FXButton(b, "S&chließen", NULL, this, ID_CANCEL, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
		load(s);
		create();
		text->setFocus();
	}
	evt::Search search() const {
		evt::Search s;
		s.info = info->getCheck(); s.warning = warning->getCheck(); s.error = error->getCheck();
		s.source = trimStr(source->getText().text()); s.eventId = trimStr(eventId->getText().text());
		s.user = trimStr(user->getText().text()); s.computer = trimStr(computer->getText().text());
		s.text = trimStr(text->getText().text());
		s.down = down;
		return s;
	}
	virtual long handle(FXObject* o, FXSelector sel, void* p) {
		if (sel == FXSEL(SEL_COMMAND, ID_FINDNEXT)) { panel->findNext(this, search()); return 1; }
		if (sel == FXSEL(SEL_COMMAND, ID_DEFAULTS)) { load(evt::Search()); return 1; }
		return FXDialogBox::handle(o, sel, p);
	}
};

// ---------------------------------------------------------------------
// EvtPanel
// ---------------------------------------------------------------------
FXDEFMAP(EvtPanel) EvtPanelMap[] = {
	FXMAPFUNC(SEL_DOUBLECLICKED, EvtPanel::ID_LIST, EvtPanel::onListDouble),
	FXMAPFUNC(SEL_RIGHTBUTTONRELEASE, EvtPanel::ID_LIST, EvtPanel::onListRight),
	FXMAPFUNC(SEL_COMMAND, EvtPanel::ID_PROPERTIES, EvtPanel::onProperties),
	FXMAPFUNCS(SEL_COMMAND, EvtPanel::ID_FIND, EvtPanel::ID_OLDEST, EvtPanel::onCommand),
	FXMAPFUNCS(SEL_UPDATE, EvtPanel::ID_ALL, EvtPanel::ID_OLDEST, EvtPanel::onUpdate),
};
FXIMPLEMENT(EvtPanel, FXVerticalFrame, EvtPanelMap, ARRAYNUMBER(EvtPanelMap))

EvtPanel::EvtPanel(FXComposite* p, FXuint opts)
	: FXVerticalFrame(p, opts, 0,0,0,0, 0,0,0,0, 0,0),
	  current(evt::LOG_APPLICATION), fromJournal(true) {
	icoInfo = new FXPNGIcon(getApp(), evticon_info, IMAGE_NEAREST);
	icoWarning = new FXPNGIcon(getApp(), evticon_warning, IMAGE_NEAREST);
	icoError = new FXPNGIcon(getApp(), evticon_error, IMAGE_NEAREST);
	for (FXIcon* i : { icoInfo, icoWarning, icoError }) i->create();

	FXPacker* frame = new FXPacker(this, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	list = new mmc::List(frame, this, ID_LIST, LAYOUT_FILL_X | LAYOUT_FILL_Y);
	// Spalten wie im Original.
	list->appendHeader("Typ", NULL, 100);
	list->appendHeader("Datum", NULL, 90);
	list->appendHeader("Uhrzeit", NULL, 80);
	list->appendHeader("Quelle", NULL, 150);
	list->appendHeader("Kategorie", NULL, 80);
	list->appendHeader("Ereignis", NULL, 70);
	list->appendHeader("Benutzer", NULL, 90);
	list->appendHeader("Computer", NULL, 110);
}

void EvtPanel::reload() {
	getApp()->beginWaitCursor();
	allEvents = evt::readAllEvents(filter.maxEntries, fromJournal);
	getApp()->endWaitCursor();
	showLog(current);
}

void EvtPanel::showLog(evt::LogKind kind) {
	current = kind;
	shown.clear();
	list->clearItems();
	for (auto& e : allEvents) {
		if (e.log != kind) continue;
		if (e.type == evt::EVT_INFO && !filter.showInfo) continue;
		if (e.type == evt::EVT_WARNING && !filter.showWarning) continue;
		if (e.type == evt::EVT_ERROR && !filter.showError) continue;
		if (!filter.source.empty() && e.source.find(filter.source) == std::string::npos) continue;
		shown.push_back(e);
	}
	std::stable_sort(shown.begin(), shown.end(), [this](const evt::EventEntry& a, const evt::EventEntry& b) {
		return newestFirst ? a.when > b.when : a.when < b.when;
	});
	for (auto& e : shown) {
		FXIcon* ic = e.type == evt::EVT_ERROR ? icoError : e.type == evt::EVT_WARNING ? icoWarning : icoInfo;
		list->appendItem(FXString(evt::typeName(e.type)) + "\t" + evt::formatDate(e.when).c_str() + "\t" +
		                 evt::formatTime(e.when).c_str() + "\t" + e.source.c_str() + "\tKeine\t" +
		                 (e.eventId.empty() ? "-" : e.eventId.c_str()) + "\t" +
		                 (e.user.empty() ? "-" : e.user.c_str()) + "\t" + e.computer.c_str(), ic, ic);
	}
}

FXString EvtPanel::logName() const {
	return current == evt::LOG_APPLICATION ? "Anwendungs" : current == evt::LOG_SECURITY ? "Sicherheits" : "System";
}

// Texte aus els.dll (217-224, 255).
void EvtPanel::fillTreeMenu(FXMenuPane* menu) {
	new FXMenuCommand(menu, "&Protokolldatei speichern unter...", NULL, this, ID_SAVE);
	new FXMenuCommand(menu, "Alle Ereignisse &löschen", NULL, this, ID_CLEAR);
}

void EvtPanel::fillViewMenu(FXMenuPane* menu) {
	new FXMenuRadio(menu, "&Alle Einträge", this, ID_ALL);
	new FXMenuRadio(menu, "&Filter...", this, ID_FILTER);
	new FXMenuSeparator(menu);
	new FXMenuRadio(menu, "&Neuere zuerst", this, ID_NEWEST);
	new FXMenuRadio(menu, "Ä&ltere zuerst", this, ID_OLDEST);
	new FXMenuSeparator(menu);
	new FXMenuCommand(menu, "&Suchen...", NULL, this, ID_FIND);
}

long EvtPanel::onUpdate(FXObject* sender, FXSelector sel, void*) {
	bool on = false;
	switch (FXSELID(sel)) {
	case ID_ALL: on = !filtered(); break;
	case ID_FILTER: on = filtered(); break;
	case ID_NEWEST: on = newestFirst; break;
	case ID_OLDEST: on = !newestFirst; break;
	}
	sender->handle(this, FXSEL(SEL_COMMAND, on ? ID_CHECK : ID_UNCHECK), NULL);
	return 1;
}

long EvtPanel::onCommand(FXObject*, FXSelector sel, void*) {
	FXWindow* owner = getShell();
	switch (FXSELID(sel)) {
	case ID_FIND: {
		FindDialog dlg(this, owner, search);
		dlg.execute(PLACEMENT_OWNER);
		search = dlg.search();
		return 1;
	}
	case ID_SAVE: saveLog(owner); return 1;
	case ID_CLEAR: clearLog(owner); break;
	case ID_ALL: {
		const int n = filter.maxEntries;
		filter = EventFilter();
		filter.maxEntries = n;
		showLog(current);
		break;
	}
	case ID_FILTER: editFilter(owner); break;
	case ID_NEWEST: case ID_OLDEST:
		newestFirst = FXSELID(sel) == ID_NEWEST;
		showLog(current);
		break;
	}
	if (target) target->handle(this, FXSEL(SEL_CHANGED, message), NULL);
	return 1;
}

// Gesucht wird in der Reihenfolge, in der die Liste gerade steht.
bool EvtPanel::findNext(FXWindow* owner, const evt::Search& s) {
	const std::vector<int> order = list->displayedRows();
	std::vector<evt::EventEntry> visible;
	int from = -1;
	for (size_t i = 0; i < order.size(); i++) {
		if (order[i] == list->currentRow()) from = (int)i;
		visible.push_back(shown[order[i]]);
	}
	int hit = evt::findNext(visible, s, from);
	if (hit < 0 && from >= 0 && ice2kui::question(owner, MBOX_YES_NO, "Ereignisanzeige",
	        s.down ? "Dies ist das Ende des Ereignisprotokolls. Möchten Sie von vorne anfangen?"
	               : "Dies ist der Anfang des Ereignisprotokolls. Möchten Sie am Ende weitersuchen?") == MBOX_CLICKED_YES)
		hit = evt::findNext(visible, s, -1);
	else if (hit < 0 && from >= 0) return false;
	if (hit < 0) {
		ice2kui::information(owner, MBOX_OK, "Ereignisanzeige", "Suche fehlgeschlagen, Ende des Protokolls erreicht");
		return false;
	}
	list->selectRow(order[hit]);
	return true;
}

// Das binäre EVT-Format gibt es hier nicht, nur Text und CSV.
bool EvtPanel::saveLog(FXWindow* owner) {
	FXFileDialog dlg(owner, logName() + "protokoll speichern unter");
	dlg.setPatternList("Text (Tabstopp-getrennt) (*.txt)\nCSV (kommagetrennt) (*.csv)");
	dlg.setFilename(logName() + "protokoll.txt");
	dlg.setSelectMode(SELECTFILE_ANY);
	if (!dlg.execute(PLACEMENT_OWNER) || dlg.getFilename().empty()) return false;
	FXString file = dlg.getFilename();
	const bool csv = dlg.getCurrentPattern() == 1 || comparecase(FXPath::extension(file), "csv") == 0;
	if (FXPath::extension(file).empty()) file += csv ? ".csv" : ".txt";
	else if (csv && comparecase(FXPath::extension(file), "txt") == 0) file = FXPath::stripExtension(file) + ".csv";
	if (FXStat::exists(file) && ice2kui::question(owner, MBOX_YES_NO, "Ereignisanzeige",
	        "%s ist bereits vorhanden.\nMöchten Sie sie ersetzen?", file.text()) != MBOX_CLICKED_YES) return false;
	std::ofstream out(file.text(), std::ios::binary);
	out << evt::exportText(shown, csv);
	out.close();
	if (!out) {
		ice2kui::error(owner, MBOX_OK, "Ereignisanzeige", "Ereignisprotokoll konnte nicht als Datei \"%s\" gespeichert werden.\n%s", file.text(), strerror(errno));
		return false;
	}
	return true;
}

FXString EvtPanel::statusText() const {
	char buf[160];
	snprintf(buf, sizeof(buf), " %d Ereignis(se)%s", (int)shown.size(),
	         fromJournal ? "" : "  --  Quelle: Logdateien unter /var/log (kein Journal gefunden)");
	return buf;
}

// Nicht die gemeldete Position verwenden: die Liste kann sortiert sein.
long EvtPanel::onListDouble(FXObject*, FXSelector, void*) { openProperties(); return 1; }

void EvtPanel::fillMenu(FXMenuPane* menu) {
	new FXMenuCommand(menu, "&Eigenschaften", NULL, this, ID_PROPERTIES);
}

long EvtPanel::onListRight(FXObject*, FXSelector, void* ptr) { return console ? console->listRightClick(ptr) : 1; }

void EvtPanel::openProperties() {
	int idx = list->currentRow();
	if (idx < 0 || idx >= (int)shown.size()) return;
	EventPropertiesDialog dlg(this, shown, idx);
	dlg.execute(PLACEMENT_OWNER);
}

bool EvtPanel::editFilter(FXWindow* owner) {
	FilterDialog dlg(owner, filter);
	if (!dlg.execute(PLACEMENT_OWNER)) return false;
	int oldMax = filter.maxEntries;
	filter = dlg.filter();
	if (filter.maxEntries != oldMax) { reload(); return true; }
	showLog(current);
	return false;
}

// Das Original leert genau ein Protokoll. Journald kennt diese Trennung
// nicht -- deshalb wird das ganze Journal geleert, und die Rueckfrage
// sagt das auch.
void EvtPanel::clearLog(FXWindow* owner) {
	if (!fromJournal) {
		ice2kui::information(owner, MBOX_OK, "Ereignisanzeige",
			"Die Ereignisse stammen aus den Logdateien unter /var/log.\n\n"
			"Diese werden von logrotate verwaltet und hier nicht gelöscht.");
		return;
	}
	const FXuint save = ice2kui::question(owner, MBOX_YES_NO_CANCEL, "Ereignisanzeige",
		"Möchten Sie \"%sprotokoll\" vor dem Löschen speichern?", logName().text());
	if (save == MBOX_CLICKED_CANCEL || (save == MBOX_CLICKED_YES && !saveLog(owner))) return;
	if (ice2kui::question(owner, MBOX_YES_NO, "Ereignisanzeige",
	        "Möchten Sie wirklich alle Ereignisse löschen?\n\n"
	        "Das systemd-Journal kennt die Trennung in Anwendung, Sicherheit und System\n"
	        "nicht: Es wird vollständig geleert, nicht nur das gewählte Protokoll.") != MBOX_CLICKED_YES)
		return;
	std::string out;
	if (!evt::clearJournal(out))
		ice2kui::error(owner, MBOX_OK, "Ereignisanzeige", "Das Journal konnte nicht geleert werden:\n\n%s", trimStr(out).c_str());
	reload();
}
