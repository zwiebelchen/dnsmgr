// compmgmt.cpp
//
// Computerverwaltung fuer ice2k -- Nachbau des Windows 2000
// "Computerverwaltung"-MMC-Snapins, Zweige "Lokale Benutzer und
// Gruppen" und "Freigegebene Ordner" (Freigaben aus der smb.conf,
// Sitzungen/Geoeffnete Dateien live aus smbstatus).
//
// Backend: echte Linux-Benutzer/-Gruppen (useradd/usermod/userdel/
// groupadd/groupdel/gpasswd) UND parallel dazu Samba (smbpasswd/
// pdbedit), damit dasselbe Konto sowohl lokal als auch fuer
// SMB-Freigaben funktioniert -- genau wie ein lokales SAM-Konto unter
// Windows 2000 fuer beides gilt.

#include <fx.h>
#include <FXPNGIcon.h>
#include <ifaddrs.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/wait.h>
#include <unistd.h>
#include <FXGIFIcon.h>
#include "../common/ui/german.h"
#include "res/foxres.h"
#include "../common/svc/svcpanel.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <signal.h>
#include <unistd.h>
#include <sys/wait.h>
#include <vector>
#include <set>
#include <pwd.h>
#include <grp.h>
#include <string>
#include <fstream>
#include <sstream>
#include <functional>
#include <memory>
#include <algorithm>
#include "../common/svcprobe/svcprobe.h"
#include "../common/svcprobe/svcprompt.h"
#include "../common/evt/evtpanel.h"
#include "../common/mmc/ask.h"
#include "../common/disk/diskpanel.h"
#include "../common/edition/edition.h"
#include "../common/shadow/shadowpanel.h"
#include "../common/ui/dlg.h"
#include "rights.h"
#include "../common/ui/msgbox.h"
#include "../common/mmc/mmc.h"
#include "../common/nfs/nfsdlg.h"
#include "../common/remote/connect.h"
#include "../common/haops/launch.h"

FXApp* app;
static bool g_haveRoot = false;

// ---------------------------------------------------------------------
// Root-Rechte ueber i2ksudo -- identisches Muster wie in dnsmgr/dhcpmgr.
// ---------------------------------------------------------------------
static int runAsRoot(const std::vector<FXString>& args) {
	std::vector<char*> argv;
	argv.push_back((char*)"i2ksudo");
	for (auto& a : args) argv.push_back((char*)a.text());
	argv.push_back(NULL);

	pid_t pid = fork();
	if (pid == 0) {
		remote::execvp("i2ksudo", argv.data());
		_exit(127);
	} else if (pid > 0) {
		int status = 0;
		waitpid(pid, &status, 0);
		if (WIFEXITED(status)) return WEXITSTATUS(status);
		return -1;
	}
	return -1;
}

// Fuehrt ein Kommando als root aus und schickt "input" (ggf. mehrzeilig,
// z.B. ein Kennwort zweimal fuer smbpasswd/chpasswd) auf dessen Standard-
// eingabe. Gebraucht, weil chpasswd/smbpasswd das Kennwort nicht als
// Kommandozeilenargument nehmen (stuende sonst sichtbar im Prozessabbild).
static int runAsRootWithStdin(const std::vector<FXString>& args, const std::string& input) {
	std::vector<char*> argv;
	argv.push_back((char*)"i2ksudo");
	for (auto& a : args) argv.push_back((char*)a.text());
	argv.push_back(NULL);

	int pipefd[2];
	if (pipe(pipefd) != 0) return -1;

	pid_t pid = fork();
	if (pid == 0) {
		dup2(pipefd[0], STDIN_FILENO);
		close(pipefd[0]);
		close(pipefd[1]);
		remote::execvp("i2ksudo", argv.data());
		_exit(127);
	} else if (pid > 0) {
		close(pipefd[0]);
		ssize_t written = write(pipefd[1], input.data(), input.size());
		(void)written;
		close(pipefd[1]);
		int status = 0;
		waitpid(pid, &status, 0);
		if (WIFEXITED(status)) return WEXITSTATUS(status);
		return -1;
	}
	return -1;
}

// Fuehrt ein Kommando als root aus und liefert dessen Standardausgabe
// zurueck (fuer lesende Befehle wie "smbstatus --json").
static int runAsRootCaptured(const std::vector<FXString>& args, std::string& output) {
	std::vector<char*> argv;
	argv.push_back((char*)"i2ksudo");
	for (auto& a : args) argv.push_back((char*)a.text());
	argv.push_back(NULL);

	int pipefd[2];
	if (pipe(pipefd) != 0) return -1;

	pid_t pid = fork();
	if (pid == 0) {
		dup2(pipefd[1], STDOUT_FILENO);
		dup2(pipefd[1], STDERR_FILENO);
		close(pipefd[0]);
		close(pipefd[1]);
		remote::execvp("i2ksudo", argv.data());
		_exit(127);
	} else if (pid > 0) {
		close(pipefd[1]);
		char buf[4096];
		ssize_t n;
		while ((n = read(pipefd[0], buf, sizeof(buf))) > 0) output.append(buf, n);
		close(pipefd[0]);
		int status = 0;
		waitpid(pid, &status, 0);
		if (WIFEXITED(status)) return WEXITSTATUS(status);
		return -1;
	}
	return -1;
}

// die Kea-Config beim DHCP-Manager gibt es hier kein Verzeichnisrechte-
// Problem.
// ---------------------------------------------------------------------
struct UserInfo {
	FXString username, uid, gid, fullName, description, homeDir, shell;
	bool locked = false;
};
struct GroupInfo {
	FXString groupname, gid;
	std::vector<FXString> members;
};
struct ShareInfo {
	FXString name, path, comment;
	bool readOnly = false;
	bool homes = false;      // legt Basisordner beim ersten Zugriff an
	bool preexec = false;    // anderes "root preexec" des Administrators
};
struct SessionInfo {
	FXString username, remoteMachine, shares, dialect, pid;
};
struct OpenFileInfo {
	FXString path, username, share, pid;
};

static std::vector<std::string> splitStr(const std::string& s, char sep) {
	std::vector<std::string> out;
	std::string cur;
	for (char c : s) { if (c == sep) { out.push_back(cur); cur.clear(); } else cur += c; }
	out.push_back(cur);
	return out;
}

// ---------------------------------------------------------------------
// Domaenencontroller-Erkennung -- gleiches Muster wie in dcpromo/dsadmin.
// Anders als bei Windows verschwinden die Linux-Konten (/etc/passwd)
// NICHT, wenn der Server zum AD-Domaenencontroller wird -- samba-tool
// domain provision ersetzt nur Sambas eigene Passwort-Datenbank
// (tdbsam), nicht die Unix-Konten selbst. Diese bleiben fuer SSH/sudo/
// Systemdienste weiterhin nötig. Deshalb sperren wir hier NICHT wie im
// Original, sondern deuten um: weiterhin nutzbar als Verwaltung fuer
// lokale Linux-Systemkonten, aber ohne Samba-Anbindung fuer neue/
// geaenderte Konten (die alte tdbsam-Datenbank ist nach der AD-
// Provisionierung ohnehin verwaist -- smbd/nmbd laufen dann gar nicht
// mehr, ihre Aufgabe uebernimmt der vereinheitlichte samba-ad-dc-Prozess).
static bool isDomainController() {
	remote::ifstream in("/etc/samba/smb.conf");
	if (!in.is_open()) return false;
	std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	std::string line;
	std::istringstream iss(content);
	while (std::getline(iss, line)) {
		size_t p = line.find('=');
		if (p == std::string::npos) continue;
		std::string k = line.substr(0, p);
		size_t a = k.find_first_not_of(" \t");
		size_t b = k.find_last_not_of(" \t");
		if (a == std::string::npos) continue;
		k = k.substr(a, b - a + 1);
		if (k != "server role") continue;
		return line.find("domain controller") != std::string::npos;
	}
	return false;
}

static std::vector<UserInfo> parseUsers() {
	std::vector<UserInfo> out;
	remote::ifstream in("/etc/passwd");
	std::string line;
	while (std::getline(in, line)) {
		auto f = splitStr(line, ':');
		if (f.size() < 7) continue;
		UserInfo u;
		u.username = f[0].c_str();
		u.uid = f[2].c_str();
		u.gid = f[3].c_str();
		// GECOS-Feld: "Vollstaendiger Name,,,Beschreibung" (wir nutzen das
		// vierte Unterfeld fuer unsere "Beschreibung", analog zum Original).
		auto gecos = splitStr(f[4], ',');
		u.fullName = gecos.size() > 0 ? gecos[0].c_str() : "";
		u.description = gecos.size() > 3 ? gecos[3].c_str() : "";
		u.homeDir = f[5].c_str();
		u.shell = f[6].c_str();
		out.push_back(u);
	}
	// Gesperrte Konten aus /etc/shadow ermitteln (Passwortfeld beginnt mit "!").
	remote::ifstream sh("/etc/shadow");
	while (std::getline(sh, line)) {
		auto f = splitStr(line, ':');
		if (f.size() < 2) continue;
		bool locked = !f[1].empty() && f[1][0] == '!';
		for (auto& u : out) if (u.username == f[0].c_str()) u.locked = locked;
	}
	return out;
}

static std::vector<GroupInfo> parseGroups() {
	std::vector<GroupInfo> out;
	remote::ifstream in("/etc/group");
	std::string line;
	while (std::getline(in, line)) {
		auto f = splitStr(line, ':');
		if (f.size() < 4) continue;
		GroupInfo g;
		g.groupname = f[0].c_str();
		g.gid = f[2].c_str();
		if (!f[3].empty()) {
			for (auto& m : splitStr(f[3], ',')) g.members.push_back(m.c_str());
		}
		out.push_back(g);
	}
	return out;
}

// ---------------------------------------------------------------------
// Freigegebene Ordner -- Freigaben werden als eigene Abschnitte in
// smb.conf verwaltet (ausser den technischen Abschnitten [global],
// [homes], [printers], [sysvol], [netlogon], die hier nicht angezeigt
// werden -- genau wie das Original administrative Freigaben wie C$
// standardmaessig ausblendet). Sitzungen/Geoeffnete Dateien kommen
// live von "smbstatus --json".
// ---------------------------------------------------------------------
static const char* HIDDEN_SHARE_NAMES[] = { "global", "homes", "printers", "print$", "sysvol", "netlogon" };
static bool isHiddenShareName(const FXString& name) {
	FXString lower = name; lower.lower();
	for (auto* h : HIDDEN_SHARE_NAMES) if (lower == h) return true;
	return false;
}

// Basisordner: Samba ruft beim Verbinden dieses Skript als root auf.
static const char* const HOMES_SCRIPT = "/usr/lib/ice2k/basisordner";
static const char* const HOMES_LINE = "\troot preexec = /usr/lib/ice2k/basisordner \"%P\" \"%u\"\n";
static const char* const HOMES_LABEL = "Für jeden Benutzer beim ersten Zugriff einen eigenen Ordner anlegen\n(Basisordner, nur für ihn lesbar)";

static std::vector<ShareInfo> parseShares() {
	std::vector<ShareInfo> out;
	remote::ifstream in("/etc/samba/smb.conf");
	std::string line;
	ShareInfo cur;
	bool haveShare = false;
	auto flush = [&]() { if (haveShare && !isHiddenShareName(cur.name)) out.push_back(cur); cur = ShareInfo(); haveShare = false; };
	while (std::getline(in, line)) {
		FXString l = line.c_str();
		l.trim();
		if (l.empty() || l[0] == ';' || l[0] == '#') continue;
		if (l[0] == '[' && l[l.length() - 1] == ']') {
			flush();
			cur.name = l.mid(1, l.length() - 2);
			haveShare = true;
			continue;
		}
		if (!haveShare) continue;
		int eq = l.find('=');
		if (eq < 0) continue;
		FXString key = l.left(eq); key.trim(); key.lower();
		FXString val = l.mid(eq + 1, l.length() - eq - 1); val.trim();
		if (key == "path") cur.path = val;
		else if (key == "comment") cur.comment = val;
		else if (key == "read only") cur.readOnly = (val.lower() == "yes" || val.lower() == "true");
		else if (key == "root preexec") (val.find(HOMES_SCRIPT) == 0 ? cur.homes : cur.preexec) = true;
	}
	flush();
	return out;
}

static bool createShare(const FXString& name, const FXString& path, const FXString& comment, bool readOnly, bool homes, FXString& errorMsg) {
	for (auto& s : parseShares()) if (s.name == name) { errorMsg = "Die Freigabe \"" + name + "\" existiert bereits."; return false; }
	std::string block = "\n[" + std::string(name.text()) + "]\n"
	                     "\tpath = " + path.text() + "\n"
	                     "\tcomment = " + comment.text() + "\n"
	                     "\tread only = " + std::string(readOnly ? "yes" : "no") + "\n"
	                     "\tguest ok = no\n" + (homes ? HOMES_LINE : "");
	std::string out;
	int rc = runAsRootWithStdin({ FXString("bash"), FXString("-c"), FXString("cat >> /etc/samba/smb.conf") }, block);
	(void)out;
	if (rc != 0) { errorMsg = "Konnte smb.conf nicht schreiben."; return false; }
	runAsRoot({ FXString("smbcontrol"), FXString("all"), FXString("reload-config") });
	return true;
}

// Ersetzt eine bestehende Freigabe komplett (Pfad/Kommentar/Schreib-
// schutz) -- einfacher und robuster als gezieltes In-Place-Bearbeiten
// der smb.conf-Zeilen.
static bool modifyShare(const FXString& name, const FXString& newPath, const FXString& newComment, bool newReadOnly, bool homes, FXString& errorMsg) {
	remote::ifstream in("/etc/samba/smb.conf");
	std::stringstream out;
	std::string line;
	bool inTarget = false, wrote = false;
	while (std::getline(in, line)) {
		FXString l = line.c_str(); FXString trimmed = l; trimmed.trim();
		if (!trimmed.empty() && trimmed[0] == '[' && trimmed[trimmed.length() - 1] == ']') {
			FXString sectionName = trimmed.mid(1, trimmed.length() - 2);
			inTarget = (sectionName == name);
			if (inTarget) {
				out << "[" << name.text() << "]\n";
				out << "\tpath = " << newPath.text() << "\n";
				out << "\tcomment = " << newComment.text() << "\n";
				out << "\tread only = " << (newReadOnly ? "yes" : "no") << "\n" << (homes ? HOMES_LINE : "");
				wrote = true;
				continue;
			}
			out << line << "\n";
			continue;
		}
		if (inTarget) {
			// Nur die drei Angaben des Dialogs ersetzen. Alles andere (valid users,
			// vfs objects, Rechte ...) gehoert dem Administrator und bleibt.
			FXString key = trimmed.left(trimmed.find('=') < 0 ? trimmed.length() : trimmed.find('=')); key.trim(); key.lower();
			static const char* const ours[] = { "path", "directory", "comment", "read only", "writeable", "writable", "write ok" };
			bool skip = false;
			for (auto o : ours) if (key == o) skip = true;
			if (key == "root preexec" && trimmed.find(HOMES_SCRIPT) >= 0) skip = true;
			if (skip) continue;
		}
		out << line << "\n";
	}
	if (!wrote) { errorMsg = "Freigabe \"" + name + "\" nicht in smb.conf gefunden."; return false; }
	int rc = runAsRootWithStdin({ FXString("bash"), FXString("-c"), FXString("cat > /etc/samba/smb.conf") }, out.str());
	if (rc != 0) { errorMsg = "Konnte smb.conf nicht schreiben."; return false; }
	runAsRoot({ FXString("smbcontrol"), FXString("all"), FXString("reload-config") });
	return true;
}

