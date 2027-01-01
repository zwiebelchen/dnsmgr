// connect.h -- "Verbindung mit anderem Computer herstellen..."
//
// Der Wechsel startet das Programm neu, im selben Prozess und mit dem neuen
// Server. So stimmen Titel, Baum, Rechte und alles Zwischengespeicherte von
// Anfang an, und kein Programm braucht eigenen Code dafür.
//
// Jedes Programm ruft als Erstes in main():   remote::start(argc, argv);
// Den Menübefehl stellt mmc::Console bereit.
#pragma once

#include "remote.h"
#include "../ui/dlg.h"

namespace remote {

using ice2kui::Dlg;
using ice2kui::fx;

inline std::string self() {
	char b[4096];
	const ssize_t n = readlink("/proc/self/exe", b, sizeof b - 1);
	std::string s = n > 0 ? std::string(b, n) : "";
	// Nach einer Aktualisierung heißt das laufende Programm "... (deleted)";
	// unter dem alten Namen liegt dann die neue Fassung.
	const size_t d = s.rfind(" (deleted)");
	if (d != std::string::npos && d + 10 == s.size()) s.resize(d);
	return s;
}

// ---------------------------------------------------------------------
// Verlauf der Computernamen
// ---------------------------------------------------------------------
inline std::string historyFile() {
	const char* h = getenv("HOME");
	return h ? std::string(h) + "/.config/ice2k/computers" : "";
}
inline std::vector<std::string> history() {
	std::vector<std::string> v;
	std::ifstream in(historyFile());
	for (std::string l; std::getline(in, l) && v.size() < 20; ) if (!l.empty()) v.push_back(l);
	return v;
}
inline void remember(const std::string& target) {
	const std::string f = historyFile();
	if (f.empty()) return;
	std::vector<std::string> v = history();
	v.erase(std::remove(v.begin(), v.end(), target), v.end());
	v.insert(v.begin(), target);
	const std::string d = f.substr(0, f.rfind('/'));
	mkdir(d.substr(0, d.rfind('/')).c_str(), 0700);
	mkdir(d.c_str(), 0700);
	std::ofstream o(f);
	for (size_t i = 0; i < v.size() && i < 20; i++) o << v[i] << "\n";
}

// ---------------------------------------------------------------------
// Dialoge
// ---------------------------------------------------------------------
inline bool askSecret(FXWindow* owner, FXApp* app, const FXString& title, const FXString& what, const FXString& label, std::string& value, bool hidden = true) {
	Dlg dlg(owner ? owner : app->getRootWindow(), title);
	FXTextField* f;
	dlg.okCancel([&] { value = f->getText().text(); return true; });
	ice2kui::text(&dlg, what);
	FXHorizontalFrame* r = ice2kui::row(&dlg);
	ice2kui::label(r, label);
	f = new FXTextField(r, 30, NULL, 0, ice2kui::FIELD | (hidden ? TEXTFIELD_PASSWD : 0) | LAYOUT_FILL_X | LAYOUT_CENTER_Y);
	dlg.focus(f);
	return dlg.execute(owner ? PLACEMENT_OWNER : PLACEMENT_SCREEN);
}

// ssh ruft dieses Programm auf, wenn es etwas wissen will
inline int askpass(int argc, char* argv[]) {
	const std::string host = getenv("ICE2K_ASKPASS");
	unsetenv("ICE2K_ASKPASS");
	std::string prompt = argc > 1 ? argv[1] : "";
	FXApp app("Askpass", "Ice2KProj");
	int one = 1;
	char* av[] = { argv[0], NULL };
	app.init(one, av);
	app.create();
	const FXString title = "Verbindung mit " + fx(host);
	if (prompt.find("(yes/no") != std::string::npos) {
		std::string print;
		const size_t p = prompt.find("fingerprint is ");
		if (p != std::string::npos) print = prompt.substr(p + 15, prompt.find_first_of("\n", p) - p - 15);
		while (!print.empty() && print.back() == '.') print.pop_back();
		const bool yes = ice2kui::question(app.getRootWindow(), MBOX_YES_NO, title.text(),
			"Mit dem Computer \"%s\" gab es noch keine Verbindung. Seine Echtheit ist nicht bestätigt.\n\nFingerabdruck:\n%s\n\nVergleichen Sie ihn mit der Ausgabe von \"ssh-keygen -lf /etc/ssh/ssh_host_ed25519_key.pub\"\nauf dem anderen Computer.\n\nMöchten Sie die Verbindung herstellen und dem Computer künftig vertrauen?", host.c_str(), print.empty() ? prompt.c_str() : print.c_str()) == MBOX_CLICKED_YES;
		puts(yes ? "yes" : "no");
		return yes ? 0 : 1;
	}
	std::string what, value;
	const size_t p = prompt.find("'s password");
	if (p != std::string::npos) { const std::string u = prompt.substr(0, p); what = "Geben Sie das Kennwort für " + u.substr(u.rfind('(') == 0 ? u.find(") ") + 2 : 0) + " ein."; }
	else if (prompt.find("Enter passphrase for") == 0) what = "Geben Sie die Passphrase für den SSH-Schlüssel ein:\n" + prompt.substr(21, prompt.rfind(':') - 21);
	else what = prompt;      // z.B. Einmalkennwort
	if (!askSecret(NULL, &app, title, fx(what), "&Kennwort:", value)) return 1;
	puts(value.c_str());
	return 0;
}

// Verbinden mit Fortschritt; fragt nach dem sudo-Kennwort. Meldet Fehler selbst.
inline bool connectTo(FXWindow* owner, FXApp* app, const std::string& target) {
	FXWindow* w = owner ? owner : app->getRootWindow();
	std::string error;
	bool cancelled = false, ok;
	{
		Dlg wait(w, "Verbindung wird hergestellt");
		ice2kui::text(&wait, "Verbindung mit " + fx(target) + " wird hergestellt...");
		wait.button(wait.buttons(), "Abbrechen", [&] { cancelled = true; });
		wait.create();
		wait.show(owner ? PLACEMENT_OWNER : PLACEMENT_SCREEN);
		ok = connect(target, self(), [&] { app->runModalWhileEvents(&wait); return !cancelled; }, error);
		wait.hide();
	}
	error.erase(std::remove(error.begin(), error.end(), '\r'), error.end());      // ssh beendet Zeilen mit CR LF
	if (!ok) {
		if (!cancelled && !error.empty()) ice2kui::error(w, MBOX_OK, "Verbindung mit anderem Computer", "Die Verbindung mit \"%s\" konnte nicht hergestellt werden.\n\n%s", target.c_str(), error.c_str());
		return false;
	}
	if (state().root == SUDO_PASSWORD) {
		FXString what = "Für Änderungen auf " + fx(name()) + " sind Root-Rechte nötig (sudo).\n\"Abbrechen\" zeigt den Server nur an.";
		for (;;) {
			std::string pw;
			if (!askSecret(owner, app, "Root-Rechte auf " + fx(name()), what, "&Kennwort für sudo:", pw)) { state().root = NO_ROOT; break; }
			if (setPassword(pw) && sudoWorks()) break;
			what = "Das Kennwort ist falsch, oder der Benutzer darf sudo nicht verwenden.\n\"Abbrechen\" zeigt den Server nur an.";
		}
	}
	remember(target);
	return true;
}

// Auswahl wie in den Snap-Ins der MMC. "" = lokaler Computer
inline bool chooseComputer(FXWindow* owner, std::string& target) {
	Dlg dlg(owner, "Computer auswählen");
	FXRadioButton *local, *other;
	FXComboBox* box;
	dlg.okCancel([&] {
		if (local->getCheck()) { target.clear(); return true; }
		const std::string t = ice2kui::trimmed(box->getText());
		Target x;
		std::string e;
		if (!parse(t, x, e)) return dlg.fail(e);
		target = t;
		return true;
	});
	FXVerticalFrame* g = ice2kui::group(&dlg, "Dieses Snap-In verwaltet");
	local = new FXRadioButton(g, "&Lokalen Computer (Computer, auf dem diese Konsole ausgeführt wird)");
	FXHorizontalFrame* r = ice2kui::row(g);
	other = new FXRadioButton(r, "&Anderen Computer:", NULL, 0, RADIOBUTTON_NORMAL | LAYOUT_CENTER_Y);
	box = new FXComboBox(r, 34, NULL, 0, ice2kui::FIELD | COMBOBOX_NORMAL | LAYOUT_CENTER_Y | LAYOUT_FILL_X);
	const std::vector<std::string> h = history();
	for (auto& x : h) box->appendItem(fx(x));
	box->setNumVisible(std::max(1, std::min<FXint>((FXint)h.size(), 10)));
	if (active()) box->setText(fx(state().target)); else if (!h.empty()) box->setText(fx(h[0]));
	ice2kui::text(g, "Name oder IP-Adresse, bei Bedarf mit Benutzer und Anschluss:\nsrv2, admin@srv2 oder admin@srv2:2222. Die Verbindung läuft über SSH.")->setPadLeft(18);
	dlg.radios({ local, other }, [&] { ice2kui::setOn(box, other->getCheck()); });
	other->setCheck(TRUE);
	dlg.focus(box);
	return dlg.execute(PLACEMENT_OWNER);
}

// ---------------------------------------------------------------------
// Programmstart und Neustart
// ---------------------------------------------------------------------
// Den verwalteten Server an ein gestartetes ice2k-Programm weitergeben.
inline void exportEnv() {
	if (!active()) return;
	setenv("ICE2K_COMPUTER", state().target.c_str(), 1);
	setenv("ICE2K_COMPUTER_HOST", state().host.c_str(), 1);
	setenv("ICE2K_COMPUTER_ROOT", (std::to_string(state().root) + ":" + std::to_string(state().password)).c_str(), 1);
}

inline void restart() {
	std::vector<std::string> args;
	std::ifstream in("/proc/self/cmdline", std::ios::binary);
	for (std::string a; std::getline(in, a, '\0'); ) if (a.compare(0, 11, "--computer=") != 0) args.push_back(a);
	std::vector<char*> v;
	for (auto& a : args) v.push_back(&a[0]);
	v.push_back(NULL);
	exportEnv();
	const std::string exe = self();
	for (int fd = 3; fd < 100; fd++) fcntl(fd, F_SETFD, FD_CLOEXEC);
	::execv(exe.c_str(), v.data());
}

// Auswahl anzeigen, verbinden, Programm mit dem neuen Ziel neu starten.
// Kehrt nur zurück, wenn es beim bisherigen Computer bleibt.
inline void switchComputer(FXMainWindow* win) {
	std::string target;
	if (!chooseComputer(win, target)) return;
	if (target.empty()) {
		if (!active()) return;
		forget();
	} else if (!connectTo(win, win->getApp(), target)) return;
	win->hide();
	win->getApp()->flush();
	restart();
	ice2kui::error(win, MBOX_OK, "Verbindung mit anderem Computer", "Das Programm konnte nicht neu gestartet werden.");
}

inline void start(int argc, char* argv[]) {
	if (getenv("ICE2K_ASKPASS")) exit(askpass(argc, argv));
	if (const char* t = getenv("ICE2K_COMPUTER")) {
		State& s = state();
		s.target = t;
		const char* h = getenv("ICE2K_COMPUTER_HOST");
		s.host = h ? h : t;
		const std::string r = getenv("ICE2K_COMPUTER_ROOT") ? getenv("ICE2K_COMPUTER_ROOT") : "3:-1";
		s.root = (Root)atoi(r.c_str());
		s.password = atoi(r.c_str() + r.find(':') + 1);
		struct stat st;
		if (fstat(0, &st) == 0) { s.inDev = st.st_dev; s.inIno = st.st_ino; }
		for (const char* e : { "ICE2K_COMPUTER", "ICE2K_COMPUTER_HOST", "ICE2K_COMPUTER_ROOT" }) unsetenv(e);
		return;
	}
	for (int i = 1; i < argc; i++) if (!strncmp(argv[i], "--computer=", 11)) {
		bool ok;
		{
			FXApp app("Connect", "Ice2KProj");
			int one = 1;
			char* av[] = { argv[0], NULL };
			app.init(one, av);
			app.create();
			ok = connectTo(NULL, &app, argv[i] + 11);
		}
		if (!ok) exit(1);      // nicht stillschweigend den lokalen Server zeigen
		return;
	}
}

} // namespace remote
