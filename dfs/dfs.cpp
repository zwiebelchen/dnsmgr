// dfs.cpp
//
// "Verteiltes Dateisystem (DFS)" fuer ice2k -- Nachbau des Snap-Ins aus
// Windows 2000 Server. Texte wortgleich aus dfsgui.dll (deutsch,
// Windows 2000 SP4); die DLL selbst liegt nicht im Repository.
//
// Unterbau ist Samba: Ein DFS-Stamm ist eine Freigabe mit
// "msdfs root = yes", eine DFS-Verknuepfung ein Symlink im Verzeichnis
// dieser Freigabe, dessen Ziel "msdfs:server\freigabe" lautet. Mehrere
// Ziele (im Original "Replikate") werden durch Komma getrennt:
// "msdfs:srv1\daten,srv2\daten".

#include <fx.h>
#include <FXPNGIcon.h>
#include <FXGIFIcon.h>
#include "../common/ui/german.h"
#include "res/foxres.h"

#include <string>
#include <vector>
#include <map>
#include <algorithm>
#include <fstream>
#include <sstream>
#include <unistd.h>
#include <fcntl.h>
#include <sys/wait.h>
#include "../common/ui/msgbox.h"
#include "../common/mmc/mmc.h"
#include "../common/remote/connect.h"
#include "../common/svcprobe/svcprobe.h"
#include "../common/edition/edition.h"
#include "../common/ui/dlg.h"
#include "dfsdomain.h"

static FXApp* app = NULL;
static bool g_haveRoot = false;

static const char* SMB_CONF = "/etc/samba/smb.conf";

// ---------------------------------------------------------------------
// Hilfsfunktionen
// ---------------------------------------------------------------------
static std::string trimStr(const std::string& s) {
	size_t a = s.find_first_not_of(" \t\r\n");
	if (a == std::string::npos) return "";
	size_t b = s.find_last_not_of(" \t\r\n");
	return s.substr(a, b - a + 1);
}

static std::vector<std::string> splitLines(const std::string& s) {
	std::vector<std::string> out;
	std::string cur;
	for (char c : s) {
		if (c == '\n') { out.push_back(cur); cur.clear(); }
		else if (c != '\r') cur += c;
	}
	if (!cur.empty()) out.push_back(cur);
	return out;
}

static std::vector<std::string> splitOn(const std::string& s, char sep) {
	std::vector<std::string> out;
	std::string cur;
	for (char c : s) { if (c == sep) { out.push_back(cur); cur.clear(); } else cur += c; }
	if (!cur.empty()) out.push_back(cur);
	return out;
}

static std::string lowerCopy(const std::string& s) {
	std::string o = s;
	std::transform(o.begin(), o.end(), o.begin(), ::tolower);
	return o;
}

static int runCaptured(const std::vector<std::string>& args, std::string& output) {
	std::vector<char*> argv;
	for (auto& a : args) argv.push_back((char*)a.c_str());
	argv.push_back(NULL);
	int pipefd[2];
	if (pipe(pipefd) != 0) return -1;
	pid_t pid = fork();
	if (pid == 0) {
		dup2(pipefd[1], STDOUT_FILENO);
		dup2(pipefd[1], STDERR_FILENO);
		close(pipefd[0]);
		close(pipefd[1]);
		remote::execvp(argv[0], argv.data());
		_exit(127);
	} else if (pid > 0) {
		close(pipefd[1]);
		char buf[8192];
		ssize_t n;
		while ((n = read(pipefd[0], buf, sizeof(buf))) > 0) output.append(buf, n);
		close(pipefd[0]);
		int status = 0;
		waitpid(pid, &status, 0);
		return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
	}
	close(pipefd[0]);
	close(pipefd[1]);
	return -1;
}

static int runAsRootCaptured(const std::vector<std::string>& args, std::string& output) {
	std::vector<std::string> full = { "i2ksudo" };
	for (auto& a : args) full.push_back(a);
	return runCaptured(full, output);
}

static int runAsRoot(const std::vector<std::string>& args) {
	std::string out;
	return runAsRootCaptured(args, out);
}

static bool writeFileAsRoot(const std::string& path, const std::string& content, FXString& errorMsg) {
	std::string err;
	if (remote::writeFile(path, content, err)) return true;
	errorMsg = FXString("Die Datei konnte nicht geschrieben werden:\n") + path.c_str() + "\n\n" + svcprobe::trimmed(err).c_str();
	return false;
}

// ---------------------------------------------------------------------
// DFS-Stämme und -Verknüpfungen
// ---------------------------------------------------------------------
struct DfsLink {
	std::string name;                   // Name der Verknüpfung
	std::vector<std::string> targets;   // "server\freigabe"
	std::vector<bool> offline;          // nur in domänenbasierten Stämmen
	std::string comment;
	bool isOffline(size_t i) const { return i < offline.size() && offline[i]; }
};

struct DfsRoot {
	std::string share;      // Freigabename = Stammname
	std::string path;       // lokales Verzeichnis
	std::string comment;
	std::vector<DfsLink> links;
	bool domain = false;                // Definition im Active Directory
	std::vector<std::string> servers;   // dann: Namespaceserver
};

static std::string netbiosName() {
	std::string out;
	runCaptured({ "sh", "-c", "testparm -s --parameter-name='netbios name' 2>/dev/null | tail -1" }, out);
	std::string n = trimStr(out);
	if (n.empty()) {
		char host[256] = { 0 };
		snprintf(host, sizeof(host), "%s", remote::hostname().c_str());
		n = host;
		size_t dot = n.find('.');
		if (dot != std::string::npos) n = n.substr(0, dot);
		std::transform(n.begin(), n.end(), n.begin(), ::toupper);
	}
	return n;
}

// Liest smb.conf als root (fuer normale Benutzer oft nicht lesbar).
static std::string readSmbConf() {
	std::string out;
	if (runAsRootCaptured({ "cat", SMB_CONF }, out) != 0) return "";
	return out;
}

// Freigaben mit "msdfs root = yes" heraussuchen.
static std::vector<DfsRoot> listDfsRoots() {
	std::vector<DfsRoot> out;
	DfsRoot cur;
	bool isRoot = false, inSection = false;
	auto flush = [&]() {
		if (inSection && isRoot && !cur.share.empty() && !cur.path.empty()) out.push_back(cur);
		cur = DfsRoot();
		isRoot = false;
	};
	for (auto& line : splitLines(readSmbConf())) {
		std::string l = trimStr(line);
		if (l.empty() || l[0] == '#' || l[0] == ';') continue;
		if (l[0] == '[') {
			flush();
			inSection = true;
			cur.share = trimStr(l.substr(1, l.find(']') - 1));
			continue;
		}
		size_t eq = l.find('=');
		if (eq == std::string::npos) continue;
		std::string key = lowerCopy(trimStr(l.substr(0, eq)));
		std::string val = trimStr(l.substr(eq + 1));
		if (key == "path") cur.path = val;
		else if (key == "comment") cur.comment = val;
		else if (key == "msdfs root" && (lowerCopy(val) == "yes" || val == "1" || lowerCopy(val) == "true")) isRoot = true;
	}
	flush();
	// Domänenbasierte Stämme verwaltet der Dienstteil
	out.erase(std::remove_if(out.begin(), out.end(), [](const DfsRoot& r) { return r.path.rfind("/var/lib/ice2k/dfs/", 0) == 0; }), out.end());
	// Verknüpfungen: Symlinks mit Ziel "msdfs:..."
	for (auto& r : out) {
		std::string raw;
		// "ls -l" liefert Name und Ziel in einer Zeile.
		runAsRootCaptured({ "sh", "-c", "ls -l --time-style=+ '" + r.path + "' 2>/dev/null" }, raw);
		for (auto& line : splitLines(raw)) {
			size_t arrow = line.find(" -> ");
			if (arrow == std::string::npos || line.empty() || line[0] != 'l') continue;
			std::string target = trimStr(line.substr(arrow + 4));
			if (target.rfind("msdfs:", 0) != 0) continue;
			// Name steht vor dem Pfeil, hinter der letzten Mehrfachleerstelle.
			std::string head = trimStr(line.substr(0, arrow));
			size_t sp = head.rfind("  ");
			std::string name = trimStr(sp == std::string::npos ? head : head.substr(sp));
			DfsLink link;
			link.name = name;
			for (auto& t : splitOn(target.substr(6), ',')) if (!trimStr(t).empty()) link.targets.push_back(trimStr(t));
			r.links.push_back(link);
		}
		std::sort(r.links.begin(), r.links.end(), [](const DfsLink& a, const DfsLink& b) { return a.name < b.name; });
	}
	return out;
}

static void reloadSamba() {
	std::string out;
	if (runAsRootCaptured({ "smbcontrol", "all", "reload-config" }, out) != 0)
		runAsRootCaptured({ "systemctl", "reload-or-restart", "samba-ad-dc" }, out);
}

