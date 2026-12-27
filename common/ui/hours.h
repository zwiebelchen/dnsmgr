// hours.h -- Wochenraster zum Auswählen von Stunden, wie "Anmeldezeiten".
// Ziehen markiert ein Rechteck; ein Klick auf Tag oder Stunde die ganze Zeile
// bzw. Spalte. Blau = zugelassen.
#pragma once

#include <fx.h>
#include <algorithm>

namespace ice2kui {

class HourGrid : public FXFrame {
	bool on[7][24];                       // Zeile 0 = Montag
	int r0 = -1, c0 = -1, r1 = -1, c1 = -1;
	static const int W = 15, H = 20, X = 80, Y = 20;
	void cell(FXint x, FXint y, int& r, int& c) const {
		r = y < Y ? -1 : std::min((y - Y) / H, 6);
		c = x < X ? -1 : std::min((x - X) / W, 23);
	}
	void range(int& a, int& b, int& c, int& d) const {
		a = std::min(r0, r1); b = std::max(r0, r1); c = std::min(c0, c1); d = std::max(c0, c1);
		if (r0 < 0) { a = 0; b = 6; }     // Klick auf die Stunde
		if (c0 < 0) { c = 0; d = 23; }    // Klick auf den Tag
		a = std::max(a, 0); c = std::max(c, 0);
	}
public:
	HourGrid(FXComposite* p) : FXFrame(p, LAYOUT_LEFT, 0,0,0,0, 0,0,0,0) { for (auto& r : on) for (bool& c : r) c = false; enable(); }
	bool get(int day, int hour) const { return on[day][hour]; }
	void set(int day, int hour, bool v) { on[day][hour] = v; update(); }
	virtual FXint getDefaultWidth() { return X + 24 * W + 10; }
	virtual FXint getDefaultHeight() { return Y + 7 * H + 2; }
	virtual long handle(FXObject* s, FXSelector sel, void* p) {
		const FXEvent* e = (const FXEvent*)p;
		switch (FXSELTYPE(sel)) {
		case SEL_PAINT: {
			FXDCWindow dc(this, (FXEvent*)p);
			dc.setForeground(getApp()->getBaseColor());
			dc.fillRectangle(0, 0, width, height);
			dc.setFont(getApp()->getNormalFont());
			dc.setForeground(getApp()->getForeColor());
			static const char* const DAY[] = { "Montag", "Dienstag", "Mittwoch", "Donnerstag", "Freitag", "Samstag", "Sonntag" };
			for (int i = 0; i < 7; i++) dc.drawText(0, Y + i * H + 14, DAY[i], (FXuint)strlen(DAY[i]));
			for (int h = 0; h <= 24; h += 3) {
				const FXString t = FXStringVal(h);
				dc.drawText(X + h * W - getApp()->getNormalFont()->getTextWidth(t) / 2, 13, t.text(), t.length());
			}
			int a = 1, b = 0, c = 1, d = 0;
			if (r1 != -1 || c1 != -1) range(a, b, c, d);
			for (int i = 0; i < 7; i++) for (int h = 0; h < 24; h++) {
				const bool drag = i >= a && i <= b && h >= c && h <= d;
				dc.setForeground(drag ? FXRGB(128, 160, 224) : on[i][h] ? FXRGB(0, 0, 192) : FXRGB(255, 255, 255));
				dc.fillRectangle(X + h * W, Y + i * H, W, H);
				dc.setForeground(FXRGB(128, 128, 128));
				dc.drawRectangle(X + h * W, Y + i * H, W, H);
			}
			return 1;
		}
		case SEL_LEFTBUTTONPRESS: grab(); cell(e->win_x, e->win_y, r0, c0); r1 = r0; c1 = c0; if (r0 >= 0 || c0 >= 0) update(); return 1;
		case SEL_MOTION: if (grabbed()) { cell(e->win_x, e->win_y, r1, c1); update(); } return 1;
		case SEL_LEFTBUTTONRELEASE: if (grabbed()) {
			ungrab();
			if (r0 < 0 && c0 < 0) { r1 = c1 = -1; update(); return 1; }
			int a, b, c, d;
			range(a, b, c, d);
			// War alles markiert, wird abgewählt, sonst ausgewählt
			bool all = true;
			for (int i = a; i <= b; i++) for (int h = c; h <= d; h++) all = all && on[i][h];
			for (int i = a; i <= b; i++) for (int h = c; h <= d; h++) on[i][h] = !all;
			r0 = c0 = r1 = c1 = -1;
			update();
		} return 1;
		}
		return FXFrame::handle(s, sel, p);
	}
};

} // namespace ice2kui
