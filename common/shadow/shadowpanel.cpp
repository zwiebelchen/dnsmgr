// shadowpanel.cpp -- siehe shadowpanel.h
#include "shadowpanel.h"
#include <algorithm>
#include <sstream>

using namespace ice2kui;

namespace shadow {

static const char* const TITLE = "Schattenkopien";

static int root(const Args& args, const std::string& input, std::string& out, std::string& err) {
	Args a = { "i2ksudo" };
	a.insert(a.end(), args.begin(), args.end());
	return remote::run(a, out, &err, false, &input);
}

} // namespace shadow
#include "movedlg.h"
namespace shadow {

static std::string when(time_t t, bool seconds = false) {
	char b[40];
	struct tm x;
	localtime_r(&t, &x);
	strftime(b, sizeof b, seconds ? "%d.%m.%Y %H:%M:%S" : "%d.%m.%Y %H:%M", &x);
	return b;
}

// ---------------------------------------------------------------------
// Zeitplan und Einstellungen
// ---------------------------------------------------------------------
class ScheduleDialog : public Dlg {
	FXCheckButton* day[7];
	FXSpinner *hour, *minute;
public:
	Schedule result;
	ScheduleDialog(FXWindow* owner, const Schedule& s) : Dlg(owner, "Zeitplan"), result(s) {
		okCancel([this] {
			result.days = 0;
			for (int i = 0; i < 7; i++) if (day[i]->getCheck()) result.days |= 1 << i;
			result.hour = hour->getValue(); result.minute = minute->getValue();
			return result.days ? true : fail("Wählen Sie mindestens einen Wochentag aus.");
		});
		FXHorizontalFrame* r = row(this);
		label(r, "&Startzeit:");
		hour = new FXSpinner(r, 3, NULL, 0, FIELD | SPIN_CYCLIC); hour->setRange(0, 23); hour->setValue(s.hour);
		label(r, ":");
		minute = new FXSpinner(r, 3, NULL, 0, FIELD | SPIN_CYCLIC); minute->setRange(0, 59); minute->setValue(s.minute);
		label(r, "Uhr");
		FXVerticalFrame* g = group(this, "Wochentage");
		static const char* const NAME[] = { "&Montag", "&Dienstag", "Mitt&woch", "D&onnerstag", "&Freitag", "S&amstag", "So&nntag" };
		FXMatrix* m = new FXMatrix(g, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 24,4);
		for (int i = 0; i < 7; i++) { day[i] = new FXCheckButton(m, NAME[i]); day[i]->setCheck(s.days >> i & 1); }
	}
};

class SettingsDialog : public Dlg {
	FXSpinner *max, *minfree;
	mmc::List* list;
	void fill(int select = 0) {
		list->clearItems();
		for (auto& s : v.schedule) list->appendItem(fx(s.text()));
		if (select >= 0 && select < (int)v.schedule.size()) list->selectRow(select);
	}
	void edit() {
		const int i = list->currentRow();
		if (i < 0) return;
		ScheduleDialog d(this, v.schedule[i]);
		if (d.execute(PLACEMENT_OWNER)) { v.schedule[i] = d.result; fill(i); }
	}
public:
	Volume v;
	SettingsDialog(FXWindow* owner, const Volume& vol) : Dlg(owner, "Einstellungen"), v(vol) {
		okCancel([this] {
			v.maxCopies = max->getValue(); v.minFree = minfree->getValue();
			return v.schedule.empty() ? fail("Der Zeitplan enthält keinen Eintrag.\n\nFügen Sie eine Uhrzeit hinzu oder deaktivieren Sie die Schattenkopien.") : true;
		});
		label(row(this), fx("Volume:  " + v.mount));
		FXVerticalFrame* g = group(this, "Speicherbereich");
		text(g, fx("Auf diesem Volume:  " + v.dir));
		FXHorizontalFrame* r = row(g);
		label(r, "&Höchstzahl der Schattenkopien:", 250);
		max = new FXSpinner(r, 4, NULL, 0, FIELD); max->setRange(1, 512); max->setValue(v.maxCopies);
		r = row(g);
		label(r, "Ä&lteste löschen, wenn weniger frei ist als:", 250);
		minfree = new FXSpinner(r, 4, NULL, 0, FIELD); minfree->setRange(0, 90); minfree->setValue(v.minFree);
		label(r, "%");
		text(g, "Die neueste Schattenkopie bleibt in jedem Fall erhalten.");
		g = group(this, "Zeitplan", LAYOUT_FILL_X | LAYOUT_FILL_Y);
		text(g, "Zu diesen Zeiten wird eine Schattenkopie erstellt:");
		list = listBox(g, 100, { { "Tage und Uhrzeit", 295 } });
		list->setTarget(on([this] { edit(); }, SEL_DOUBLECLICKED));
		r = row(g, LAYOUT_RIGHT | PACK_UNIFORM_WIDTH);
		button(r, "&Neu...", [this] {
			ScheduleDialog d(this, Schedule());
			if (d.execute(PLACEMENT_OWNER)) { v.schedule.push_back(d.result); fill((int)v.schedule.size() - 1); }
		});
		button(r, "&Bearbeiten...", [this] { edit(); });
		button(r, "L&öschen", [this] { const int i = list->currentRow(); if (i >= 0) { v.schedule.erase(v.schedule.begin() + i); fill(); } });
		fill();
	}
};

// Zusätzlich zu den Schattenkopien: jede gespeicherte Änderung aufheben
class VersionsDialog : public Dlg {
	FXCheckButton *on1, *days, *copies, *gb, *maxmb;
	FXSpinner *nDays, *nCopies, *nGb, *nMax;
	FXListBox* mode;
	FXTextField* skip;
	void update() {
		const bool on = on1->getCheck();
		for (auto p : { std::make_pair(days, nDays), std::make_pair(copies, nCopies), std::make_pair(gb, nGb), std::make_pair(maxmb, nMax) }) {
			if (on) p.first->enable(); else p.first->disable();
			if (on && p.first->getCheck()) p.second->enable(); else p.second->disable();
		}
		const int n = (days->getCheck() != 0) + (copies->getCheck() != 0) + (gb->getCheck() != 0);
		if (on && n > 1) mode->enable(); else mode->disable();
		if (on) skip->enable(); else skip->disable();
	}
	void limit(FXComposite* g, const char* t, const char* unit, FXCheckButton*& c, FXSpinner*& s, int value, int fallback, int top) {
		FXHorizontalFrame* r = row(g);
		FXHorizontalFrame* l = new FXHorizontalFrame(r, LAYOUT_FIX_WIDTH | LAYOUT_CENTER_Y, 0,0,235,0, 0,0,0,0);
		c = new FXCheckButton(l, t, this->on([this] { update(); }));
		c->setCheck(value > 0);
		s = new FXSpinner(r, 5, NULL, 0, FIELD); s->setRange(1, top); s->setValue(value > 0 ? value : fallback);
		label(r, unit);
	}
public:
	Versions v;
	VersionsDialog(FXWindow* owner, const std::string& mount, const Versions& now) : Dlg(owner, "Dateiversionen"), v(now) {
		okCancel([this] {
			v.on = on1->getCheck();
			v.days = days->getCheck() ? nDays->getValue() : 0;
			v.copies = copies->getCheck() ? nCopies->getValue() : 0;
			v.gb = gb->getCheck() ? nGb->getValue() : 0;
			v.maxMb = maxmb->getCheck() ? nMax->getValue() : 0;
			v.all = mode->getCurrentItem() == 1;
			v.skip = trimmed(skip->getText());
			if (v.on && !v.days && !v.copies && !v.gb)
				return warning(this, MBOX_YES_NO, "Dateiversionen", "Ohne Grenze bleiben alle Versionen liegen, bis auf dem Volume zu wenig Platz frei ist.\n\nMöchten Sie das so übernehmen?") == MBOX_CLICKED_YES;
			return true;
		});
		text(this, "Zusätzlich zu den Schattenkopien nach Zeitplan hebt der Server jeden gespeicherten Stand\n"
		           "einer freigegebenen Datei auf. Benutzer finden ihn in Windows unter \"Vorgängerversionen\".");
		on1 = new FXCheckButton(this, fx("&Jede gespeicherte Änderung auf " + mount + " archivieren"), this->on([this] { update(); }));
		on1->setCheck(v.on);
		FXVerticalFrame* g = group(this, "Wie lange aufheben?");
		limit(g, "Höchstens so &viele Tage:", "Tage", days, nDays, v.days, 14, 3650);
		limit(g, "Höchstens so viele &Kopien je Datei:", "Kopien", copies, nCopies, v.copies, 64, 10000);
		limit(g, "Höchstens so viel &Platz für alle Versionen:", "GB", gb, nGb, v.gb, 10, 100000);
		FXHorizontalFrame* r = row(g);
		label(r, "&Gelöscht wird eine Version:");
		mode = new FXListBox(r, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_FILL_X);
		mode->appendItem("ODER: sobald eine der Grenzen überschritten ist");
		mode->appendItem("UND: erst, wenn alle Grenzen überschritten sind");
		mode->setNumVisible(2);
		mode->setCurrentItem(v.all ? 1 : 0);
		text(g, "Zuerst gehen immer die ältesten. Wird der Platz auf dem Volume knapp (Einstellungen der\n"
		        "Schattenkopien), löscht der Server auch vor Erreichen der Grenzen.");
		g = group(this, "Ausnahmen");
		limit(g, "&Nur Dateien bis zu dieser Größe:", "MB", maxmb, nMax, v.maxMb, 500, 1000000);
		r = row(g);
		label(r, "&Diese Dateien nicht:");
		skip = field(r, v.skip, 44);
		text(this, v.on ? fx("Zurzeit: " + std::to_string(v.count) + " Versionen aus " + std::to_string(v.files) + (v.files == 1 ? " Datei" : " Dateien") + ", zusammen " + sizeText(std::to_string(v.bytes)) + " (volle Dateigrößen)." + (v.active ? "" : "\nDer Dienst läuft nicht! Grund: Ereignisanzeige, Dienst ice2k-dateiversionen."))
		                : FXString("Zurzeit ausgeschaltet."));
		update();
	}
};

// FSRVP uses a separate, opt-in Snapper backend for individual shares.
class VssDialog : public Dlg {
	mmc::List* list;
	FXTextField* name;
	FXButton *prepare,*activate,*deactivate;
	std::vector<VssShare> shares;
	VssShare* selected() {
		int i=list->currentRow(); return i>=0 && i<(int)shares.size()?&shares[i]:nullptr;
	}
	void update() {
		auto* s=selected();
		setOn(prepare,s && s->available && !s->backend.empty() && s->config.empty());
		setOn(activate,s && s->available && !s->backend.empty() && !s->config.empty());
		setOn(deactivate,s && s->managed && s->active);
	}
	void reload() {
		std::string e;
		list->clearItems(); shares.clear();
		getApp()->beginWaitCursor();
		bool ok=loadVss(root,shares,e);
		getApp()->endWaitCursor();
		if (!ok) { fail(e); update(); return; }
		for (auto& s:shares) list->appendItem(fx(s.name+"\t"+s.path+"\t"+s.config+"\t"+s.status));
		if (!shares.empty()) list->selectRow(0);
		update();
	}
	void change(bool enable) {
		auto* s=selected(); if (!s) return;
		const VssShare copy=*s;
		if (question(this,MBOX_YES_NO,"Remote-VSS (FSRVP)",
			enable?"FSRVP für %s aktivieren? Samba-Registry-Shares werden ggf. eingeschaltet.\nSnapper-Berechtigungen separat auf Backupkonten begrenzen.":"FSRVP für %s deaktivieren? Snapper-Konfiguration und Snapshots bleiben erhalten.",
			copy.name.c_str())!=MBOX_CLICKED_YES) return;
		std::string e;
		getApp()->beginWaitCursor(); bool ok=setVss(root,copy,enable,e); getApp()->endWaitCursor();
		if (!ok) fail(e);
		reload();
	}
public:
	VssDialog(FXWindow* owner):Dlg(owner,"Remote-VSS (FSRVP)") {
		button(buttons(),"Schließen",[this]{finish(true);},BUTTON_DEFAULT|BUTTON_INITIAL);
		text(this,"Windows-Backupsoftware kann Snapshots per FSRVP anfordern.\n"
		          "Eigenes Btrfs-Untervolume oder eingehängtes LVM-Thin-Volume je Freigabe erforderlich.\n"
		          "Normale Schattenkopien und Snapper bleiben getrennt.");
		list=listBox(this,205,{{"Freigabe",115},{"Pfad",210},{"Snapper",135},{"Status",200}});
		list->setTarget(on([this]{update();},SEL_SELECTED));
		FXHorizontalFrame* r=row(this);
		label(r,"Neue Snapper-Konfiguration:");
		name=field(r,"ice2k-vss");
		prepare=button(r,"Anlegen",[this]{
			auto* s=selected(); if (!s) return;
			VssShare copy=*s;
			if (question(this,MBOX_YES_NO,"Snapper","Snapper-Konfiguration für %s anlegen? Keine automatische Berechtigungsvergabe.",copy.path.c_str())!=MBOX_CLICKED_YES) return;
			std::string e; getApp()->beginWaitCursor();
			bool ok=prepareVss(root,copy,trimmed(name->getText()),e);
			getApp()->endWaitCursor(); if (!ok) fail(e); reload();
		});
		r=row(this);
		activate=button(r,"FSRVP aktivieren",[this]{change(true);});
		deactivate=button(r,"FSRVP deaktivieren",[this]{change(false);});
		button(r,"Aktualisieren",[this]{reload();});
		text(this,"Keine automatische Rechtevergabe, kein VSS für lokale Windows-Datenträger.\n"
		          "Backupkonto und gegebenenfalls Computerkonto in Snapper berechtigen; Handbuch beachten.");
		setWidth(720); setHeight(390);
		update();
	}
	void create() override { Dlg::create(); reload(); }
};

// ---------------------------------------------------------------------
// Register
// ---------------------------------------------------------------------
Panel::Panel(FXComposite* p, const std::string& mount, FXuint opts) : FXVerticalFrame(p, opts, 0,0,0,0, 0,0,0,0, 0,6), wanted(mount) {
	auto act = [this](std::function<void()> f, FXuint type = SEL_COMMAND) { acts.emplace_back(new Act(f, type)); return acts.back().get(); };
	auto btn = [&](FXComposite* r, const char* t, std::function<void()> f) { return new FXButton(r, t, NULL, act(f), 0, BUTTON, 0,0,0,0, 10,10,3,3); };
	text(this, "Schattenkopien halten den Inhalt freigegebener Ordner zu bestimmten Zeitpunkten fest.\n"
	           "Benutzer holen gelöschte oder geänderte Dateien selbst unter \"Vorgängerversionen\" zurück.");
	text(this, "Wählen Sie ein &Volume aus:");
	volumes = listBox(this, 130, { { "Volume", 150 }, { "Nächste Ausführung", 125 }, { "Freigaben", 70 }, { "Kopien", 60 } });
	volumes->setTarget(act([this] { showCopies(); }, SEL_SELECTED));   // bei SEL_CHANGED ist die neue Zeile noch nicht markiert
	FXHorizontalFrame* r = row(this, LAYOUT_RIGHT | PACK_UNIFORM_WIDTH);
	onBtn = btn(r, "&Aktivieren", [this] { turnOn(); });
	offBtn = btn(r, "&Deaktivieren", [this] { turnOff(); });
	setBtn = btn(r, "&Einstellungen...", [this] { settings(); });
	r = row(this);
	moveBtn = btn(r, "Daten &umziehen...", [this] { moveData(); });
	dropBtn = btn(r, "Alte Daten lös&chen...", [this] { dropOld(); });
	verBtn = btn(r, "Datei&versionen...", [this] { versions(); });
	browseBtn = btn(r, "Versionen ver&walten...", [this] { if (Volume* v = current()) { versionsBrowser(this, v->mount); reload(); } });
	note = text(this, " \n ");
	FXVerticalFrame* g = group(this, "Schattenkopien des ausgewählten Volumes", LAYOUT_FILL_X | LAYOUT_FILL_Y);
	r = row(g, LAYOUT_FILL_X | LAYOUT_FILL_Y);
	copies = listBox(r, 0, { { "Erstellt", 220 } });
	FXVerticalFrame* c = new FXVerticalFrame(r, PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 0,6);
	newBtn = btn(c, "&Jetzt erstellen", [this] { create1(); });
	delBtn = btn(c, "Jetzt &löschen", [this] { delete1(); });
	r = row(this);
	btn(r, "&Remote-VSS (FSRVP)...", [this] { remoteVss(); });
	label(r, "nur für Windows-Sicherungsprogramme im Netz");
	for (FXButton* b : { onBtn, offBtn, setBtn, newBtn, delBtn, moveBtn, dropBtn, verBtn, browseBtn }) b->disable();
}

Volume* Panel::current() {
	const int i = volumes->currentRow();
	return i >= 0 && i < (int)vols.size() ? &vols[i] : NULL;
}

void Panel::reload() {
	loaded = true;
	if (Volume* v = current()) wanted = v->mount;
	std::string e;
	getApp()->beginWaitCursor();
	std::vector<Volume> neu;
	const bool ok = shadow::load(root, neu, e);
	getApp()->endWaitCursor();
	if (!ok) { note->setText("Die Volumes konnten nicht gelesen werden."); error(this, MBOX_OK, TITLE, "%s", e.c_str()); return; }
	vols = neu;
	old.clear();
	std::string out, err;
	moveRun({ "old" }, out, err);
	for (auto& t : table(out)) if (t.size() == 2) old[t[0]] = t[1];
	fill();
}

void Panel::fill() {
	volumes->clearItems();
	int sel = vols.empty() ? -1 : 0;
	const time_t now = time(NULL);
	for (int i = (int)vols.size() - 1; i >= 0; i--) if (vols[i].possible()) sel = i;     // das erste brauchbare
	for (size_t i = 0; i < vols.size(); i++) {
		const Volume& v = vols[i];
		if (v.mount == wanted) sel = (int)i;
		const time_t n = v.enabled ? nextRun(v.schedule, now) : 0;
		volumes->appendItem(fx(v.mount + "\t" + (v.enabled ? when(n) : v.possible() ? "Deaktiviert" : "Nicht möglich") + "\t" + std::to_string(v.shares.size()) + "\t" + std::to_string(v.copies.size())));
	}
	if (sel >= 0) volumes->selectRow(sel);
	showCopies();
}

void Panel::showCopies() {
	const Volume* v = current();
	copies->clearItems();
	auto en = [](FXButton* b, bool on) { if (on) b->enable(); else b->disable(); };
	if (v) for (auto& c : v->copies) copies->appendItem(fx(when(copyTime(c), true)));
	en(onBtn, v && v->possible() && !v->enabled);
	en(offBtn, v && v->enabled);
	en(setBtn, v && v->possible());
	en(newBtn, v && v->enabled);
	en(verBtn, v && v->enabled && v->kind == "btrfs");
	en(browseBtn, v && v->kind == "btrfs" && !v->copies.empty());
	en(moveBtn, v && !v->possible() && (v->why == "fs" || v->why == "thick") && !v->shares.empty());
	en(dropBtn, v && old.count(v->mount));
	if (v && !v->copies.empty()) copies->selectRow(0);
	en(delBtn, v && v->possible() && !v->copies.empty());
	std::string t = " ";
	if (v && !v->possible()) t = v->reason();
	else if (v && !v->enabled && old.count(v->mount)) t = "Die Daten sind umgezogen. Die alten liegen noch unter " + v->mount + ".alt (" + sizeText(old[v->mount]) + ").";
	else if (v && v->enabled && v->shares.empty()) t = "Auf diesem Volume ist noch kein Ordner freigegeben.";
	else if (v && !v->shares.empty()) { t = "Freigaben: " + joined(v->shares, ", "); if (t.size() > 80) t = t.substr(0, t.rfind(',', 80)) + ", ..."; }
	if (t.find('\n') == std::string::npos) t += "\n ";
	note->setText(fx(t));
}

bool Panel::action(const char* title, std::function<bool(std::string&)> f) {
	std::string e;
	getApp()->beginWaitCursor();
	const bool ok = f(e);
	getApp()->endWaitCursor();
	if (!ok) error(this, MBOX_OK, title, "%s", e.c_str());
	reload();
	return ok;
}

void Panel::moveData() {
	Volume* c = current();
	if (!c) return;
	const Volume v = *c;
	std::string conf, err;
	if (root({ "cat", "/etc/samba/smb.conf" }, "", conf, err) != 0) { error(this, MBOX_OK, "Daten umziehen", "%s", err.c_str()); return; }
	std::vector<std::string> folders;
	std::map<std::string, int> uses;
	for (auto& s : sharesOf(conf)) {
		const std::string f = topFolder(s.path);
		if (std::find(v.shares.begin(), v.shares.end(), s.name) == v.shares.end() || f.empty()) continue;
		if (!uses[f]++) folders.push_back(f);
	}
	// Vorschlag: der Ordner mit den meisten Freigaben
	std::stable_sort(folders.begin(), folders.end(), [&](const std::string& a, const std::string& b) { return uses[a] > uses[b]; });
	if (folders.empty()) { error(this, MBOX_OK, "Daten umziehen", "Auf diesem Volume liegt kein freigegebener Datenordner."); return; }
	MoveDialog d(this, folders);
	if (!d.execute(PLACEMENT_OWNER)) return;
	if (!d.start(err)) { error(this, MBOX_OK, "Daten umziehen", "%s", err.c_str()); return; }
	MoveProgress p(this);
	p.execute(PLACEMENT_OWNER);
	if (p.done) wanted = d.source;
	volumes->killSelection(); volumes->clearItems(); vols.clear();
	reload();
	if (!p.ok || !current() || current()->mount != d.source || !current()->possible()) return;
	if (question(this, MBOX_YES_NO, TITLE, "Der Umzug ist fertig. Möchten Sie die Schattenkopien für %s gleich aktivieren?", d.source.c_str()) == MBOX_CLICKED_YES) turnOn();
}

void Panel::dropOld() {
	Volume* c = current();
	if (!c) return;
	const std::string m = c->mount;
	if (warning(this, MBOX_YES_NO, "Alte Daten löschen",
		"Die Daten von vor dem Umzug werden endgültig gelöscht:\n\n    %s.alt  (%s)\n\n"
		"Prüfen Sie vorher, ob in %s alles da ist und die Benutzer arbeiten können.\n\nMöchten Sie sie löschen?", m.c_str(), sizeText(old[m]).c_str(), m.c_str()) != MBOX_CLICKED_YES) return;
	action("Alte Daten löschen", [&](std::string& e) { std::string out; return moveRun({ "drop", m }, out, e) == 0; });
}

void Panel::turnOn() {
	Volume* c = current();
	if (!c) return;
	const Volume v = *c;
	std::string plan;
	for (auto& s : v.schedule) plan += (plan.empty() ? "" : ", ") + s.text();
	if (question(this, MBOX_YES_NO, "Schattenkopien aktivieren",
		"Möchten Sie Schattenkopien für das Volume %s aktivieren?\n\n"
		"Die erste entsteht sofort, weitere %s Uhr.\n"
		"Die Freigaben auf dem Volume bekommen dafür in der smb.conf das Modul shadow_copy2.\n\n"
		"Schattenkopien ersetzen keine Sicherung: Sie liegen auf demselben Volume.", v.mount.c_str(), plan.c_str()) != MBOX_CLICKED_YES) return;
	action("Schattenkopien aktivieren", [&](std::string& e) { return shadow::enable(root, v, e) && shadow::create(root, v, e); });
}

void Panel::turnOff() {
	Volume* c = current();
	if (!c) return;
	const Volume v = *c;
	if (warning(this, MBOX_YES_NO, "Schattenkopien deaktivieren",
		"Beim Deaktivieren werden alle %d Schattenkopien des Volumes %s gelöscht.\nDie aktuellen Dateien bleiben unverändert.\n\nMöchten Sie den Vorgang fortsetzen?",
		(int)v.copies.size(), v.mount.c_str()) != MBOX_CLICKED_YES) return;
	action("Schattenkopien deaktivieren", [&](std::string& e) { return shadow::disable(root, v, e); });
}

void Panel::settings() {
	Volume* c = current();
	if (!c) return;
	SettingsDialog d(this, *c);
	if (!d.execute(PLACEMENT_OWNER)) return;
	// Noch nicht aktiviert: bis dahin nur merken
	if (!d.v.enabled) { *c = d.v; return; }
	if (d.v.maxCopies < (int)d.v.copies.size() && warning(this, MBOX_YES_NO, TITLE,
		"Es gibt bereits %d Schattenkopien. Die ältesten %d werden gelöscht.\n\nMöchten Sie den Vorgang fortsetzen?",
		(int)d.v.copies.size(), (int)d.v.copies.size() - d.v.maxCopies) != MBOX_CLICKED_YES) return;
	action("Einstellungen", [&](std::string& e) { return shadow::enable(root, d.v, e); });
}

void Panel::versions() {
	Volume* c = current();
	if (!c) return;
	const Volume v = *c;
	Versions now;
	std::string e;
	getApp()->beginWaitCursor();
	const bool ok = loadVersions(root, v, now, e);
	getApp()->endWaitCursor();
	if (!ok) { error(this, MBOX_OK, "Dateiversionen", "%s", e.c_str()); return; }
	VersionsDialog d(this, v.mount, now);
	if (!d.execute(PLACEMENT_OWNER) || (!d.v.on && !now.on)) return;
	if (!d.v.on && warning(this, MBOX_YES_NO, "Dateiversionen", "Alle %lld Dateiversionen auf %s werden gelöscht.\nDie Schattenkopien und die aktuellen Dateien bleiben.\n\nMöchten Sie den Vorgang fortsetzen?", now.count, v.mount.c_str()) != MBOX_CLICKED_YES) return;
	if (!action("Dateiversionen", [&](std::string& err) { return setVersions(root, v, d.v, err); })) return;
	if (d.v.on && !now.on) information(this, MBOX_OK, "Dateiversionen", "Ab jetzt wird jede gespeicherte Änderung auf %s archiviert.\n\nDer Stand von vor der ersten Änderung steckt in der letzten Schattenkopie.", v.mount.c_str());
}

void Panel::remoteVss() {
	std::string out, e;
	if (root({ "sh", "-c", "command -v snapper" }, "", out, e) != 0) {
		if (question(this, MBOX_YES_NO, "Remote-VSS (FSRVP)",
			"Damit fordern Windows-Sicherungsprogramme über das Netz eigene Schnappschüsse an.\n"
			"Für Schattenkopien und Vorgängerversionen brauchen Sie es nicht.\n\n"
			"Es fehlt das Paket \"snapper\". Möchten Sie es jetzt installieren?") != MBOX_CLICKED_YES) return;
		if (!action("Remote-VSS (FSRVP)", [&](std::string& err) { return root({ "env", "DEBIAN_FRONTEND=noninteractive", "apt-get", "install", "-y", "snapper" }, "", out, err) == 0; })) return;
	}
	VssDialog(this).execute(PLACEMENT_OWNER);
	reload();
}

void Panel::create1() {
	Volume* c = current();
	if (!c) return;
	const Volume v = *c;
	action("Schattenkopie erstellen", [&](std::string& e) { return shadow::create(root, v, e); });
}

void Panel::delete1() {
	Volume* c = current();
	const int i = copies->currentRow();
	if (!c || i < 0 || i >= (int)c->copies.size()) return;
	const Volume v = *c;
	if (question(this, MBOX_YES_NO, "Schattenkopie löschen", "Möchten Sie die Schattenkopie vom %s wirklich löschen?", when(copyTime(v.copies[i]), true).c_str()) != MBOX_CLICKED_YES) return;
	action("Schattenkopie löschen", [&](std::string& e) { return shadow::remove(root, v, v.copies[i], e); });
}

} // namespace shadow
#include "versionsdlg.h"
namespace shadow {

// ---------------------------------------------------------------------
class ConfigureDialog : public Dlg {
	Panel* panel;
public:
	ConfigureDialog(FXWindow* owner) : Dlg(owner, TITLE) {
		button(buttons(), "Schließen", [this] { finish(true); }, BUTTON_DEFAULT | BUTTON_INITIAL);
		panel = new Panel(this);
		setWidth(545); setHeight(535);
	}
	virtual void create() { Dlg::create(); panel->loadOnce(); }
};

void configureDialog(FXWindow* owner) { ConfigureDialog(owner).execute(PLACEMENT_OWNER); }

bool sharesChanged(std::string& e) {
	// Ohne eingeschaltetes Volume bleibt die smb.conf unberührt
	std::string out, err;
	if (root({ "sh", "-c", "ls /etc/ice2k/shadowcopy/*.conf" }, "", out, err) != 0) return true;
	return syncShares(root, e);
}

} // namespace shadow
