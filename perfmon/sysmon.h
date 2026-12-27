// sysmon.h -- die Systemmonitorsteuerung (sysmon.ocx) als FOX-Widget:
// Symbolleiste, Diagramm/Histogramm/Bericht, Wertleiste und Legende.
#pragma once

#include <fx.h>
#include <map>
#include <string>
#include <vector>
#include "pdcore.h"
#include "../common/mmc/mmc.h"

struct Series {
	pd::Path path;
	FXColor color = 0;
	double scale = 1;
	bool autoScale = true;            // "Standard"
	int width = 1, style = 0;         // 0 durchgezogen, 1 gestrichelt, 2 gepunktet
	std::vector<double> values;       // aktuelle Aktivität: 100 Plätze im Kreis; Protokoll: alle
	double last = NAN, sum = 0, low = NAN, high = NAN;
	long count = 0;
	void clear(size_t n) { values.assign(n, NAN); last = low = high = NAN; sum = 0; count = 0; }
	void add(double v);
	double average() const { return count ? sum / count : NAN; }
};

struct MonitorOptions {
	int view = 0;                     // 0 Diagramm, 1 Histogramm, 2 Bericht
	bool legend = true, valueBar = true, toolbar = true;
	int data = 0;                     // Bericht/Histogramm: Standard, Aktuell, Durchschnitt, Minimum, Maximum
	bool automatic = true;
	double interval = 1;
	FXString title, axis;
	bool gridV = false, gridH = false, labels = true;
	double low = 0, high = 100;
};

class GraphCanvas;

class SysMonitor : public FXVerticalFrame {
	FXDECLARE(SysMonitor)
	friend class GraphCanvas;
	std::vector<Series> series;
	MonitorOptions opt;
	pd::Snapshot before;
	bool haveBefore = false, frozen = false, highlight = false;
	size_t position = 0;              // Zeitlinie
	bool wrapped = false;
	std::string logFile;              // leer = aktuelle Aktivität
	pd::LogData log;
	double viewFrom = 0, viewTo = 1;  // Ausschnitt des Protokolls
	std::string computer;
	std::map<const unsigned char*, FXIcon*> icons;
	FXHorizontalFrame *bar = NULL, *values = NULL;
	FXTextField* valueField[5];
	FXScrollWindow* scroll = NULL;
	GraphCanvas* canvas = NULL;
	FXPacker* legendFrame = NULL;
	mmc::List* legend = NULL;
	std::vector<FXIcon*> legendIcons;
	FXString clipped;
	FXint colorNext = 0;

	FXIcon* icon(const unsigned char* d);
	void rebuildLegend();
	void showValues();
	void applyOptions();
	void schedule();
	void loadLogValues();
	void take();
	bool newSeries(const pd::Path& p, bool complain = true);
	double shown(const Series& s) const;   // Zahl für Bericht und Histogramm
protected:
	SysMonitor() : valueField{} {}
public:
	enum { ID_TIMER = FXVerticalFrame::ID_LAST, ID_LEGEND, ID_NEW, ID_CLEAR, ID_CURRENT, ID_LOG, ID_CHART, ID_HISTOGRAM, ID_REPORT, ID_ADD, ID_DELETE,
	       ID_HIGHLIGHT, ID_COPY, ID_PASTE, ID_PROPERTIES, ID_FREEZE, ID_SAMPLE, ID_HELP, ID_SAVEAS, ID_LAST };
	SysMonitor(FXComposite* p, FXuint opts = LAYOUT_FILL_X | LAYOUT_FILL_Y);
	virtual ~SysMonitor();
	virtual void create();
	void restoreSettings(FXRegistry& r, bool defaults);
	void saveSettings(FXRegistry& r) const;
	void fillMenu(FXMenuPane* menu);
	int selected() const;
	long onTimer(FXObject*, FXSelector, void*);
	long onCommand(FXObject*, FXSelector, void*);
	long onUpdate(FXObject*, FXSelector, void*);
	long onLegend(FXObject*, FXSelector, void*);
	long onMenu(FXObject*, FXSelector, void*);
	long onClipboardRequest(FXObject*, FXSelector, void*);
	bool openLog(const std::string& file);
};

// "Leistungsindikatoren hinzufügen" (pdh.dll); add wird je Auswahl gerufen.
void browseCounters(FXWindow* owner, std::function<void(const pd::Path&)> add);
FXString numberText(double v);
