// movedlg.h -- Dialog "Daten umziehen": Datenordner auf eine leere Festplatte
// mit btrfs bringen, damit Schattenkopien möglich werden (siehe movescript.h).
// Nur für shadowpanel.cpp.
#pragma once

#include "movescript.h"
#include "../disk/btrfsopts.h"

namespace shadow {

static std::string moveScript() {
	// Nur für Prüfungen ohne echte Festplatte
	return (getenv("ICE2K_UMZUG_LOOP") ? std::string("#!/bin/bash\nexport ICE2K_UMZUG_LOOP=1\n") : std::string()) + MOVE_SCRIPT;
}
static int moveRun(const Args& args, std::string& out, std::string& err) {
	Args a = { "bash", "-c", moveScript(), "ice2k-umzug" };
	a.insert(a.end(), args.begin(), args.end());
	return root(a, "", out, err);
}
static std::vector<std::vector<std::string>> table(const std::string& s) {
	std::vector<std::vector<std::string>> o;
	std::istringstream in(s);
	for (std::string l; std::getline(in, l);) {
		std::vector<std::string> f(1);
		for (char c : l) { if (c == '\t') f.emplace_back(); else f.back() += c; }
		if (!l.empty()) o.push_back(f);
	}
	return o;
}
static std::string sizeText(const std::string& bytes) {
	char b[40];
	const double g = atof(bytes.c_str()) / 1073741824.0;
	if (g < 1) snprintf(b, sizeof b, "%.0f MB", g * 1024); else snprintf(b, sizeof b, "%.1f GB", g);
	for (char& c : b) if (c == '.') c = ',';
	return b;
}
// /srv/daten/vertrieb -> /srv/daten: Der ganze Datenordner zieht um, nicht eine Freigabe
static std::string topFolder(const std::string& p) {
	const size_t a = p.find('/', 1);
	return a == std::string::npos ? "" : p.substr(0, p.find('/', a + 1));
}

class MoveProgress : public Dlg {
	FXProgressBar* bar;
	FXLabel *info, *head, *foot;
	FXButton* close;
	void poll() {
		std::string out, err;
		remote::run({ "cat", "/run/ice2k-umzug" }, out, &err);
		const auto t = table(out);
		if (!t.empty() && t[0].size() == 3) {
			bar->setProgress(atoi(t[0][1].c_str()));
			std::string m = t[0][2];
			for (size_t i = 1; i < t.size(); i++) m += "\n" + t[i][0];
			info->setText(fx(m));
			if (t[0][0] != "laeuft") { ok = t[0][0] == "fertig"; done = true; message = m; head->setText(ok ? "Der Umzug ist fertig. Samba läuft wieder." : "Der Umzug ist fehlgeschlagen."); foot->hide(); foot->recalc(); close->enable(); close->setFocus(); return; }
		}
		getApp()->addTimeout(on([this] { poll(); }, SEL_TIMEOUT), 0, 1000);
	}
public:
	bool ok = false, done = false;
	std::string message;
	MoveProgress(FXWindow* owner) : Dlg(owner, "Daten umziehen") {
		close = button(buttons(), "Schließen", [this] { finish(true); }, BUTTON_DEFAULT | BUTTON_INITIAL);
		head = text(this, "Der Umzug läuft. Währenddessen sind die Freigaben nicht erreichbar.");
		bar = new FXProgressBar(this, NULL, 0, PROGRESSBAR_NORMAL | PROGRESSBAR_PERCENTAGE | FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
		info = text(this, "Der Umzug wird vorbereitet.\n \n ");
		foot = text(this, "Sie können dieses Fenster schließen, der Umzug läuft auf dem Server weiter.");
		setWidth(470); setHeight(200);
	}
	virtual void create() { Dlg::create(); poll(); }
	virtual ~MoveProgress() {}
};

class MoveDialog : public Dlg {
	FXListBox *folder, *comp;
	mmc::List* list;
	std::vector<std::vector<std::string>> disks;
	void read() {
		std::string out, err;
		getApp()->beginWaitCursor();
		moveRun({ "disks" }, out, err);
		getApp()->endWaitCursor();
		disks = table(out);
		list->clearItems();
		int first = -1;
		for (size_t i = 0; i < disks.size(); i++) {
			auto& d = disks[i];
			d.resize(4);
			if (d[3].empty() && first < 0) first = (int)i;
			list->appendItem(fx(d[0] + "\t" + sizeText(d[1]) + "\t" + (d[3].empty() ? "leer, kann verwendet werden" : d[3]) + "\t" + d[2]));
		}
		if (first >= 0) list->selectRow(first);
	}
public:
	std::string source, disk, option;
	MoveDialog(FXWindow* owner, const std::vector<std::string>& folders) : Dlg(owner, "Daten umziehen") {
		okCancel([this, folders] {
			const int i = list->currentRow();
			if (i < 0) return fail("Es ist keine leere Festplatte da.\n\nBauen Sie eine ein oder fügen Sie dem virtuellen Computer eine hinzu.\nKlicken Sie danach auf \"Neu einlesen\".");
			if (!disks[i][3].empty()) return fail("Die Festplatte " + disks[i][0] + " kann nicht verwendet werden: " + disks[i][3] + ".\n\n"
				"Brauchen Sie die Daten darauf nicht mehr, löschen Sie ihre Partitionen in der\nDatenträgerverwaltung und klicken Sie danach auf \"Neu einlesen\".");
			source = folders[folder->getCurrentItem()]; disk = disks[i][0];
			option = btrfsopts::CHOICES[comp->getCurrentItem()].option;
			std::string out, err;
			getApp()->beginWaitCursor();
			const int rc = moveRun({ "check", source, disk }, out, err);
			getApp()->endWaitCursor();
			if (rc != 0) return fail(err);
			return warning(this, MBOX_YES_NO, "Daten umziehen",
				"Der Ordner %s zieht auf die Festplatte %s (%s) um.\n\n"
				"Die Festplatte wird dabei mit btrfs formatiert. Komprimierung: %s.\n"
				"Samba hält während des Umzugs an. Alle Benutzer müssen abgemeldet sein.\n"
				"Die alten Daten bleiben als %s.alt liegen, bis Sie sie löschen.\n\nMöchten Sie den Umzug starten?",
				source.c_str(), disk.c_str(), sizeText(disks[i][1]).c_str(), option.empty() ? "keine" : option.c_str(), source.c_str()) == MBOX_CLICKED_YES;
		});
		text(this, "Schattenkopien brauchen das Dateisystem btrfs. Ihre Daten liegen auf einem anderen.\n"
		           "Hier ziehen sie auf eine leere Festplatte um. Pfade, Freigaben und Rechte bleiben gleich.");
		FXHorizontalFrame* r = row(this);
		label(r, "&Ordner:", 60);
		folder = new FXListBox(r, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_FILL_X);
		for (auto& f : folders) folder->appendItem(fx(f));
		folder->setNumVisible((FXint)folders.size());
		text(this, "Auf diese &Festplatte:");
		list = listBox(this, 110, { { "Gerät", 80 }, { "Größe", 70 }, { "Zustand", 190 }, { "Modell", 130 } });
		button(row(this, LAYOUT_RIGHT), "Neu &einlesen", [this] { read(); });
		text(this, "Nur eine leere Festplatte ist möglich, also ohne Partitionen und ohne Dateisystem.");
		FXHorizontalFrame* k = row(this);
		label(k, "&Komprimierung:");
		comp = new FXListBox(k, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_FILL_X);
		for (auto& c : btrfsopts::CHOICES) comp->appendItem(c.text);
		comp->setNumVisible(btrfsopts::COUNT);
		text(this, "btrfs komprimiert beim Schreiben, ohne dass Benutzer etwas merken. Büro- und Textdateien\n"
		           "belegen oft nur die Hälfte. Später ändern: Datenträgerverwaltung, Rechtsklick auf die\n"
		           "Partition, \"Komprimierung...\"");
	}
	virtual void create() { Dlg::create(); read(); }
	bool start(std::string& e) {
		std::string out;
		return root({ "sh", "-c",
			"X=/usr/local/lib/ice2k/ice2k-umzug; mkdir -p /usr/local/lib/ice2k && cat > $X.neu && chmod 755 $X.neu && mv $X.neu $X || exit 1; rm -f /run/ice2k-umzug; "
			"if [ -d /run/systemd/system ]; then systemctl reset-failed ice2k-umzug 2>/dev/null; exec systemd-run -q --collect --unit=ice2k-umzug $X move \"$1\" \"$2\" \"$3\"; fi; "
			"setsid $X move \"$1\" \"$2\" \"$3\" </dev/null >/dev/null 2>&1 &", "sh", source, disk, option }, moveScript(), out, e) == 0;
	}
};

} // namespace shadow
