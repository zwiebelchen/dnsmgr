// sysmon.cpp -- siehe sysmon.h. Beschriftungen aus der deutschen
// sysmon.ocx (Windows 2000 SP4).
#include "sysmon.h"
#include "res/foxres.h"
#include "../common/edition/edition.h"
#include "../common/ui/msgbox.h"

#include <FXPNGIcon.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>
#include <fstream>
#include <memory>
#include <sstream>

static const FXuint BUTTON = BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK;
static const size_t POINTS = 100;
static const FXColor COLORS[] = { FXRGB(255,0,0), FXRGB(0,128,0), FXRGB(0,0,255), FXRGB(255,255,0), FXRGB(255,0,255), FXRGB(0,255,255), FXRGB(128,0,0), FXRGB(128,128,0),
	FXRGB(0,0,128), FXRGB(128,0,128), FXRGB(0,128,128), FXRGB(0,255,0), FXRGB(128,128,128), FXRGB(0,0,0), FXRGB(255,128,0), FXRGB(255,255,255) };
static const int COLOR_COUNT = ARRAYNUMBER(COLORS);

void Series::add(double v) {
	last = v;
	if (std::isnan(v)) return;
	sum += v;
	count++;
	if (std::isnan(low) || v < low) low = v;
	if (std::isnan(high) || v > high) high = v;
}

FXString numberText(double v) {
	if (std::isnan(v)) return "---";
	char b[64];
	snprintf(b, sizeof(b), "%.*f", fabs(v) < 1 && v != 0 ? 5 : 3, v);
	std::string s = b;
	size_t p = s.find('.');
	s[p] = ',';
	for (int i = (int)p - 3; i > (s[0] == '-' ? 1 : 0); i -= 3) s.insert(i, ".");
	return s.c_str();
}

static FXString scaleText(double s) {
	char b[32];
	snprintf(b, sizeof(b), s < 1 ? "%.8f" : "%.3f", s);
	std::string t = b;
	if (s < 1) while (t.back() == '0') t.pop_back();
	std::replace(t.begin(), t.end(), '.', ',');
	return t.c_str();
}

// ---------------------------------------------------------------------
// Zeichenfläche
// ---------------------------------------------------------------------
class GraphCanvas : public FXCanvas {
	SysMonitor* m;
	FXFont* small;
	FXImage* back = NULL;
	void graph(FXDC& dc, FXint w, FXint h);
	void report(FXDC& dc);
	FXString time(double t) const { time_t x = (time_t)t; tm b; char s[32]; localtime_r(&x, &b); strftime(s, sizeof(s), "%d.%m.%Y %H:%M:%S", &b); return s; }
public:
	GraphCanvas(FXComposite* p, SysMonitor* mon) : FXCanvas(p, mon, 0, LAYOUT_FILL_X | LAYOUT_FILL_Y), m(mon) {
		small = new FXFont(getApp(), "Tahoma", 8);
	}
	virtual ~GraphCanvas() { delete small; delete back; }
	virtual void create() { FXCanvas::create(); small->create(); }
	virtual bool canFocus() const { return TRUE; }
	virtual FXint getDefaultHeight();
	virtual FXint getDefaultWidth();
	virtual long handle(FXObject* s, FXSelector sel, void* p) {
		if (FXSELTYPE(sel) == SEL_PAINT) { paint(); return 1; }
		if (FXSELTYPE(sel) == SEL_RIGHTBUTTONPRESS) return m->onMenu(this, sel, p);
		if (FXSELTYPE(sel) == SEL_LEFTBUTTONPRESS) setFocus();
		return FXCanvas::handle(s, sel, p);
	}
	void paint() {
		const FXint w = getWidth(), h = getHeight();
		if (!back) { back = new FXImage(getApp(), NULL, 0, w, h); back->create(); }
		else if (back->getWidth() != w || back->getHeight() != h) back->resize(w, h);
		{
			FXDCWindow dc(back);
			dc.setForeground(getApp()->getBaseColor());
			dc.fillRectangle(0, 0, w, h);
			dc.setFont(small);
			if (m->opt.view == 2) report(dc); else graph(dc, w, h);
		}
		FXDCWindow dc(this);
		dc.drawImage(back, 0, 0);
	}
};

FXint GraphCanvas::getDefaultWidth() {
	if (m->opt.view != 2) return 100;
	std::map<std::string, std::vector<std::string> > columns;
	size_t n = 0;
	for (auto& s : m->series) { auto& c = columns[s.path.computer + "\\" + s.path.object]; if (std::find(c.begin(), c.end(), s.path.instance) == c.end()) c.push_back(s.path.instance); n = FXMAX(n, c.size()); }
	return 340 + 110 * (FXint)n;
}

FXint GraphCanvas::getDefaultHeight() {
	if (m->opt.view != 2) return 60;
	std::set<std::string> objects, rows;
	for (auto& s : m->series) { objects.insert(s.path.computer + "\\" + s.path.object); rows.insert(s.path.computer + "\\" + s.path.object + "\\" + s.path.counter); }
	return 40 + 60 * (FXint)objects.size() + 17 * (FXint)rows.size();
}

void GraphCanvas::report(FXDC& dc) {
	const FXint asc = small->getFontAscent();
	FXint y = 12;
	std::vector<std::string> computers;
	for (auto& s : m->series) if (std::find(computers.begin(), computers.end(), s.path.computer) == computers.end()) computers.push_back(s.path.computer);
	dc.setForeground(FXRGB(0,0,0));
	auto text = [&](FXint x, FXint yy, const FXString& t) { dc.drawText(x, yy + asc, t); };
	auto right = [&](FXint x, FXint yy, const FXString& t) { dc.drawText(x - small->getTextWidth(t), yy + asc, t); };
	const Series* marked = m->highlight && m->selected() >= 0 ? &m->series[m->selected()] : NULL;
	for (auto& c : computers) {
		text(10, y, FXString("\\\\") + c.c_str());
		y += 20;
		std::vector<std::string> objects;
		for (auto& s : m->series) if (s.path.computer == c && std::find(objects.begin(), objects.end(), s.path.object) == objects.end()) objects.push_back(s.path.object);
		for (auto& o : objects) {
			std::vector<std::string> inst, counters;
			for (auto& s : m->series) if (s.path.computer == c && s.path.object == o) {
				if (std::find(inst.begin(), inst.end(), s.path.instance) == inst.end()) inst.push_back(s.path.instance);
				if (std::find(counters.begin(), counters.end(), s.path.counter) == counters.end()) counters.push_back(s.path.counter);
			}
			text(24, y, o.c_str());
			for (size_t i = 0; i < inst.size(); i++) right(400 + 110 * (FXint)i, y, inst[i].c_str());
			y += 16;
			dc.drawLine(24, y, 404 + 110 * ((FXint)inst.size() - 1), y);
			y += 3;
			for (auto& k : counters) {
				text(38, y, k.c_str());
				for (size_t i = 0; i < inst.size(); i++) for (auto& s : m->series)
					if (s.path.computer == c && s.path.object == o && s.path.counter == k && s.path.instance == inst[i]) {
						const FXString v = numberText(m->shown(s));
						if (&s == marked) { dc.setForeground(FXRGB(255,255,255)); dc.fillRectangle(400 + 110 * (FXint)i - 100, y - 1, 104, 16); dc.setForeground(FXRGB(0,0,0)); }
						right(400 + 110 * (FXint)i, y, v);
					}
				y += 17;
			}
			y += 12;
		}
	}
}

