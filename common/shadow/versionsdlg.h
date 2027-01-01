// versionsdlg.h -- "Dateiversionen verwalten": archivierte Stände einzelner
// Dateien finden, ansehen, zurückholen, kopieren und löschen. Nur für
// shadowpanel.cpp.
#pragma once

#include <fcntl.h>
#include <unistd.h>

namespace shadow {

class VersionsBrowser : public Dlg {
	FXListBox *volume, *user, *state;
	FXTextField* search;
	mmc::List *files, *versions;
	FXLabel *count, *chosen;
	std::vector<std::string> mounts, users;
	std::vector<VersionedFile> all, shown;
	std::vector<FileVersion> states;
	std::string file;                   // ab dem Volume
	bool busy = false;

	const std::string& mount() const { return mounts[volume->getCurrentItem()]; }
	std::string full(const std::string& rel) const { return (mount() == "/" ? "" : mount()) + "/" + rel; }

	template<class F> bool work(F f) {
		std::string e;
		getApp()->beginWaitCursor();
		const bool ok = f(e);
		getApp()->endWaitCursor();
		if (!ok && !e.empty()) error(this, MBOX_OK, "Dateiversionen", "%s", e.c_str());
		return ok;
	}
	void load() {
		all.clear();
		if (mounts.empty()) return;
		work([&](std::string& e) { return listFiles(root, mount(), "", all, e); });
		const std::string before = user->getCurrentItem() > 0 ? users[user->getCurrentItem() - 1] : "";
		std::map<std::string, int> names;
		for (auto& f : all) { names[f.owner]; for (auto& n : f.savers) names[n]; }
		users.clear(); user->clearItems(); user->appendItem("Alle Benutzer");
		for (auto& n : names) { users.push_back(n.first); user->appendItem(fx(n.first)); if (n.first == before) user->setCurrentItem((FXint)users.size()); }
		user->setNumVisible(std::min(12, user->getNumItems()));
		fill();
	}
	void fill() {
		FXString s = search->getText(); s.trim(); s.lower();
		const std::string who = user->getCurrentItem() > 0 ? users[user->getCurrentItem() - 1] : "";
		shown.clear();
		for (auto& f : all) {
			FXString n = fx(full(f.path)); n.lower();
			if (!s.empty() && n.find(s) < 0) continue;
			if (!who.empty() && f.owner != who && std::find(f.savers.begin(), f.savers.end(), who) == f.savers.end()) continue;
			if (state->getCurrentItem() == 1 && !f.exists) continue;
			if (state->getCurrentItem() == 2 && f.exists) continue;
			shown.push_back(f);
		}
		busy = true;
		files->clearItems();
		int sel = -1;
		for (size_t i = 0; i < shown.size(); i++) {
			auto& f = shown[i];
			const size_t c = f.path.rfind('/');
			const std::string name = c == std::string::npos ? f.path : f.path.substr(c + 1), dir = c == std::string::npos ? "" : f.path.substr(0, c);
			files->appendItem(fx(name + "\t" + full(dir) + "\t" + std::to_string(f.count) + "\t" + when(f.last) + "\t" + f.owner + "\t" + (f.exists ? "vorhanden" : "gelöscht")));
			if (f.path == file) sel = (int)i;
		}
		busy = false;
		count->setText(fx(std::to_string(shown.size()) + (shown.size() == 1 ? " Datei" : " Dateien") + (shown.size() == all.size() ? "" : " von " + std::to_string(all.size()))));
		if (sel >= 0) files->selectRow(sel);
		else if (file.empty() || !keep) { if (!shown.empty()) files->selectRow(0); pick(); return; }
		showVersions();
	}
	// Eine Datei, die über ihren Pfad geöffnet wurde und keine Dateiversionen
	// hat, bleibt gewählt: Sie kann trotzdem in Schattenkopien stecken
	bool keep = false;
	void pick() {
		if (busy) return;
		const int i = files->currentRow();
		if (i >= 0) { file = shown[i].path; keep = false; } else if (!keep) file.clear();
		showVersions();
	}
	void showVersions() {
		states.clear(); versions->clearItems();
		chosen->setText(file.empty() ? "Stände der gewählten Datei:" : fx("Stände von " + full(file) + ":"));
		if (file.empty()) return;
		if (!work([&](std::string& e) { return listVersions(root, mount(), file, states, e); })) return;
		for (auto& v : states)
			versions->appendItem(fx(when(v.saved, true) + "\t" + sizes(v.bytes) + "\t" + (v.saver.empty() ? "-" : v.saver) + "\t" + (v.snapshot ? "Schattenkopie vom " + when(copyTime(v.label)) : "Dateiversion") + "\t" + (v.current ? "ist die jetzige Fassung" : "")));
		if (!states.empty()) versions->selectRow(0);
	}
	static std::string sizes(long long b) {
		char t[40];
		if (b < 1024) snprintf(t, sizeof t, "%lld Byte", b);
		else if (b < 1048576) snprintf(t, sizeof t, "%.1f KB", b / 1024.0);
		else return sizeText(std::to_string(b));
		for (char& c : t) if (c == '.') c = ',';
		return t;
	}
	const FileVersion* one() {
		const auto r = versions->selectedRows();
		if (r.size() == 1) return &states[r[0]];
		fail(states.empty() ? "Zu dieser Datei gibt es keinen gespeicherten Stand." : "Markieren Sie unten genau einen Stand.");
		return NULL;
	}
	std::string stored(const FileVersion& v) const { return full(".shadowcopy/" + v.label + "/" + file); }
	bool fetch(const FileVersion& v, const std::string& target, mode_t mode, std::string& e) {
		std::string data;
		if (root({ "cat", "--", stored(v) }, "", data, e) != 0) { if (e.empty()) e = "Der Stand lässt sich nicht lesen."; return false; }
		const int fd = ::open(target.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, mode);
		size_t n = 0;
		if (fd >= 0) while (n < data.size()) { const ssize_t w = ::write(fd, data.data() + n, data.size() - n); if (w <= 0) break; n += (size_t)w; }
		const int why = errno;
		if (fd < 0 || n < data.size()) { if (fd >= 0) ::close(fd); e = target + " lässt sich nicht schreiben: " + strerror(why); return false; }
		::close(fd);
		return true;
	}
	void view() {
		const FileVersion* v = one();
		if (!v) return;
		char dir[] = "/tmp/ice2k-version-XXXXXX";
		if (!mkdtemp(dir)) { fail("Der Ordner für die Vorschau ließ sich nicht anlegen."); return; }
		const std::string t = std::string(dir) + "/" + file.substr(file.rfind('/') + 1);
		if (!work([&](std::string& e) { return fetch(*v, t, 0600, e); })) return;
		::chmod(t.c_str(), 0400);       // eine Kopie zum Ansehen, Änderungen gingen verloren
		if (fork() == 0) { setsid(); ::execlp("xdg-open", "xdg-open", t.c_str(), (char*)NULL); _exit(127); }
	}
	void bringBack() {
		const FileVersion* p = one();
		if (!p) return;
		const FileVersion v = *p;
		if (v.current) { information(this, MBOX_OK, "Wiederherstellen", "Das ist schon die jetzige Fassung."); return; }
		if (question(this, MBOX_YES_NO, "Wiederherstellen",
			"Möchten Sie\n\n    %s\n\nauf den Stand vom %s zurücksetzen?\n\nDer jetzige Stand wird vorher als Version aufgehoben, sofern Dateiversionen eingeschaltet sind.\nDie Benutzer sehen die zurückgeholte Datei sofort in der Freigabe.",
			full(file).c_str(), when(v.saved, true).c_str()) != MBOX_CLICKED_YES) return;
		std::string open;
		bool ok = work([&](std::string& e) { return restoreVersion(root, mount(), v.label, file, false, open, e); });
		if (!ok && !open.empty()) {
			if (warning(this, MBOX_YES_NO, "Wiederherstellen", "Die Datei ist gerade geöffnet von: %s\n\nWer sie offen hat, arbeitet mit dem alten Inhalt weiter und überschreibt beim\nSpeichern den zurückgeholten Stand. Bitten Sie ihn zuerst, sie zu schließen.\n\nMöchten Sie sie trotzdem ersetzen?", open.c_str()) != MBOX_CLICKED_YES) return;
			ok = work([&](std::string& e) { return restoreVersion(root, mount(), v.label, file, true, open, e); });
		}
		if (!ok) return;
		information(this, MBOX_OK, "Wiederherstellen", "Die Datei ist wieder auf dem Stand vom %s.", when(v.saved, true).c_str());
		keep = true; load();
	}
	void saveAs() {
		const FileVersion* p = one();
		if (!p) return;
		const FileVersion v = *p;
		const char* home = getenv("HOME");
		const FXString t = FXFileDialog::getSaveFilename(this, "Kopie speichern unter", fx(std::string(home ? home : "/tmp") + "/" + file.substr(file.rfind('/') + 1)));
		if (t.empty()) return;
		if (FXStat::exists(t) && question(this, MBOX_YES_NO, "Kopie speichern unter", "%s gibt es schon. Ersetzen?", t.text()) != MBOX_CLICKED_YES) return;
		if (work([&](std::string& e) { return fetch(v, t.text(), 0600, e); })) information(this, MBOX_OK, "Kopie speichern unter", "Gespeichert als\n\n    %s", t.text());
	}
	void drop(const std::vector<std::pair<std::string, std::string> >& what, const std::string& text) {
		if (warning(this, MBOX_YES_NO, "Versionen löschen", "%s\n\nDie Datei selbst bleibt, wie sie ist. Gelöschte Versionen lassen sich nicht zurückholen.\n\nMöchten Sie fortfahren?", text.c_str()) != MBOX_CLICKED_YES) return;
		if (work([&](std::string& e) { return deleteVersions(root, mount(), what, e); })) { keep = true; load(); }
	}
	void deleteSome() {
		std::vector<std::pair<std::string, std::string> > what;
		const auto r = versions->selectedRows();
		int fixed = 0;
		for (int i : r) if (states[i].snapshot) fixed++; else what.push_back({ states[i].label, file });
		if (r.empty()) { fail("Markieren Sie unten die Stände, die Sie löschen möchten.\n\nMehrere: mit gedrückter Strg- oder Umschalttaste klicken."); return; }
		const char* why = "Stände aus einer Schattenkopie lassen sich nicht einzeln löschen, nur die ganze Schattenkopie\n(Schattenkopien konfigurieren, \"Jetzt löschen\").";
		if (what.empty()) { fail(why); return; }
		drop(what, std::to_string(what.size()) + (what.size() == 1 ? " Version" : " Versionen") + " von " + full(file) + (what.size() == 1 ? " wird" : " werden") + " gelöscht." + (fixed ? std::string("\n\n") + why : ""));
	}
	void deleteAll() {
		std::vector<std::pair<std::string, std::string> > what;
		for (auto& v : states) if (!v.snapshot) what.push_back({ v.label, file });
		if (what.empty()) { fail("Zu dieser Datei gibt es keine Dateiversionen."); return; }
		drop(what, "Alle " + std::to_string(what.size()) + " Dateiversionen von " + full(file) + " werden gelöscht.");
	}
public:
	VersionsBrowser(FXWindow* owner, const std::vector<std::string>& volumes, int which, const std::string& rel, bool folder) : Dlg(owner, "Dateiversionen verwalten"), mounts(volumes) {
		button(buttons(), "Schließen", [this] { finish(true); }, BUTTON_DEFAULT | BUTTON_INITIAL);
		FXHorizontalFrame* r = row(this);
		label(r, "&Volume:");
		volume = new FXListBox(r, on([this] { file.clear(); keep = false; load(); }), 0, FIELD | LISTBOX_NORMAL);
		for (auto& m : mounts) volume->appendItem(fx(m));
		volume->setNumVisible((FXint)mounts.size()); volume->setCurrentItem(which);
		label(r, "&Benutzer:");
		user = new FXListBox(r, on([this] { fill(); }), 0, FIELD | LISTBOX_NORMAL | LAYOUT_FILL_X);
		user->appendItem("Alle Benutzer");
		label(r, "&Zeigen:");
		state = new FXListBox(r, on([this] { fill(); }), 0, FIELD | LISTBOX_NORMAL);
		for (const char* t : { "Alle Dateien", "Nur vorhandene", "Nur gelöschte" }) state->appendItem(t);
		state->setNumVisible(3);
		r = row(this);
		label(r, "&Suchen in Name und Ordner:");
		search = field(r, folder ? rel : "");
		search->setTarget(on([this] { fill(); }, SEL_CHANGED));
		button(r, "A&ktualisieren", [this] { load(); });
		files = listBox(this, 190, { { "Datei", 170 }, { "Ordner", 200 }, { "Versionen", 65 }, { "Zuletzt gespeichert", 120 }, { "Besitzer", 110 }, { "Zustand", 75 } });
		files->setTarget(on([this] { pick(); }, SEL_CHANGED));
		count = text(this, " ");
		chosen = text(this, " ");
		r = row(this, LAYOUT_FILL_X | LAYOUT_FILL_Y);
		versions = listBox(r, 0, { { "Gespeichert am", 130 }, { "Größe", 75 }, { "Gespeichert von", 110 }, { "Herkunft", 195 }, { "", 130 } });
		versions->setMultiSelect(true);
		versions->setTarget(on([this] { view(); }, SEL_DOUBLECLICKED));
		FXVerticalFrame* c = new FXVerticalFrame(r, PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 0,6);
		button(c, "&Ansehen", [this] { view(); });
		button(c, "&Wiederherstellen...", [this] { bringBack(); });
		button(c, "K&opie speichern...", [this] { saveAs(); });
		button(c, "&Löschen...", [this] { deleteSome(); });
		button(c, "All&e löschen...", [this] { deleteAll(); });
		text(this, "\"Wiederherstellen\" legt den Stand an seinen Platz in der Freigabe zurück, auch wenn die Datei gelöscht wurde.\n"
		           "\"Kopie speichern\" legt ihn an einer Stelle Ihrer Wahl auf diesem Server ab, die Freigabe bleibt unverändert.");
		if (!folder && !rel.empty()) { file = rel; keep = true; }
		setWidth(800); setHeight(600);
	}
	virtual void create() { Dlg::create(); load(); }
};

void versionsBrowser(FXWindow* owner, const std::string& path) {
	std::vector<Volume> v;
	std::string e, rel;
	owner->getApp()->beginWaitCursor();
	const bool ok = shadow::load(root, v, e);
	owner->getApp()->endWaitCursor();
	if (!ok) { error(owner, MBOX_OK, "Dateiversionen", "%s", e.c_str()); return; }
	std::vector<std::string> mounts;
	int which = 0;
	size_t best = 0;
	std::string p = path;
	while (p.size() > 1 && p.back() == '/') p.pop_back();
	for (auto& x : v) {
		if (x.kind != "btrfs" || (!x.enabled && x.copies.empty())) continue;
		const std::string m = x.mount == "/" ? "" : x.mount;
		if ((p + "/").compare(0, m.size() + 1, m + "/") == 0 && m.size() + 1 > best) { best = m.size() + 1; which = (int)mounts.size(); rel = p.size() > m.size() ? p.substr(m.size() + 1) : ""; }
		mounts.push_back(x.mount);
		std::string ignore;
		updateVersions(root, x.mount, ignore);
	}
	if (mounts.empty() || (!p.empty() && !best)) {
		information(owner, MBOX_OK, "Dateiversionen", "%s keine Schattenkopien und damit keine Versionen.\n\nEinschalten: Computerverwaltung, Rechtsklick auf \"Freigegebene Ordner\",\n\"Schattenkopien konfigurieren...\"", p.empty() ? "Auf diesem Server gibt es" : ("Zu " + p + " gibt es").c_str());
		return;
	}
	std::string out;
	const bool folder = rel.empty() || root({ "test", "-d", p }, "", out, e) == 0;
	VersionsBrowser(owner, mounts, which, rel, folder).execute(owner->shown() ? PLACEMENT_OWNER : PLACEMENT_SCREEN);
}

} // namespace shadow