// Legt eine Freigabe mit "msdfs root = yes" an.
static bool createDfsRoot(const std::string& share, const std::string& path, const std::string& comment, FXString& errorMsg) {
	std::string conf = readSmbConf();
	if (conf.empty()) { errorMsg = "Die Datei smb.conf konnte nicht gelesen werden."; return false; }
	for (auto& line : splitLines(conf))
		if (lowerCopy(trimStr(line)) == "[" + lowerCopy(share) + "]") {
			errorMsg = FXString("Es gibt bereits eine Freigabe namens \"") + share.c_str() + "\".";
			return false;
		}
	std::string out;
	if (runAsRootCaptured({ "mkdir", "-p", path }, out) != 0) {
		errorMsg = FXString("Das Verzeichnis konnte nicht angelegt werden:\n") + trimStr(out).c_str();
		return false;
	}
	std::string section = "\n[" + share + "]\n";
	if (!comment.empty()) section += "\tcomment = " + comment + "\n";
	section += "\tpath = " + path + "\n"
	           "\tmsdfs root = yes\n"
	           "\tread only = no\n";
	if (!writeFileAsRoot(SMB_CONF, conf + section, errorMsg)) return false;
	reloadSamba();
	return true;
}

static bool domainCall(const dfsd::Args& a, FXString& errorMsg) {
	std::string out, e;
	if (dfsd::agent(a, "", out, e)) return true;
	errorMsg = e.c_str();
	return false;
}

static bool removeDfsRoot(const DfsRoot& root, FXString& errorMsg) {
	if (root.domain) return domainCall({ "ns-delete", root.share }, errorMsg);
	std::string conf = readSmbConf();
	std::string result;
	bool inTarget = false;
	for (auto& line : splitLines(conf)) {
		std::string l = trimStr(line);
		if (!l.empty() && l[0] == '[') inTarget = lowerCopy(l) == "[" + lowerCopy(root.share) + "]";
		if (inTarget) continue;
		result += line + "\n";
	}
	if (!writeFileAsRoot(SMB_CONF, result, errorMsg)) return false;
	reloadSamba();
	return true;
}

// Verknüpfung = Symlink "msdfs:ziel[,ziel...]"
static bool writeLink(const DfsRoot& root, const DfsLink& link, FXString& errorMsg) {
	if (root.domain) {
		dfsd::Args a = { "link-set", root.share, link.name, link.comment };
		for (size_t i = 0; i < link.targets.size(); i++) a.push_back((link.isOffline(i) ? "-\\\\" : "\\\\") + link.targets[i]);
		return domainCall(a, errorMsg);
	}
	std::string target = "msdfs:";
	for (size_t i = 0; i < link.targets.size(); i++) target += (i ? "," : "") + link.targets[i];
	std::string full = root.path + "/" + link.name;
	std::string out;
	runAsRootCaptured({ "rm", "-f", full }, out);
	if (runAsRootCaptured({ "ln", "-s", target, full }, out) != 0) {
		errorMsg = FXString("Die Verknüpfung konnte nicht angelegt werden:\n") + trimStr(out).c_str();
		return false;
	}
	return true;
}

static bool removeLink(const DfsRoot& root, const DfsLink& link, FXString& errorMsg) {
	if (root.domain) return domainCall({ "link-delete", root.share, link.name }, errorMsg);
	std::string out;
	if (runAsRootCaptured({ "rm", "-f", root.path + "/" + link.name }, out) != 0) {
		errorMsg = FXString("Die Verknüpfung konnte nicht gelöscht werden:\n") + trimStr(out).c_str();
		return false;
	}
	return true;
}

// "\\server\freigabe" -> "server\freigabe"; leer, wenn ungültig.
static std::string normalizeTarget(const std::string& input) {
	std::string t = trimStr(input);
	while (t.size() > 1 && (t[0] == '\\' || t[0] == '/')) t.erase(0, 1);
	for (auto& c : t) if (c == '/') c = '\\';
	size_t sep = t.find('\\');
	if (sep == std::string::npos || sep == 0 || sep + 1 >= t.size()) return "";
	return t;
}

// Seit Server 2003 R2 heißt das Snap-In "DFS-Verwaltung"
static bool r2() { return ice2kedition::tools() >= ice2kedition::Srv03R2; }
static FXString programTitle() { return r2() ? "DFS-Verwaltung" : "Verteiltes Dateisystem (DFS)"; }

static FXString sizeText(long long b) {
	if (b < 1024) return FXString(std::to_string(b).c_str()) + " Byte";
	static const char* const U[] = { "KB", "MB", "GB", "TB" };
	double v = b / 1024.0;
	int i = 0;
	while (v >= 1024 && i < 3) { v /= 1024; i++; }
	FXString s = FXStringFormat(v < 10 ? "%.1f %s" : "%.0f %s", v, U[i]);
	s.substitute('.', ',');
	return s;
}

static FXString displayTarget(const std::string& t) { return FXString("\\\\") + t.c_str(); }

// ---------------------------------------------------------------------
// Dialoge
// ---------------------------------------------------------------------
class NewRootDialog : public FXDialogBox {
	FXDECLARE(NewRootDialog)
private:
	FXTextField *nameField = nullptr, *pathField = nullptr, *commentField = nullptr;
	FXRadioButton *domainRadio = nullptr, *aloneRadio = nullptr;
	FXLabel* where = nullptr;
	std::string host, realm;
protected:
	NewRootDialog() {}
public:
	enum { ID_OK = FXDialogBox::ID_LAST, ID_KIND_DOMAIN, ID_KIND_ALONE };
	void showKind() {
		const bool d = domainRadio->getCheck();
		if (d) pathField->disable(); else pathField->enable();
		where->setText(FXString("Der Stamm ist danach erreichbar unter \\\\") + (d ? realm : host).c_str() + "\\<DFS-Stammname>" +
			(d ? "\nund bleibt es, solange ein Domänencontroller mit dem Stamm läuft." : "\nund hängt von diesem Server ab."));
	}
	long onKind(FXObject*, FXSelector sel, void*) { domainRadio->setCheck(FXSELID(sel) == ID_KIND_DOMAIN); aloneRadio->setCheck(FXSELID(sel) == ID_KIND_ALONE); showKind(); return 1; }
	bool domain() const { return domainRadio->getCheck(); }
	NewRootDialog(FXWindow* owner, const std::string& hostName, const dfsd::State& st)
		: FXDialogBox(owner, "Assistent zum Erstellen eines neuen DFS-Stamms", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,520,0), host(hostName), realm(st.realm) {
		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 12,12,12,12, 0,4);
		new FXLabel(main, "Wählen Sie den Typ des DFS-Stamms:", NULL, JUSTIFY_LEFT);
		domainRadio = new FXRadioButton(main, "D&omänen-DFS-Stamm (im Active Directory gespeichert, mehrere Server möglich)", this, ID_KIND_DOMAIN);
		aloneRadio = new FXRadioButton(main, "&Eigenständiger DFS-Stamm (nur auf diesem Server)", this, ID_KIND_ALONE);
		(st.noDomain.empty() ? domainRadio : aloneRadio)->setCheck(TRUE);
		if (!st.noDomain.empty()) domainRadio->disable();
		where = new FXLabel(main, " \n ", NULL, JUSTIFY_LEFT);
		new FXHorizontalSeparator(main, SEPARATOR_GROOVE | LAYOUT_FILL_X);
		auto row = [&](const char* label, const char* value) {
			FXHorizontalFrame* r = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
			new FXLabel(r, label, NULL, LAYOUT_CENTER_Y | LAYOUT_FIX_WIDTH | JUSTIFY_LEFT, 0,0,150,0);
			FXTextField* tf = new FXTextField(r, 20, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
			tf->setText(value);
			return tf;
		};
		nameField = row("&DFS-Stammname:", "dfs");
		pathField = row("&Ordner:", "/srv/dfs");
		commentField = row("&Kommentar:", "");
		showKind();
		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,10,0, 6,0);
		new FXFrame(btnf, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
		new FXButton(btnf, "OK", NULL, this, ID_OK, BUTTON_NORMAL | BUTTON_DEFAULT | BUTTON_INITIAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH, 0,0,88,0, 4,4,3,3);
		new FXButton(btnf, "Abbrechen", NULL, this, FXDialogBox::ID_CANCEL, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH, 0,0,88,0, 4,4,3,3);
	}
	long onOk(FXObject*, FXSelector, void*) {
		std::string n = trimStr(nameField->getText().text()), p = trimStr(pathField->getText().text());
		if (n.empty() || n.find_first_of(" \\/[]") != std::string::npos) {
			ice2kui::error(this, MBOX_OK, "Neuer DFS-Stamm", "Geben Sie einen Stammnamen ohne Leer- und Sonderzeichen an.");
			return 1;
		}
		if (!domain() && (p.empty() || p[0] != '/')) {
			ice2kui::error(this, MBOX_OK, "Neuer DFS-Stamm", "Geben Sie einen absoluten Pfad für den Ordner an.");
			return 1;
		}
		return handle(this, FXSEL(SEL_COMMAND, ID_ACCEPT), NULL);
	}
	std::string name() const { return trimStr(nameField->getText().text()); }
	std::string path() const { return trimStr(pathField->getText().text()); }
	std::string comment() const { return trimStr(commentField->getText().text()); }
	virtual ~NewRootDialog() {}
};
FXDEFMAP(NewRootDialog) NewRootDialogMap[] = {
	FXMAPFUNC(SEL_COMMAND, NewRootDialog::ID_OK, NewRootDialog::onOk),
	FXMAPFUNCS(SEL_COMMAND, NewRootDialog::ID_KIND_DOMAIN, NewRootDialog::ID_KIND_ALONE, NewRootDialog::onKind),
};
FXIMPLEMENT(NewRootDialog, FXDialogBox, NewRootDialogMap, ARRAYNUMBER(NewRootDialogMap))