void GraphCanvas::graph(FXDC& dc, FXint w, FXint h) {
	const MonitorOptions& o = m->opt;
	const FXint asc = small->getFontAscent(), fh = small->getFontHeight();
	const bool logs = !m->logFile.empty() && o.view == 0;
	const FXint left = (o.labels ? 42 : 10) + (o.axis.empty() ? 0 : fh + 4), top = o.title.empty() ? 10 : fh + 14, right = w - 12, bottom = h - (logs ? fh + 14 : 12);
	if (right - left < 20 || bottom - top < 20) return;
	dc.setForeground(FXRGB(0,0,0));
	if (!o.title.empty()) dc.drawText((left + right - small->getTextWidth(o.title)) / 2, 6 + asc, o.title);
	if (!o.axis.empty()) {   // senkrecht, Buchstabe unter Buchstabe
		FXint n = 0;
		for (FXint i = 0; i < o.axis.length(); i = o.axis.inc(i)) n++;
		FXint y = (top + bottom - n * (fh - 2)) / 2;
		for (FXint i = 0; i < o.axis.length(); i = o.axis.inc(i)) { dc.drawText(6, y + asc, o.axis.mid(i, o.axis.inc(i) - i)); y += fh - 2; }
	}
	// Bis 2000 grau, danach weiß
	const bool white = ice2kedition::tools() >= ice2kedition::Srv03;
	dc.setForeground(white ? FXRGB(255,255,255) : FXRGB(212,208,200));
	dc.fillRectangle(left, top, right - left, bottom - top);
	const FXColor gridColor = FXRGB(128,128,128);
	auto yOf = [&](double v) { return bottom - (FXint)((FXCLAMP(o.low, v, o.high) - o.low) / (o.high - o.low) * (bottom - top - 1)) - 1; };
	int steps = 10;
	while (steps > 1 && (bottom - top) / steps < fh + 2) steps = steps == 10 ? 5 : steps == 5 ? 2 : 1;
	for (int i = 0; i <= steps; i++) {
		const double v = o.low + (o.high - o.low) * i / steps;
		const FXint y = yOf(v);
		if (o.gridH && i && i < steps) { dc.setForeground(gridColor); dc.drawLine(left, y, right - 1, y); }
		if (!o.labels) continue;
		FXString t = FXStringFormat("%.4g", v);
		t.substitute('.', ',');
		dc.setForeground(FXRGB(0,0,0));
		dc.drawText(left - 6 - small->getTextWidth(t), y + asc / 2, t);
		dc.drawLine(left - 4, y, left, y);
	}
	if (o.gridV) { dc.setForeground(gridColor); for (int i = 1; i < 10; i++) { const FXint x = left + (right - left) * i / 10; dc.drawLine(x, top, x, bottom - 1); } }

	dc.setClipRectangle(left, top, right - left, bottom - top);
	const int marked = m->highlight ? m->selected() : -1;
	if (o.view == 1) {
		const FXint n = (FXint)m->series.size();
		for (FXint i = 0; i < n; i++) {
			const Series& s = m->series[i];
			const double v = m->shown(s);
			if (std::isnan(v)) continue;
			const FXint a = left + (right - left) * i / n, b = left + (right - left) * (i + 1) / n, y = yOf(v * s.scale);
			dc.setForeground(i == marked ? (white ? FXRGB(0,0,0) : FXRGB(255,255,255)) : s.color);
			dc.fillRectangle(a + 1, y, FXMAX(1, b - a - 2), bottom - y);
		}
	} else {
		auto draw = [&](const Series& s, bool strong) {
			const size_t n = s.values.size();
			if (n < 2) return;
			dc.setForeground(strong ? (white ? FXRGB(0,0,0) : FXRGB(255,255,255)) : s.color);
			dc.setLineWidth(strong ? FXMAX(3, s.width) : s.width);
			dc.setLineStyle(s.style ? LINE_ONOFF_DASH : LINE_SOLID);
			if (s.style) dc.setDashes(0, s.style == 1 ? "\6\4" : "\2\3", 2);
			std::vector<FXPoint> run;
			auto flush = [&]() { if (run.size() > 1) dc.drawLines(run.data(), (FXuint)run.size()); else if (run.size() == 1) dc.drawPoint(run[0].x, run[0].y); run.clear(); };
			if (logs) {
				const double from = m->viewFrom * (n - 1), span = FXMAX(1e-9, (m->viewTo - m->viewFrom) * (n - 1));
				// Mehr Werte als Bildpunkte: je Punkt der Durchschnitt, wie im Original.
				FXint lastX = -1; double sum = 0; int cnt = 0;
				auto put = [&]() { if (cnt) run.push_back(FXPoint((FXshort)lastX, (FXshort)yOf(sum / cnt * s.scale))); sum = 0; cnt = 0; };
				for (size_t i = (size_t)from; i < n && i <= from + span + 1; i++) {
					const FXint x = left + (FXint)((i - from) / span * (right - left - 1));
					if (x != lastX) { put(); lastX = x; }
					if (std::isnan(s.values[i])) { put(); flush(); continue; }
					sum += s.values[i]; cnt++;
				}
				put();
			} else for (size_t i = 0; i < n; i++) {
				if (i == m->position + 1 && m->wrapped) flush();   // hinter der Zeitlinie stehen die alten Werte
				if (std::isnan(s.values[i])) { flush(); continue; }
				run.push_back(FXPoint((FXshort)(left + (right - left - 1) * (FXint)i / (FXint)(n - 1)), (FXshort)yOf(s.values[i] * s.scale)));
			}
			flush();
			dc.setLineWidth(0);
			dc.setLineStyle(LINE_SOLID);
		};
		for (int i = 0; i < (int)m->series.size(); i++) if (i != marked) draw(m->series[i], false);
		if (marked >= 0) draw(m->series[marked], true);
		if (!logs && !m->series.empty()) {
			const FXint x = left + (right - left - 1) * (FXint)m->position / (FXint)(POINTS - 1);
			dc.setForeground(FXRGB(255,0,0));
			dc.fillRectangle(x, top, 2, bottom - top);
		}
	}
	dc.clearClipRectangle();
	// vertiefter Rand
	dc.setForeground(getApp()->getShadowColor());
	dc.drawLine(left - 1, top - 1, right, top - 1);
	dc.drawLine(left - 1, top - 1, left - 1, bottom);
	dc.setForeground(getApp()->getHiliteColor());
	dc.drawLine(left - 1, bottom, right, bottom);
	dc.drawLine(right, top - 1, right, bottom);
	if (logs && !m->log.times.empty()) {
		const double n = (double)m->log.times.size() - 1;
		const FXString a = time(m->log.times[(size_t)(m->viewFrom * n)]), b = time(m->log.times[(size_t)(m->viewTo * n)]);
		dc.setForeground(FXRGB(0,0,0));
		dc.drawText(left, bottom + 5 + asc, a);
		dc.drawText(right - small->getTextWidth(b), bottom + 5 + asc, b);
	}
}