static bool deleteShare(const FXString& name, FXString& errorMsg) {
	remote::ifstream in("/etc/samba/smb.conf");
	std::stringstream out;
	std::string line;
	bool inTarget = false, found = false;
	while (std::getline(in, line)) {
		FXString l = line.c_str(); FXString trimmed = l; trimmed.trim();
		if (!trimmed.empty() && trimmed[0] == '[' && trimmed[trimmed.length() - 1] == ']') {
			FXString sectionName = trimmed.mid(1, trimmed.length() - 2);
			inTarget = (sectionName == name);
			if (inTarget) { found = true; continue; }
			out << line << "\n";
			continue;
		}
		if (inTarget) continue;
		out << line << "\n";
	}
	if (!found) { errorMsg = "Freigabe \"" + name + "\" nicht in smb.conf gefunden."; return false; }
	int rc = runAsRootWithStdin({ FXString("bash"), FXString("-c"), FXString("cat > /etc/samba/smb.conf") }, out.str());
	if (rc != 0) { errorMsg = "Konnte smb.conf nicht schreiben."; return false; }
	runAsRoot({ FXString("smbcontrol"), FXString("all"), FXString("reload-config") });
	return true;
}

// Sitzungen und geoeffnete Dateien kommen live von "smbstatus --json"
// -- ueber ein kleines Python-Skript in TSV umgewandelt, das ist
// deutlich robuster als eigenes JSON-Parsing in C++ fuer eine reine
// Anzeige-Funktion.
static std::vector<SessionInfo> parseSessions() {
	std::vector<SessionInfo> out;
	std::string script =
		"import json,sys\n"
		"d = json.load(sys.stdin)\n"
		"tcons = d.get('tcons', {})\n"
		"for sid, s in d.get('sessions', {}).items():\n"
		"    shares = [t.get('service','') for t in tcons.values() if t.get('session_id') == sid]\n"
		"    print(s.get('username','') + '\\t' + s.get('remote_machine','') + '\\t' + ','.join(shares) + '\\t' + s.get('session_dialect','') + '\\t' + str(s.get('server_id',{}).get('pid','')))\n";
	std::string out1;
	runAsRootCaptured({ FXString("bash"), FXString("-c"), FXString("smbstatus --json 2>/dev/null | python3 -c \"") + script.c_str() + "\"" }, out1);
	for (auto& line : splitStr(out1, (char)10)) {
		if (line.empty()) continue;
		auto f = splitStr(line, '\t');
		if (f.size() < 5) continue;
		SessionInfo s;
		s.username = f[0].c_str(); s.remoteMachine = f[1].c_str(); s.shares = f[2].c_str(); s.dialect = f[3].c_str(); s.pid = f[4].c_str();
		out.push_back(s);
	}
	return out;
}

static std::vector<OpenFileInfo> parseOpenFiles(const std::vector<ShareInfo>& shares) {
	std::vector<OpenFileInfo> out;
	std::string script =
		// Je Datei führt smbstatus unter "opens" jeden, der sie offen hat. Die
		// Freigabe steht nicht dabei, nur ihr Ordner.
		"import json,sys\n"
		"d = json.load(sys.stdin)\n"
		"users = {}\n"
		"for s in d.get('sessions', {}).values(): users[(s['server_id']['pid'], s.get('uid'))] = s.get('username','')\n"
		"for f in d.get('open_files', {}).values():\n"
		"    for o in f.get('opens', {}).values():\n"
		"        pid = o['server_id']['pid']\n"
		"        print(f.get('filename','') + '\\t' + users.get((pid, o.get('uid')), '') + '\\t' + f.get('service_path','') + '\\t' + str(pid))\n";
	std::string out1;
	runAsRootCaptured({ FXString("bash"), FXString("-c"), FXString("smbstatus --json 2>/dev/null | python3 -c \"") + script.c_str() + "\"" }, out1);
	for (auto& line : splitStr(out1, (char)10)) {
		if (line.empty()) continue;
		auto f = splitStr(line, '\t');
		if (f.size() < 4) continue;
		OpenFileInfo o;
		o.path = f[0].c_str(); o.username = f[1].c_str(); o.pid = f[3].c_str();
		o.share = f[2].c_str();
		for (auto& s : shares) if (s.path == f[2].c_str()) o.share = s.name;
		out.push_back(o);
	}
	return out;
}

// ---------------------------------------------------------------------
// Dialog "Neuer Benutzer" -- wie im Original: "Erstellen" legt den
// Benutzer sofort an und der Dialog bleibt fuer weitere Benutzer offen,
// "Schließen" beendet.
// ---------------------------------------------------------------------
class CompMgmt; // vorwaertsdeklariert

class NewUserDialog : public FXDialogBox {
	FXDECLARE(NewUserDialog)
private:
	FXTextField *userField, *fullNameField, *descField, *pwField, *pwConfirmField;
	FXCheckButton *disabledCheck;
	CompMgmt* mgr;
protected:
	NewUserDialog() {}
public:
	enum { ID_CREATE = FXDialogBox::ID_LAST };
	long onCreate(FXObject*, FXSelector, void*);

	NewUserDialog(FXWindow* owner, CompMgmt* m)
		: FXDialogBox(owner, "Neuer Benutzer", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,400,0, 0,0,0,0),
		  mgr(m) {

		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10);

		new FXLabel(main, "Benutzername:");
		userField = new FXTextField(main, 30, NULL, 0, FRAME_SUNKEN | LAYOUT_FILL_X);

		new FXLabel(main, "Vollständiger Name:");
		fullNameField = new FXTextField(main, 30, NULL, 0, FRAME_SUNKEN | LAYOUT_FILL_X);

		new FXLabel(main, "Beschreibung:");
		descField = new FXTextField(main, 30, NULL, 0, FRAME_SUNKEN | LAYOUT_FILL_X);

		new FXLabel(main, "Kennwort:");
		pwField = new FXTextField(main, 30, NULL, 0, FRAME_SUNKEN | LAYOUT_FILL_X | TEXTFIELD_PASSWD);

		new FXLabel(main, "Kennwort bestätigen:");
		pwConfirmField = new FXTextField(main, 30, NULL, 0, FRAME_SUNKEN | LAYOUT_FILL_X | TEXTFIELD_PASSWD);

		disabledCheck = new FXCheckButton(main, "Konto ist deaktiviert");

		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,8,0);
		new FXFrame(btnf, LAYOUT_FILL_X);
		new FXButton(btnf, "&Erstellen", NULL, this, ID_CREATE,
		             BUTTON_NORMAL | BUTTON_DEFAULT | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
		new FXButton(btnf, "&Schließen", NULL, this, FXDialogBox::ID_CANCEL,
		             BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
	}
	void resetFields() {
		userField->setText(""); fullNameField->setText(""); descField->setText("");
		pwField->setText(""); pwConfirmField->setText(""); disabledCheck->setCheck(FALSE);
		userField->setFocus();
	}
	virtual ~NewUserDialog() {}
};
FXDEFMAP(NewUserDialog) NewUserDialogMap[] = {
	FXMAPFUNC(SEL_COMMAND, NewUserDialog::ID_CREATE, NewUserDialog::onCreate),
};
FXIMPLEMENT(NewUserDialog, FXDialogBox, NewUserDialogMap, ARRAYNUMBER(NewUserDialogMap))

// ---------------------------------------------------------------------
// Dialog "Eigenschaften" eines Benutzers -- Benutzername ist read-only
// (dafuer gibt es wie im Original "Umbenennen"), Vollstaendiger
// Name/Beschreibung/Deaktiviert sind editierbar.
// ---------------------------------------------------------------------
class UserPropertiesDialog : public FXDialogBox {
	FXDECLARE(UserPropertiesDialog)
private:
	FXTextField *fullNameField, *descField;
	FXCheckButton *disabledCheck;
protected:
	UserPropertiesDialog() {}
public:
	UserPropertiesDialog(FXWindow* owner, const UserInfo& u)
		: FXDialogBox(owner, "Eigenschaften von " + u.username, DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,380,0, 0,0,0,0) {

		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10);

		new FXLabel(main, "Benutzername:");
		FXTextField* userField = new FXTextField(main, 30, this, FXDialogBox::ID_ACCEPT, TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | LAYOUT_FILL_X);
		userField->setText(u.username); userField->disable();

		new FXLabel(main, "Vollständiger Name:");
		fullNameField = new FXTextField(main, 30, this, FXDialogBox::ID_ACCEPT, TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | LAYOUT_FILL_X);
		fullNameField->setText(u.fullName);

		new FXLabel(main, "Beschreibung:");
		descField = new FXTextField(main, 30, this, FXDialogBox::ID_ACCEPT, TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | LAYOUT_FILL_X);
		descField->setText(u.description);

		disabledCheck = new FXCheckButton(main, "Konto ist deaktiviert");
		disabledCheck->setCheck(u.locked);

		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,10,0);
		new FXFrame(btnf, LAYOUT_FILL_X);
		new FXButton(btnf, "OK", NULL, this, FXDialogBox::ID_ACCEPT,
		             BUTTON_NORMAL | BUTTON_DEFAULT | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
		new FXButton(btnf, "Abbrechen", NULL, this, FXDialogBox::ID_CANCEL,
		             BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
	}
	FXString getFullName() const { return fullNameField->getText(); }
	FXString getDescription() const { return descField->getText(); }
	FXbool getDisabled() const { return disabledCheck->getCheck(); }
	virtual ~UserPropertiesDialog() {}
};
FXIMPLEMENT(UserPropertiesDialog, FXDialogBox, NULL, 0)

// ---------------------------------------------------------------------
// Dialog "Kennwort festlegen" -- eigener Menuepunkt im Original, nicht
// Teil der Eigenschaften.
// ---------------------------------------------------------------------
class SetPasswordDialog : public FXDialogBox {
	FXDECLARE(SetPasswordDialog)
private:
	FXTextField *pwField, *pwConfirmField;
protected:
	SetPasswordDialog() {}
public:
	SetPasswordDialog(FXWindow* owner, const FXString& username)
		: FXDialogBox(owner, "Kennwort festlegen", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,360,0, 0,0,0,0) {

		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10);
		new FXLabel(main, "Neues Kennwort für: " + username);

		new FXLabel(main, "Neues Kennwort:");
		pwField = new FXTextField(main, 30, this, FXDialogBox::ID_ACCEPT, TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | LAYOUT_FILL_X | TEXTFIELD_PASSWD);

		new FXLabel(main, "Kennwort bestätigen:");
		pwConfirmField = new FXTextField(main, 30, this, FXDialogBox::ID_ACCEPT, TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | LAYOUT_FILL_X | TEXTFIELD_PASSWD);

		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,10,0);
		new FXFrame(btnf, LAYOUT_FILL_X);
		new FXButton(btnf, "OK", NULL, this, FXDialogBox::ID_ACCEPT,
		             BUTTON_NORMAL | BUTTON_DEFAULT | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
		new FXButton(btnf, "Abbrechen", NULL, this, FXDialogBox::ID_CANCEL,
		             BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
	}
	FXString getPassword() const { return pwField->getText(); }
	FXString getConfirm() const { return pwConfirmField->getText(); }
	virtual void create() { FXDialogBox::create(); pwField->setFocus(); }
	virtual ~SetPasswordDialog() {}
};
FXIMPLEMENT(SetPasswordDialog, FXDialogBox, NULL, 0)

// ---------------------------------------------------------------------
// Dialog "Neue Gruppe" -- Gruppenname anlegen; Mitglieder werden danach
// ueber die Eigenschaften der Gruppe verwaltet (wie im Original, wo man
// im New-Group-Dialog zwar auch schon Mitglieder hinzufuegen kann, wir
// das aber der Einfachheit halber in einem Schritt trennen).
// ---------------------------------------------------------------------
class NewGroupDialog : public FXDialogBox {
	FXDECLARE(NewGroupDialog)
private:
	FXTextField *nameField;
	CompMgmt* mgr;
protected:
	NewGroupDialog() {}
public:
	enum { ID_CREATE = FXDialogBox::ID_LAST };
	long onCreate(FXObject*, FXSelector, void*);

	NewGroupDialog(FXWindow* owner, CompMgmt* m)
		: FXDialogBox(owner, "Neue Gruppe", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,360,0, 0,0,0,0),
		  mgr(m) {
		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10);
		new FXLabel(main, "Gruppenname:");
		nameField = new FXTextField(main, 30, NULL, 0, FRAME_SUNKEN | LAYOUT_FILL_X);

		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,8,0);
		new FXFrame(btnf, LAYOUT_FILL_X);
		new FXButton(btnf, "&Erstellen", NULL, this, ID_CREATE,
		             BUTTON_NORMAL | BUTTON_DEFAULT | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
		new FXButton(btnf, "&Schließen", NULL, this, FXDialogBox::ID_CANCEL,
		             BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
	}
	void resetFields() { nameField->setText(""); nameField->setFocus(); }
	virtual ~NewGroupDialog() {}
};
FXDEFMAP(NewGroupDialog) NewGroupDialogMap[] = {
	FXMAPFUNC(SEL_COMMAND, NewGroupDialog::ID_CREATE, NewGroupDialog::onCreate),
};
FXIMPLEMENT(NewGroupDialog, FXDialogBox, NewGroupDialogMap, ARRAYNUMBER(NewGroupDialogMap))

// ---------------------------------------------------------------------
// Dialog "Neue Freigabe" -- Ordner auswaehlen, Freigabename,
// Beschreibung, Schreibschutz. Wie bei "Neuer Benutzer" bleibt der
// Dialog nach dem Erstellen offen, damit gleich mehrere Freigaben
// angelegt werden koennen.
// ---------------------------------------------------------------------
static int rightsRun(const std::vector<std::string>& args, std::string& out) {
	std::vector<FXString> a;
	for (auto& x : args) a.push_back(x.c_str());
	out.clear();
	return runAsRootCaptured(a, out);
}

// Gruppen und Benutzer der Domäne (winbind), sonst die lokalen ab UID/GID 1000.
static std::vector<rights::Entry> accounts() {
	std::vector<rights::Entry> out;
	for (bool group : { true, false }) {
		std::string raw;
		bool domain = rightsRun({ "wbinfo", group ? "-g" : "-u" }, raw) == 0;
		if (!domain) rightsRun({ "getent", group ? "group" : "passwd" }, raw);
		std::istringstream in(raw);
		for (std::string l; std::getline(in, l);) {
			if (!domain) {
				const size_t a = l.find(':'), b = a == std::string::npos ? a : l.find(':', a + 1);
				const int id = b == std::string::npos ? 0 : atoi(l.c_str() + b + 1);
				if (id < 1000 || id >= 65000) continue;
				l = l.substr(0, a);
			}
			if (l.empty() || l.back() == '$' || l.find("krbtgt") != std::string::npos) continue;
			rights::Entry e;
			e.group = group; e.name = l;
			out.push_back(e);
		}
	}
	std::sort(out.begin(), out.end(), [](const rights::Entry& a, const rights::Entry& b) { return a.group != b.group ? a.group : a.name < b.name; });
	return out;
}