// "Neue DFS-Verknüpfung" und "Neues Replikat" -- dasselbe Formular, nur
// ohne Namensfeld beim Replikat.
class LinkDialog : public FXDialogBox {
	FXDECLARE(LinkDialog)
private:
	FXTextField *nameField = nullptr, *targetField = nullptr;
protected:
	LinkDialog() {}
public:
	enum { ID_OK = FXDialogBox::ID_LAST };
	LinkDialog(FXWindow* owner, const FXString& title, bool withName, const FXString& intro)
		: FXDialogBox(owner, title, DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,460,0) {
		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 12,12,12,12, 0,4);
		new FXLabel(main, intro, NULL, JUSTIFY_LEFT);
		new FXHorizontalSeparator(main, SEPARATOR_GROOVE | LAYOUT_FILL_X);
		auto row = [&](const char* label, const char* value) {
			FXHorizontalFrame* r = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
			new FXLabel(r, label, NULL, LAYOUT_CENTER_Y | LAYOUT_FIX_WIDTH | JUSTIFY_LEFT, 0,0,170,0);
			FXTextField* tf = new FXTextField(r, 20, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
			tf->setText(value);
			return tf;
		};
		// Beschriftungen wie dfsgui.dll (Dialoge 194 und 205).
		if (withName) nameField = row("&Verknüpfungsname:", "");
		targetField = row(withName ? "&Benutzer zu diesem freigegebenen Ordner senden:"
		                           : "&Benutzer an diesen freigegebenen Ordner verweisen:", "\\\\server\\freigabe");
		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,10,0, 6,0);
		new FXFrame(btnf, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
		new FXButton(btnf, "OK", NULL, this, ID_OK, BUTTON_NORMAL | BUTTON_DEFAULT | BUTTON_INITIAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH, 0,0,88,0, 4,4,3,3);
		new FXButton(btnf, "Abbrechen", NULL, this, FXDialogBox::ID_CANCEL, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH, 0,0,88,0, 4,4,3,3);
	}
	long onOk(FXObject*, FXSelector, void*) {
		if (nameField) {
			std::string n = trimStr(nameField->getText().text());
			if (n.empty() || n.find_first_of(" \\/") != std::string::npos) {
				ice2kui::error(this, MBOX_OK, "DFS", "Geben Sie einen Verknüpfungsnamen ohne Leer- und Sonderzeichen an.");
				return 1;
			}
		}
		if (normalizeTarget(targetField->getText().text()).empty()) {
			ice2kui::error(this, MBOX_OK, "DFS", "Geben Sie das Verweisziel als UNC-Pfad an, z.B. \\\\server\\freigabe.");
			return 1;
		}
		return handle(this, FXSEL(SEL_COMMAND, ID_ACCEPT), NULL);
	}
	std::string name() const { return nameField ? trimStr(nameField->getText().text()) : std::string(); }
	std::string target() const { return normalizeTarget(targetField->getText().text()); }
	virtual ~LinkDialog() {}
};
FXDEFMAP(LinkDialog) LinkDialogMap[] = {
	FXMAPFUNC(SEL_COMMAND, LinkDialog::ID_OK, LinkDialog::onOk),
};
FXIMPLEMENT(LinkDialog, FXDialogBox, LinkDialogMap, ARRAYNUMBER(LinkDialogMap))

// ---------------------------------------------------------------------
// Hauptfenster
// ---------------------------------------------------------------------
class DfsWindow : public FXMainWindow {
	FXDECLARE(DfsWindow)
private:
	FXTreeList* tree = nullptr;
	mmc::List* list = nullptr;
	mmc::Console* console = nullptr;
	FXLabel* statusbar = nullptr;
	FXTreeItem* rootItem = nullptr;
	FXIcon *icoRoot = nullptr, *icoDfs = nullptr, *icoLink = nullptr, *icoTarget = nullptr;
	std::vector<DfsRoot> roots;
	std::map<FXTreeItem*, std::pair<int, int>> itemIndex;   // Baumknoten -> (Stamm, Verknüpfung oder -1)
	std::string host;
	dfsd::State ad;
	FXTreeItem* replItem = nullptr;
	std::map<FXTreeItem*, int> groupIndex;                  // Baumknoten -> Replikationsgruppe
	int menuGroup = -1;
protected:
	DfsWindow() {}
public:
	enum { ID_TREE = FXMainWindow::ID_LAST, ID_LIST, ID_NEW_ROOT, ID_DELETE_ROOT, ID_NEW_LINK,
	       ID_DELETE_LINK, ID_NEW_REPLICA, ID_DELETE_REPLICA, ID_REFRESH, ID_ABOUT,
	       ID_TOGGLE, ID_SERVERS, ID_NEW_GROUP, ID_GROUP_PROPS, ID_DELETE_GROUP, ID_ADD_MEMBER, ID_REMOVE_MEMBER };

	DfsWindow(FXApp* a);
	virtual void create();
	long onTree(FXObject*, FXSelector, void*);
	long onTreeRight(FXObject*, FXSelector, void*);
	long onListRight(FXObject*, FXSelector, void*);
	long onListDouble(FXObject*, FXSelector, void*);
	long onNewRoot(FXObject*, FXSelector, void*);
	long onDeleteRoot(FXObject*, FXSelector, void*);
	long onNewLink(FXObject*, FXSelector, void*);
	long onDeleteLink(FXObject*, FXSelector, void*);
	long onNewReplica(FXObject*, FXSelector, void*);
	long onDeleteReplica(FXObject*, FXSelector, void*);
	long onRefresh(FXObject*, FXSelector, void*);
	long onAbout(FXObject*, FXSelector, void*);
	long onToggle(FXObject*, FXSelector, void*);
	long onServers(FXObject*, FXSelector, void*);
	long onNewGroup(FXObject*, FXSelector, void*);
	long onGroupProps(FXObject*, FXSelector, void*);
	long onDeleteGroup(FXObject*, FXSelector, void*);
	long onAddMember(FXObject*, FXSelector, void*);
	long onRemoveMember(FXObject*, FXSelector, void*);
	bool replPage() const { return tree->getCurrentItem() && (tree->getCurrentItem() == replItem || groupIndex.count(tree->getCurrentItem())); }
	int currentGroup() const;
	std::string unc(const DfsRoot& r) const { return "\\\\" + (r.domain ? ad.realm : host) + "\\" + r.share; }
	bool joinServer(FXWindow* w, const DfsRoot& r, const std::string& server);
	bool prepareMember(FXWindow* w, dfsd::Member& m, int& files);
	bool memberDialog(FXWindow* w, dfsd::Member& m);
	bool distribute(FXWindow* w, const dfsd::Group& g, const std::vector<dfsd::Member>& gone = {});
	std::string sshOf(const dfsd::Member& m) const { return m.host == localHost() ? "" : m.ssh.empty() ? m.host : m.ssh; }
	std::string localHost() const { return selfName; }
	std::string selfName;
	void reload();
	void showFor(FXTreeItem* item);
	void treeMenu(FXMenuPane* menu);
	void listMenu(FXMenuPane* menu);
	int currentRoot() const;
	int currentLink() const;
	virtual ~DfsWindow() {}
};

FXDEFMAP(DfsWindow) DfsWindowMap[] = {
	FXMAPFUNC(SEL_CHANGED, DfsWindow::ID_TREE, DfsWindow::onTree),
	FXMAPFUNC(SEL_RIGHTBUTTONRELEASE, DfsWindow::ID_TREE, DfsWindow::onTreeRight),
	FXMAPFUNC(SEL_RIGHTBUTTONRELEASE, DfsWindow::ID_LIST, DfsWindow::onListRight),
	FXMAPFUNC(SEL_DOUBLECLICKED, DfsWindow::ID_LIST, DfsWindow::onListDouble),
	FXMAPFUNC(SEL_COMMAND, DfsWindow::ID_NEW_ROOT, DfsWindow::onNewRoot),
	FXMAPFUNC(SEL_COMMAND, DfsWindow::ID_DELETE_ROOT, DfsWindow::onDeleteRoot),
	FXMAPFUNC(SEL_COMMAND, DfsWindow::ID_NEW_LINK, DfsWindow::onNewLink),
	FXMAPFUNC(SEL_COMMAND, DfsWindow::ID_DELETE_LINK, DfsWindow::onDeleteLink),
	FXMAPFUNC(SEL_COMMAND, DfsWindow::ID_NEW_REPLICA, DfsWindow::onNewReplica),
	FXMAPFUNC(SEL_COMMAND, DfsWindow::ID_DELETE_REPLICA, DfsWindow::onDeleteReplica),
	FXMAPFUNC(SEL_COMMAND, DfsWindow::ID_REFRESH, DfsWindow::onRefresh),
	FXMAPFUNC(SEL_COMMAND, DfsWindow::ID_TOGGLE, DfsWindow::onToggle),
	FXMAPFUNC(SEL_COMMAND, DfsWindow::ID_SERVERS, DfsWindow::onServers),
	FXMAPFUNC(SEL_COMMAND, DfsWindow::ID_NEW_GROUP, DfsWindow::onNewGroup),
	FXMAPFUNC(SEL_COMMAND, DfsWindow::ID_GROUP_PROPS, DfsWindow::onGroupProps),
	FXMAPFUNC(SEL_COMMAND, DfsWindow::ID_DELETE_GROUP, DfsWindow::onDeleteGroup),
	FXMAPFUNC(SEL_COMMAND, DfsWindow::ID_ADD_MEMBER, DfsWindow::onAddMember),
	FXMAPFUNC(SEL_COMMAND, DfsWindow::ID_REMOVE_MEMBER, DfsWindow::onRemoveMember),
	FXMAPFUNC(SEL_COMMAND, DfsWindow::ID_ABOUT, DfsWindow::onAbout),
};
FXIMPLEMENT(DfsWindow, FXMainWindow, DfsWindowMap, ARRAYNUMBER(DfsWindowMap))