// ---------------------------------------------------------------------
// Leistungsindikatoren hinzufügen
// ---------------------------------------------------------------------
class CounterDialog : public FXDialogBox {
	std::function<void(const pd::Path&)> add;
	FXListBox* object;
	FXList *counters, *insts;
	FXint allCounters = 0, allInstances = 0;
	FXDataTarget tC, tI;
	FXRadioButton *rAllI, *rSelI;
	FXText* help;
	FXPacker* helpFrame;
	std::vector<std::string> objects;
	enum { ID_OBJECT = FXDialogBox::ID_LAST, ID_COUNTER, ID_INSTANCE, ID_ADD, ID_EXPLAIN, ID_MODE };
	std::string currentObject() const { return objects[object->getCurrentItem()]; }
	void fill() {
		const std::string o = currentObject();
		counters->clearItems();
		for (auto& d : pd::catalog()) if (o == d.object) counters->appendItem(d.name);
		counters->selectItem(0);
		counters->setCurrentItem(0);
		insts->clearItems();
		const auto v = pd::instances(o);
		for (auto& i : v) insts->appendItem(i.c_str());
		if (!v.empty()) { insts->selectItem(0); insts->setCurrentItem(0); }
		for (FXWindow* w : { (FXWindow*)insts, (FXWindow*)rAllI, (FXWindow*)rSelI }) if (v.empty()) w->disable(); else w->enable();
		modes();
		explain();
	}
	void modes() {
		if (allCounters) counters->disable(); else counters->enable();
		if (allInstances || !insts->getNumItems()) insts->disable(); else insts->enable();
	}
	void explain() {
		const FXint i = counters->getCurrentItem();
		const pd::CounterDef* d = i >= 0 ? pd::find(currentObject(), counters->getItemText(i).text()) : NULL;
		help->setText(d ? d->help : "");
	}
public:
	CounterDialog(FXWindow* owner, std::function<void(const pd::Path&)> add_)
		: FXDialogBox(owner, "Leistungsindikatoren hinzufügen", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,0,0, 12,12,12,12, 0,6), add(add_), tC(allCounters, this, ID_MODE), tI(allInstances, this, ID_MODE) {
		FXLabel* l = new FXLabel(this, FXString("Leistungsindikatoren dieses Computers:   \\\\") + pd::computerName().c_str(), NULL, JUSTIFY_LEFT);
		(void)l;
		new FXLabel(this, "&Datenobjekt:", NULL, JUSTIFY_LEFT);
		object = new FXListBox(this, this, ID_OBJECT, LISTBOX_NORMAL | FRAME_SUNKEN | FRAME_THICK | LAYOUT_FIX_WIDTH, 0,0,250,0);
		objects = pd::objects();
		for (auto& o : objects) object->appendItem(o.c_str());
		object->setNumVisible((FXint)objects.size());
		for (size_t i = 0; i < objects.size(); i++) if (objects[i] == "Prozessor") object->setCurrentItem((FXint)i);
		FXHorizontalFrame* h = new FXHorizontalFrame(this, LAYOUT_FILL_X, 0,0,0,0, 0,0,4,4, 12,0);
		FXVerticalFrame* a = new FXVerticalFrame(h, 0, 0,0,0,0, 0,0,0,0, 0,2);
		new FXRadioButton(a, "&Alle Leistungsindikatoren", &tC, FXDataTarget::ID_OPTION + 1);
		new FXRadioButton(a, "&Leistungsindikatoren wählen:", &tC, FXDataTarget::ID_OPTION + 0);
		FXPacker* p = new FXPacker(a, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,270,170, 0,0,0,0);
		counters = new FXList(p, this, ID_COUNTER, LIST_EXTENDEDSELECT | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		a = new FXVerticalFrame(h, 0, 0,0,0,0, 0,0,0,0, 0,2);
		rAllI = new FXRadioButton(a, "Alle &Instanzen", &tI, FXDataTarget::ID_OPTION + 1);
		rSelI = new FXRadioButton(a, "I&nstanzen wählen:", &tI, FXDataTarget::ID_OPTION + 0);
		p = new FXPacker(a, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,200,170, 0,0,0,0);
		insts = new FXList(p, this, ID_INSTANCE, LIST_EXTENDEDSELECT | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		FXHorizontalFrame* b = new FXHorizontalFrame(this, LAYOUT_FILL_X | PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 6,0);
		new FXButton(b, "&Hinzufügen", NULL, this, ID_ADD, BUTTON | BUTTON_DEFAULT | BUTTON_INITIAL, 0,0,0,0, 14,14,3,3);
		new FXButton(b, "&Erklärung", NULL, this, ID_EXPLAIN, BUTTON, 0,0,0,0, 14,14,3,3);
		new FXButton(b, "&Schließen", NULL, this, ID_ACCEPT, BUTTON | LAYOUT_RIGHT, 0,0,0,0, 14,14,3,3);
		helpFrame = new FXPacker(this, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,62, 0,0,0,0);
		help = new FXText(helpFrame, NULL, 0, TEXT_READONLY | TEXT_WORDWRAP | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		helpFrame->hide();
		fill();
	}
	virtual long handle(FXObject* s, FXSelector sel, void* ptr) {
		if (FXSELTYPE(sel) == SEL_COMMAND || (FXSELTYPE(sel) == SEL_CHANGED && FXSELID(sel) == ID_COUNTER)) switch (FXSELID(sel)) {
		case ID_OBJECT: fill(); return 1;
		case ID_MODE: modes(); return 1;
		case ID_COUNTER: explain(); return 1;
		case ID_EXPLAIN: if (helpFrame->shown()) helpFrame->hide(); else helpFrame->show(); resize(getWidth(), getDefaultHeight()); return 1;
		case ID_ADD: {
			std::vector<std::string> cs, is;
			for (FXint i = 0; i < counters->getNumItems(); i++) if (allCounters || counters->isItemSelected(i)) cs.push_back(counters->getItemText(i).text());
			for (FXint i = 0; i < insts->getNumItems(); i++) if (allInstances || insts->isItemSelected(i)) is.push_back(insts->getItemText(i).text());
			if (is.empty()) { if (insts->getNumItems()) return 1; is.push_back(""); }
			for (auto& c : cs) for (auto& i : is) {
				pd::Path p;
				p.computer = pd::computerName();
				p.object = currentObject();
				p.instance = i;
				p.counter = c;
				add(p);
			}
			return 1;
		}
		}
		return FXDialogBox::handle(s, sel, ptr);
	}
};

void browseCounters(FXWindow* owner, std::function<void(const pd::Path&)> add) { CounterDialog(owner, add).execute(PLACEMENT_OWNER); }

// ---------------------------------------------------------------------
// Eigenschaften
// ---------------------------------------------------------------------
class RangeBar : public FXFrame {   // Zeitraum: zwei Griffe
public:
	double from, to;
	FXint drag = 0;
	RangeBar(FXComposite* p, double a, double b) : FXFrame(p, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,24), from(a), to(b) { enable(); }
	FXint pos(double v) const { return 4 + (FXint)(v * (width - 14)); }
	virtual long handle(FXObject* s, FXSelector sel, void* ptr) {
		FXEvent* e = (FXEvent*)ptr;
		switch (FXSELTYPE(sel)) {
		case SEL_PAINT: {
			FXDCWindow dc(this, e);
			dc.setForeground(getApp()->getBackColor());
			dc.fillRectangle(0, 0, width, height);
			dc.setForeground(getApp()->getSelbackColor());
			dc.fillRectangle(pos(from), 4, pos(to) - pos(from) + 6, height - 8);
			for (double v : { from, to }) { dc.setForeground(getApp()->getBaseColor()); dc.fillRectangle(pos(v), 2, 6, height - 4); drawRaisedRectangle(dc, pos(v), 2, 6, height - 4); }
			drawFrame(dc, 0, 0, width, height);
			return 1;
		}
		case SEL_LEFTBUTTONPRESS: grab(); drag = abs(e->win_x - pos(from)) < abs(e->win_x - pos(to)) ? 1 : 2; return 1;
		case SEL_LEFTBUTTONRELEASE: ungrab(); drag = 0; return 1;
		case SEL_MOTION:
			if (drag) {
				const double v = FXCLAMP(0.0, (e->win_x - 7.0) / (width - 14), 1.0);
				if (drag == 1) from = FXMIN(v, to - 0.01); else to = FXMAX(v, from + 0.01);
				update();
				if (target) target->handle(this, FXSEL(SEL_CHANGED, message), NULL);
			}
			return 1;
		}
		return FXFrame::handle(s, sel, ptr);
	}
};

static FXIcon* swatch(FXApp* app, FXColor c, FXint w, FXint width = 0, FXint style = 0) {
	FXIcon* i = new FXIcon(app, NULL, 0, IMAGE_KEEP | IMAGE_OPAQUE, w, 13);
	FXColor* d;
	FXMALLOC(&d, FXColor, w * 13);
	for (FXint y = 0; y < 13; y++) for (FXint x = 0; x < w; x++) {
		const bool line = !width || (y >= 6 - (width - 1) / 2 && y <= 6 + width / 2 && (style == 0 || x % (style == 1 ? 10 : 5) < (style == 1 ? 6 : 2)));
		d[y * w + x] = line ? c : app->getBackColor();
	}
	i->setData(d, IMAGE_OWNED);
	i->create();
	return i;
}

class MonitorProperties : public FXDialogBox {
	std::vector<Series> series;
	bool applying = false;
	FXint view, data, source;
	FXDataTarget tv, td, ts;
	FXCheckButton *legend, *valueBar, *toolbar, *automatic, *gridV, *gridH, *labels;
	FXTextField *interval, *title, *axis, *low, *high, *file;
	FXList* list;
	FXListBox *color, *scale, *width, *style;
	RangeBar* range;
	enum { ID_ADD = FXDialogBox::ID_LAST, ID_REMOVE, ID_PICK, ID_ATTR, ID_BROWSE };
	static FXString label(const Series& s) { return s.path.text().c_str(); }
	void show() {
		const FXint i = list->getCurrentItem();
		for (FXListBox* b : { color, scale, width, style }) if (i < 0) b->disable(); else b->enable();
		if (i < 0) return;
		const Series& s = series[i];
		for (int c = 0; c < COLOR_COUNT; c++) if (COLORS[c] == s.color) color->setCurrentItem(c);
		scale->setCurrentItem(0);
		if (!s.autoScale) for (int e = -8; e <= 6; e++) if (fabs(log10(s.scale) - e) < 0.01) scale->setCurrentItem(e + 9);
		width->setCurrentItem(s.width - 1);
		style->setCurrentItem(s.style);
	}
	FXVerticalFrame* page(FXTabBook* t, const char* name) {
		new FXTabItem(t, name);
		return new FXVerticalFrame(t, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 12,12,12,12, 0,7);
	}
	static FXTextField* field(FXComposite* p, const FXString& v, FXint cols = 8) {
		FXTextField* f = new FXTextField(p, cols, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_CENTER_Y);
		f->setText(v);
		return f;
	}
	static double number(FXTextField* f) { FXString t = f->getText(); t.substitute(',', '.'); return atof(t.text()); }
	static FXString text(double v) { FXString t = FXStringFormat("%.10g", v); return t.substitute('.', ','); }
public:
	MonitorOptions opt;
	MonitorProperties(FXWindow* owner, const MonitorOptions& o, const std::vector<Series>& s, const std::string& logFile, double from, double to, int current, int startPage)
		: FXDialogBox(owner, "Eigenschaften von Systemmonitor", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,0,0, 8,8,8,8, 0,6), series(s), view(o.view), data(o.data), source(logFile.empty() ? 0 : 1), tv(view), td(data), ts(source), opt(o) {
		FXHorizontalFrame* b = new FXHorizontalFrame(this, LAYOUT_SIDE_BOTTOM | LAYOUT_RIGHT | PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,2,0, 6,0);
		new FXButton(b, "OK", NULL, this, ID_ACCEPT, BUTTON | BUTTON_DEFAULT | BUTTON_INITIAL, 0,0,0,0, 14,14,3,3);
		new FXButton(b, "Abbrechen", NULL, this, ID_CANCEL, BUTTON, 0,0,0,0, 14,14,3,3);
		FXTabBook* t = new FXTabBook(this, NULL, 0, LAYOUT_FILL_X | LAYOUT_FILL_Y);

		FXVerticalFrame* p = page(t, "Allgemein");
		FXHorizontalFrame* h = new FXHorizontalFrame(p, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 10,0);
		FXGroupBox* g = new FXGroupBox(h, "Ansicht", GROUPBOX_TITLE_LEFT | FRAME_GROOVE | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,6,8, 0,3);
		const char* views[] = { "&Diagramm", "&Histogramm", "&Bericht" };
		for (int i = 0; i < 3; i++) new FXRadioButton(g, views[i], &tv, FXDataTarget::ID_OPTION + i);
		g = new FXGroupBox(h, "Anzeigeelemente", GROUPBOX_TITLE_LEFT | FRAME_GROOVE | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,6,8, 0,3);
		legend = new FXCheckButton(g, "&Legende"); legend->setCheck(o.legend);
		valueBar = new FXCheckButton(g, "&Wertleiste"); valueBar->setCheck(o.valueBar);
		toolbar = new FXCheckButton(g, "&Symbolleiste"); toolbar->setCheck(o.toolbar);
		g = new FXGroupBox(p, "Bericht- und Histogrammdaten", GROUPBOX_TITLE_LEFT | FRAME_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 10,10,6,8, 0,3);
		FXMatrix* mt = new FXMatrix(g, 3, MATRIX_BY_COLUMNS, 0,0,0,0, 0,0,0,0, 24,3);
		const char* datas[] = { "S&tandard", "A&ktuell", "D&urchschnitt", "Minim&um", "Ma&ximum" };
		for (int i = 0; i < 5; i++) new FXRadioButton(mt, datas[i], &td, FXDataTarget::ID_OPTION + i);
		h = new FXHorizontalFrame(p, 0, 0,0,0,0, 0,0,0,0, 6,0);
		automatic = new FXCheckButton(h, "&Automatisch aktualisieren alle", NULL, 0, CHECKBUTTON_NORMAL | LAYOUT_CENTER_Y);
		automatic->setCheck(o.automatic);
		interval = field(h, text(o.interval), 6);
		new FXLabel(h, "Sekunden", NULL, LAYOUT_CENTER_Y);

		p = page(t, "Quelle");
		g = new FXGroupBox(p, "Datenquelle", GROUPBOX_TITLE_LEFT | FRAME_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 10,10,6,8, 0,4);
		new FXRadioButton(g, "&Aktueller Vorgang", &ts, FXDataTarget::ID_OPTION + 0);
		new FXRadioButton(g, "&Protokolldatei:", &ts, FXDataTarget::ID_OPTION + 1);
		h = new FXHorizontalFrame(g, LAYOUT_FILL_X, 0,0,0,0, 18,0,0,0, 6,0);
		file = field(h, logFile.c_str(), 34);
		new FXButton(h, "&Durchsuchen...", NULL, this, ID_BROWSE, BUTTON, 0,0,0,0, 10,10,2,2);
		new FXLabel(p, "Anzeigebereich der Protokolldatei. Ziehen Sie die beiden Griffe nach links\noder rechts, um einen kürzeren Zeitraum anzuzeigen.", NULL, JUSTIFY_LEFT);
		range = new RangeBar(p, from, to);

		p = page(t, "Daten");
		new FXLabel(p, "&Leistungsindikatoren:", NULL, JUSTIFY_LEFT);
		FXPacker* f = new FXPacker(p, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,130, 0,0,0,0);
		list = new FXList(f, this, ID_PICK, LIST_BROWSESELECT | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		for (auto& x : series) list->appendItem(label(x));
		h = new FXHorizontalFrame(p, PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 6,0);
		new FXButton(h, "&Hinzufügen...", NULL, this, ID_ADD, BUTTON, 0,0,0,0, 10,10,2,2);
		new FXButton(h, "&Entfernen", NULL, this, ID_REMOVE, BUTTON, 0,0,0,0, 10,10,2,2);
		mt = new FXMatrix(p, 4, MATRIX_BY_COLUMNS, 0,0,0,0, 0,0,0,0, 10,5);
		auto box = [&](const char* l) { new FXLabel(mt, l, NULL, LAYOUT_CENTER_Y); FXListBox* x = new FXListBox(mt, this, ID_ATTR, LISTBOX_NORMAL | FRAME_SUNKEN | FRAME_THICK | LAYOUT_FIX_WIDTH, 0,0,120,0); return x; };
		color = box("&Farbe:");
		for (int i = 0; i < COLOR_COUNT; i++) color->appendItem(" ", swatch(getApp(), COLORS[i], 70));
		width = box("B&reite:");
		for (int i = 1; i <= 8; i++) width->appendItem(FXStringVal(i));
		scale = box("Fa&ktor:");
		scale->appendItem("Standard");
		for (int e = -8; e <= 6; e++) scale->appendItem(scaleText(pow(10, e)));
		style = box("St&il:");
		for (const char* x : { "Durchgezogen", "Gestrichelt", "Gepunktet" }) style->appendItem(x);
		for (FXListBox* x : { color, width, scale, style }) x->setNumVisible(FXMIN(x->getNumItems(), 10));
		if (!series.empty()) { list->setCurrentItem(FXCLAMP(0, current, (FXint)series.size() - 1)); list->selectItem(list->getCurrentItem()); }
		show();

		p = page(t, "Grafik");
		mt = new FXMatrix(p, 2, MATRIX_BY_COLUMNS, 0,0,0,0, 0,0,0,0, 10,6);
		new FXLabel(mt, "&Titel:", NULL, LAYOUT_CENTER_Y); title = field(mt, o.title, 40);
		new FXLabel(mt, "&Vertikale Achse:", NULL, LAYOUT_CENTER_Y); axis = field(mt, o.axis, 40);
		g = new FXGroupBox(p, "Anzeigen", GROUPBOX_TITLE_LEFT | FRAME_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 10,10,6,8, 0,3);
		gridV = new FXCheckButton(g, "V&ertikales Raster"); gridV->setCheck(o.gridV);
		gridH = new FXCheckButton(g, "&Horizontales Raster"); gridH->setCheck(o.gridH);
		labels = new FXCheckButton(g, "&Skalabeschriftung der vertikalen Achse"); labels->setCheck(o.labels);
		g = new FXGroupBox(p, "Vertikale Skala", GROUPBOX_TITLE_LEFT | FRAME_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 10,10,6,8);
		h = new FXHorizontalFrame(g, 0, 0,0,0,0, 0,0,0,0, 8,0);
		new FXLabel(h, "Ma&ximum:", NULL, LAYOUT_CENTER_Y); high = field(h, text(o.high));
		new FXLabel(h, "    Mi&nimum:", NULL, LAYOUT_CENTER_Y); low = field(h, text(o.low));
		t->setCurrent(startPage);
	}
	const std::vector<Series>& getSeries() const { return series; }
	std::string logFile() const { return source ? FXString(file->getText()).trim().text() : ""; }
	double from() const { return range->from; }
	double to() const { return range->to; }
	virtual long handle(FXObject* s, FXSelector sel, void* ptr) {
		if (sel == FXSEL(SEL_CHANGED, ID_PICK)) { show(); return 1; }
		if (FXSELTYPE(sel) == SEL_COMMAND) switch (FXSELID(sel)) {
		case ID_PICK: show(); return 1;
		case ID_BROWSE: {
			const FXString n = FXFileDialog::getOpenFilename(this, "Protokolldatei wählen", file->getText().empty() ? FXString("/var/log/PerfLogs/") : file->getText(), "Leistungsprotokolle (*.csv,*.tsv)\nAlle Dateien (*)");
			if (!n.empty()) { file->setText(n); source = 1; range->from = 0; range->to = 1; range->update(); }
			return 1;
		}
		case ID_ADD:
			browseCounters(this, [&](const pd::Path& p) {
				for (auto& x : series) if (x.path.text() == p.text()) return;
				Series n;
				n.path = p;
				n.color = COLORS[series.size() % COLOR_COUNT];
				if (const pd::CounterDef* d = pd::find(p.object, p.counter)) n.scale = d->scale;
				series.push_back(n);
				list->appendItem(label(n));
				list->setCurrentItem(list->getNumItems() - 1);
				list->selectItem(list->getNumItems() - 1);
			});
			show();
			return 1;
		case ID_REMOVE: {
			const FXint i = list->getCurrentItem();
			if (i < 0) return 1;
			series.erase(series.begin() + i);
			list->removeItem(i);
			if (list->getCurrentItem() >= 0) list->selectItem(list->getCurrentItem());
			show();
			return 1;
		}
		case ID_ATTR: {
			const FXint i = list->getCurrentItem();
			if (i < 0) return 1;
			Series& x = series[i];
			x.color = COLORS[color->getCurrentItem()];
			x.width = width->getCurrentItem() + 1;
			x.style = style->getCurrentItem();
			x.autoScale = scale->getCurrentItem() == 0;
			const pd::CounterDef* d = pd::find(x.path.object, x.path.counter);
			x.scale = x.autoScale ? (d ? d->scale : 1) : pow(10, scale->getCurrentItem() - 9);
			return 1;
		}
		case ID_ACCEPT: {
			opt.view = view; opt.data = data;
			opt.legend = legend->getCheck(); opt.valueBar = valueBar->getCheck(); opt.toolbar = toolbar->getCheck();
			opt.automatic = automatic->getCheck(); opt.interval = number(interval);
			opt.title = title->getText(); opt.axis = axis->getText();
			opt.gridV = gridV->getCheck(); opt.gridH = gridH->getCheck(); opt.labels = labels->getCheck();
			opt.low = number(low); opt.high = number(high);
			const char* e = NULL;
			if (opt.interval < 0.5 || opt.interval > 45 * 86400) e = "Das Abtastintervall muss zwischen 1  Sekunde und 45 Tagen liegen.";
			else if (opt.low < 0) e = "Der Minimalwert der Skala muss eine positive ganze Zahl sein.";
			else if (opt.high <= opt.low) e = "Der Maximalwert der Skala muss größer als der Minimalwert der Skala sein.";
			else if (source && logFile().empty()) e = "Es wurde kein Protokolldateiname angegeben.";
			if (e) { ice2kui::error(this, MBOX_OK, "Systemmonitorsteuerung", "%s", e); return 1; }
			break;
		}
		}
		return FXDialogBox::handle(s, sel, ptr);
	}
};

// ---------------------------------------------------------------------
// SysMonitor
// ---------------------------------------------------------------------
FXDEFMAP(SysMonitor) SysMonitorMap[] = {
	FXMAPFUNC(SEL_TIMEOUT, SysMonitor::ID_TIMER, SysMonitor::onTimer),
	FXMAPFUNCS(SEL_COMMAND, SysMonitor::ID_NEW, SysMonitor::ID_SAVEAS, SysMonitor::onCommand),
	FXMAPFUNCS(SEL_UPDATE, SysMonitor::ID_NEW, SysMonitor::ID_SAVEAS, SysMonitor::onUpdate),
	FXMAPFUNC(SEL_CHANGED, SysMonitor::ID_LEGEND, SysMonitor::onLegend),
	FXMAPFUNC(SEL_SELECTED, SysMonitor::ID_LEGEND, SysMonitor::onLegend),
	FXMAPFUNC(SEL_DOUBLECLICKED, SysMonitor::ID_LEGEND, SysMonitor::onLegend),
	FXMAPFUNC(SEL_RIGHTBUTTONPRESS, SysMonitor::ID_LEGEND, SysMonitor::onMenu),
	FXMAPFUNC(SEL_CLIPBOARD_REQUEST, 0, SysMonitor::onClipboardRequest),
};
FXIMPLEMENT(SysMonitor, FXVerticalFrame, SysMonitorMap, ARRAYNUMBER(SysMonitorMap))

FXIcon* SysMonitor::icon(const unsigned char* d) {
	FXIcon*& i = icons[d];
	if (!i) { i = new FXPNGIcon(getApp(), d, 0, IMAGE_NEAREST); i->create(); }
	return i;
}

SysMonitor::SysMonitor(FXComposite* p, FXuint opts) : FXVerticalFrame(p, opts, 0,0,0,0, 6,6,4,6, 0,4), computer(pd::computerName()) {
	bar = new FXHorizontalFrame(this, LAYOUT_CENTER_X, 0,0,0,0, 0,0,0,0, 0,0);
	auto button = [&](const char* tip, const unsigned char* d, FXSelector sel, bool toggle = false) {
		if (toggle) new FXToggleButton(bar, FXString("\t") + tip, FXString("\t") + tip, icon(d), icon(d), this, sel, TOGGLEBUTTON_TOOLBAR | TOGGLEBUTTON_KEEPSTATE | FRAME_RAISED, 0,0,0,0, 3,3,3,3);
		else new FXButton(bar, FXString("\t") + tip, icon(d), this, sel, BUTTON_TOOLBAR | FRAME_RAISED, 0,0,0,0, 3,3,3,3);
	};
	auto gap = [&]() { new FXVerticalSeparator(bar, SEPARATOR_GROOVE | LAYOUT_FILL_Y | LAYOUT_FIX_WIDTH, 0,0,8,0); };
	button("Neuer Leistungsindikatorensatz", resico_sm_new, ID_NEW);
	button("Anzeige löschen", resico_sm_clear, ID_CLEAR);
	gap();
	button("Aktuellen Vorgang anzeigen", resico_sm_current, ID_CURRENT, true);
	button("Protokolldaten anzeigen", resico_sm_log, ID_LOG, true);
	gap();
	button("Diagramm anzeigen", resico_sm_chart, ID_CHART, true);
	button("Histogramm anzeigen", resico_sm_histogram, ID_HISTOGRAM, true);
	button("Bericht anzeigen", resico_sm_report, ID_REPORT, true);
	gap();
	button("Hinzufügen", resico_sm_add, ID_ADD);
	button("Löschen", resico_sm_delete, ID_DELETE);
	button("Markierung", resico_sm_highlight, ID_HIGHLIGHT, true);
	gap();
	button("Eigenschaften kopieren", resico_sm_copy, ID_COPY);
	button("Leistungsindikatorenliste einfügen", resico_sm_paste, ID_PASTE);
	button("Eigenschaften", resico_sm_properties, ID_PROPERTIES);
	gap();
	button("Anzeige fixieren", resico_sm_freeze, ID_FREEZE, true);
	button("Aktualisierungsdaten", resico_sm_update, ID_SAMPLE);
	gap();
	button("Hilfe", resico_sm_help, ID_HELP);

	FXPacker* f = new FXPacker(this, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	scroll = new FXScrollWindow(f, LAYOUT_FILL_X | LAYOUT_FILL_Y);
	canvas = new GraphCanvas(scroll, this);
	values = new FXHorizontalFrame(this, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 4,0);
	const char* names[] = { "Vorherige", "Durchschnitt", "Minimum", "Maximum", "Dauer" };
	for (int i = 0; i < 5; i++) {
		new FXLabel(values, names[i], NULL, LAYOUT_CENTER_Y);
		valueField[i] = new FXTextField(values, 9, NULL, 0, TEXTFIELD_READONLY | FRAME_SUNKEN | JUSTIFY_RIGHT | LAYOUT_CENTER_Y | LAYOUT_FILL_X);
		valueField[i]->setBackColor(getApp()->getBaseColor());
	}
	legendFrame = new FXPacker(this, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,112, 0,0,0,0);
	legend = new mmc::List(legendFrame, this, ID_LEGEND, LAYOUT_FILL_X | LAYOUT_FILL_Y);
	const std::pair<const char*, int> cols[] = { { "Farbe", 50 }, { "Faktor", 70 }, { "Leistungsindikator", 190 }, { "Instanz", 80 }, { "Übergeordnet", 80 }, { "Objekt", 150 }, { "Computer", 90 } };
	for (auto& c : cols) legend->appendHeader(c.first, NULL, c.second);
}

SysMonitor::~SysMonitor() { getApp()->removeTimeout(this, ID_TIMER); }

void SysMonitor::create() {
	FXVerticalFrame::create();
	applyOptions();
	rebuildLegend();
	take();
	schedule();
}

void SysMonitor::schedule() {
	getApp()->removeTimeout(this, ID_TIMER);
	if (opt.automatic && logFile.empty() && !frozen) getApp()->addTimeout(this, ID_TIMER, (FXuint)(opt.interval * 1000));
}

void SysMonitor::applyOptions() {
	if (opt.toolbar) bar->show(); else bar->hide();
	if (opt.valueBar && opt.view != 2) values->show(); else values->hide();
	if (opt.legend && opt.view != 2) legendFrame->show(); else legendFrame->hide();
	recalc();
	scroll->recalc();
	canvas->recalc();
	canvas->update();
	showValues();
}

int SysMonitor::selected() const { const int r = legend->currentRow(); return r < (int)series.size() ? r : -1; }

void SysMonitor::rebuildLegend() {
	const int cur = selected();
	legend->clearItems();
	for (FXIcon* i : legendIcons) delete i;
	legendIcons.clear();
	for (auto& s : series) {
		FXIcon* i = swatch(getApp(), s.color, 34, FXMAX(1, s.width), s.style);
		legendIcons.push_back(i);
		std::string inst = s.path.instance, parent = "---";
		if (inst.empty()) inst = "---";
		legend->appendItem(FXString("\t") + scaleText(s.scale) + "\t" + s.path.counter.c_str() + "\t" + inst.c_str() + "\t" + parent.c_str() + "\t" + s.path.object.c_str() + "\t\\\\" + s.path.computer.c_str(), i, i);
	}
	if (!series.empty()) legend->selectRow(FXCLAMP(0, cur, (int)series.size() - 1));
	showValues();
	canvas->recalc();
	canvas->update();
}

void SysMonitor::showValues() {
	const int i = selected();
	const Series* s = i >= 0 ? &series[i] : NULL;
	const double v[] = { s ? s->last : NAN, s ? s->average() : NAN, s ? s->low : NAN, s ? s->high : NAN };
	for (int k = 0; k < 4; k++) valueField[k]->setText(s ? numberText(v[k]) : FXString(""));
	double span = POINTS * opt.interval;
	if (!logFile.empty() && !log.times.empty()) span = (log.times.back() - log.times.front()) * (viewTo - viewFrom);
	const long t = lround(span);
	valueField[4]->setText(t >= 86400 ? FXStringFormat("%ld:%02ld:%02ld:%02ld", t / 86400, t / 3600 % 24, t / 60 % 60, t % 60) : t >= 3600 ? FXStringFormat("%ld:%02ld:%02ld", t / 3600, t / 60 % 60, t % 60) : FXStringFormat("%ld:%02ld", t / 60, t % 60));
}

double SysMonitor::shown(const Series& s) const {
	switch (opt.data) {
	case 1: return s.last;
	case 2: return s.average();
	case 3: return s.low;
	case 4: return s.high;
	default: return logFile.empty() ? s.last : s.average();   // "Standard"
	}
}

// Eine Abtastung. Der erste Messwert eines Zählers braucht zwei davon.
void SysMonitor::take() {
	if (!logFile.empty() || series.empty()) return;
	std::set<std::string> objects;
	for (auto& s : series) objects.insert(s.path.object);
	pd::Snapshot now = pd::sample(objects);
	if (haveBefore) {
		position = position + 1;
		if (position >= POINTS) { position = 0; wrapped = true; }
	}
	for (auto& s : series) {
		if (s.values.size() != POINTS) s.values.assign(POINTS, NAN);
		double v;
		s.add(pd::compute(before, now, s.path.key(), v) ? v : NAN);
		s.values[position] = s.last;
	}
	before = now;
	haveBefore = true;
	showValues();
	canvas->update();
}

long SysMonitor::onTimer(FXObject*, FXSelector, void*) { take(); schedule(); return 1; }

bool SysMonitor::newSeries(const pd::Path& p, bool complain) {
	for (auto& s : series) if (s.path.text() == p.text()) {
		if (complain) ice2kui::information(getShell(), MBOX_OK, "Systemmonitorsteuerung", "Mindestens einer der ausgewählten Leistungsindikatoren ist bereits vorhanden\nund wird nicht hinzugefügt.");
		return false;
	}
	Series s;
	s.path = p;
	s.color = COLORS[colorNext++ % COLOR_COUNT];
	if (const pd::CounterDef* d = pd::find(p.object, p.counter)) s.scale = d->scale;
	s.clear(POINTS);
	// Ausgangswert gleich nehmen, damit schon die nächste Abtastung zählt.
	if (logFile.empty() && haveBefore) for (auto& e : pd::sample({ p.object })) before.insert(e);
	series.push_back(s);
	return true;
}

bool SysMonitor::openLog(const std::string& file) {
	std::ifstream in(file);
	std::stringstream t;
	t << in.rdbuf();
	pd::LogData d;
	std::string err = "Die Datei wurde nicht gefunden oder ist nicht lesbar.";
	if (!in || !pd::parseLog(t.str(), d, err)) {
		ice2kui::error(getShell(), MBOX_OK, "Systemmonitorsteuerung", "Die Datenquelle %s ist ungültig oder wurde nicht gefunden.\n\n%s", file.c_str(), err.c_str());
		return false;
	}
	log = d;
	logFile = file;
	viewFrom = 0;
	viewTo = 1;
	// Nichts davon in der Datei: dann alles zeigen, was sie enthält.
	bool any = false;
	for (auto& s : series) for (auto& p : log.paths) { pd::Path x; if (pd::Path::parse(p, x) && x.key() == s.path.key()) any = true; }
	if (!any) {
		series.clear();
		colorNext = 0;
		for (auto& p : log.paths) { pd::Path x; if (pd::Path::parse(p, x) && series.size() < 32) newSeries(x, false); }
	}
	loadLogValues();
	return true;
}

void SysMonitor::loadLogValues() {
	for (auto& s : series) {
		int col = -1;
		for (size_t i = 0; i < log.paths.size(); i++) { pd::Path x; if (pd::Path::parse(log.paths[i], x) && x.key() == s.path.key()) col = (int)i; }
		s.clear(0);
		const size_t n = log.rows.size();
		for (size_t r = 0; r < n; r++) {
			const double v = col >= 0 ? log.rows[r][col] : NAN;
			s.values.push_back(v);
			const double at = n > 1 ? (double)r / (n - 1) : 0;
			if (at >= viewFrom - 1e-9 && at <= viewTo + 1e-9 && !std::isnan(v)) s.add(v);
		}
	}
	rebuildLegend();
}

long SysMonitor::onLegend(FXObject*, FXSelector sel, void*) {
	showValues();
	if (highlight) canvas->update();
	if (FXSELTYPE(sel) == SEL_DOUBLECLICKED) return onCommand(this, FXSEL(SEL_COMMAND, ID_PROPERTIES), (void*)(FXuval)2);
	return 1;
}

void SysMonitor::fillMenu(FXMenuPane* m) {
	new FXMenuCommand(m, "Leistungsindikatoren &hinzufügen...", NULL, this, ID_ADD);
	new FXMenuCommand(m, "Speichern &unter...", NULL, this, ID_SAVEAS);
	new FXMenuSeparator(m);
	new FXMenuCommand(m, "&Eigenschaften...", NULL, this, ID_PROPERTIES);
}

long SysMonitor::onMenu(FXObject*, FXSelector, void* ptr) {
	FXEvent* e = (FXEvent*)ptr;
	std::unique_ptr<FXMenuPane> m(mmc::newMenuPane(this));
	fillMenu(m.get());
	m->create();
	m->popup(NULL, e->root_x, e->root_y);
	m->grabKeyboard();
	getApp()->runModalWhileShown(m.get());
	return 1;
}

long SysMonitor::onUpdate(FXObject* o, FXSelector sel, void*) {
	bool on = true, check = false;
	switch (FXSELID(sel)) {
	case ID_CLEAR: case ID_FREEZE: on = logFile.empty() && !series.empty(); check = frozen; break;
	case ID_SAMPLE: on = logFile.empty() && !series.empty() && (frozen || !opt.automatic); break;
	case ID_NEW: case ID_COPY: case ID_SAVEAS: on = !series.empty(); break;
	case ID_DELETE: on = selected() >= 0; break;
	case ID_HIGHLIGHT: on = !series.empty(); check = highlight; break;
	case ID_CURRENT: check = logFile.empty(); break;
	case ID_LOG: check = !logFile.empty(); break;
	case ID_CHART: check = opt.view == 0; break;
	case ID_HISTOGRAM: check = opt.view == 1; break;
	case ID_REPORT: check = opt.view == 2; break;
	}
	o->handle(this, FXSEL(SEL_COMMAND, on ? ID_ENABLE : ID_DISABLE), NULL);
	if (dynamic_cast<FXToggleButton*>(o)) o->handle(this, FXSEL(SEL_COMMAND, check ? ID_CHECK : ID_UNCHECK), NULL);
	return 1;
}

static const char* MAGIC = "ice2k-perfmon";

long SysMonitor::onCommand(FXObject*, FXSelector sel, void* ptr) {
	auto reset = [&]() { for (auto& s : series) s.clear(POINTS); position = 0; wrapped = haveBefore = false; before.clear(); };
	switch (FXSELID(sel)) {
	case ID_NEW:
		series.clear();
		colorNext = 0;
		reset();
		rebuildLegend();
		break;
	case ID_CLEAR:
		if (ice2kui::question(getShell(), MBOX_YES_NO, "Systemmonitorsteuerung", "Die Grafikdaten werden gelöscht.\nMöchten Sie den Vorgang fortsetzen?") != MBOX_CLICKED_YES) break;
		reset();
		take();
		break;
	case ID_CURRENT:
		if (logFile.empty()) break;
		logFile.clear();
		for (auto& s : series) s.path.computer = computer;
		reset();
		rebuildLegend();
		take();
		schedule();
		break;
	case ID_LOG: {
		const FXString n = FXFileDialog::getOpenFilename(getShell(), "Protokolldatei wählen", logFile.empty() ? FXString("/var/log/PerfLogs/") : FXString(logFile.c_str()), "Leistungsprotokolle (*.csv,*.tsv)\nAlle Dateien (*)");
		if (!n.empty()) openLog(n.text());
		schedule();
		break;
	}
	case ID_CHART: case ID_HISTOGRAM: case ID_REPORT:
		opt.view = FXSELID(sel) - ID_CHART;
		applyOptions();
		break;
	case ID_ADD:
		browseCounters(getShell(), [&](const pd::Path& p) {
			if (!newSeries(p)) return;
			rebuildLegend();
			legend->selectRow((int)series.size() - 1);
			if (logFile.empty()) take(); else loadLogValues();
			showValues();
		});
		break;
	case ID_DELETE: {
		const int i = selected();
		if (i < 0) break;
		series.erase(series.begin() + i);
		rebuildLegend();
		break;
	}
	case ID_HIGHLIGHT:
		highlight = !highlight;
		canvas->update();
		break;
	case ID_COPY: {
		clipped = FXString(MAGIC) + "\n";
		for (auto& s : series) clipped += FXStringFormat("%u %.12g %d %d %d ", s.color, s.scale, s.autoScale, s.width, s.style) + s.path.key().c_str() + "\n";
		FXDragType t[1] = { FXWindow::stringType };
		acquireClipboard(t, 1);
		break;
	}
	case ID_PASTE: {
		FXuchar* d = NULL;
		FXuint n = 0;
		if (!getDNDData(FROM_CLIPBOARD, FXWindow::stringType, d, n)) break;
		std::istringstream in(std::string((char*)d, n));
		FXFREE(&d);
		std::string l;
		if (!std::getline(in, l) || l.compare(0, strlen(MAGIC), MAGIC) != 0) break;
		while (std::getline(in, l)) {
			unsigned c; double sc; int a, w, st, used = 0;
			pd::Path p;
			if (sscanf(l.c_str(), "%u %lg %d %d %d %n", &c, &sc, &a, &w, &st, &used) < 5 || !pd::Path::parse(l.substr(used), p)) continue;
			p.computer = computer;
			if (!newSeries(p, false)) continue;
			Series& s = series.back();
			s.color = c; s.scale = sc; s.autoScale = a; s.width = FXCLAMP(1, w, 8); s.style = FXCLAMP(0, st, 2);
		}
		if (!logFile.empty()) loadLogValues();
		rebuildLegend();
		break;
	}
	case ID_PROPERTIES: {
		MonitorProperties dlg(getShell(), opt, series, logFile, viewFrom, viewTo, selected(), (FXint)(FXival)ptr == 2 ? 2 : 0);
		if (!dlg.execute(PLACEMENT_OWNER)) break;
		opt = dlg.opt;
		// Neu hinzugekommene ohne, vorhandene mit ihren bisherigen Werten
		series = dlg.getSeries();
		for (auto& s : series) if (s.values.empty()) s.clear(POINTS);
		colorNext = FXMAX(colorNext, (FXint)series.size());
		if (dlg.logFile() != logFile) {
			if (dlg.logFile().empty()) return onCommand(this, FXSEL(SEL_COMMAND, ID_CURRENT), NULL);
			if (openLog(dlg.logFile())) { viewFrom = dlg.from(); viewTo = dlg.to(); loadLogValues(); }
		} else if (!logFile.empty()) { viewFrom = dlg.from(); viewTo = dlg.to(); loadLogValues(); }
		rebuildLegend();
		applyOptions();
		schedule();
		break;
	}
	case ID_FREEZE:
		frozen = !frozen;
		schedule();
		break;
	case ID_SAMPLE: take(); break;
	case ID_HELP:
		ice2kui::information(getShell(), MBOX_OK, "Systemmonitorsteuerung",
			"Die Werte stammen aus /proc und /sys dieses Computers.\n\n"
			"\"Faktor\" ist die Zahl, mit der ein Wert für das Diagramm malgenommen wird,\n"
			"damit große und kleine Werte auf eine gemeinsame Skala passen.\n"
			"Wertleiste und Bericht zeigen immer den echten Wert.");
		break;
	case ID_SAVEAS: {
		FXFileDialog dlg(getShell(), "Speichern unter");
		dlg.setPatternList("Bericht (*.tsv)\nBericht (*.csv)");
		dlg.setFilename("Systemmonitor.tsv");
		if (!dlg.execute(PLACEMENT_OWNER) || dlg.getFilename().empty()) break;
		FXString f = dlg.getFilename();
		const bool csv = dlg.getCurrentPattern() == 1 || comparecase(FXPath::extension(f), "csv") == 0;
		if (csv && comparecase(FXPath::extension(f), "tsv") == 0) f = FXPath::stripExtension(f) + ".csv";
		if (FXStat::exists(f) && ice2kui::question(getShell(), MBOX_YES_NO, "Systemmonitorsteuerung", "Die Datei %s ist bereits vorhanden.\nErsetzen?", f.text()) != MBOX_CLICKED_YES) break;
		// Als Protokolldatei, damit sie sich wieder öffnen lässt.
		std::vector<std::string> paths;
		for (auto& s : series) paths.push_back(s.path.text());
		std::ofstream out(f.text(), std::ios::binary);
		out << pd::logHeader(paths, csv ? ',' : '\t');
		const size_t n = series[0].values.size();
		for (size_t k = 0; k < n; k++) {
			const size_t i = logFile.empty() && wrapped ? (position + 1 + k) % n : k;
			std::vector<double> v;
			bool any = false;
			for (auto& s : series) { v.push_back(i < s.values.size() ? s.values[i] : NAN); any |= !std::isnan(v.back()); }
			const double age = ((double)position - (double)i + (i > position ? (double)n : 0)) * opt.interval;
			if (any) out << pd::logRow(logFile.empty() ? pd::wallClock() - age : log.times[i], v, csv ? ',' : '\t');
		}
		out.close();
		if (!out) ice2kui::error(getShell(), MBOX_OK, "Systemmonitorsteuerung", "Beim Schreiben in die Datei %s ist ein Fehler aufgetreten.", f.text());
		break;
	}
	}
	return 1;
}

long SysMonitor::onClipboardRequest(FXObject* s, FXSelector sel, void* ptr) {
	if (((FXEvent*)ptr)->target == FXWindow::stringType) { setDNDData(FROM_CLIPBOARD, FXWindow::stringType, clipped); return 1; }
	return FXVerticalFrame::onClipboardRequest(s, sel, ptr);
}

// Der Satz vom letzten Mal; beim ersten Start wie das Original: 2000 ist
// leer, ab 2003 stehen die drei Standardindikatoren da.
void SysMonitor::restoreSettings(FXRegistry& r, bool defaults) {
	const FXint n = r.readIntEntry("Systemmonitor", "Anzahl", -1);
	for (FXint i = 0; i < n; i++) {
		const std::string l = r.readStringEntry("Systemmonitor", FXStringFormat("Indikator%d", i).text(), "");
		unsigned c; double sc; int a, w, st, used = 0;
		pd::Path p;
		if (sscanf(l.c_str(), "%u %lg %d %d %d %n", &c, &sc, &a, &w, &st, &used) < 5 || !pd::Path::parse(l.substr(used), p)) continue;
		p.computer = computer;
		newSeries(p, false);
		Series& s = series.back();
		s.color = c; s.scale = sc; s.autoScale = a; s.width = FXCLAMP(1, w, 8); s.style = FXCLAMP(0, st, 2);
	}
	if (n < 0 && defaults) for (const char* t : { "\\Speicher\\Seiten/s", "\\Physikalischer Datenträger(_Total)\\Durchschnittl. Warteschlangenlänge des Datenträgers", "\\Prozessor(_Total)\\Prozessorzeit (%)" }) {
		pd::Path p;
		pd::Path::parse(t, p);
		p.computer = computer;
		newSeries(p, false);
	}
	opt.view = FXCLAMP(0, r.readIntEntry("Systemmonitor", "Ansicht", 0), 2);
	opt.interval = FXMAX(0.5, r.readRealEntry("Systemmonitor", "Intervall", 1));
	opt.gridV = r.readIntEntry("Systemmonitor", "RasterV", 0);
	opt.gridH = r.readIntEntry("Systemmonitor", "RasterH", 0);
	opt.high = r.readRealEntry("Systemmonitor", "Maximum", 100);
	opt.low = FXMIN(r.readRealEntry("Systemmonitor", "Minimum", 0), opt.high - 1);
}

void SysMonitor::saveSettings(FXRegistry& r) const {
	r.deleteSection("Systemmonitor");
	r.writeIntEntry("Systemmonitor", "Anzahl", (FXint)series.size());
	for (size_t i = 0; i < series.size(); i++) {
		const Series& s = series[i];
		r.writeStringEntry("Systemmonitor", FXStringFormat("Indikator%d", (int)i).text(), (FXStringFormat("%u %.12g %d %d %d ", s.color, s.scale, s.autoScale, s.width, s.style) + s.path.key().c_str()).text());
	}
	r.writeIntEntry("Systemmonitor", "Ansicht", opt.view);
	r.writeRealEntry("Systemmonitor", "Intervall", opt.interval);
	r.writeIntEntry("Systemmonitor", "RasterV", opt.gridV);
	r.writeIntEntry("Systemmonitor", "RasterH", opt.gridH);
	r.writeRealEntry("Systemmonitor", "Maximum", opt.high);
	r.writeRealEntry("Systemmonitor", "Minimum", opt.low);
}