class PickAccountDialog : public ice2kui::Dlg {
	std::vector<rights::Entry> all, shown;
	FXTextField* filter;
	mmc::List* list;
	void fill() {
		FXString f = filter->getText(); f.trim(); f.lower();
		shown.clear(); list->clearItems();
		for (auto& e : all) {
			FXString n = e.name.c_str(); n.lower();
			if (!f.empty() && n.find(f) < 0) continue;
			shown.push_back(e);
			list->appendItem(FXString(e.name.c_str()) + "\t" + (e.group ? "Gruppe" : "Benutzer"));
		}
		if (!shown.empty()) list->selectRow(0);
	}
public:
	rights::Entry result;
	PickAccountDialog(FXWindow* owner) : Dlg(owner, "Gruppe oder Benutzer hinzufügen"), all(accounts()) {
		FXListBox* acc = nullptr;
		okCancel([this, &acc] {
			const int i = list->currentRow();
			if (i < 0) return fail("Wählen Sie eine Gruppe oder einen Benutzer aus der Liste.");
			result = shown[i];
			result.access = level->getCurrentItem() == 0 ? rights::CHANGE : rights::READ;
			return true;
		});
		ice2kui::text(this, "&Suchen:");
		filter = ice2kui::field(this, "", 50);
		filter->setTarget(on([this] { fill(); }, SEL_CHANGED));
		list = ice2kui::listBox(this, 200, { { "Name", 250 }, { "Art", 80 } });
		FXHorizontalFrame* r = ice2kui::row(this);
		ice2kui::label(r, "&Zugriff:");
		acc = level = new FXListBox(r, NULL, 0, ice2kui::FIELD | LISTBOX_NORMAL);
		level->appendItem("Ändern (lesen, schreiben, löschen)");
		level->appendItem("Lesen");
		level->setNumVisible(2);
		focus(filter);
		fill();
	}
private:
	FXListBox* level = nullptr;
};

// Der Teil "Wer darf hinein?" in den Freigabedialogen
class RightsPanel : public FXVerticalFrame {
	mmc::List* list;
	FXListBox* others;
	FXButton *add, *change, *del;
	std::vector<std::unique_ptr<ice2kui::Act> > acts;
	FXButton* btn(FXComposite* p, const char* t, std::function<void()> f) {
		acts.emplace_back(new ice2kui::Act(f, SEL_COMMAND));
		return new FXButton(p, t, NULL, acts.back().get(), 0, ice2kui::BUTTON, 0,0,0,0, 8,8,3,3);
	}
	void fill(int sel) {
		static const char* const A[] = { "Kein Zugriff", "Lesen", "Ändern" };
		list->clearItems();
		for (auto& e : value.entries) list->appendItem(FXString(e.name.c_str()) + "\t" + A[e.access]);
		if (sel >= 0 && sel < (int)value.entries.size()) list->selectRow(sel);
		others->setCurrentItem(value.others);
	}
public:
	rights::Rights value;
	RightsPanel(FXComposite* p) : FXVerticalFrame(p, LAYOUT_FILL_X, 0,0,0,0, 0,0,4,0, 0,4) {
		new FXLabel(this, "Wer darf hinein?");
		list = ice2kui::listBox(this, 90, { { "Gruppe oder Benutzer", 250 }, { "Zugriff", 110 } });
		FXHorizontalFrame* b = new FXHorizontalFrame(this, LAYOUT_RIGHT | PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 6,0);
		add = btn(b, "&Hinzufügen...", [this] {
			PickAccountDialog d(getShell());
			if (!d.execute(PLACEMENT_OWNER)) return;
			for (size_t i = 0; i < value.entries.size(); i++) if (value.entries[i].group == d.result.group && value.entries[i].name == d.result.name) { value.entries[i] = d.result; fill((int)i); return; }
			value.entries.push_back(d.result);
			fill((int)value.entries.size() - 1);
		});
		change = btn(b, "&Lesen/Ändern", [this] {
			const int i = list->currentRow();
			if (i < 0) return;
			value.entries[i].access = value.entries[i].access == rights::CHANGE ? rights::READ : rights::CHANGE;
			fill(i);
		});
		del = btn(b, "E&ntfernen", [this] { const int i = list->currentRow(); if (i >= 0) { value.entries.erase(value.entries.begin() + i); fill(i ? i - 1 : 0); } });
		FXHorizontalFrame* o = new FXHorizontalFrame(this, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 6,0);
		new FXLabel(o, "Alle anderen angemeldeten Benutzer:", NULL, LAYOUT_CENTER_Y);
		acts.emplace_back(new ice2kui::Act([this] { value.others = others->getCurrentItem(); }, SEL_COMMAND));
		others = new FXListBox(o, acts.back().get(), 0, ice2kui::FIELD | LISTBOX_NORMAL);
		for (const char* t : { "Kein Zugriff", "Lesen", "Ändern" }) others->appendItem(t);
		others->setNumVisible(3);
		fill(0);
	}
	void set(const rights::Rights& r) { value = r; fill(0); }
	void allow(bool on) { for (FXWindow* w : std::initializer_list<FXWindow*>{ list, others, add, change, del }) { if (on) w->enable(); else w->disable(); } }
};

// Alle Benutzer der Domäne: FIRMA\domain users, auf einem Server ohne Domäne "users"
static std::string everyoneGroup() {
	for (auto& e : accounts()) {
		FXString n = e.name.c_str(); n.lower();
		if (e.group && (n.right(13) == "\\domain users" || n == "domain users" || n.right(18) == "\\domänen-benutzer")) return e.name;
	}
	return "users";
}

// Fehlt setfacl, das Paket nach Rückfrage installieren
static bool ensureAcl(FXWindow* w) {
	std::string out;
	if (rightsRun({ "sh", "-c", "command -v setfacl" }, out) == 0) return true;
	if (ice2kui::question(w, MBOX_YES_NO, "Fehlendes Paket", "Für Zugriffsrechte wird das Paket \"acl\" benötigt.\n\nJetzt installieren?") != MBOX_CLICKED_YES) return false;
	if (rightsRun({ "env", "DEBIAN_FRONTEND=noninteractive", "apt-get", "install", "-y", "acl" }, out) == 0) return true;
	ice2kui::error(w, MBOX_OK, "Fehlendes Paket", "Das Paket \"acl\" ließ sich nicht installieren:\n\n%s", out.c_str());
	return false;
}

// Legt den Ordner einer Freigabe an und setzt die Rechte. old: bestehende Freigabe.
static bool saveRights(FXWindow* w, const FXString& path, bool homes, const rights::Rights& r, const ShareInfo* old, bool all) {
	const std::string p = path.text();
	if (rights::systemPath(p)) {
		ice2kui::error(w, MBOX_OK, "Freigabe", "%s gehört zum System. Geben Sie einen eigenen Ordner frei, zum Beispiel\n/srv/daten/vertrieb.", p.c_str());
		return false;
	}
	if (!homes && r.entries.empty() && r.others == rights::NONE &&
	    ice2kui::question(w, MBOX_YES_NO, "Freigabe", "Niemand hat Zugriff auf diesen Ordner. Fügen Sie unter \"Wer darf hinein?\"\neine Gruppe hinzu.\n\nTrotzdem so speichern?") != MBOX_CLICKED_YES) return false;
	if (!ensureAcl(w)) return false;
	std::string e;
	if (!old && !homes && remote::isDir(p)) {
		// Vorhandener Ordner: Rechte nur anfassen, wenn sie sich unterscheiden
		rights::Rights now;
		if (rights::load(rightsRun, p, now, e) && now == r) return true;
	}
	if (homes ? rights::applyHomes(rightsRun, p, everyoneGroup(), e) : rights::apply(rightsRun, p, r, all, r.others == rights::NONE ? std::string() : everyoneGroup(), e)) return true;
	ice2kui::error(w, MBOX_OK, "Freigabe", "Die Zugriffsrechte ließen sich nicht setzen:\n\n%s", e.c_str());
	return false;
}

class NewShareDialog : public FXDialogBox {
	FXDECLARE(NewShareDialog)
private:
	FXTextField *pathField, *nameField, *commentField;
	FXCheckButton *readOnlyCheck, *homesCheck;
	RightsPanel* who;
	CompMgmt* mgr;
protected:
	NewShareDialog() {}
public:
	enum { ID_BROWSE = FXDialogBox::ID_LAST, ID_CREATE, ID_HOMES, ID_PATH };
	long onHomes(FXObject*, FXSelector, void*) { who->allow(!homesCheck->getCheck()); return 1; }
	// Gibt es den Ordner schon, seine jetzigen Rechte zeigen
	long onPath(FXObject*, FXSelector, void*) {
		FXString p = pathField->getText(); p.trim();
		std::string e;
		rights::Rights r;
		if (!rights::systemPath(p.text()) && remote::isDir(p.text()) && rights::load(rightsRun, p.text(), r, e)) who->set(r);
		return 1;
	}
	long onBrowse(FXObject*, FXSelector, void*) {
		FXString picked = FXDirDialog::getOpenDirectory(this, "Ordner auswählen", FXStat::isDirectory("/srv") ? FXString("/srv") : FXSystem::getHomeDirectory());
		if (!picked.empty()) {
			pathField->setText(picked);
			onPath(NULL, 0, NULL);
			if (nameField->getText().empty()) {
				FXString base = picked;
				int slash = base.rfind('/');
				if (slash >= 0) base = base.mid(slash + 1, base.length() - slash - 1);
				nameField->setText(base);
			}
		}
		return 1;
	}
	long onCreate(FXObject*, FXSelector, void*);

	NewShareDialog(FXWindow* owner, CompMgmt* m)
		: FXDialogBox(owner, "Neue Freigabe", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,420,0, 0,0,0,0),
		  mgr(m) {
		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10);
		new FXLabel(main, "Ordnerpfad (wird angelegt, wenn es ihn noch nicht gibt):");
		FXHorizontalFrame* pf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
		pathField = new FXTextField(pf, 30, this, ID_PATH, FRAME_SUNKEN | LAYOUT_FILL_X);
		new FXButton(pf, "&Durchsuchen...", NULL, this, ID_BROWSE, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK);
		new FXLabel(main, "Freigabename:");
		nameField = new FXTextField(main, 30, NULL, 0, FRAME_SUNKEN | LAYOUT_FILL_X);
		new FXLabel(main, "Beschreibung:");
		commentField = new FXTextField(main, 30, NULL, 0, FRAME_SUNKEN | LAYOUT_FILL_X);
		who = new RightsPanel(main);
		readOnlyCheck = new FXCheckButton(main, "Schreibgeschützt (für alle, auch mit dem Recht \"Ändern\")");
		homesCheck = new FXCheckButton(main, HOMES_LABEL, this, ID_HOMES, CHECKBUTTON_NORMAL | JUSTIFY_LEFT);

		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,8,0);
		new FXFrame(btnf, LAYOUT_FILL_X);
		new FXButton(btnf, "&Erstellen", NULL, this, ID_CREATE,
		             BUTTON_NORMAL | BUTTON_DEFAULT | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
		new FXButton(btnf, "&Schließen", NULL, this, FXDialogBox::ID_CANCEL,
		             BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
	}
	virtual void create() { FXDialogBox::create(); pathField->setFocus(); }
	void resetFields() { pathField->setText(""); nameField->setText(""); commentField->setText(""); readOnlyCheck->setCheck(false); homesCheck->setCheck(false); who->set(rights::Rights()); who->allow(true); pathField->setFocus(); }
	virtual ~NewShareDialog() {}
};
FXDEFMAP(NewShareDialog) NewShareDialogMap[] = {
	FXMAPFUNC(SEL_COMMAND, NewShareDialog::ID_BROWSE, NewShareDialog::onBrowse),
	FXMAPFUNC(SEL_COMMAND, NewShareDialog::ID_CREATE, NewShareDialog::onCreate),
	FXMAPFUNC(SEL_COMMAND, NewShareDialog::ID_HOMES, NewShareDialog::onHomes),
	FXMAPFUNC(SEL_COMMAND, NewShareDialog::ID_PATH, NewShareDialog::onPath),
};
FXIMPLEMENT(NewShareDialog, FXDialogBox, NewShareDialogMap, ARRAYNUMBER(NewShareDialogMap))

// ---------------------------------------------------------------------
// Dialog "Eigenschaften" einer Freigabe -- Ordnerpfad/Beschreibung/
// Schreibschutz bearbeiten (Freigabename selbst bleibt fest, wie im
// Original -- dafuer muesste man die Freigabe aufheben und neu anlegen).
// ---------------------------------------------------------------------
class SharePropertiesDialog : public FXDialogBox {
	FXDECLARE(SharePropertiesDialog)
private:
	FXTextField *pathField, *commentField;
	FXCheckButton *readOnlyCheck, *homesCheck, *allCheck;
	FXString shareName;
	RightsPanel* who;
	rights::Rights before;
	bool known = false;
protected:
	SharePropertiesDialog() {}
public:
	SharePropertiesDialog(FXWindow* owner, const ShareInfo& s)
		: FXDialogBox(owner, "Eigenschaften von " + s.name, DECOR_TITLE | DECOR_BORDER, 0,0,420,0),
		  shareName(s.name) {
		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10);
		new FXLabel(main, "Freigabename: " + s.name);
		new FXLabel(main, "Ordnerpfad:");
		pathField = new FXTextField(main, 30, NULL, 0, FRAME_SUNKEN | LAYOUT_FILL_X);
		pathField->setText(s.path);
		new FXLabel(main, "Beschreibung:");
		commentField = new FXTextField(main, 30, NULL, 0, FRAME_SUNKEN | LAYOUT_FILL_X);
		commentField->setText(s.comment);
		who = new RightsPanel(main);
		allCheck = new FXCheckButton(main, s.homes ? "Vorhandene Basisordner ihren Benutzern übereignen" : "Auch für vorhandene Dateien und Unterordner übernehmen");
		std::string e;
		known = !s.homes && !rights::systemPath(s.path.text()) && rights::load(rightsRun, s.path.text(), before, e);
		if (known) who->set(before);
		else { who->allow(false); if (!s.homes) allCheck->disable(); }
		readOnlyCheck = new FXCheckButton(main, "Schreibgeschützt");
		readOnlyCheck->setCheck(s.readOnly);
		homesCheck = new FXCheckButton(main, HOMES_LABEL, NULL, 0, CHECKBUTTON_NORMAL | JUSTIFY_LEFT);
		homesCheck->setCheck(s.homes);
		if (s.preexec) homesCheck->disable();   // die Freigabe ruft schon ein eigenes Skript auf

		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,10,0);
		new FXFrame(btnf, LAYOUT_FILL_X);
		new FXButton(btnf, "OK", NULL, this, FXDialogBox::ID_ACCEPT, BUTTON_NORMAL | BUTTON_DEFAULT | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
		new FXButton(btnf, "Abbrechen", NULL, this, FXDialogBox::ID_CANCEL, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
	}
	FXString getPath() const { return pathField->getText(); }
	FXString getComment() const { return commentField->getText(); }
	bool getReadOnly() const { return readOnlyCheck->getCheck(); }
	bool getHomes() const { return homesCheck->getCheck(); }
	bool rightsChanged() const { return known && (allCheck->getCheck() || !(who->value == before)); }
	const rights::Rights& getRights() const { return who->value; }
	bool getAll() const { return allCheck->getCheck(); }
	virtual ~SharePropertiesDialog() {}
};
FXIMPLEMENT(SharePropertiesDialog, FXDialogBox, NULL, 0)

