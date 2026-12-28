// exgeneral.h -- Register "Exchange Allgemein" der Benutzereigenschaften:
// Speichergrenzwerte und Übermittlungsoptionen (Weiterleitung, Senden im
// Auftrag). Wird nur von dsadmin.cpp eingebunden, vor UserPropertiesDialog.
#pragma once
#include "../common/ui/dlg.h"
#include "../common/exchange/mailboxopts.h"

namespace exgen {

using ice2kui::Dlg;
using ice2kui::trimmed;

struct LimitRow {
	FXCheckButton* on = nullptr;
	FXSpinner* kb = nullptr;
	void build(Dlg& d, FXComposite* p, const char* text, long value, long preset) {
		on = new FXCheckButton(p, text, d.on([this] { sync(true); }), 0, CHECKBUTTON_NORMAL | LAYOUT_CENTER_Y);
		kb = new FXSpinner(p, 10, NULL, 0, FRAME_SUNKEN | FRAME_THICK | SPIN_NORMAL);
		kb->setRange(1, 2000000000);
		kb->setIncrement(1024);
		kb->setValue((FXint)(value > 0 ? std::min(value, 2000000000L) : preset));
		on->setCheck(value > 0);
		sync(true);
	}
	void sync(bool all) { ice2kui::setOn(kb, all && on->getCheck()); }
	long value() const { return on->getCheck() ? kb->getValue() : 0; }
};

static bool editLimits(FXWindow* owner, mbxopt::Options& o) {
	Dlg d(owner, "Speichergrenzwerte");
	FXCheckButton* def = nullptr;
	LimitRow w, s, r;
	d.okCancel([&] {
		mbxopt::Limits l;
		l.warn = w.value(); l.send = s.value(); l.receive = r.value();
		if (!def->getCheck() && !d.fail(mbxopt::problem(l))) return false;
		o.ownLimits = !def->getCheck();
		o.limits = o.ownLimits ? l : mbxopt::Limits();
		return true;
	});
	def = new FXCheckButton(&d, "Standardwerte des &Postfachspeichers verwenden");
	FXVerticalFrame* g = ice2kui::group(&d, "Speichergrenzwerte");
	ice2kui::text(g, "Wenn das Postfach folgende Größe (KB) überschreitet:");
	FXMatrix* m = new FXMatrix(g, 2, MATRIX_BY_COLUMNS, 0,0,0,0, 0,0,0,0, 12,6);
	w.build(d, m, "&Warnmeldung ausgeben ab:", o.limits.warn, 900 * 1024);
	s.build(d, m, "&Senden verbieten ab:", o.limits.send, 1000 * 1024);
	r.build(d, m, "Senden und &Empfangen verbieten ab:", o.limits.receive, 1100 * 1024);
	auto sync = [&] { const bool on = !def->getCheck(); for (auto* x : { &w, &s, &r }) { if (on) x->on->enable(); else x->on->disable(); x->sync(on); } };
	def->setCheck(!o.ownLimits);
	def->setTarget(d.on(sync));
	sync();
	return d.execute(PLACEMENT_OWNER);
}

static bool editDelivery(FXWindow* owner, const FXString& realm, const std::string& self, mbxopt::Options& o) {
	Dlg d(owner, "Übermittlungsoptionen");
	mbxopt::Options n = o;
	std::vector<GroupEntry> users = listAllUsersAsEntries(), choice;
	for (auto& u : users) if (lowerCopy(u.sam.text()) != lowerCopy(self)) choice.push_back(u);
	mmc::List* l = nullptr;
	FXRadioButton *none = nullptr, *to = nullptr;
	FXTextField* addr = nullptr;
	FXCheckButton* copy = nullptr;
	auto fill = [&] {
		l->clearItems();
		FXIcon* ic = sharedPngIcon(resico_user);
		for (auto& s : n.delegates) {
			std::string name = s + " (nicht gefunden)";
			for (auto& u : users) if (lowerCopy(u.sam.text()) == lowerCopy(s)) name = std::string(u.cn.text()) + " (" + s + ")";
			l->appendItem(name.c_str(), ic, ic);
		}
	};
	d.okCancel([&] {
		const std::string a = trimmed(addr->getText());
		if (to->getCheck() && !exch::validSmtp(a)) return d.fail("Geben Sie die E-Mail-Adresse ein, an die weitergeleitet werden soll.");
		n.forward = to->getCheck() ? a : "";
		n.keepCopy = to->getCheck() && copy->getCheck();
		o = n;
		return true;
	});
	new FXFrame(&d, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,400,1);
	FXVerticalFrame* g = ice2kui::group(&d, "Senden im Auftrag von");
	ice2kui::text(g, "Diese Benutzer dürfen unter der Adresse des Postfachs senden:");
	l = ice2kui::listBox(g, 90, { { "Name", 340 } });
	FXHorizontalFrame* r = ice2kui::row(g);
	d.button(r, "&Hinzufügen...", [&] {
		GroupPickerDialog p(&d, realm, choice, "Empfänger auswählen", resico_user);
		if (!p.execute(PLACEMENT_OWNER)) return;
		for (int i : p.getResult()) {
			const std::string s = choice[i].sam.text();
			bool have = false;
			for (auto& x : n.delegates) have |= lowerCopy(x) == lowerCopy(s);
			if (!have) n.delegates.push_back(s);
		}
		fill();
	});
	d.button(r, "&Entfernen", [&] { const int i = l->currentRow(); if (i >= 0 && i < (int)n.delegates.size()) { n.delegates.erase(n.delegates.begin() + i); fill(); } });
	g = ice2kui::group(&d, "Weiterleitungsadresse");
	none = new FXRadioButton(g, "&Keine");
	r = ice2kui::row(g);
	to = new FXRadioButton(r, "&Weiterleiten an:", NULL, 0, RADIOBUTTON_NORMAL | LAYOUT_CENTER_Y);
	addr = ice2kui::field(r, n.forward);
	copy = new FXCheckButton(g, "Nachrichten an &beide übermitteln, Weiterleitungsadresse und Postfach");
	copy->setCheck(n.keepCopy);
	auto sync = [&] { ice2kui::setOn(addr, to->getCheck()); ice2kui::setOn(copy, to->getCheck()); };
	none->setCheck(n.forward.empty()); to->setCheck(!n.forward.empty());
	d.radios({ none, to }, sync);
	sync();
	fill();
	return d.execute(PLACEMENT_OWNER);
}

} // namespace exgen
