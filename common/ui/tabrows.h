// tabrows.h -- Registerkarten in mehreren Reihen, wie unter Windows: Passen sie
// nicht nebeneinander, bricht die Reihe um. Die Reihe der gewählten Karte steht unten.
#pragma once
#include <fx.h>
#include <algorithm>
#include <vector>

class TabRows : public FXTabBook {
	enum { OVER = 2 };                       // so weit steht die gewählte Karte über
	struct Pair { FXWindow *tab, *page; };
	std::vector<Pair> pairs() const {
		std::vector<Pair> v;
		for (FXWindow* t = getFirst(); t && t->getNext(); t = t->getNext()->getNext()) if (t->shown()) v.push_back({ t, t->getNext() });
		return v;
	}
	std::vector<std::vector<Pair> > rows(FXint w) const {
		std::vector<std::vector<Pair> > r(1);
		FXint x = 2 * OVER;
		for (auto& p : pairs()) {
			const FXint tw = p.tab->getDefaultWidth();
			if (!r.back().empty() && x + tw > w) { r.push_back({}); x = 2 * OVER; }
			r.back().push_back(p);
			x += tw;
		}
		return r;
	}
public:
	TabRows(FXComposite* p, FXuint opts = LAYOUT_FILL_X | LAYOUT_FILL_Y) : FXTabBook(p, NULL, 0, TABBOOK_NORMAL | opts, 0,0,0,0, 0,0,0,0) {}
	FXint getDefaultWidth() override {
		FXint w = 0;
		for (auto& p : pairs()) w = std::max(w, p.page->getDefaultWidth());
		return w;
	}
	FXint getDefaultHeight() override {
		FXint h = 0, t = 0;
		for (auto& p : pairs()) { h = std::max(h, p.page->getDefaultHeight()); t = std::max(t, p.tab->getDefaultHeight()); }
		return h + OVER + t * (FXint)rows(width > 1 ? width : getDefaultWidth()).size();
	}
	void layout() override {
		auto r = rows(width);
		FXWindow *active = childAtIndex(2 * getCurrent());
		FXint th = 0;
		for (size_t i = 0; i < r.size(); i++)
			for (auto& p : r[i]) {
				th = std::max(th, p.tab->getDefaultHeight());
				if (p.tab == active) { std::swap(r[i], r.back()); }
			}
		FXint y = OVER;
		for (auto& line : r) {
			FXint sum = 0, x = OVER, spare = 0;
			for (auto& p : line) sum += p.tab->getDefaultWidth();
			if (r.size() > 1) spare = std::max(0, width - 2 * OVER - sum);   // mehrere Reihen füllen die Breite
			for (size_t i = 0; i < line.size(); i++) {
				const FXint add = spare / (FXint)(line.size() - i), tw = line[i].tab->getDefaultWidth() + add;
				spare -= add;
				if (line[i].tab == active) line[i].tab->position(x - OVER, y - OVER, tw + 2 * OVER, th + 2 * OVER);
				else line[i].tab->position(x, y, tw, th + (&line == &r.back() ? 0 : OVER));
				x += tw;
			}
			y += th;
		}
		FXWindow *front = NULL;
		for (auto& p : pairs()) {
			p.page->position(0, y, width, std::max(1, height - y));
			if (p.tab == active) front = p.page; else p.page->hide();
		}
		if (front) { front->show(); front->raise(); active->raise(); }
		flags &= ~FLAG_DIRTY;
	}
};