DfsWindow::DfsWindow(FXApp* a)
	: FXMainWindow(a, programTitle(), NULL, NULL, DECOR_ALL, 0,0, 900,560) {
	host = netbiosName();
	// Symbole aus dfsgui.dll (deutsches Windows 2000 SP4).
	icoRoot = new FXPNGIcon(a, resico_dfs_root, IMAGE_NEAREST);
	icoDfs = new FXPNGIcon(a, resico_dfs_dfsroot, IMAGE_NEAREST);
	icoLink = new FXPNGIcon(a, resico_dfs_link, IMAGE_NEAREST);
	icoTarget = new FXPNGIcon(a, resico_dfs_replica, IMAGE_NEAREST);
	for (FXIcon* i : { icoRoot, icoDfs, icoLink, icoTarget }) i->create();

	console = new mmc::Console(this, ID_REFRESH, ID_ABOUT);
	console->canConnect = true;
	console->treeMenu = [this](FXMenuPane* m) { treeMenu(m); };
	console->listMenu = [this](FXMenuPane* m) { listMenu(m); };
	console->deleteNames = { "DFS-Stamm löschen", "DFS-Verknüpfung entfernen", "Replikat entfernen", "Replikationsgruppe löschen", "Mitglied entfernen" };
	FXMenuBar* menubar = new FXMenuBar(this, LAYOUT_SIDE_TOP | LAYOUT_FILL_X);
	new FXMenuTitle(menubar, "V&organg", NULL, console->actionMenu());
	new FXMenuTitle(menubar, "&Ansicht", NULL, console->viewPane());
	FXMenuPane* hilfe = new FXMenuPane(this);
	new FXMenuTitle(menubar, "&?", NULL, hilfe);
	new FXMenuCommand(hilfe, "&Info", NULL, this, ID_ABOUT);

	FXToolBar* toolbar = new FXToolBar(this, LAYOUT_SIDE_TOP | LAYOUT_FILL_X | FRAME_RAISED);
	console->toolbar(toolbar);
	new FXToolTip(getApp());

	statusbar = new FXLabel(this, " ", NULL, LABEL_NORMAL | FRAME_SUNKEN | LAYOUT_SIDE_BOTTOM | LAYOUT_FILL_X | JUSTIFY_LEFT, 0,0,0,0, 4,4,2,2);

	FXSplitter* splitter = new FXSplitter(this, LAYOUT_FILL_X | LAYOUT_FILL_Y | SPLITTER_TRACKING);
	FXPacker* treeframe = new FXPacker(splitter, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_Y, 0,0,300,0, 0,0,0,0);
	tree = new FXTreeList(treeframe, this, ID_TREE,
	                      LAYOUT_FILL_X | LAYOUT_FILL_Y | TREELIST_SHOWS_BOXES | TREELIST_SHOWS_LINES | TREELIST_BROWSESELECT | TREELIST_ROOT_BOXES);
	FXPacker* listframe = new FXPacker(splitter, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	list = new mmc::List(listframe, this, ID_LIST, LAYOUT_FILL_X | LAYOUT_FILL_Y);
	console->attach(tree, treeframe, list);
	console->part("Standardsym&bolleiste", toolbar);
	console->part("&Statusleiste", statusbar);
}

void DfsWindow::create() {
	FXMainWindow::create();
	reload();
	show(PLACEMENT_SCREEN);
}

void DfsWindow::reload() {
	// Auswahl merken, damit sie eine Änderung übersteht.
	std::string selRoot, selLink;
	{
		auto it = itemIndex.find(tree->getCurrentItem());
		if (it != itemIndex.end() && it->second.first < (int)roots.size()) {
			selRoot = roots[it->second.first].share;
			if (it->second.second >= 0 && it->second.second < (int)roots[it->second.first].links.size())
				selLink = roots[it->second.first].links[it->second.second].name;
		}
	}
	const bool wasRepl = tree->getCurrentItem() && tree->getCurrentItem() == replItem;
	const std::string selGroup = groupIndex.count(tree->getCurrentItem()) ? ad.groups[groupIndex[tree->getCurrentItem()]].name : "";
	getApp()->beginWaitCursor();
	roots.clear();
	std::string out, e;
	ad = dfsd::State();
	if (g_haveRoot) {
		if (dfsd::agent({ "state" }, "", out, e)) ad = dfsd::parse(out); else ad.noDomain = e;
	} else ad.noDomain = "Ohne Root-Rechte ist das Active Directory nicht lesbar.";
	selfName = ad.host;
	for (auto& n : ad.spaces) {
		DfsRoot r;
		r.domain = true;
		r.share = n.name; r.comment = n.comment; r.servers = n.servers;
		r.path = "Active Directory";
		for (auto& l : n.links) {
			DfsLink x;
			x.name = l.path; x.comment = l.comment;
			for (auto& t : l.targets) { x.targets.push_back(t.unc); x.offline.push_back(!t.online); }
			r.links.push_back(x);
		}
		roots.push_back(r);
	}
	for (auto& r : listDfsRoots()) roots.push_back(r);
	getApp()->endWaitCursor();
	tree->clearItems();
	itemIndex.clear();
	groupIndex.clear();
	rootItem = tree->appendItem(0, r2() ? "Namespaces" : "Verteiltes Dateisystem (DFS)", icoRoot, icoRoot);
	for (size_t i = 0; i < roots.size(); i++) {
		FXTreeItem* ri = tree->appendItem(rootItem, unc(roots[i]).c_str(), icoDfs, icoDfs);
		itemIndex[ri] = { (int)i, -1 };
		for (size_t j = 0; j < roots[i].links.size(); j++) {
			FXTreeItem* li = tree->appendItem(ri, roots[i].links[j].name.c_str(), icoLink, icoLink);
			itemIndex[li] = { (int)i, (int)j };
		}
		tree->expandTree(ri);
	}
	tree->expandTree(rootItem);
	replItem = tree->appendItem(0, "Replikation", icoLink, icoLink);
	for (size_t i = 0; i < ad.groups.size(); i++) groupIndex[tree->appendItem(replItem, ad.groups[i].name.c_str(), icoTarget, icoTarget)] = (int)i;
	tree->expandTree(replItem);
	FXTreeItem* select = wasRepl || !selGroup.empty() ? replItem : rootItem;
	for (auto& g : groupIndex) if (ad.groups[g.second].name == selGroup) select = g.first;
	for (auto& kv : itemIndex) {
		const DfsRoot& r = roots[kv.second.first];
		if (r.share != selRoot) continue;
		if (kv.second.second < 0 && selLink.empty()) select = kv.first;
		else if (kv.second.second >= 0 && r.links[kv.second.second].name == selLink) select = kv.first;
	}
	tree->setCurrentItem(select);
	tree->selectItem(select);
	tree->makeItemVisible(select);
	showFor(select);
}

int DfsWindow::currentRoot() const {
	auto it = itemIndex.find(tree->getCurrentItem());
	return it == itemIndex.end() ? -1 : it->second.first;
}

int DfsWindow::currentLink() const {
	auto it = itemIndex.find(tree->getCurrentItem());
	return it == itemIndex.end() ? -1 : it->second.second;
}

void DfsWindow::showFor(FXTreeItem* item) {
	while (list->getNumHeaders() > 0) list->removeHeader(0);
	list->clearItems();
	if (item == replItem) {
		list->appendHeader("Replikationsgruppe", NULL, 170);
		list->appendHeader("Mitglieder", NULL, 210);
		list->appendHeader("Status", NULL, 150);
		list->appendHeader("Größe", NULL, 80);
		list->appendHeader("Ausstehend", NULL, 80);
		list->appendHeader("Konflikte", NULL, 70);
		for (auto& g : ad.groups) {
			std::string m;
			for (auto& x : g.members) m += (m.empty() ? "" : ", ") + x.host.substr(0, x.host.find('.'));
			list->appendItem(FXString(g.name.c_str()) + "\t" + m.c_str() + "\t" + g.status().c_str() + "\t" + sizeText(g.bytes) + "\t" + FXStringVal((FXint)g.needItems) + "\t" + FXStringVal((FXint)g.conflicts), icoTarget, icoTarget);
		}
		statusbar->setText(ad.groups.empty() ? " Noch keine Replikationsgruppe. Rechtsklick: Neue Replikationsgruppe." : " \"Aktualisieren\" (F5) zeigt den neuesten Stand.");
		return;
	}
	if (groupIndex.count(item)) {
		const dfsd::Group& g = ad.groups[groupIndex[item]];
		list->appendHeader("Mitglied", NULL, 190);
		list->appendHeader("Lokaler Pfad", NULL, 200);
		list->appendHeader("Verbindung", NULL, 120);
		list->appendHeader("Abgeglichen", NULL, 80);
		list->appendHeader("Ausstehend", NULL, 80);
		for (auto& m : g.members)
			list->appendItem(FXString(m.host.c_str()) + "\t" + m.path.c_str() + "\t" + (m.connection == "self" ? "Dieser Server" : m.connection == "on" ? "Verbunden" : m.connection == "off" ? "Getrennt" : "-") + "\t" +
			                 (m.percent < 0 ? FXString("-") : FXStringVal(m.connection == "self" && g.needItems ? (FXint)(100 - 100 * g.needBytes / std::max(1LL, g.bytes)) : m.percent) + " %") + "\t" + FXStringVal((FXint)(m.connection == "self" ? g.needItems : m.missing)), icoTarget, icoTarget);
		statusbar->setText(FXString(" ") + g.status().c_str() + (g.conflicts ? FXString("  --  ") + FXStringVal((FXint)g.conflicts) + " Konfliktkopie(n), erkennbar an \"sync-conflict\" im Dateinamen" : FXString("")));
		return;
	}
	auto it = itemIndex.find(item);
	if (it == itemIndex.end()) {
		// Wurzel: die Stämme dieses Servers
		list->appendHeader("DFS-Stamm", NULL, 240);
		list->appendHeader("Ordner", NULL, 240);
		list->appendHeader("Verknüpfungen", NULL, 110);
		list->appendHeader("Kommentar", NULL, 200);
		for (auto& r : roots)
			list->appendItem(FXString(unc(r).c_str()) + "\t" + (r.domain ? "Active Directory" : r.path.c_str()) + "\t" +
			                 FXString(std::to_string(r.links.size()).c_str()) + "\t" + r.comment.c_str(), icoDfs, icoDfs);
		statusbar->setText(roots.empty()
			? " Kein DFS-Stamm eingerichtet. Rechtsklick: Neuen DFS-Stamm anlegen."
			: FXString(" ") + FXString(std::to_string(roots.size()).c_str()) + " DFS-Stamm/Stämme");
		return;
	}
	const DfsRoot& r = roots[it->second.first];
	if (it->second.second < 0) {
		// Stamm: seine Verknüpfungen
		list->appendHeader("DFS-Verknüpfung", NULL, 200);
		list->appendHeader("Verweisziel", NULL, 300);
		list->appendHeader("Replikate", NULL, 90);
		list->appendHeader("Status", NULL, 120);
		for (auto& l : r.links)
			list->appendItem(FXString(l.name.c_str()) + "\t" + (l.targets.empty() ? FXString("-") : displayTarget(l.targets[0])) + "\t" +
			                 FXString(std::to_string(l.targets.size()).c_str()) + "\t" + (std::count(l.offline.begin(), l.offline.end(), true) == (int)l.targets.size() && !l.targets.empty() ? "Offline" : "Aktiviert"), icoLink, icoLink);
		if (r.domain) {
			std::string on, missing;
			for (auto& x : r.servers) on += (on.empty() ? "" : ", ") + x.substr(0, x.find('.'));
			for (auto& c : ad.controllers) if (std::find(r.servers.begin(), r.servers.end(), c) == r.servers.end()) missing += (missing.empty() ? "" : ", ") + c.substr(0, c.find('.'));
			statusbar->setText(FXString(" Stammreplikate: ") + on.c_str() + (missing.empty() ? FXString("") : FXString("  --  Achtung: fehlt auf ") + missing.c_str() + ". Clients, die dort landen, finden den Stamm nicht."));
			return;
		}
		statusbar->setText(FXString(" ") + r.path.c_str() + "  --  Rechtsklick in die Liste: Verknüpfung anlegen oder löschen.");
		return;
	}
	// Verknüpfung: ihre Verweisziele (im Original die Replikate)
	const DfsLink& l = r.links[it->second.second];
	list->appendHeader("Verweisziel", NULL, 320);
	list->appendHeader("Status", NULL, 140);
	for (size_t i = 0; i < l.targets.size(); i++) list->appendItem(displayTarget(l.targets[i]) + (l.isOffline(i) ? "\tOffline" : "\tAktiviert"), icoTarget, icoTarget);
	statusbar->setText(FXString(" Verknüpfung ") + l.name.c_str() + "  --  Rechtsklick in die Liste: Replikat hinzufügen oder entfernen.");
}

long DfsWindow::onTree(FXObject*, FXSelector, void*) {
	showFor(tree->getCurrentItem());
	return 1;
}

void DfsWindow::treeMenu(FXMenuPane* menu) {
	if (tree->getCurrentItem() == replItem) { new FXMenuCommand(menu, "&Neue Replikationsgruppe...", NULL, this, ID_NEW_GROUP); return; }
	if (replPage()) {
		new FXMenuCommand(menu, "&Neues Mitglied...", NULL, this, ID_ADD_MEMBER);
		new FXMenuCommand(menu, "Replikationsgruppe &löschen", NULL, this, ID_DELETE_GROUP);
		new FXMenuCommand(menu, "&Eigenschaften", NULL, this, ID_GROUP_PROPS);
		return;
	}
	if (currentRoot() < 0) {
		new FXMenuCommand(menu, "Ne&uen DFS-Stamm...", NULL, this, ID_NEW_ROOT);
	} else if (currentLink() < 0) {
		new FXMenuCommand(menu, "Neue DFS-&Verknüpfung...", NULL, this, ID_NEW_LINK);
		if (roots[currentRoot()].domain) new FXMenuCommand(menu, "&Stammreplikate...", NULL, this, ID_SERVERS);
		new FXMenuCommand(menu, "DFS-Stamm &löschen", NULL, this, ID_DELETE_ROOT);
	} else {
		new FXMenuCommand(menu, "Neues &Replikat...", NULL, this, ID_NEW_REPLICA);
		new FXMenuCommand(menu, "DFS-Ver&knüpfung entfernen", NULL, this, ID_DELETE_LINK);
	}
}

long DfsWindow::onTreeRight(FXObject*, FXSelector, void* ptr) { return console->treeRightClick(ptr); }

void DfsWindow::listMenu(FXMenuPane* menu) {
	if (tree->getCurrentItem() == replItem) {
		if (list->currentRow() < 0) return;
		new FXMenuCommand(menu, "Replikationsgruppe &löschen", NULL, this, ID_DELETE_GROUP);
		new FXMenuCommand(menu, "&Eigenschaften", NULL, this, ID_GROUP_PROPS);
		return;
	}
	if (replPage()) { if (list->currentRow() >= 0) new FXMenuCommand(menu, "Mitglied &entfernen", NULL, this, ID_REMOVE_MEMBER); return; }
	if (currentRoot() < 0) return;
	if (currentLink() < 0) new FXMenuCommand(menu, "DFS-Ver&knüpfung entfernen", NULL, this, ID_DELETE_LINK);
	else {
		// Text 401 aus dfsgui.dll
		if (roots[currentRoot()].domain) new FXMenuCommand(menu, "Replikat &offline/online schalten", NULL, this, ID_TOGGLE);
		new FXMenuCommand(menu, "&Replikat entfernen", NULL, this, ID_DELETE_REPLICA);
	}
}

long DfsWindow::onListRight(FXObject*, FXSelector, void* ptr) { return console->listRightClick(ptr); }
long DfsWindow::onListDouble(FXObject*, FXSelector, void*) {
	console->openChild(list->rowText(list->currentRow()).section('\t', 0));
	return 1;
}

long DfsWindow::onNewRoot(FXObject*, FXSelector, void*) {
	if (!g_haveRoot) { ice2kui::error(this, MBOX_OK, "DFS", "Ohne Root-Rechte kann nichts geändert werden."); return 1; }
	NewRootDialog dlg(this, host, ad);
	if (!dlg.execute(PLACEMENT_OWNER)) return 1;
	FXString errorMsg;
	if (dlg.domain()) {
		if (!domainCall({ "ns-create", dlg.name(), dlg.comment() }, errorMsg)) { ice2kui::error(this, MBOX_OK, "Neuer DFS-Stamm", "%s", errorMsg.text()); return 1; }
		reload();
		for (auto& i : itemIndex) if (i.second.second < 0 && roots[i.second.first].domain && lowerCopy(roots[i.second.first].share) == lowerCopy(dlg.name())) { tree->setCurrentItem(i.first); tree->selectItem(i.first); showFor(i.first); }
		if (ad.controllers.size() > 1 && ice2kui::question(this, MBOX_YES_NO, "Neuer DFS-Stamm",
			"Die Domäne hat %d Domänencontroller. Clients landen über den Domänennamen auf irgendeinem\ndavon. Der Stamm sollte deshalb auf allen eingerichtet sein.\n\nMöchten Sie das jetzt tun?", (int)ad.controllers.size()) == MBOX_CLICKED_YES) onServers(NULL, 0, NULL);
		return 1;
	}
	if (!createDfsRoot(dlg.name(), dlg.path(), dlg.comment(), errorMsg))
		ice2kui::error(this, MBOX_OK, "Neuer DFS-Stamm", "%s", errorMsg.text());
	reload();
	return 1;
}

long DfsWindow::onDeleteRoot(FXObject*, FXSelector, void*) {
	int ri = currentRoot();
	if (ri < 0 || currentLink() >= 0) return 1;
	if (roots[ri].domain) {
		if (ice2kui::question(this, MBOX_YES_NO, programTitle().text(),
			"Hiermit wird der DFS-Stamm %s gelöscht. Clients werden nicht mehr auf dieses\nverteilte Dateisystem (DFS) zugreifen können. Möchten Sie fortfahren?\n\n"
			"Der Stamm wird samt %d Verknüpfung(en) aus dem Active Directory entfernt. Die Dateien\nauf den Verweiszielen bleiben erhalten.", unc(roots[ri]).c_str(), (int)roots[ri].links.size()) != MBOX_CLICKED_YES) return 1;
		FXString e;
		if (!removeDfsRoot(roots[ri], e)) ice2kui::error(this, MBOX_OK, "DFS", "%s", e.text());
		reload();
		return 1;
	}
	// Wortlaut wie dfsgui.dll (Text 190), ergänzt um das, was hier wirklich
	// passiert.
	if (ice2kui::question(this, MBOX_YES_NO, "Verteiltes Dateisystem (DFS)",
	        "Hiermit wird der DFS-Stamm gelöscht. Clients werden nicht mehr auf dieses\n"
	        "verteilte Dateisystem (DFS) zugreifen können. Möchten Sie fortfahren?\n\n"
	        "Die Freigabe \"%s\" wird aus der Konfiguration genommen; das Verzeichnis %s\n"
	        "und die darin liegenden Verknüpfungen bleiben erhalten.",
	        roots[ri].share.c_str(), roots[ri].path.c_str()) != MBOX_CLICKED_YES) return 1;
	FXString errorMsg;
	if (!removeDfsRoot(roots[ri], errorMsg)) ice2kui::error(this, MBOX_OK, "DFS", "%s", errorMsg.text());
	reload();
	return 1;
}

long DfsWindow::onNewLink(FXObject*, FXSelector, void*) {
	int ri = currentRoot();
	if (ri < 0) return 1;
	if (!g_haveRoot) { ice2kui::error(this, MBOX_OK, "DFS", "Ohne Root-Rechte kann nichts geändert werden."); return 1; }
	LinkDialog dlg(this, "Neue DFS-Verknüpfung erstellen", true,
		FXString("Die Verknüpfung erscheint unter ") + unc(roots[ri]).c_str() +
		"\\<Name>\nund verweist auf eine Freigabe eines anderen Servers.");
	if (!dlg.execute(PLACEMENT_OWNER)) return 1;
	DfsLink link;
	link.name = dlg.name();
	link.targets = { dlg.target() };
	for (auto& l : roots[ri].links) if (lowerCopy(l.name) == lowerCopy(link.name)) { ice2kui::error(this, MBOX_OK, "DFS", "Eine Verknüpfung mit diesem Namen gibt es bereits."); return 1; }
	FXString errorMsg;
	if (!writeLink(roots[ri], link, errorMsg)) ice2kui::error(this, MBOX_OK, "DFS", "%s", errorMsg.text());
	reload();
	return 1;
}

long DfsWindow::onDeleteLink(FXObject*, FXSelector, void*) {
	int ri = currentRoot(), li = currentLink();
	if (ri < 0) return 1;
	if (li < 0) {
		int idx = list->currentRow();
		if (idx < 0 || idx >= (int)roots[ri].links.size()) return 1;
		li = idx;
	}
	// Text 193 aus dfsgui.dll.
	if (ice2kui::question(this, MBOX_YES_NO, "Verteiltes Dateisystem (DFS)",
	        "Dies entfernt die DFS-Verknüpfung %s vom logischen Namespace.\n"
	        "Es werden keine Daten auf dem DFS-Verknüpfungsziel gelöscht.\n\n"
	        "Möchten Sie fortfahren?", roots[ri].links[li].name.c_str()) != MBOX_CLICKED_YES) return 1;
	FXString errorMsg;
	if (!removeLink(roots[ri], roots[ri].links[li], errorMsg)) ice2kui::error(this, MBOX_OK, "DFS", "%s", errorMsg.text());
	reload();
	return 1;
}

long DfsWindow::onNewReplica(FXObject*, FXSelector, void*) {
	int ri = currentRoot(), li = currentLink();
	if (ri < 0 || li < 0) {
		ice2kui::information(this, MBOX_OK, "DFS", "Wählen Sie zuerst die Verknüpfung, zu der ein Replikat gehören soll.");
		return 1;
	}
	LinkDialog dlg(this, "Neues Replikat hinzufügen", false,
		FXString("Zusätzliches Verweisziel für die Verknüpfung \"") + roots[ri].links[li].name.c_str() + "\".\n"
		"Clients wählen eines der Ziele aus. Damit der Inhalt überall gleich ist, legen Sie unter\n\"Replikation\" eine Gruppe mit beiden Ordnern an.");
	if (!dlg.execute(PLACEMENT_OWNER)) return 1;
	DfsLink link = roots[ri].links[li];
	if (std::find(link.targets.begin(), link.targets.end(), dlg.target()) != link.targets.end()) {
		ice2kui::error(this, MBOX_OK, "DFS", "Dieses Verweisziel ist bereits eingetragen.");
		return 1;
	}
	link.targets.push_back(dlg.target());
	FXString errorMsg;
	if (!writeLink(roots[ri], link, errorMsg)) ice2kui::error(this, MBOX_OK, "DFS", "%s", errorMsg.text());
	reload();
	return 1;
}

long DfsWindow::onDeleteReplica(FXObject*, FXSelector, void*) {
	int ri = currentRoot(), li = currentLink();
	int idx = list->currentRow();
	if (ri < 0 || li < 0 || idx < 0 || idx >= (int)roots[ri].links[li].targets.size()) return 1;
	DfsLink link = roots[ri].links[li];
	if (link.targets.size() <= 1) {
		ice2kui::information(this, MBOX_OK, "Verteiltes Dateisystem (DFS)",
			"Das letzte Replikat lässt sich nicht entfernen.\n\n"
			"Entfernen Sie stattdessen die DFS-Verknüpfung.");
		return 1;
	}
	// Text 192 aus dfsgui.dll.
	if (ice2kui::question(this, MBOX_YES_NO, "Verteiltes Dateisystem (DFS)",
	        "Dies entfernt das Replikat %s von dieser DFS-Verknüpfung.\n\n"
	        "Möchten Sie fortfahren?", displayTarget(link.targets[idx]).text()) != MBOX_CLICKED_YES) return 1;
	link.targets.erase(link.targets.begin() + idx);
	if (idx < (int)link.offline.size()) link.offline.erase(link.offline.begin() + idx);
	FXString errorMsg;
	if (!writeLink(roots[ri], link, errorMsg)) ice2kui::error(this, MBOX_OK, "DFS", "%s", errorMsg.text());
	reload();
	return 1;
}

// ---------------------------------------------------------------------
// Domänenbasierte Stämme
// ---------------------------------------------------------------------
long DfsWindow::onToggle(FXObject*, FXSelector, void*) {
	const int ri = currentRoot(), li = currentLink(), i = list->currentRow();
	if (ri < 0 || li < 0 || i < 0 || !roots[ri].domain || i >= (int)roots[ri].links[li].targets.size()) return 1;
	DfsLink l = roots[ri].links[li];
	l.offline.resize(l.targets.size());
	l.offline[i] = !l.offline[i];
	if (std::count(l.offline.begin(), l.offline.end(), true) == (int)l.targets.size() && ice2kui::question(this, MBOX_YES_NO, programTitle().text(),
		"Danach ist kein Verweisziel mehr online. Clients finden die Verknüpfung nicht mehr.\n\nMöchten Sie fortfahren?") != MBOX_CLICKED_YES) return 1;
	FXString e;
	if (!writeLink(roots[ri], l, e)) ice2kui::error(this, MBOX_OK, "DFS", "%s", e.text());
	reload();
	return 1;
}

// Stamm auf einem weiteren Domänencontroller einrichten. Der muss den Stamm
// schon aus dem Active Directory kennen; das dauert unter Umständen etwas.
bool DfsWindow::joinServer(FXWindow* w, const DfsRoot& r, const std::string& server) {
	std::string e;
	const bool ok = dfsd::onHost(w, server == selfName ? "" : server, [&] {
		std::string out;
		getApp()->beginWaitCursor();
		bool done = false;
		for (int i = 0; i < 6 && !(done = dfsd::agent({ "ns-join", r.share }, "", out, e)) && e.find("gibt es nicht") != std::string::npos; i++) sleep(2);
		getApp()->endWaitCursor();
		if (!done) ice2kui::error(w, MBOX_OK, programTitle().text(), "Der Stamm konnte auf %s nicht eingerichtet werden.\n\n%s%s", server.c_str(), e.c_str(),
			e.find("gibt es nicht") != std::string::npos ? "\n\nDie Active Directory-Replikation hat ihn dort noch nicht bekannt gemacht. Versuchen Sie es\nin einigen Minuten noch einmal." : "");
		return done;
	});
	return ok;
}

long DfsWindow::onServers(FXObject*, FXSelector, void*) {
	const int ri = currentRoot();
	if (ri < 0 || !roots[ri].domain) return 1;
	DfsRoot r = roots[ri];
	ice2kui::Dlg d(this, ("Stammreplikate von " + unc(r)).c_str());
	d.button(d.buttons(), "Schließen", [&] { d.finish(true); }, BUTTON_DEFAULT | BUTTON_INITIAL);
	ice2kui::text(&d, "Clients lösen den Domänennamen auf irgendeinen Domänencontroller auf. Richten Sie den\nStamm deshalb auf jedem ein. Neue Verknüpfungen kommen über das Active Directory an.");
	mmc::List* l = ice2kui::listBox(&d, 130, { { "Domänencontroller", 270 }, { "Stamm", 130 } });
	auto fill = [&] {
		l->clearItems();
		for (auto& c : ad.controllers) l->appendItem(FXString(c.c_str()) + "\t" + (std::find(r.servers.begin(), r.servers.end(), c) != r.servers.end() ? "Eingerichtet" : "Fehlt"), icoTarget, icoTarget);
		if (!ad.controllers.empty()) l->selectRow(0);
	};
	fill();
	FXHorizontalFrame* b = ice2kui::row(&d, LAYOUT_RIGHT | PACK_UNIFORM_WIDTH);
	d.button(b, "&Hinzufügen", [&] {
		const int i = l->currentRow();
		if (i < 0 || std::find(r.servers.begin(), r.servers.end(), ad.controllers[i]) != r.servers.end()) return;
		if (joinServer(&d, r, ad.controllers[i])) { r.servers.push_back(ad.controllers[i]); fill(); }
	});
	d.button(b, "&Entfernen", [&] {
		const int i = l->currentRow();
		if (i < 0 || std::find(r.servers.begin(), r.servers.end(), ad.controllers[i]) == r.servers.end()) return;
		FXString e;
		if (!domainCall({ "ns-leave", r.share, ad.controllers[i] }, e)) { ice2kui::error(&d, MBOX_OK, programTitle().text(), "%s", e.text()); return; }
		r.servers.erase(std::find(r.servers.begin(), r.servers.end(), ad.controllers[i]));
		fill();
	});
	d.execute(PLACEMENT_OWNER);
	reload();
	return 1;
}

// ---------------------------------------------------------------------
// Replikation
// ---------------------------------------------------------------------
int DfsWindow::currentGroup() const {
	auto it = groupIndex.find(tree->getCurrentItem());
	if (it != groupIndex.end()) return it->second;
	const int i = list->currentRow();
	return tree->getCurrentItem() == replItem && i >= 0 && i < (int)ad.groups.size() ? i : -1;
}

// Verbinden, Syncthing bei Bedarf installieren, Kennung und Ordner abfragen
bool DfsWindow::prepareMember(FXWindow* w, dfsd::Member& m, int& files) {
	return dfsd::onHost(w, m.ssh, [&] {
		const std::string where = m.ssh.empty() ? "diesem Server" : m.ssh;
		std::string out, e;
		getApp()->beginWaitCursor();
		bool ok = dfsd::agent({ "repl-id" }, "", out, e);
		getApp()->endWaitCursor();
		if (!ok && e.find("syncthing fehlt") != std::string::npos) {
			if (ice2kui::question(w, MBOX_YES_NO, programTitle().text(), "Für die Replikation fehlt auf %s das Paket syncthing.\n\nSoll es jetzt installiert werden?", where.c_str()) != MBOX_CLICKED_YES) return false;
			getApp()->beginWaitCursor();
			std::string log, err;
			if (remote::run({ "i2ksudo", "env", "DEBIAN_FRONTEND=noninteractive", "apt-get", "install", "-y", "--no-install-recommends", "syncthing" }, log, &err) == 0) ok = dfsd::agent({ "repl-id" }, "", out, e);
			else e = err;
			getApp()->endWaitCursor();
		}
		if (ok) {
			const std::vector<std::string> f = dfsd::fields(out.substr(0, out.find('\n')));
			m.host = f[0]; m.device = f.size() > 1 ? f[1] : "";
			if (m.addr.empty()) m.addr = m.host + ":22000";
			ok = dfsd::agent({ "repl-check", m.path }, "", out, e);
			files = atoi(out.c_str());
		}
		if (!ok) ice2kui::error(w, MBOX_OK, programTitle().text(), "%s kann nicht teilnehmen.\n\n%s", where.c_str(), e.c_str());
		return ok;
	});
}

static bool goodPath(ice2kui::Dlg& d, std::string& p) {
	while (p.size() > 1 && p.back() == '/') p.pop_back();
	if (p.size() < 2 || p[0] != '/' || p.find('\t') != std::string::npos) return d.fail("Geben Sie den vollständigen Pfad eines Ordners ein, zum Beispiel /srv/daten.");
	return true;
}

bool DfsWindow::memberDialog(FXWindow* w, dfsd::Member& m) {
	ice2kui::Dlg d(w, "Neues Mitglied");
	FXTextField *server, *path;
	d.okCancel([&] {
		m.ssh = trimStr(server->getText().text());
		m.path = trimStr(path->getText().text());
		remote::Target t;
		std::string e;
		return remote::parse(m.ssh, t, e) ? goodPath(d, m.path) : d.fail(e);
	});
	FXHorizontalFrame* r = ice2kui::row(&d);
	ice2kui::label(r, "&Server:", 90);
	server = ice2kui::field(r, "", 34);
	ice2kui::text(&d, "Wie bei \"Verbindung mit anderem Computer\", zum Beispiel admin@srv2.")->setPadLeft(96);
	r = ice2kui::row(&d);
	ice2kui::label(r, "&Ordner dort:", 90);
	path = ice2kui::field(r, m.path.empty() ? "/srv/daten" : m.path, 34);
	d.focus(server);
	return d.execute(PLACEMENT_OWNER);
}

// Die Gruppe auf allen Mitgliedern eintragen, bei den ausgeschiedenen löschen
bool DfsWindow::distribute(FXWindow* w, const dfsd::Group& g, const std::vector<dfsd::Member>& gone) {
	bool all = true;
	auto call = [&](const dfsd::Member& m, const dfsd::Args& a, const std::string& in) {
		std::string e;
		const bool ok = dfsd::onHost(w, sshOf(m), [&] {
			std::string out;
			getApp()->beginWaitCursor();
			const bool done = dfsd::agent(a, in, out, e);
			getApp()->endWaitCursor();
			if (!done) ice2kui::error(w, MBOX_OK, programTitle().text(), "Auf %s konnte die Änderung nicht übernommen werden.\n\n%s", m.host.c_str(), e.c_str());
			return done;
		});
		all = all && ok;
	};
	for (auto& m : gone) call(m, { "repl-delete", g.name }, "");
	for (auto& m : g.members) call(m, { "repl-set" }, g.text());
	return all;
}

static bool goodFilters(ice2kui::Dlg& d, const FXTextField* f, std::string& out) {
	out.clear();
	std::istringstream in(f->getText().text());
	for (std::string x; std::getline(in, x, ','); ) if (!(x = trimStr(x)).empty()) {
		if (x.find_first_of("/\\\t") != std::string::npos || x == "*") return d.fail("Der Dateifilter \"" + x + "\" ist nicht möglich.");
		out += (out.empty() ? "" : "/") + x;
	}
	return true;
}
static std::string shownFilters(std::string f) { std::string o; for (char c : f) o += c == '/' ? std::string(", ") : std::string(1, c); return o; }

long DfsWindow::onNewGroup(FXObject*, FXSelector, void*) {
	if (!g_haveRoot) { ice2kui::error(this, MBOX_OK, "DFS", "Ohne Root-Rechte kann nichts geändert werden."); return 1; }
	dfsd::Group g;
	std::vector<dfsd::Member> others;
	ice2kui::Dlg d(this, "Neue Replikationsgruppe");
	FXTextField *name, *path, *filter;
	FXSpinner* rate;
	mmc::List* l;
	d.okCancel([&] {
		g.name = trimStr(name->getText().text());
		if (g.name.empty() || g.name.find_first_of("\t/|") != std::string::npos) return d.fail("Geben Sie einen Namen für die Gruppe ein.");
		for (auto& x : ad.groups) if (x.name == g.name) return d.fail("Eine Replikationsgruppe mit diesem Namen gibt es bereits.");
		dfsd::Member me;
		me.path = trimStr(path->getText().text());
		if (!goodPath(d, me.path) || !goodFilters(d, filter, g.filters)) return false;
		for (auto& x : ad.groups) for (auto& m : x.members) if (m.host == selfName && (m.path == me.path || m.path.rfind(me.path + "/", 0) == 0 || me.path.rfind(m.path + "/", 0) == 0)) return d.fail("Der Ordner überschneidet sich mit der Replikationsgruppe \"" + x.name + "\".");
		if (others.empty()) return d.fail("Fügen Sie mindestens ein weiteres Mitglied hinzu.");
		g.rate = std::to_string(rate->getValue());
		g.members = { me };
		for (auto& o : others) g.members.push_back(o);
		int filled = 0;
		std::string list;
		for (auto& m : g.members) {
			int n = 0;
			if (!prepareMember(&d, m, n)) return false;
			for (auto& o : g.members) if (&o != &m && o.device == m.device) return d.fail(m.host + " kommt doppelt vor.");
			if (n) { filled++; list += "\n" + m.host + ": " + m.path; }
		}
		selfName = g.members[0].host;
		if (filled > 1 && ice2kui::warning(&d, MBOX_YES_NO, programTitle().text(),
			"Mehrere Ordner enthalten bereits Dateien:\n%s\n\nDie Bestände werden zusammengeführt. Liegt dieselbe Datei verschieden vor, gewinnt die neuere;\ndie andere bleibt als Kopie mit \"sync-conflict\" im Namen erhalten.\n\nMöchten Sie den Vorgang fortsetzen?", list.c_str()) != MBOX_CLICKED_YES) return false;
		char id[40];
		snprintf(id, sizeof id, "ice2k-%lx-%x", (long)time(NULL), (unsigned)getpid());
		g.id = id;
		if (distribute(&d, g)) return true;
		if (ice2kui::question(&d, MBOX_YES_NO, programTitle().text(), "Die Gruppe ist nicht auf allen Mitgliedern eingerichtet.\n\nSoll sie wieder entfernt werden?") == MBOX_CLICKED_YES) { dfsd::Group none = g; none.members.clear(); distribute(&d, none, g.members); return false; }
		return true;
	});
	FXHorizontalFrame* r = ice2kui::row(&d);
	ice2kui::label(r, "&Name:", 150);
	name = ice2kui::field(r, "");
	r = ice2kui::row(&d);
	ice2kui::label(r, "&Ordner auf diesem Server:", 150);
	path = ice2kui::field(r, "/srv/daten");
	d.button(r, "&Durchsuchen...", [&] { ice2kui::browseDir(&d, path); });
	FXVerticalFrame* f = ice2kui::group(&d, "Weitere Mitglieder");
	l = ice2kui::listBox(f, 90, { { "Server", 190 }, { "Ordner", 200 } });
	auto fill = [&] { l->clearItems(); for (auto& m : others) l->appendItem(FXString(m.ssh.c_str()) + "\t" + m.path.c_str(), icoTarget, icoTarget); };
	r = ice2kui::row(f, LAYOUT_RIGHT | PACK_UNIFORM_WIDTH);
	d.button(r, "&Hinzufügen...", [&] { dfsd::Member m; m.path = trimStr(path->getText().text()); if (memberDialog(&d, m)) { others.push_back(m); fill(); } });
	d.button(r, "&Entfernen", [&] { const int i = l->currentRow(); if (i >= 0) { others.erase(others.begin() + i); fill(); } });
	r = ice2kui::row(&d);
	ice2kui::label(r, "&Dateifilter (nicht replizieren):", 190);
	filter = ice2kui::field(r, shownFilters(g.filters));
	r = ice2kui::row(&d);
	ice2kui::label(r, "&Bandbreite begrenzen auf:", 190);
	rate = new FXSpinner(r, 7, NULL, 0, ice2kui::FIELD); rate->setRange(0, 10000000); rate->setValue(0); rate->setIncrement(128);
	ice2kui::label(r, "KB/s (0 = unbegrenzt)");
	ice2kui::text(&d, "Die Mitglieder verbinden sich direkt über TCP-Port 22000, verschlüsselt.");
	d.focus(name);
	if (d.execute(PLACEMENT_OWNER)) { reload(); tree->setCurrentItem(replItem); tree->selectItem(replItem); showFor(replItem); }
	return 1;
}

long DfsWindow::onAddMember(FXObject*, FXSelector, void*) {
	const int i = currentGroup();
	if (i < 0) return 1;
	dfsd::Group g = ad.groups[i];
	dfsd::Member m;
	for (auto& x : g.members) if (x.host == selfName) m.path = x.path;
	int files = 0;
	if (!memberDialog(this, m) || !prepareMember(this, m, files)) return 1;
	for (auto& x : g.members) if (x.device == m.device) { ice2kui::error(this, MBOX_OK, programTitle().text(), "%s ist bereits Mitglied.", m.host.c_str()); return 1; }
	if (files && ice2kui::warning(this, MBOX_YES_NO, programTitle().text(), "Der Ordner %s auf %s enthält bereits Dateien. Sie kommen damit auch auf alle anderen Mitglieder.\n\nMöchten Sie den Vorgang fortsetzen?", m.path.c_str(), m.host.c_str()) != MBOX_CLICKED_YES) return 1;
	g.members.push_back(m);
	distribute(this, g);
	reload();
	return 1;
}

long DfsWindow::onRemoveMember(FXObject*, FXSelector, void*) {
	const int gi = currentGroup(), i = list->currentRow();
	if (!groupIndex.count(tree->getCurrentItem()) || gi < 0 || i < 0 || i >= (int)ad.groups[gi].members.size()) return 1;
	dfsd::Group g = ad.groups[gi];
	if (g.members.size() <= 2) { ice2kui::information(this, MBOX_OK, programTitle().text(), "Eine Replikationsgruppe braucht mindestens zwei Mitglieder.\n\nLöschen Sie stattdessen die Gruppe."); return 1; }
	const dfsd::Member m = g.members[i];
	if (ice2kui::question(this, MBOX_YES_NO, programTitle().text(), "Möchten Sie %s aus der Gruppe \"%s\" entfernen?\n\nDer Ordner %s bleibt dort erhalten, wird aber nicht mehr abgeglichen.", m.host.c_str(), g.name.c_str(), m.path.c_str()) != MBOX_CLICKED_YES) return 1;
	g.members.erase(g.members.begin() + i);
	distribute(this, g, { m });
	reload();
	return 1;
}

long DfsWindow::onDeleteGroup(FXObject*, FXSelector, void*) {
	const int i = currentGroup();
	if (i < 0) return 1;
	dfsd::Group g = ad.groups[i];
	if (ice2kui::question(this, MBOX_YES_NO, programTitle().text(), "Möchten Sie die Replikationsgruppe \"%s\" wirklich löschen?\n\nDie Ordner bleiben auf allen Mitgliedern erhalten, werden aber nicht mehr abgeglichen.", g.name.c_str()) != MBOX_CLICKED_YES) return 1;
	const std::vector<dfsd::Member> all = g.members;
	g.members.clear();
	distribute(this, g, all);
	reload();
	return 1;
}

long DfsWindow::onGroupProps(FXObject*, FXSelector, void*) {
	const int i = currentGroup();
	if (i < 0) return 1;
	dfsd::Group g = ad.groups[i];
	ice2kui::Dlg d(this, ("Eigenschaften von " + g.name).c_str());
	FXTextField* filter;
	FXSpinner* rate;
	d.okCancel([&] {
		if (!goodFilters(d, filter, g.filters)) return false;
		g.rate = std::to_string(rate->getValue());
		return g.text() == ad.groups[i].text() || distribute(&d, g);
	});
	ice2kui::text(&d, FXString("Status:  ") + g.status().c_str() + "\nGröße:  " + sizeText(g.bytes) + "\nKonfliktkopien:  " + FXStringVal((FXint)g.conflicts));
	new FXHorizontalSeparator(&d, SEPARATOR_GROOVE | LAYOUT_FILL_X);
	FXHorizontalFrame* r = ice2kui::row(&d);
	ice2kui::label(r, "&Dateifilter (nicht replizieren):", 190);
	filter = ice2kui::field(r, shownFilters(g.filters), 34);
	r = ice2kui::row(&d);
	ice2kui::label(r, "&Bandbreite begrenzen auf:", 190);
	rate = new FXSpinner(r, 7, NULL, 0, ice2kui::FIELD); rate->setRange(0, 10000000); rate->setValue(atoi(g.rate.c_str())); rate->setIncrement(128);
	ice2kui::label(r, "KB/s (0 = unbegrenzt)");
	ice2kui::text(&d, "Gelöschte und überschriebene Dateien liegen 30 Tage im Ordner .stversions\ndes jeweiligen Mitglieds. Die Bandbreite gilt für den ganzen Server, bei mehreren\nGruppen die kleinste Angabe.");
	if (d.execute(PLACEMENT_OWNER)) reload();
	return 1;
}

long DfsWindow::onRefresh(FXObject*, FXSelector, void*) { reload(); return 1; }

long DfsWindow::onAbout(FXObject*, FXSelector, void*) {
	ice2kui::information(this, MBOX_OK, "Info",
		"Verteiltes Dateisystem (ice2k)\n\n"
		"Domänen-DFS-Stämme stehen im Active Directory, die Replikation übernimmt Syncthing.\n\n"
		"Ein eigenständiger DFS-Stamm ist eine Samba-Freigabe mit \"msdfs root = yes\",\n"
		"eine Verknüpfung ein Symlink mit dem Ziel \"msdfs:server\\freigabe\".\n"
		"Mehrere Ziele einer Verknüpfung entsprechen den Replikaten.");
	return 1;
}

int main(int argc, char* argv[]) {
	remote::start(argc, argv);
	FXApp application("Dfs", "Ice2KProj");
	ice2kui::Session ice2kSession(application);
	app = &application;
	application.init(argc, argv);
	ice2kui::dialogTitle() = programTitle();
	g_haveRoot = (runAsRoot({ "true" }) == 0);
	DfsWindow* win = new DfsWindow(&application);
	application.create();
	if (!g_haveRoot)
		ice2kui::warning(win, MBOX_OK, "Keine Root-Rechte",
			"Es wurden keine Root-Rechte erlangt.\n\nDie Anzeige funktioniert, Änderungen sind nicht möglich.");
	return application.run();
}