// ---------------------------------------------------------------------
// Dialog "Eigenschaften" einer Gruppe -- Mitgliederliste mit
// Hinzufuegen/Entfernen, wie im Original.
// ---------------------------------------------------------------------
class GroupPropertiesDialog : public FXDialogBox {
	FXDECLARE(GroupPropertiesDialog)
private:
	FXList* memberList;
	FXTextField* addField;
public:
	enum { ID_ADDMEMBER = FXDialogBox::ID_LAST, ID_REMOVEMEMBER };
	long onAddMember(FXObject*, FXSelector, void*) {
		FXString name = addField->getText().trim();
		if (name.empty()) return 1;
		for (int i = 0; i < memberList->getNumItems(); ++i) {
			if (memberList->getItemText(i) == name) return 1; // schon drin
		}
		memberList->appendItem(name);
		addField->setText("");
		addField->setFocus();
		return 1;
	}
	long onRemoveMember(FXObject*, FXSelector, void*) {
		int sel = memberList->getCurrentItem();
		if (sel >= 0) memberList->removeItem(sel);
		return 1;
	}
protected:
	GroupPropertiesDialog() {}
public:
	GroupPropertiesDialog(FXWindow* owner, const GroupInfo& g)
		: FXDialogBox(owner, "Eigenschaften von " + g.groupname, DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,360,380, 0,0,0,0) {

		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10);
		new FXLabel(main, "Gruppenname: " + g.groupname);
		new FXLabel(main, "Mitglieder:");

		memberList = new FXList(main, NULL, 0, LISTBOX_NORMAL | FRAME_SUNKEN | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		for (auto& m : g.members) memberList->appendItem(m);

		FXHorizontalFrame* addf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
		addField = new FXTextField(addf, 20, NULL, 0, FRAME_SUNKEN | LAYOUT_FILL_X);
		new FXButton(addf, "&Hinzufügen", NULL, this, ID_ADDMEMBER, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK);
		new FXButton(addf, "&Entfernen", NULL, this, ID_REMOVEMEMBER, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK);

		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,10,0);
		new FXFrame(btnf, LAYOUT_FILL_X);
		new FXButton(btnf, "OK", NULL, this, FXDialogBox::ID_ACCEPT,
		             BUTTON_NORMAL | BUTTON_DEFAULT | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
		new FXButton(btnf, "Abbrechen", NULL, this, FXDialogBox::ID_CANCEL,
		             BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
	}
	std::vector<FXString> getMembers() const {
		std::vector<FXString> out;
		for (int i = 0; i < memberList->getNumItems(); ++i) out.push_back(memberList->getItemText(i));
		return out;
	}
	virtual ~GroupPropertiesDialog() {}
};
FXDEFMAP(GroupPropertiesDialog) GroupPropertiesDialogMap[] = {
	FXMAPFUNC(SEL_COMMAND, GroupPropertiesDialog::ID_ADDMEMBER, GroupPropertiesDialog::onAddMember),
	FXMAPFUNC(SEL_COMMAND, GroupPropertiesDialog::ID_REMOVEMEMBER, GroupPropertiesDialog::onRemoveMember),
};
FXIMPLEMENT(GroupPropertiesDialog, FXDialogBox, GroupPropertiesDialogMap, ARRAYNUMBER(GroupPropertiesDialogMap))

// ---------------------------------------------------------------------
// Hauptfenster
// ---------------------------------------------------------------------

// Ist ein Programm im PATH? (für die Zweige unter "Dienste und Anwendungen")
static bool programInstalled(const char* name) {
	const char* env = getenv("PATH");
	std::string path = env ? env : "/usr/local/bin:/usr/bin:/bin";
	size_t pos = 0;
	while (pos <= path.size()) {
		size_t end = path.find(':', pos);
		if (end == std::string::npos) end = path.size();
		std::string dir = path.substr(pos, end - pos);
		if (!dir.empty() && remote::access((dir + "/" + name).c_str(), X_OK) == 0) return true;
		pos = end + 1;
	}
	return false;
}

// Erste IPv4-Adresse außer 127.x -- für "server [192.168.0.1]" wie im
// DHCP-Snap-In.
static FXString primaryAddress() {
	for (auto& a : remote::addresses()) if (a.compare(0, 4, "127.") != 0) return a.c_str();
	return "127.0.0.1";
}

static int nfsRunner(const std::vector<std::string>& args, const std::string& input, std::string& out);

enum NodeKind { NK_NONE, NK_USERS, NK_GROUPS, NK_SHARES, NK_SESSIONS, NK_OPENFILES, NK_NFS, NK_NFSCLIENTS, NK_SERVICES, NK_SNAPIN };

class CompMgmt : public FXMainWindow {
	FXDECLARE(CompMgmt)
private:
	FXDockSite* topdock;
	FXHorizontalFrame* statusbarcont;
	FXLabel* statuslbl;

	FXToolBarShell* mbshell;
	FXMenuBar* menubar;
	FXMenuPane *konsolemenu, *fenstermenu, *hilfemenu;

	FXToolBarShell* tbshell;
	FXToolBar* toolbar;

	FXSplitter* splitter;
	FXTreeList* tree;
	mmc::List* list;
	mmc::Console* console = NULL;
	void treeMenu(FXMenuPane* menu);
	void listMenu(FXMenuPane* menu);

	FXTreeItem *rootItem, *sysToolsItem, *lugItem, *usersItem, *groupsItem;
	FXTreeItem *eventViewerItem = NULL, *appLogItem = NULL, *secLogItem = NULL, *sysLogItem = NULL;
	EvtPanel* evtPanel = NULL;
	DiskPanel* diskPanel = NULL;
	FXTreeItem *storageItem = NULL, *diskItem = NULL;
	bool eventsLoaded = false;
	FXTreeItem *sharedFoldersItem, *sharesItem, *sessionsItem, *openFilesItem, *nfsItem, *nfsClientsItem;
	FXTreeItem *svcAppsItem, *servicesItem;
	FXSwitcher* rightPane;   // 0 = normale Liste, 1 = Dienste-Ansicht, 2 = Ereignisanzeige
	SvcPanel* svcPanel;
	std::vector<UserInfo> users;
	std::vector<GroupInfo> groups;
	std::vector<ShareInfo> shares;
	std::vector<SessionInfo> sessions;
	std::vector<OpenFileInfo> openFiles;
	std::vector<nfs::Export> nfsExports;

	FXIcon *icoRoot, *icoFolder, *icoUser, *icoUsers, *icoKey;
	// Symbole der Original-Snap-Ins (aus einem Bildschirmfoto der deutschen
	// Windows-2000-Computerverwaltung ausgeschnitten).
	FXIcon *icoSystem, *icoEventVwr, *icoEvtLog, *icoShared, *icoLusr, *icoStorage, *icoDisk,
	       *icoSvcApps, *icoServices, *icoDhcp, *icoDns, *icoDnsServer, *icoRras;
	// Weitere Dienste unter "Dienste und Anwendungen" -- wie im Original
	// nur, wenn sie installiert sind. Sie öffnen das jeweilige Programm.
	struct SnapIn { FXTreeItem* item; FXString program, title, serverLine; FXIcon* listIcon; };
	std::vector<SnapIn> snapIns;
	const SnapIn* currentSnapIn = NULL;

	NodeKind currentNodeKind;
	FXString contextUserName, contextGroupName, contextShareName;
	int contextRow = -1;
	bool isDC;
	bool sambaErrorShown = false, nfsAsked = false;
	FXLabel* dcNoticeLabel;

protected:
	CompMgmt() {}
public:
	enum { ID_TREE = FXMainWindow::ID_LAST, ID_LIST, ID_REFRESH, ID_ABOUT,
	       ID_NEWUSER, ID_NEWGROUP, ID_USERPROPS, ID_SETPASSWORD, ID_DELETEUSER,
	       ID_GROUPPROPS, ID_DELETEGROUP, ID_NEWSHARE, ID_SHAREPROPS, ID_DELETESHARE, ID_OPENSNAPIN,
	       ID_RENAMEUSER, ID_RENAMEGROUP, ID_CLOSESESSION, ID_CLOSEALLSESSIONS, ID_CLOSEFILE, ID_CLOSEALLFILES, ID_EVTCHANGED, ID_SHADOW, ID_VERSIONS, ID_SHAREVERSIONS,
	       ID_NEWNFS, ID_NFSPROPS, ID_DELETENFS, ID_SMBSETTINGS, ID_SMBSHARE };

	long onTreeChanged(FXObject*, FXSelector, void*);
	bool checkSamba();
	bool checkNfs();
	void saveNfs(const nfs::Export& e, bool remove);
	long onNfs(FXObject*, FXSelector, void*);
	long onTreeRightClick(FXObject*, FXSelector, void*);
	long onOpenSnapIn(FXObject*, FXSelector, void*);
	long onListDouble(FXObject*, FXSelector, void*);
	long onListRightClick(FXObject*, FXSelector, void*);
	long onRefresh(FXObject*, FXSelector, void*);
	long onAbout(FXObject*, FXSelector, void*);
	long onShadow(FXObject*, FXSelector, void*) { shadow::configureDialog(this); return 1; }
	long onVersions(FXObject*, FXSelector, void*) { shadow::versionsBrowser(this); return 1; }
	long onShareVersions(FXObject*, FXSelector, void*) {
		for (auto& s : shares) if (s.name == contextShareName) { shadow::versionsBrowser(this, s.path.text()); break; }
		return 1;
	}
	long onSmbSettings(FXObject*, FXSelector sel, void*) {
		if (!haops::open(getApp(), haops::Dialog::SMB, FXSELID(sel)==ID_SMBSHARE ? contextShareName.text() : ""))
            ice2kui::warning(this, MBOX_OK, "SMB-Einstellungen", "Das Paket ice2k-cli ist auf diesem Computer nicht installiert.");
		return 1;
	}
	long onNewUser(FXObject*, FXSelector, void*);
	long onNewGroup(FXObject*, FXSelector, void*);
	long onUserProperties(FXObject*, FXSelector, void*);
	long onSetPassword(FXObject*, FXSelector, void*);
	long onDeleteUser(FXObject*, FXSelector, void*);
	long onGroupProperties(FXObject*, FXSelector, void*);
	long onDeleteGroup(FXObject*, FXSelector, void*);
	long onNewShare(FXObject*, FXSelector, void*);
	long onShareProperties(FXObject*, FXSelector, void*);
	long onDeleteShare(FXObject*, FXSelector, void*);
	long onEvtChanged(FXObject*, FXSelector, void*) { statuslbl->setText(evtPanel->statusText()); return 1; }
	long onRename(FXObject*, FXSelector, void*);
	long onCloseSession(FXObject*, FXSelector, void*);
	long onCloseFile(FXObject*, FXSelector, void*);

	CompMgmt(FXApp* a);
	void loadAll();
	void showListFor(NodeKind kind);
	bool createUser(const FXString& username, const FXString& fullName, const FXString& desc,
	                const FXString& password, bool disabled, FXString& errorMsg);
	bool createGroup(const FXString& groupname, FXString& errorMsg);
	virtual void create();
	virtual ~CompMgmt() {}
};

FXDEFMAP(CompMgmt) CompMgmtMap[] = {
	FXMAPFUNC(SEL_CHANGED, CompMgmt::ID_TREE, CompMgmt::onTreeChanged),
	FXMAPFUNC(SEL_RIGHTBUTTONPRESS, CompMgmt::ID_TREE, CompMgmt::onTreeRightClick),
	FXMAPFUNC(SEL_RIGHTBUTTONPRESS, CompMgmt::ID_LIST, CompMgmt::onListRightClick),
	FXMAPFUNC(SEL_COMMAND, CompMgmt::ID_OPENSNAPIN, CompMgmt::onOpenSnapIn),
	FXMAPFUNC(SEL_DOUBLECLICKED, CompMgmt::ID_LIST, CompMgmt::onListDouble),
	FXMAPFUNC(SEL_COMMAND, CompMgmt::ID_REFRESH, CompMgmt::onRefresh),
	FXMAPFUNC(SEL_COMMAND, CompMgmt::ID_ABOUT, CompMgmt::onAbout),
	FXMAPFUNC(SEL_COMMAND, CompMgmt::ID_SHADOW, CompMgmt::onShadow),
	FXMAPFUNC(SEL_COMMAND, CompMgmt::ID_VERSIONS, CompMgmt::onVersions),
	FXMAPFUNC(SEL_COMMAND, CompMgmt::ID_SHAREVERSIONS, CompMgmt::onShareVersions),
	FXMAPFUNC(SEL_COMMAND, CompMgmt::ID_SMBSETTINGS, CompMgmt::onSmbSettings),
	FXMAPFUNC(SEL_COMMAND, CompMgmt::ID_SMBSHARE, CompMgmt::onSmbSettings),
	FXMAPFUNC(SEL_COMMAND, CompMgmt::ID_NEWUSER, CompMgmt::onNewUser),
	FXMAPFUNC(SEL_COMMAND, CompMgmt::ID_NEWGROUP, CompMgmt::onNewGroup),
	FXMAPFUNC(SEL_COMMAND, CompMgmt::ID_USERPROPS, CompMgmt::onUserProperties),
	FXMAPFUNC(SEL_COMMAND, CompMgmt::ID_SETPASSWORD, CompMgmt::onSetPassword),
	FXMAPFUNC(SEL_COMMAND, CompMgmt::ID_DELETEUSER, CompMgmt::onDeleteUser),
	FXMAPFUNC(SEL_COMMAND, CompMgmt::ID_GROUPPROPS, CompMgmt::onGroupProperties),
	FXMAPFUNC(SEL_COMMAND, CompMgmt::ID_DELETEGROUP, CompMgmt::onDeleteGroup),
	FXMAPFUNC(SEL_COMMAND, CompMgmt::ID_NEWSHARE, CompMgmt::onNewShare),
	FXMAPFUNC(SEL_COMMAND, CompMgmt::ID_SHAREPROPS, CompMgmt::onShareProperties),
	FXMAPFUNC(SEL_COMMAND, CompMgmt::ID_DELETESHARE, CompMgmt::onDeleteShare),
	FXMAPFUNCS(SEL_COMMAND, CompMgmt::ID_RENAMEUSER, CompMgmt::ID_RENAMEGROUP, CompMgmt::onRename),
	FXMAPFUNCS(SEL_COMMAND, CompMgmt::ID_CLOSESESSION, CompMgmt::ID_CLOSEALLSESSIONS, CompMgmt::onCloseSession),
	FXMAPFUNCS(SEL_COMMAND, CompMgmt::ID_CLOSEFILE, CompMgmt::ID_CLOSEALLFILES, CompMgmt::onCloseFile),
	FXMAPFUNCS(SEL_COMMAND, CompMgmt::ID_NEWNFS, CompMgmt::ID_DELETENFS, CompMgmt::onNfs),
	FXMAPFUNC(SEL_CHANGED, CompMgmt::ID_EVTCHANGED, CompMgmt::onEvtChanged),
};
FXIMPLEMENT(CompMgmt, FXMainWindow, CompMgmtMap, ARRAYNUMBER(CompMgmtMap))

static void setListColumns(FXIconList* list, std::vector<std::pair<FXString,int>> cols) {
	while (list->getNumHeaders() > 0) list->removeHeader(0);
	for (auto& c : cols) list->appendHeader(c.first, NULL, c.second);
}

CompMgmt::CompMgmt(FXApp* a)
	: FXMainWindow(a, "Computerverwaltung", NULL, NULL, DECOR_ALL, 0, 0, 820, 480, 0,0,0,0,0,0),
	  currentNodeKind(NK_NONE) {

	isDC = isDomainController();

	topdock = new FXDockSite(this, FRAME_SUNKEN | DOCKSITE_NO_WRAP | LAYOUT_SIDE_TOP | LAYOUT_FILL_X);

	statusbarcont = new FXHorizontalFrame(this, JUSTIFY_LEFT | LAYOUT_FILL_X | LAYOUT_SIDE_BOTTOM,
	                                       0,0,0,0, 0,1,2,0,2,2);
	statuslbl = new FXLabel(statusbarcont, " ", NULL,
	                         LABEL_NORMAL | FRAME_SUNKEN | LAYOUT_FILL_X | JUSTIFY_LEFT, 0,0,0,0, 1,1,1,1);

	mbshell = new FXToolBarShell(this, FRAME_SUNKEN);
	menubar = new FXMenuBar(topdock, mbshell,
	                         LAYOUT_DOCK_SAME | LAYOUT_SIDE_TOP | LAYOUT_FILL_Y | FRAME_RAISED,
	                         0,0,0,0, 2,6,2,2, 4,4);
	new FXToolBarGrip(menubar, menubar, FXMenuBar::ID_TOOLBARGRIP, TOOLBARGRIP_SINGLE, 0,0,0,0, 0,2,0,0);

	konsolemenu = new FXMenuPane(this);
	new FXMenuTitle(menubar, "&Konsole", NULL, konsolemenu);
	new FXMenuCommand(konsolemenu, "&Beenden", NULL, getApp(), FXApp::ID_QUIT);

	console = new mmc::Console(this, ID_REFRESH, ID_ABOUT);
	console->canConnect = true;
	console->treeMenu = [this](FXMenuPane* m) { treeMenu(m); };
	console->listMenu = [this](FXMenuPane* m) { listMenu(m); };
	console->deleteNames = { "Freigabe aufheben" };
	// Rechts steht je nach Knoten eine andere Liste.
	console->activeList = [this]() -> mmc::List* {
		switch (rightPane->getCurrent()) {
		case 0: return list;
		case 1: return svcPanel->listWidget();
		case 2: return evtPanel->listWidget();
		}
		return NULL;
	};
	new FXMenuTitle(menubar, "V&organg", NULL, console->actionMenu());
	new FXMenuTitle(menubar, "&Ansicht", NULL, console->viewPane());

	fenstermenu = new FXMenuPane(this);
	new FXMenuTitle(menubar, "&Fenster", NULL, fenstermenu);
	console->fillWindowMenu(fenstermenu);

	hilfemenu = new FXMenuPane(this);
	new FXMenuTitle(menubar, "&?", NULL, hilfemenu);
	new FXMenuCommand(hilfemenu, "&Info...", NULL, this, ID_ABOUT);

	tbshell = new FXToolBarShell(this, FRAME_SUNKEN);
	toolbar = new FXToolBar(topdock, tbshell,
	                         LAYOUT_FILL_Y | LAYOUT_DOCK_SAME | LAYOUT_SIDE_TOP | FRAME_RAISED,
	                         0,0,0,0, 0,5,0,0, 1,1);
	new FXToolBarGrip(toolbar, toolbar, FXToolBar::ID_TOOLBARGRIP, TOOLBARGRIP_SINGLE, 0,0,0,0, 2,3,2,2);

	console->toolbar(toolbar);

	new FXSeparator(this, SEPARATOR_NONE|LAYOUT_FIX_HEIGHT, 0,0,0,2);

	dcNoticeLabel = new FXLabel(this,
		"Dieser Server ist ein Domänencontroller. Netzwerk-Anmeldekonten werden über \"Active Directory-Benutzer und -Computer\" verwaltet. Lokale Linux-Benutzerkonten (z.B. für SSH-Zugang) lassen sich hier weiterhin vollständig anlegen/bearbeiten/löschen -- nur die Samba-Netzwerkfreigabe-Anbindung ist deaktiviert.",
		NULL, LABEL_NORMAL | FRAME_SUNKEN | LAYOUT_FILL_X | JUSTIFY_LEFT, 0,0,0,0, 6,6,4,4);
	dcNoticeLabel->setBackColor(FXRGB(255, 250, 205));
	if (!isDC) dcNoticeLabel->hide();

	splitter = new FXSplitter(this, LAYOUT_FILL_X|LAYOUT_FILL_Y|SPLITTER_TRACKING);

	FXPacker* treeframe = new FXPacker(splitter, FRAME_NORMAL|LAYOUT_FILL_Y, 0,0,270,0, 0,0,0,0);
	tree = new FXTreeList(treeframe, this, ID_TREE,
	                       SCROLLERS_DONT_TRACK|FRAME_NORMAL|LAYOUT_FILL_X|LAYOUT_FILL_Y|
	                       TREELIST_SHOWS_BOXES|TREELIST_SHOWS_LINES|TREELIST_BROWSESELECT|TREELIST_ROOT_BOXES);

	FXPacker* listframe = new FXPacker(splitter, FRAME_NORMAL|LAYOUT_FILL_Y|LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
	// Die rechte Haelfte zeigt entweder die gewohnte Liste oder -- im
	// Zweig "Dienste und Anwendungen" -- dasselbe SvcPanel, das auch das
	// eigenstaendige "Dienste"-Programm verwendet.
	rightPane = new FXSwitcher(listframe, LAYOUT_FILL_X|LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	list = new mmc::List(rightPane, this, ID_LIST, LAYOUT_FILL_X|LAYOUT_FILL_Y|FRAME_NORMAL);
	console->attach(tree, treeframe, list);
	console->part("Standardsym&bolleiste", toolbar);
	console->part("&Statusleiste", statusbarcont);

	icoFolder = new FXPNGIcon(getApp(), resico_folder, IMAGE_NEAREST); icoFolder->create();
	icoUser = new FXPNGIcon(getApp(), resico_user, IMAGE_NEAREST); icoUser->create();
	icoUsers = new FXPNGIcon(getApp(), resico_users, IMAGE_NEAREST); icoUsers->create();
	icoKey = new FXPNGIcon(getApp(), resico_key, IMAGE_NEAREST); icoKey->create();

	auto png = [&](const unsigned char* data) { FXIcon* i = new FXPNGIcon(getApp(), data, IMAGE_NEAREST); i->create(); return i; };
	icoRoot = png(resico_cm_root);
	icoSystem = png(resico_cm_system);
	icoEventVwr = png(resico_cm_eventvwr);
	icoEvtLog = png(resico_cm_evtlog);
	icoShared = png(resico_cm_sharedfolders);
	// Auf einem Domänencontroller trägt das Snap-In im Original das rote
	// Kreuz (lokale Konten gesperrt). Das Symbol ohne Kreuz stammt nicht
	// aus dem Original.
	icoLusr = isDC ? png(resico_cm_lusrmgr_dc) : icoUsers;
	icoStorage = png(resico_cm_storage);
	icoDisk = png(resico_cm_diskmgmt);
	icoSvcApps = png(resico_cm_svcapps);
	icoServices = png(resico_cm_services);
	icoDhcp = png(resico_cm_dhcp);
	icoDns = png(resico_cm_dns);
	icoDnsServer = png(resico_cm_dns_server);
	icoRras = png(resico_cm_rras);

	// Baum wie in der deutschen Computerverwaltung von Windows 2000:
	// "System", "Datenspeicher", "Dienste und Anwendungen" -- jeweils in der
	// Reihenfolge des Originals, soweit es die Zweige hier gibt.
	rootItem = tree->appendItem(0, remote::label("Computerverwaltung").c_str(), icoRoot, icoRoot);
	sysToolsItem = tree->appendItem(rootItem, "System", icoSystem, icoSystem);
	eventViewerItem = tree->appendItem(sysToolsItem, "Ereignisanzeige", icoEventVwr, icoEventVwr);
	appLogItem = tree->appendItem(eventViewerItem, "Anwendung", icoEvtLog, icoEvtLog);
	secLogItem = tree->appendItem(eventViewerItem, "Sicherheit", icoEvtLog, icoEvtLog);
	sysLogItem = tree->appendItem(eventViewerItem, "System", icoEvtLog, icoEvtLog);
	sharedFoldersItem = tree->appendItem(sysToolsItem, "Freigegebene Ordner", icoShared, icoShared);
	sharesItem = tree->appendItem(sharedFoldersItem, "Freigaben", icoFolder, icoFolder);
	sessionsItem = tree->appendItem(sharedFoldersItem, "Sitzungen", icoFolder, icoFolder);
	openFilesItem = tree->appendItem(sharedFoldersItem, "Geöffnete Dateien", icoFolder, icoFolder);
	// Zusatz: unter Windows ein eigenes Snap-In (Dienste für UNIX bzw.
	// "Microsoft-Dienste für NFS")
	nfsItem = tree->appendItem(sharedFoldersItem, "NFS-Freigaben", icoFolder, icoFolder);
	nfsClientsItem = tree->appendItem(sharedFoldersItem, "NFS-Clients", icoFolder, icoFolder);
	lugItem = tree->appendItem(sysToolsItem, "Lokale Benutzer und Gruppen", icoLusr, icoLusr);
	usersItem = tree->appendItem(lugItem, "Benutzer", icoFolder, icoFolder);
	groupsItem = tree->appendItem(lugItem, "Gruppen", icoFolder, icoFolder);
	storageItem = tree->appendItem(rootItem, "Datenspeicher", icoStorage, icoStorage);
	diskItem = tree->appendItem(storageItem, "Datenträgerverwaltung", icoDisk, icoDisk);
	svcAppsItem = tree->appendItem(rootItem, "Dienste und Anwendungen", icoSvcApps, icoSvcApps);
	// Reihenfolge wie im Original: DHCP, (Telefonie, WMI-Steuerung),
	// Dienste, (Indexdienst), DNS, (Internet-Informationsdienste), Routing
	// und RAS.
	char host[256] = "localhost";
	snprintf(host, sizeof(host), "%s", remote::hostname().c_str());
	FXString hostUpper = FXString(host).upper();
	auto addSnapIn = [&](const char* program, const char* title, FXIcon* ico, FXIcon* listIcon, const FXString& line, FXTreeItem* parent = nullptr) {
		if (!programInstalled(program)) return;
		SnapIn si;
		si.item = tree->appendItem(parent ? parent : svcAppsItem, title, ico, ico);
		si.program = program;
		si.title = title;
		si.serverLine = line;
		si.listIcon = listIcon;
		snapIns.push_back(si);
	};
	addSnapIn("dhcpmgr", "DHCP", icoDhcp, icoDhcp, FXString(host) + " [" + primaryAddress() + "]");
	servicesItem = tree->appendItem(svcAppsItem, "Dienste", icoServices, icoServices);
	addSnapIn("dnsmgr", "DNS", icoDns, icoDnsServer, hostUpper);
	addSnapIn("rras", "Routing und RAS", icoRras, icoRras, hostUpper + (remote::active() ? "" : " (lokal)"));
	svcPanel = new SvcPanel(rightPane, icoKey);
	svcPanel->setConsole(console);
	// Dieselbe Ereignisansicht wie im eigenen Programm (common/evt).
	evtPanel = new EvtPanel(rightPane);
	evtPanel->setConsole(console);
	evtPanel->setTarget(this);
	evtPanel->setSelector(ID_EVTCHANGED);
	console->viewMenu = [this](FXMenuPane* m) { if (rightPane->getCurrent() == 2) evtPanel->fillViewMenu(m); };
	diskPanel = new DiskPanel(rightPane);   // Seite 3
	tree->expandTree(rootItem);
	tree->expandTree(sysToolsItem);
	tree->expandTree(storageItem);
	tree->expandTree(svcAppsItem);

	loadAll();
}

void CompMgmt::loadAll() {
	users = parseUsers();
	groups = parseGroups();
	shares = parseShares();
}

void CompMgmt::showListFor(NodeKind kind) {
	currentNodeKind = kind;
	if (kind == NK_SERVICES) {
		// Eigene Ansicht -- die gemeinsame Liste bleibt unberuehrt.
		rightPane->setCurrent(1);
		svcPanel->reload();
		return;
	}
	rightPane->setCurrent(0);
	list->clearItems();
	if (kind == NK_USERS) {
		setListColumns(list, { {"Name", 140}, {"Vollständiger Name", 180}, {"Beschreibung", 220} });
		for (auto& u : users) {
			FXString name = u.locked ? (u.username + " (deaktiviert)") : u.username;
			FXString txt = name + "\t" + u.fullName + "\t" + u.description;
			list->appendItem(txt, icoUser, icoUser);
		}
	} else if (kind == NK_GROUPS) {
		setListColumns(list, { {"Name", 180}, {"Beschreibung", 260} });
		for (auto& g : groups) {
			FXString txt = g.groupname + "\t";
			list->appendItem(txt, icoUsers, icoUsers);
		}
	} else if (kind == NK_SHARES) {
		shares = parseShares();
		setListColumns(list, { {"Freigabename", 140}, {"Ordnerpfad", 220}, {"Beschreibung", 200} });
		for (auto& s : shares) {
			FXString txt = s.name + "\t" + s.path + "\t" + s.comment;
			list->appendItem(txt, icoFolder, icoFolder);
		}
	} else if (kind == NK_SESSIONS) {
		sessions = parseSessions();
		setListColumns(list, { {"Benutzer", 140}, {"Computer", 160}, {"Freigaben", 160}, {"Protokoll", 100} });
		for (auto& s : sessions) {
			FXString txt = s.username + "\t" + s.remoteMachine + "\t" + s.shares + "\t" + s.dialect;
			list->appendItem(txt, icoUser, icoUser);
		}
	} else if (kind == NK_OPENFILES) {
		shares = parseShares();
		openFiles = parseOpenFiles(shares);
		setListColumns(list, { {"Geöffnete Datei", 240}, {"Benutzer", 140}, {"Freigabe", 140} });
		for (auto& o : openFiles) {
			FXString txt = o.path + "\t" + o.username + "\t" + o.share;
			list->appendItem(txt, icoFolder, icoFolder);
		}
	} else if (kind == NK_NFS) {
		std::string error;
		if (!nfs::load(nfsRunner, nfsExports, error) && !error.empty()) ice2kui::error(this, MBOX_OK, "NFS-Freigaben", "Die Freigaben können nicht gelesen werden:\n\n%s", error.c_str());
		setListColumns(list, { {"Ordnerpfad", 240}, {"Computer und Netze", 240}, {"Zugriff", 160} });
		for (auto& e : nfsExports) {
			std::string hosts;
			int rw = 0;
			for (auto& c : e.clients) { hosts += (hosts.empty() ? "" : ", ") + (c.host == "*" ? std::string("alle") : c.host); rw += c.writable(); }
			list->appendItem((e.path + "\t" + hosts + "\t" + (rw == 0 ? "Nur lesen" : rw == (int)e.clients.size() ? "Lesen und schreiben" : "Unterschiedlich")).c_str(), icoFolder, icoFolder);
		}
		statuslbl->setText(FXStringFormat("%d NFS-Freigabe(n)", (int)nfsExports.size()));
	} else if (kind == NK_NFSCLIENTS) {
		setListColumns(list, { {"Computer", 180}, {"NFS-Version", 90}, {"Name bzw. Ordner", 300}, {"Status", 120} });
		for (auto& m : nfs::clients(nfsRunner)) list->appendItem((m.address + "\t" + m.version + "\t" + m.name + "\t" + m.state).c_str(), icoUser, icoUser);
		statuslbl->setText(FXStringFormat("%d Client(s)", (int)list->getNumItems()));
	} else {
		setListColumns(list, {});
	}
}

// Fehlt der NFS-Server oder steht er: einmal je Sitzung nachfragen
bool CompMgmt::checkNfs() {
	if (nfsAsked || !shown()) return true;
	nfsAsked = true;
	svcprobe::Runner run = [](const std::vector<std::string>& args, std::string& out) { return nfsRunner(args, "", out); };
	svcprompt::Service svc;
	svc.caption = "NFS-Freigaben";
	svc.what = "Der NFS-Server";
	svc.unit = "nfs-server";
	svc.pkgs = { "nfs-kernel-server" };
	svc.missingHint = "Ohne ihn erreichen Linux- und UNIX-Computer die Freigaben nicht.";
	const svcprompt::Outcome o = svcprompt::ensure(this, svc, run, g_haveRoot, [this](const char* t) { statuslbl->setText(t); });
	return o == svcprompt::Running || o == svcprompt::Started || o == svcprompt::Installed;
}

void CompMgmt::saveNfs(const nfs::Export& e, bool remove) {
	std::string error, warning;
	getApp()->beginWaitCursor();
	const bool ok = nfs::store(nfsRunner, e, remove, error, warning);
	getApp()->endWaitCursor();
	if (!ok) ice2kui::error(this, MBOX_OK, "NFS-Freigaben", "%s", error.c_str());
	else if (!warning.empty()) ice2kui::warning(this, MBOX_OK, "NFS-Freigaben", "Gespeichert. Der NFS-Server meldet dazu:\n\n%s", warning.c_str());
	showListFor(NK_NFS);
}

long CompMgmt::onNfs(FXObject*, FXSelector sel, void*) {
	ice2kui::dialogTitle() = "NFS-Freigaben";
	if (!g_haveRoot) { ice2kui::error(this, MBOX_OK, "Keine Root-Rechte", "Ohne Root-Rechte kann nichts geändert werden."); return 1; }
	if (FXSELID(sel) == ID_NEWNFS) {
		nfs::Export e;
		if (nfs::editExport(this, e, nfsExports)) saveNfs(e, false);
		return 1;
	}
	if (contextRow < 0 || contextRow >= (int)nfsExports.size()) return 1;
	nfs::Export e = nfsExports[contextRow];
	if (FXSELID(sel) == ID_NFSPROPS) {
		if (nfs::editExport(this, e, nfsExports)) saveNfs(e, false);
	} else if (ice2kui::question(this, MBOX_YES_NO, "NFS-Freigaben", "NFS-Freigabe \"%s\" wirklich aufheben?\n\nDer Ordner und seine Dateien bleiben erhalten. Verbundene Clients verlieren den Zugriff.", e.path.c_str()) == MBOX_CLICKED_YES)
		saveNfs(e, true);
	return 1;
}

// Freigaben, Sitzungen und geoeffnete Dateien kommen aus "smbstatus" --
// ohne laufenden Samba sind die Listen leer, obwohl Freigaben in der
// smb.conf stehen.
bool CompMgmt::checkSamba() {
	svcprobe::Runner run = [](const std::vector<std::string>& args, std::string& out) {
		std::vector<FXString> a;
		for (auto& x : args) a.push_back(FXString(x.c_str()));
		return runAsRootCaptured(a, out);
	};
	const char* unit = isDC ? "samba-ad-dc" : "smbd";
	// Einmal pro Sitzung nachfragen: fehlt Samba -> installieren?,
	// steht es -> starten?
	if (!sambaErrorShown && shown()) {
		sambaErrorShown = true;
		svcprompt::Service svc;
		svc.caption = "Computerverwaltung";
		svc.what = isDC ? "Der Domänencontroller (samba-ad-dc)" : "Der Dateiserverdienst (Samba)";
		svc.unit = unit;
		svc.pkgs = { "samba" };
		svc.missingHint = "Ohne ihn gibt es keine Freigaben, Sitzungen und geöffneten Dateien.";
		svcprompt::Outcome o = svcprompt::ensure(this, svc, run, g_haveRoot,
			[this](const char* t) { statuslbl->setText(t); });
		if (o == svcprompt::Running || o == svcprompt::Started || o == svcprompt::Installed) {
			sambaErrorShown = false;
			if (o != svcprompt::Running) { loadAll(); statuslbl->setText("Der Dateiserverdienst läuft."); }
			return true;
		}
		if (o == svcprompt::Unknown) {
			svcprobe::Result r = svcprobe::unitActive(run, unit);
			if (r.ok) { sambaErrorShown = false; return true; }
			ice2kui::error(this, MBOX_OK, "Computerverwaltung", "%s",
				svcprobe::message("Der Dateiserverdienst (Samba)", unit, r.detail).c_str());
		}
	} else {
		svcprobe::UnitState st = svcprobe::unitState(svcprobe::localRunner(), unit);
		if (st.known ? st.running() : svcprobe::unitActive(run, unit).ok) { sambaErrorShown = false; return true; }
	}
	statuslbl->setText(FXString("Der Dateiserverdienst (") + unit + ") läuft nicht -- Sitzungen und geöffnete Dateien fehlen.");
	return false;
}

long CompMgmt::onTreeChanged(FXObject*, FXSelector, void*) {
	FXTreeItem* cur = tree->getCurrentItem();
	if (!cur) return 1;
	if (cur == usersItem) { showListFor(NK_USERS); return 1; }
	if (cur == groupsItem) { showListFor(NK_GROUPS); return 1; }
	if (cur == sharesItem) { checkSamba(); showListFor(NK_SHARES); return 1; }
	if (cur == sessionsItem) { checkSamba(); showListFor(NK_SESSIONS); return 1; }
	if (cur == openFilesItem) { checkSamba(); showListFor(NK_OPENFILES); return 1; }
	if (cur == nfsItem) { checkNfs(); showListFor(NK_NFS); return 1; }
	if (cur == nfsClientsItem) { checkNfs(); showListFor(NK_NFSCLIENTS); return 1; }
	if (cur == servicesItem) { showListFor(NK_SERVICES); return 1; }
	if (cur == appLogItem || cur == secLogItem || cur == sysLogItem) {
		// Erst beim ersten Aufruf einlesen -- das kostet sonst bei jedem
		// Start Zeit.
		if (!eventsLoaded) { evtPanel->reload(); eventsLoaded = true; }
		evtPanel->showLog(cur == appLogItem ? evt::LOG_APPLICATION
		                : cur == secLogItem ? evt::LOG_SECURITY : evt::LOG_SYSTEM);
		rightPane->setCurrent(2);
		statuslbl->setText(evtPanel->statusText());
		return 1;
	}
	if (cur == diskItem) {
		diskPanel->reload();
		rightPane->setCurrent(3);
		statuslbl->setText(diskPanel->statusText());
		return 1;
	}
	if (cur == storageItem) {
		rightPane->setCurrent(0);
		list->clearItems();
		statuslbl->setText("Datenträgerverwaltung: Datenträger, Partitionen und LVM-Volumes.");
		return 1;
	}
	for (auto& si : snapIns)
		if (cur == si.item) {
			// Wie das Snap-In im Original: der Server als einziger Eintrag.
			rightPane->setCurrent(0);
			list->clearItems();
			setListColumns(list, { { si.title, 320 } });
			list->appendItem(si.serverLine, si.listIcon, si.listIcon);
			currentNodeKind = NK_SNAPIN;
			currentSnapIn = &si;
			statuslbl->setText(FXString("Doppelklicken Sie auf den Server, um \"") + si.title + "\" zu öffnen.");
			return 1;
		}
	if (cur == eventViewerItem) {
		rightPane->setCurrent(0);
		list->clearItems();
		statuslbl->setText("Wählen Sie ein Protokoll: Anwendung, Sicherheit oder System.");
		return 1;
	}
	rightPane->setCurrent(0);
	list->clearItems();
	setListColumns(list, {});
	currentNodeKind = NK_NONE;
	return 1;
}

// Beschriftungen aus localsec.dll (5040, 5053, 5102) und filemgmt.dll
// (32830, 32893).
void CompMgmt::treeMenu(FXMenuPane* menu) {
	FXTreeItem* item = tree->getCurrentItem();
	if (item == diskItem && diskItem) diskPanel->fillMenu(menu);
	else if (item == usersItem) new FXMenuCommand(menu, "&Neuer Benutzer...", NULL, this, ID_NEWUSER);
	else if (item == groupsItem) new FXMenuCommand(menu, "Neue &Gruppe...", NULL, this, ID_NEWGROUP);
	else if (item == sharesItem || item == sharedFoldersItem) {
		if (item == sharesItem) new FXMenuCommand(menu, "Neue Datei&freigabe...", NULL, this, ID_NEWSHARE);
		if (ice2kedition::tools() >= ice2kedition::Srv12 && haops::available(haops::Dialog::SMB))
			new FXMenuCommand(menu, "S&MB-Einstellungen...", NULL, this, ID_SMBSETTINGS);
		// Neu in Server 2003; dort unter "Alle Tasks"
		// Gibt es im Original erst ab 2003. Hier in jeder Oberfläche: Ohne diesen Weg
		// bleibt der Reiter "Vorgängerversionen" auf den Clients leer.
		new FXMenuCommand(menu, "&Schattenkopien konfigurieren...", NULL, this, ID_SHADOW);
		new FXMenuCommand(menu, "Datei&versionen verwalten...", NULL, this, ID_VERSIONS);
	}
	else if (item == sessionsItem) new FXMenuCommand(menu, "A&lle Sitzungen trennen", NULL, this, ID_CLOSEALLSESSIONS);
	else if (item == openFilesItem) new FXMenuCommand(menu, "&Alle geöffneten Dateien trennen", NULL, this, ID_CLOSEALLFILES);
	else if (item == nfsItem) new FXMenuCommand(menu, "Neue &NFS-Freigabe...", NULL, this, ID_NEWNFS);
	else if (item && item == eventViewerItem) return;
	else if (item && item->getParent() == eventViewerItem) evtPanel->fillTreeMenu(menu);
	else for (auto& si : snapIns)
		if (item == si.item) {
			currentSnapIn = &si;
			new FXMenuCommand(menu, "Ö&ffnen", NULL, this, ID_OPENSNAPIN);
		}
}

long CompMgmt::onTreeRightClick(FXObject*, FXSelector, void* ptr) { return console->treeRightClick(ptr); }

// Das eigenständige Programm des Dienstes starten (dhcpmgr, dnsmgr, rras).
// Es fragt selbst über i2ksudo nach Root-Rechten.
long CompMgmt::onOpenSnapIn(FXObject*, FXSelector, void*) {
	if (!currentSnapIn) return 1;
	if (currentNodeKind != NK_SNAPIN && tree->getCurrentItem() != currentSnapIn->item) return 1;
	pid_t pid = fork();
	if (pid == 0) {
		setsid();
		// Doppelt forken, damit kein Zombie zurückbleibt.
		if (fork() == 0) {
			remote::exportEnv();     // dasselbe Ziel wie hier
			execlp(currentSnapIn->program.text(), currentSnapIn->program.text(), (char*)NULL);
			_exit(127);
		}
		_exit(0);
	}
	if (pid > 0) waitpid(pid, NULL, 0);
	statuslbl->setText(currentSnapIn->title + " wird geöffnet...");
	return 1;
}

void CompMgmt::listMenu(FXMenuPane* menu) {
	if (rightPane->getCurrent() == 1) { svcPanel->fillMenu(menu); return; }
	if (rightPane->getCurrent() == 2) { evtPanel->fillMenu(menu); return; }
	const int idx = list->currentRow();
	if (idx < 0) return;
	if (currentNodeKind == NK_USERS && idx < (int)users.size()) {
		contextUserName = users[idx].username;
		new FXMenuCommand(menu, "&Kennwort festlegen...", NULL, this, ID_SETPASSWORD);
		new FXMenuCommand(menu, "&Löschen", NULL, this, ID_DELETEUSER);
		new FXMenuCommand(menu, "&Umbenennen", NULL, this, ID_RENAMEUSER);
		new FXMenuCommand(menu, "&Eigenschaften", NULL, this, ID_USERPROPS);
	} else if (currentNodeKind == NK_GROUPS && idx < (int)groups.size()) {
		contextGroupName = groups[idx].groupname;
		new FXMenuCommand(menu, "&Löschen", NULL, this, ID_DELETEGROUP);
		new FXMenuCommand(menu, "&Umbenennen", NULL, this, ID_RENAMEGROUP);
		new FXMenuCommand(menu, "&Eigenschaften", NULL, this, ID_GROUPPROPS);
	} else if (currentNodeKind == NK_SHARES && idx < (int)shares.size()) {
		contextShareName = shares[idx].name;
		new FXMenuCommand(menu, "Freiga&be aufheben", NULL, this, ID_DELETESHARE);
		new FXMenuCommand(menu, "Datei&versionen verwalten...", NULL, this, ID_SHAREVERSIONS);
		new FXMenuSeparator(menu);
		new FXMenuCommand(menu, "&Eigenschaften", NULL, this, ID_SHAREPROPS);
		if (ice2kedition::tools() >= ice2kedition::Srv12 && haops::available(haops::Dialog::SMB))
			new FXMenuCommand(menu, "S&MB-Einstellungen...", NULL, this, ID_SMBSHARE);
	} else if (currentNodeKind == NK_SESSIONS && idx < (int)sessions.size()) {
		contextRow = idx;
		new FXMenuCommand(menu, "&Sitzung schließen", NULL, this, ID_CLOSESESSION);
	} else if (currentNodeKind == NK_OPENFILES && idx < (int)openFiles.size()) {
		contextRow = idx;
		new FXMenuCommand(menu, "&Geöffnete Datei schließen", NULL, this, ID_CLOSEFILE);
	} else if (currentNodeKind == NK_NFS && idx < (int)nfsExports.size()) {
		contextRow = idx;
		new FXMenuCommand(menu, "Freiga&be aufheben", NULL, this, ID_DELETENFS);
		new FXMenuCommand(menu, "&Eigenschaften", NULL, this, ID_NFSPROPS);
	} else if (currentNodeKind == NK_SNAPIN) {
		new FXMenuCommand(menu, "Ö&ffnen", NULL, this, ID_OPENSNAPIN);
	}
}

long CompMgmt::onListDouble(FXObject*, FXSelector, void*) {
	if (currentNodeKind == NK_SNAPIN) return onOpenSnapIn(NULL, 0, NULL);
	return console->handle(this, FXSEL(SEL_COMMAND, mmc::Console::ID_PROPERTIES), NULL);
}

long CompMgmt::onListRightClick(FXObject*, FXSelector, void* ptr) { return console->listRightClick(ptr); }

long CompMgmt::onRefresh(FXObject*, FXSelector, void*) {
	loadAll();
	statuslbl->setText("Aktualisiert.");
	// Bei den Samba-Ansichten fragt "Aktualisieren" erneut nach.
	if (currentNodeKind == NK_SHARES || currentNodeKind == NK_SESSIONS || currentNodeKind == NK_OPENFILES) {
		sambaErrorShown = false;
		checkSamba();
	}
	showListFor(currentNodeKind);
	return 1;
}

long CompMgmt::onAbout(FXObject*, FXSelector, void*) {
	ice2kui::information(this, MBOX_OK, "Über Computerverwaltung",
		"Computerverwaltung für ice2k\n\n"
		"Ein Nachbau des Windows 2000 Computerverwaltung-Snapins\n"
		"(Lokale Benutzer und Gruppen).\n"
		"Verwaltet echte Linux-Benutzer/-Gruppen und hält Samba\n"
		"(smbpasswd/pdbedit) synchron.");
	return 1;
}

long CompMgmt::onNewUser(FXObject*, FXSelector, void*) {
	if (!g_haveRoot) {
		ice2kui::error(this, MBOX_OK, "Keine Root-Rechte", "Ohne Root-Rechte kann kein Benutzer angelegt werden.");
		return 1;
	}
	NewUserDialog dlg(this, this);
	dlg.execute(PLACEMENT_OWNER);
	return 1;
}

long CompMgmt::onNewGroup(FXObject*, FXSelector, void*) {
	if (!g_haveRoot) {
		ice2kui::error(this, MBOX_OK, "Keine Root-Rechte", "Ohne Root-Rechte kann keine Gruppe angelegt werden.");
		return 1;
	}
	NewGroupDialog dlg(this, this);
	dlg.execute(PLACEMENT_OWNER);
	return 1;
}

long CompMgmt::onUserProperties(FXObject*, FXSelector, void*) {
	UserInfo* found = NULL;
	for (auto& u : users) if (u.username == contextUserName) { found = &u; break; }
	if (!found) return 1;
	UserInfo u = *found;

	UserPropertiesDialog dlg(this, u);
	if (!dlg.execute(PLACEMENT_OWNER)) return 1;
	if (!g_haveRoot) {
		ice2kui::error(this, MBOX_OK, "Keine Root-Rechte", "Ohne Root-Rechte können keine Änderungen gespeichert werden.");
		return 1;
	}

	FXString gecos = dlg.getFullName() + ",,," + dlg.getDescription();
	runAsRoot({ FXString("usermod"), FXString("-c"), gecos, u.username });

	bool wantDisabled = dlg.getDisabled();
	if (wantDisabled != u.locked) {
		if (wantDisabled) {
			runAsRoot({ FXString("usermod"), FXString("-L"), u.username });
			if (!isDC) runAsRoot({ FXString("smbpasswd"), FXString("-d"), u.username });
		} else {
			runAsRoot({ FXString("usermod"), FXString("-U"), u.username });
			if (!isDC) runAsRoot({ FXString("smbpasswd"), FXString("-e"), u.username });
		}
	}

	onRefresh(NULL, 0, NULL);
	statuslbl->setText("Eigenschaften von " + u.username + " aktualisiert.");
	return 1;
}

long CompMgmt::onSetPassword(FXObject*, FXSelector, void*) {
	if (!g_haveRoot) {
		ice2kui::error(this, MBOX_OK, "Keine Root-Rechte", "Ohne Root-Rechte kann kein Kennwort gesetzt werden.");
		return 1;
	}
	SetPasswordDialog dlg(this, contextUserName);
	if (!dlg.execute(PLACEMENT_OWNER)) return 1;

	FXString pw = dlg.getPassword();
	FXString confirm = dlg.getConfirm();
	if (pw.empty()) {
		ice2kui::error(this, MBOX_OK, "Kennwort fehlt", "Bitte ein Kennwort eingeben.");
		return 1;
	}
	if (pw != confirm) {
		ice2kui::error(this, MBOX_OK, "Kennwörter stimmen nicht überein", "Die beiden eingegebenen Kennwörter sind unterschiedlich.");
		return 1;
	}

	std::string chpasswdInput = std::string(contextUserName.text()) + ":" + pw.text() + "\n";
	runAsRootWithStdin({ FXString("chpasswd") }, chpasswdInput);

	if (!isDC) {
		std::string smbInput = std::string(pw.text()) + "\n" + pw.text() + "\n";
		runAsRootWithStdin({ FXString("smbpasswd"), FXString("-s"), FXString("-a"), contextUserName }, smbInput);
	}

	// chpasswd/"smbpasswd -a" setzen den Passwort-Hash komplett neu und
	// heben dabei nebenbei eine vorherige Sperre auf ("!"-Praefix bzw.
	// Samba-D-Flag verschwinden). Das widerspricht dem Original, wo
	// Kennwort und Aktiviert/Deaktiviert-Status unabhaengig voneinander
	// sind -- also den Sperrzustand von vorher explizit wiederherstellen.
	for (auto& u : users) {
		if (u.username == contextUserName && u.locked) {
			runAsRoot({ FXString("usermod"), FXString("-L"), contextUserName });
			if (!isDC) runAsRoot({ FXString("smbpasswd"), FXString("-d"), contextUserName });
			break;
		}
	}

	statuslbl->setText("Kennwort für " + contextUserName + " geändert.");
	return 1;
}

// root und die Konten der Dienste (Kennung unter 1000) braucht das System
// unter genau diesem Namen.
static bool systemAccount(FXWindow* owner, bool user, const FXString& name) {
	const long id = remote::accountId(user, name.text());
	if (id < 0 || (id >= 1000 && id != 65534)) return false;
	ice2kui::error(owner, MBOX_OK, "Lokale Benutzer und Gruppen",
		"\"%s\" ist ein vordefiniertes Konto des Systems und kann nicht umbenannt oder gelöscht werden.", name.text());
	return true;
}

long CompMgmt::onDeleteUser(FXObject*, FXSelector, void*) {
	if (!g_haveRoot) {
		ice2kui::error(this, MBOX_OK, "Keine Root-Rechte", "Ohne Root-Rechte kann nichts gelöscht werden.");
		return 1;
	}
	if (systemAccount(this, true, contextUserName)) return 1;
	if (ice2kui::question(this, MBOX_YES_NO, "Löschen bestätigen",
	        "Benutzer \"%s\" wirklich löschen? Das Home-Verzeichnis wird mit entfernt.", contextUserName.text())
	        != MBOX_CLICKED_YES) {
		return 1;
	}
	if (!isDC) runAsRoot({ FXString("smbpasswd"), FXString("-x"), contextUserName });
	int rc = runAsRoot({ FXString("userdel"), FXString("-r"), contextUserName });
	if (rc == 0) {
		onRefresh(NULL, 0, NULL);
		statuslbl->setText("Benutzer " + contextUserName + " gelöscht.");
	} else {
		statuslbl->setText("Fehler beim Löschen des Benutzers " + contextUserName + ".");
	}
	return 1;
}

// Benutzer und Gruppen umbenennen. Kennung, Kennwort, Mitgliedschaften und
// Samba-SID bleiben erhalten, das Home-Verzeichnis behält wie der
// Profilordner unter Windows seinen Namen.
long CompMgmt::onRename(FXObject*, FXSelector sel, void*) {
	const bool user = FXSELID(sel) == ID_RENAMEUSER;
	if (!g_haveRoot) {
		ice2kui::error(this, MBOX_OK, "Keine Root-Rechte", "Ohne Root-Rechte kann nichts umbenannt werden.");
		return 1;
	}
	const FXString old = user ? contextUserName : contextGroupName;
	if (systemAccount(this, user, old)) return 1;
	FXString neu = old;
	if (!mmc::askText(this, "Umbenennen", user ? "Neuer Benutzername:" : "Neuer Gruppenname:", neu)) return 1;
	bool valid = neu.length() <= 32 && neu[0] != '-';
	for (FXint i = 0; i < neu.length(); i++) if (!isalnum((unsigned char)neu[i]) && !strchr("_-.", neu[i])) valid = false;
	if (!valid) {
		ice2kui::error(this, MBOX_OK, "Lokale Benutzer und Gruppen",
			"Der Name \"%s\" ist ungültig. Erlaubt sind bis zu 32 Buchstaben (ohne Umlaute),\nZiffern, Punkt, Bindestrich und Unterstrich.", neu.text());
		return 1;
	}
	std::string out;
	int rc;
	if (user) {
		// pdbedit kann nicht umbenennen und findet ein Konto nur, solange der
		// Unix-Name stimmt -- also vorher sichern, danach neu einlesen.
		static const char* SCRIPT =
			"umask 077; O=$1; N=$2; L=; "
			"if [ \"$3\" = samba ] && command -v pdbedit >/dev/null; then "
			"  L=$(pdbedit -L -w -u \"$O\" 2>/dev/null); "
			"  S=$(pdbedit -L -v -u \"$O\" 2>/dev/null | sed -n 's/^User SID: *//p'); fi; "
			"G=$(id -g \"$O\"); "
			"usermod -l \"$N\" \"$O\" || exit 1; "
			// eigene Gruppe des Benutzers mitziehen, sonst ist der alte Name weiter belegt
			"E=$(getent group \"$O\"); if [ -n \"$E\" ] && [ \"$(echo \"$E\" | cut -d: -f3)\" = \"$G\" ] && [ -z \"$(echo \"$E\" | cut -d: -f4)\" ]; then groupmod -n \"$N\" \"$O\"; fi; "
			"[ -n \"$L\" ] || exit 0; "
			"T=$(mktemp); printf '%s\\n' \"$N${L#\"$O\"}\" > \"$T\"; "
			"pdbedit -x \"$O\" 2>/dev/null; pdbedit -i \"smbpasswd:$T\"; r=$?; rm -f \"$T\"; "
			"[ $r = 0 ] || exit 2; pdbedit -u \"$N\" -U \"$S\" >/dev/null || exit 2";
		rc = runAsRootCaptured({ FXString("bash"), FXString("-c"), FXString(SCRIPT), FXString("bash"), old, neu, FXString(isDC ? "-" : "samba") }, out);
	} else rc = runAsRootCaptured({ FXString("groupmod"), FXString("-n"), neu, old }, out);
	if (rc != 0) {
		std::string why = out;
		if (out.find("currently used by process") != std::string::npos) why = "Der Benutzer ist gerade angemeldet oder es laufen noch Programme unter seinem Konto.";
		else if (out.find("already exists") != std::string::npos) why = "Der Name wird bereits verwendet.";
		ice2kui::error(this, MBOX_OK, "Lokale Benutzer und Gruppen", user && out.find("mporting") != std::string::npos
			? "\"%s\" wurde umbenannt, das Samba-Konto aber nicht vollständig übernommen.\nLegen Sie das Kennwort neu fest.\n\n%s" : "\"%s\" konnte nicht umbenannt werden:\n\n%s", old.text(), why.c_str());
	}
	onRefresh(NULL, 0, NULL);
	if (rc == 0) statuslbl->setText(old + " in " + neu + " umbenannt.");
	return 1;
}

// Jeder Client hat einen eigenen smbd-Prozess; "shutdown" beendet genau ihn.
long CompMgmt::onCloseSession(FXObject*, FXSelector sel, void*) {
	const bool all = FXSELID(sel) == ID_CLOSEALLSESSIONS;
	if (!all && (contextRow < 0 || contextRow >= (int)sessions.size())) return 1;
	if (!g_haveRoot) {
		ice2kui::error(this, MBOX_OK, "Keine Root-Rechte", "Ohne Root-Rechte kann keine Sitzung beendet werden.");
		return 1;
	}
	std::vector<SessionInfo> which = all ? parseSessions() : std::vector<SessionInfo>{ sessions[contextRow] };
	if (which.empty()) return 1;
	if (ice2kui::question(this, MBOX_YES_NO, "Freigegebene Ordner", "%s",
	        all ? "Sind Sie sicher, dass Sie alle Sitzungen beenden möchten?" : "Sind Sie sicher, dass Sie die Sitzung beenden möchten?") != MBOX_CLICKED_YES) return 1;
	FXString failed;
	std::set<std::string> done;
	for (auto& s : which) {
		if (!done.insert(s.pid.text()).second) continue;
		std::string out;
		if (runAsRootCaptured({ FXString("smbcontrol"), s.pid, FXString("shutdown") }, out) != 0) failed += s.remoteMachine + ": " + out.c_str() + "\n";
	}
	if (!failed.empty()) ice2kui::error(this, MBOX_OK, "Freigegebene Ordner", "Fehler beim Beenden der Sitzung:\n\n%s", failed.text());
	usleep(300000);
	onRefresh(NULL, 0, NULL);
	return 1;
}

// Samba bietet keinen Befehl für eine einzelne Datei. Getrennt wird deshalb
// die Freigabe, über die der Client sie offen hat; er verbindet sich bei
// Bedarf neu.
long CompMgmt::onCloseFile(FXObject*, FXSelector sel, void*) {
	const bool all = FXSELID(sel) == ID_CLOSEALLFILES;
	if (!all && (contextRow < 0 || contextRow >= (int)openFiles.size())) return 1;
	if (!g_haveRoot) {
		ice2kui::error(this, MBOX_OK, "Keine Root-Rechte", "Ohne Root-Rechte kann keine Datei geschlossen werden.");
		return 1;
	}
	std::vector<OpenFileInfo> which = all ? parseOpenFiles(shares) : std::vector<OpenFileInfo>{ openFiles[contextRow] };
	if (which.empty()) return 1;
	const FXString text = all ? FXString("Sind Sie sicher, dass Sie alle Ressourcen schließen möchten?\n\nNicht gespeicherte Änderungen der Benutzer gehen verloren.")
		: "Sind Sie sicher, dass Sie die geöffnete Datei schließen möchten?\n\nSamba kann nur die ganze Verbindung zur Freigabe \"" + which[0].share + "\" trennen: Auch andere\n"
		  "Dateien, die " + (which[0].username.empty() ? FXString("der Benutzer") : which[0].username) + " von diesem Computer aus dort geöffnet hat, werden geschlossen.\n"
		  "Nicht gespeicherte Änderungen gehen verloren.";
	if (ice2kui::question(this, MBOX_YES_NO, "Freigegebene Ordner", "%s", text.text()) != MBOX_CLICKED_YES) return 1;
	FXString failed;
	std::set<std::string> done;
	for (auto& o : which) {
		if (!done.insert(std::string(o.pid.text()) + "/" + o.share.text()).second) continue;
		std::string out;
		if (runAsRootCaptured({ FXString("smbcontrol"), o.pid, FXString("close-share"), o.share }, out) != 0) failed += o.path + ": " + out.c_str() + "\n";
	}
	if (!failed.empty()) ice2kui::error(this, MBOX_OK, "Freigegebene Ordner", "Fehler beim Schließen der geöffneten Datei:\n\n%s", failed.text());
	usleep(300000);
	onRefresh(NULL, 0, NULL);
	return 1;
}

long CompMgmt::onGroupProperties(FXObject*, FXSelector, void*) {
	GroupInfo* found = NULL;
	for (auto& g : groups) if (g.groupname == contextGroupName) { found = &g; break; }
	if (!found) return 1;
	GroupInfo g = *found;

	GroupPropertiesDialog dlg(this, g);
	if (!dlg.execute(PLACEMENT_OWNER)) return 1;
	if (!g_haveRoot) {
		ice2kui::error(this, MBOX_OK, "Keine Root-Rechte", "Ohne Root-Rechte können keine Änderungen gespeichert werden.");
		return 1;
	}

	std::vector<FXString> newMembers = dlg.getMembers();
	FXString memberList;
	for (size_t i = 0; i < newMembers.size(); ++i) {
		if (i > 0) memberList += ",";
		memberList += newMembers[i];
	}
	runAsRoot({ FXString("gpasswd"), FXString("-M"), memberList, g.groupname });

	onRefresh(NULL, 0, NULL);
	statuslbl->setText("Mitglieder von " + g.groupname + " aktualisiert.");
	return 1;
}

long CompMgmt::onDeleteGroup(FXObject*, FXSelector, void*) {
	if (!g_haveRoot) {
		ice2kui::error(this, MBOX_OK, "Keine Root-Rechte", "Ohne Root-Rechte kann nichts gelöscht werden.");
		return 1;
	}
	if (systemAccount(this, false, contextGroupName)) return 1;
	if (ice2kui::question(this, MBOX_YES_NO, "Löschen bestätigen",
	        "Gruppe \"%s\" wirklich löschen?", contextGroupName.text()) != MBOX_CLICKED_YES) {
		return 1;
	}
	int rc = runAsRoot({ FXString("groupdel"), contextGroupName });
	if (rc == 0) {
		onRefresh(NULL, 0, NULL);
		statuslbl->setText("Gruppe " + contextGroupName + " gelöscht.");
	} else {
		statuslbl->setText("Fehler beim Löschen der Gruppe " + contextGroupName + " (ist sie evtl. primäre Gruppe eines Benutzers?).");
	}
	return 1;
}

long CompMgmt::onNewShare(FXObject*, FXSelector, void*) {
	if (!g_haveRoot) {
		ice2kui::error(this, MBOX_OK, "Keine Root-Rechte", "Ohne Root-Rechte kann keine Freigabe angelegt werden.");
		return 1;
	}
	NewShareDialog dlg(this, this);
	dlg.execute(PLACEMENT_OWNER);
	return 1;
}

long CompMgmt::onShareProperties(FXObject*, FXSelector, void*) {
	ShareInfo* found = NULL;
	for (auto& s : shares) if (s.name == contextShareName) { found = &s; break; }
	if (!found) return 1;
	ShareInfo s = *found;

	SharePropertiesDialog dlg(this, s);
	if (!dlg.execute(PLACEMENT_OWNER)) return 1;
	if (!g_haveRoot) {
		ice2kui::error(this, MBOX_OK, "Keine Root-Rechte", "Ohne Root-Rechte können keine Änderungen gespeichert werden.");
		return 1;
	}
	if ((dlg.rightsChanged() || (dlg.getHomes() && !s.homes)) && !saveRights(this, dlg.getPath(), dlg.getHomes(), dlg.getRights(), &s, dlg.getAll())) return 1;
	if (s.homes && dlg.getAll()) {
		std::vector<std::string> users, done;
		for (auto& a : accounts()) if (!a.group) users.push_back(a.name);
		std::string e;
		if (!rights::fixOwners(rightsRun, dlg.getPath().text(), users, done, e)) {
			ice2kui::error(this, MBOX_OK, "Freigabe", "Der Besitzer ließ sich nicht ändern:\n\n%s", e.c_str());
			return 1;
		}
		FXString names;
		for (size_t i = 0; i < done.size() && i < 15; i++) names += FXString("\n") + done[i].c_str();
		if (done.size() > 15) names += "\n...";
		ice2kui::information(this, MBOX_OK, "Freigabe", "Diese Ordner gehören jetzt samt Inhalt ihren Benutzern (%d):\n%s", (int)done.size(), names.text());
	}
	FXString errorMsg;
	if (modifyShare(s.name, dlg.getPath(), dlg.getComment(), dlg.getReadOnly(), dlg.getHomes(), errorMsg)) {
		std::string e;
		if (dlg.getPath() != s.path && !shadow::sharesChanged(e)) ice2kui::warning(this, MBOX_OK, "Schattenkopien", "Die Freigabe ist geändert, aber die Schattenkopien ließen sich nicht anpassen.\n\n%s", e.c_str());
		showListFor(NK_SHARES);
		statuslbl->setText("Eigenschaften von " + s.name + " aktualisiert.");
	} else {
		ice2kui::error(this, MBOX_OK, "Fehler", "%s", errorMsg.text());
	}
	return 1;
}

long CompMgmt::onDeleteShare(FXObject*, FXSelector, void*) {
	if (!g_haveRoot) {
		ice2kui::error(this, MBOX_OK, "Keine Root-Rechte", "Ohne Root-Rechte kann nichts geändert werden.");
		return 1;
	}
	if (ice2kui::question(this, MBOX_YES_NO, "Freigabe aufheben bestätigen",
	        "Freigabe \"%s\" wirklich aufheben? Der Ordner selbst und seine Dateien bleiben erhalten.", contextShareName.text()) != MBOX_CLICKED_YES) {
		return 1;
	}
	FXString errorMsg;
	if (deleteShare(contextShareName, errorMsg)) {
		showListFor(NK_SHARES);
		statuslbl->setText("Freigabe " + contextShareName + " aufgehoben.");
	} else {
		ice2kui::error(this, MBOX_OK, "Fehler", "%s", errorMsg.text());
	}
	return 1;
}

bool CompMgmt::createUser(const FXString& username, const FXString& fullName, const FXString& desc,
                          const FXString& password, bool disabled, FXString& errorMsg) {
	FXString uname = username; uname.trim();
	if (uname.empty()) { errorMsg = "Bitte einen Benutzernamen angeben."; return false; }
	for (auto& u : users) if (u.username == uname) { errorMsg = "Der Benutzer \"" + uname + "\" existiert bereits."; return false; }

	FXString gecos = fullName + ",,," + desc;
	int rc = runAsRoot({ FXString("useradd"), FXString("-m"), FXString("-c"), gecos, uname });
	if (rc != 0) { errorMsg = "Fehler beim Anlegen des Linux-Benutzers (useradd)."; return false; }

	if (!password.empty()) {
		std::string chpasswdInput = std::string(uname.text()) + ":" + password.text() + "\n";
		runAsRootWithStdin({ FXString("chpasswd") }, chpasswdInput);
		if (!isDC) {
			std::string smbInput = std::string(password.text()) + "\n" + password.text() + "\n";
			runAsRootWithStdin({ FXString("smbpasswd"), FXString("-s"), FXString("-a"), uname }, smbInput);
		}
	}

	if (disabled) {
		runAsRoot({ FXString("usermod"), FXString("-L"), uname });
		if (!isDC) runAsRoot({ FXString("smbpasswd"), FXString("-d"), uname });
	}

	onRefresh(NULL, 0, NULL);
	statuslbl->setText("Benutzer " + uname + " angelegt.");
	return true;
}

bool CompMgmt::createGroup(const FXString& groupname, FXString& errorMsg) {
	FXString gname = groupname; gname.trim();
	if (gname.empty()) { errorMsg = "Bitte einen Gruppennamen angeben."; return false; }
	for (auto& g : groups) if (g.groupname == gname) { errorMsg = "Die Gruppe \"" + gname + "\" existiert bereits."; return false; }

	int rc = runAsRoot({ FXString("groupadd"), gname });
	if (rc != 0) { errorMsg = "Fehler beim Anlegen der Gruppe (groupadd)."; return false; }

	onRefresh(NULL, 0, NULL);
	statuslbl->setText("Gruppe " + gname + " angelegt.");
	return true;
}

// Als root, mit Eingabe und Ausgabe
static int nfsRunner(const std::vector<std::string>& args, const std::string& input, std::string& out) {
	std::vector<char*> argv = { (char*)"i2ksudo" };
	for (auto& a : args) argv.push_back((char*)a.c_str());
	argv.push_back(NULL);
	int in[2], o[2];
	if (pipe(in) != 0 || pipe(o) != 0) return -1;
	const pid_t pid = fork();
	if (pid == 0) {
		dup2(in[0], 0); dup2(o[1], 1); dup2(o[1], 2);
		for (int f : { in[0], in[1], o[0], o[1] }) close(f);
		remote::execvp("i2ksudo", argv.data());
		_exit(127);
	}
	close(in[0]); close(o[1]);
	if (pid < 0) { close(in[1]); close(o[0]); return -1; }
	signal(SIGPIPE, SIG_IGN);
	ssize_t n = write(in[1], input.data(), input.size());     // exports-Dateien passen in den Puffer
	(void)n;
	close(in[1]);
	char buf[4096];
	while ((n = read(o[0], buf, sizeof buf)) > 0) out.append(buf, n);
	close(o[0]);
	int st = 0;
	waitpid(pid, &st, 0);
	return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

// Muss nach der vollstaendigen CompMgmt-Definition stehen.
long NewUserDialog::onCreate(FXObject*, FXSelector, void*) {
	FXString username = userField->getText().trim();
	FXString fullName = fullNameField->getText();
	FXString desc = descField->getText();
	FXString pw = pwField->getText();
	FXString pwConfirm = pwConfirmField->getText();

	if (pw != pwConfirm) {
		ice2kui::error(this, MBOX_OK, "Kennwörter stimmen nicht überein", "Die beiden eingegebenen Kennwörter sind unterschiedlich.");
		return 1;
	}

	FXString errorMsg;
	if (mgr->createUser(username, fullName, desc, pw, disabledCheck->getCheck(), errorMsg)) {
		ice2kui::information(this, MBOX_OK, "Neuer Benutzer",
			"Der Benutzer \"%s\" wurde erfolgreich erstellt.", username.text());
		resetFields();
	} else {
		ice2kui::error(this, MBOX_OK, "Fehler", "%s", errorMsg.text());
	}
	return 1;
}

long NewGroupDialog::onCreate(FXObject*, FXSelector, void*) {
	FXString groupname = nameField->getText().trim();
	FXString errorMsg;
	if (mgr->createGroup(groupname, errorMsg)) {
		ice2kui::information(this, MBOX_OK, "Neue Gruppe",
			"Die Gruppe \"%s\" wurde erfolgreich erstellt.", groupname.text());
		resetFields();
	} else {
		ice2kui::error(this, MBOX_OK, "Fehler", "%s", errorMsg.text());
	}
	return 1;
}

long NewShareDialog::onCreate(FXObject*, FXSelector, void*) {
	FXString path = pathField->getText().trim();
	FXString name = nameField->getText().trim();
	FXString comment = commentField->getText().trim();
	if (path.empty() || name.empty()) {
		ice2kui::error(this, MBOX_OK, "Fehler", "Geben Sie den Ordnerpfad und den Freigabenamen an.");
		return 1;
	}
	if (path[0] != '/') {
		ice2kui::error(this, MBOX_OK, "Fehler", "Der Ordnerpfad beginnt mit einem Schrägstrich, zum Beispiel /srv/daten/vertrieb.");
		return 1;
	}
	for (auto& s : parseShares()) if (comparecase(s.name, name) == 0) {
		ice2kui::error(this, MBOX_OK, "Fehler", "Die Freigabe \"%s\" gibt es schon.", name.text());
		return 1;
	}
	if (!saveRights(this, path, homesCheck->getCheck(), who->value, NULL, false)) return 1;
	FXString errorMsg;
	if (createShare(name, path, comment, readOnlyCheck->getCheck(), homesCheck->getCheck(), errorMsg)) {
		std::string e;
		if (!shadow::sharesChanged(e)) ice2kui::warning(this, MBOX_OK, "Schattenkopien", "Die Freigabe ist angelegt, bekommt aber noch keine Schattenkopien.\n\n%s", e.c_str());
		mgr->handle(this, FXSEL(SEL_COMMAND, CompMgmt::ID_REFRESH), NULL);   // sofort in der Liste zeigen
		ice2kui::information(this, MBOX_OK, "Neue Freigabe",
			"Die Freigabe \"%s\" wurde erfolgreich erstellt.", name.text());
		resetFields();
	} else {
		ice2kui::error(this, MBOX_OK, "Fehler", "%s", errorMsg.text());
	}
	return 1;
}

void CompMgmt::create() {
	FXMainWindow::create();
	show(PLACEMENT_SCREEN);
}

int main(int argc, char* argv[]) {
	remote::start(argc, argv);
	if (int rc = haops::direct(argc, argv, haops::Dialog::SMB, "--smb-settings"); rc >= 0) return rc;
	FXApp application("CompMgmt", "Ice2KProj");
	ice2kui::Session ice2kSession(application);
	app = &application;
	application.init(argc, argv);

	// Root-Rechte anfragen, BEVOR das Hauptfenster aufgebaut wird -- wie
	// bei dnsmgr/dhcpmgr: i2ksudo zeigt die GUI-Passwortabfrage im
	// Win2k-Stil.
	g_haveRoot = (runAsRoot({ FXString("true") }) == 0);

	// "compmgmt --versions [Ordner oder Datei]": nur die Dateiversionen, z. B.
	// aus dem Explorer heraus
	if (argc > 1 && std::string(argv[1]) == "--versions") {
		FXMainWindow* hidden = new FXMainWindow(&application, "Dateiversionen", NULL, NULL, DECOR_NONE, 0, 0, 1, 1);
		application.create();
		if (!g_haveRoot) { ice2kui::error(hidden, MBOX_OK, "Keine Root-Rechte", "Dateiversionen verwalten dürfen nur Administratoren."); return 1; }
		char full[PATH_MAX];
		const std::string p = argc > 2 ? (realpath(argv[2], full) ? full : argv[2]) : "";
		shadow::versionsBrowser(hidden, p);
		return 0;
	}

	CompMgmt* win = new CompMgmt(&application);
	application.create();
	win->show(PLACEMENT_SCREEN);

	if (!g_haveRoot) {
		ice2kui::warning(win, MBOX_OK, "Keine Root-Rechte",
			"Es wurden keine Root-Rechte erlangt.\n\n"
			"Die Computerverwaltung kann bestehende Benutzer/Gruppen weiterhin\n"
			"anzeigen, aber keine Änderungen vornehmen.");
	}

	return application.run();
}
