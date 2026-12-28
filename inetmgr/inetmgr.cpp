// inetmgr.cpp -- "Internetdienste-Manager" für ice2k
//
// Nachbau des Snap-Ins "Internet-Informationsdienste" (IIS 5.0) aus Windows
// 2000 Server; verwaltet werden die Sites von Apache. Texte, Symbole und die
// Dialoge für Sicherungskopie und Neustart stammen aus inetmgr.dll. Die
// Eigenschaftenseiten und Assistenten liegen im Original in w3scfg.dll und
// sind hier nach Kenntnis des Originals gebaut, nicht nach der Datei.

#include <fx.h>
#include <fxkeys.h>
#include <FXPNGIcon.h>
#include <FXPNGImage.h>
#include <FXGIFIcon.h>
#include "res/foxres.h"
#include "iiscore.h"
#include "ftpcore.h"
#include "ftpdialogs.h"
#include "apply.h"
#include "../common/edition/edition.h"
#include "../common/mmc/ask.h"
#include "../common/mmc/mmc.h"
#include "../common/mmc/overlay.h"
#include "../common/svcprobe/svcprompt.h"
#include "../common/ui/dlg.h"
#include "../common/ui/wizard2k.h"
#include "../common/ui/certdlg.h"

#include <algorithm>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fstream>
#include <functional>
#include <ifaddrs.h>
#include <arpa/inet.h>
#include <memory>
#include <set>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>

using iis::Strings;
using namespace ice2kui;

static const char* const ETC = "/etc/apache2";
static const char* const BACKUPS = "/var/lib/ice2k/inetmgr";
static bool g_haveRoot = false;

static FXString programTitle() { return ice2kedition::tools() >= ice2kedition::Srv03 ? "Internetinformationsdienste-Manager" : "Internet-Informationsdienste"; }

static bool isDir(const std::string& p) { struct stat st; return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode); }

Strings localAddresses() {
	Strings o;
	struct ifaddrs* all = NULL;
	if (getifaddrs(&all) != 0) return o;
	for (struct ifaddrs* a = all; a; a = a->ifa_next) {
		if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET) continue;
		char b[64];
		inet_ntop(AF_INET, &((struct sockaddr_in*)a->ifa_addr)->sin_addr, b, sizeof b);
		if (std::find(o.begin(), o.end(), b) == o.end()) o.push_back(b);
	}
	freeifaddrs(all);
	return o;
}

// ---------------------------------------------------------------------
// Eigenschaften einer Site, eines virtuellen Verzeichnisses oder Ordners
// ---------------------------------------------------------------------
struct Target {
	enum Kind { SITE, VDIR, DIR } kind = SITE;
	iis::Site site;
	iis::Dir dir;
	iis::Redirect redirect;
	std::string name, url, path;
};

static const std::pair<int, const char*> ERRORS[] = {
	{ 400, "Ungültige Anforderung" }, { 401, "Nicht autorisiert" }, { 403, "Verboten" }, { 404, "Nicht gefunden" },
	{ 405, "Methode nicht erlaubt" }, { 408, "Zeitüberschreitung" }, { 413, "Anforderung zu groß" }, { 414, "Adresse zu lang" },
	{ 500, "Interner Serverfehler" }, { 501, "Nicht implementiert" }, { 502, "Ungültige Antwort eines Gateways" }, { 503, "Dienst nicht verfügbar" },
};

static bool accessDialog(FXWindow* owner, iis::Dir& d) {
	Dlg dlg(owner, "Authentifizierungsmethoden");
	FXCheckButton *anon, *basic;
	FXTextField* realm;
	dlg.okCancel([&] {
		if (!anon->getCheck() && !basic->getCheck()) return dlg.fail("Wählen Sie mindestens eine Authentifizierungsmethode aus.");
		if (basic->getCheck() && !d.basic && ice2kui::warning(&dlg, MBOX_YES_NO, programTitle().text(),
			"Bei der Standardauthentifizierung werden Kennwörter ohne Verschlüsselung über\ndas Netzwerk übertragen. Verwenden Sie sie nur zusammen mit einem\nSSL-Anschluss.\n\nMöchten Sie den Vorgang fortsetzen?") != MBOX_CLICKED_YES) return false;
		d.anonymous = anon->getCheck();
		d.basic = basic->getCheck();
		d.realm = trimmed(realm->getText());
		return true;
	});
	anon = new FXCheckButton(&dlg, "A&nonymer Zugriff");
	new FXLabel(&dlg, "Für den Zugriff auf diese Ressource sind kein Benutzername und kein Kennwort erforderlich.", NULL, JUSTIFY_LEFT, 0,0,0,0, 18,0,0,4);
	FXVerticalFrame* g = group(&dlg, "Authentifizierter Zugriff");
	text(g, "Benutzername und Kennwort sind erforderlich, wenn der anonyme Zugriff\ndeaktiviert ist.");
	basic = new FXCheckButton(g, "&Standardauthentifizierung (Kennwort wird als Klartext gesendet)");
	FXHorizontalFrame* r = row(g);
	r->setPadLeft(18);
	label(r, "&Bereich:");
	realm = field(r, d.realm);
	text(g, "Geprüft werden die Konten dieses Computers und, über winbind, der Domäne.");
	anon->setCheck(d.anonymous);
	basic->setCheck(d.basic);
	return dlg.execute(PLACEMENT_OWNER);
}

bool ipDialog(FXWindow* owner, iis::Dir& d) {
	Dlg dlg(owner, "Einschränkungen für IP-Adressen und Domänennamen");
	FXRadioButton *grant, *deny;
	mmc::List* list;
	Strings ips = d.ips;
	dlg.okCancel([&] { d.grantByDefault = grant->getCheck(); d.ips = ips; return true; });
	FXVerticalFrame* g = group(&dlg, "IP-Adressen-Zugriffsbeschränkungen");
	FXHorizontalFrame* r = row(g);
	label(r, "Standardmäßig wird allen Computern der Zugriff");
	grant = new FXRadioButton(r, "&gewährt", NULL, 0, RADIOBUTTON_NORMAL | LAYOUT_CENTER_Y);
	deny = new FXRadioButton(r, "&verweigert", NULL, 0, RADIOBUTTON_NORMAL | LAYOUT_CENTER_Y);
	text(g, "mit Ausnahme der unten aufgeführten:");
	FXHorizontalFrame* h = row(g, LAYOUT_FILL_X);
	list = listBox(h, 130, { { "Zugriff", 100 }, { "IP-Adresse (Subnetzmaske)", 200 } }, LAYOUT_FIX_WIDTH);
	list->getParent()->setWidth(320);
	FXVerticalFrame* b = new FXVerticalFrame(h, PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 0,6);
	auto fill = [&] { list->clearItems(); for (auto& i : ips) list->appendItem(FXString(grant->getCheck() ? "Verweigert" : "Gewährt") + "\t" + i.c_str()); };
	dlg.radios({ grant, deny }, fill);
	grant->setCheck(d.grantByDefault);
	deny->setCheck(!d.grantByDefault);
	dlg.button(b, "&Hinzufügen...", [&] {
		FXString v;
		if (!mmc::askText(&dlg, "Zugriff", "Computer (192.168.1.10) oder Gruppe von Computern (192.168.1.0/24):", v)) return;
		if (dlg.fail(iis::checkIp(v.text())) && std::find(ips.begin(), ips.end(), v.text()) == ips.end()) { ips.push_back(v.text()); fill(); }
	});
	dlg.button(b, "&Entfernen", [&] { const int i = list->currentRow(); if (i >= 0) { ips.erase(ips.begin() + i); fill(); } });
	fill();
	return dlg.execute(PLACEMENT_OWNER);
}

static bool bindingDialog(FXWindow* owner, iis::Site& s) {
	Dlg dlg(owner, "Erweiterte Konfiguration mehrerer Websites");
	std::vector<iis::Binding> b = s.bindings;
	FXTextField* hosts;
	mmc::List* list;
	dlg.okCancel([&] {
		iis::Site t = s;
		t.bindings = b;
		t.hosts = words(hosts->getText().text());
		t.sslPort = 0;
		if (!dlg.fail(iis::checkSite(t))) return false;
		s.bindings = t.bindings;
		s.hosts = t.hosts;
		return true;
	});
	FXVerticalFrame* g = group(&dlg, "Mehrere Identitäten für diese Website");
	list = listBox(g, 120, { { "IP-Adresse", 220 }, { "TCP-Anschluss", 140 } });
	auto fill = [&] { list->clearItems(); for (auto& x : b) list->appendItem((x.ip == "*" ? FXString("(Standard)") : fx(x.ip)) + "\t" + FXStringVal(x.port)); };
	FXHorizontalFrame* r = row(g, LAYOUT_RIGHT);
	dlg.button(r, "&Hinzufügen...", [&] {
		FXString v = "*:80";
		if (!mmc::askText(&dlg, "Identität der Website", "IP-Adresse und Anschluss (* für alle Adressen), z.B. *:8080:", v)) return;
		const int c = v.rfind(':');
		iis::Binding n;
		n.ip = c > 0 ? v.left(c).text() : "*";
		n.port = FXIntVal(c >= 0 ? v.mid(c + 1, v.length()) : v);
		iis::Site t = s;
		t.bindings = { n };
		t.sslPort = 0;
		if (dlg.fail(iis::checkSite(t))) { b.push_back(n); fill(); }
	});
	dlg.button(r, "&Entfernen", [&] { const int i = list->currentRow(); if (i >= 0) { b.erase(b.begin() + i); fill(); } });
	g = group(&dlg, "Hostheadernamen");
	text(g, "Namen, auf die diese Site antwortet, durch Leerzeichen getrennt. Ohne Namen\nantwortet sie auf alle Anfragen, für die es keine andere Site gibt.");
	hosts = field(g, joined(s.hosts, " "));
	fill();
	return dlg.execute(PLACEMENT_OWNER);
}

class Properties : public Dlg {
public:
	typedef std::function<bool(FXWindow*, Target&)> Save;
private:
	Target t;
	Save save;
	FXTabBook* tabs;
	// Website
	FXTextField *desc = NULL, *port = NULL, *ssl = NULL, *timeout = NULL, *logFile = NULL, *rate = NULL;
	FXComboBox* ip = NULL;
	FXCheckButton *keep = NULL, *log = NULL, *limit = NULL;
	FXListBox* format = NULL;
	// Basisverzeichnis
	FXRadioButton *local, *redir;
	FXTextField *path = NULL, *url;
	FXCheckButton *read, *browse, *exact, *permanent;
	FXListBox* exec;
	// Dokumente, HTTP-Header, Fehler
	FXCheckButton *docsOn, *expOn;
	FXList* docs;
	FXRadioButton *expNow, *expAfter;
	FXTextField* expN;
	FXListBox* expUnit;
	bool expForeign = false;
	mmc::List *headers, *errors;

	FXVerticalFrame* tab(const char* name) {
		new FXTabItem(tabs, name, NULL, TAB_TOP_NORMAL, 0,0,0,0, 6,6,2,3);
		return new FXVerticalFrame(tabs, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10, 0,8);
	}

	void siteTab() {
		FXVerticalFrame* p = tab("Website"), *g = group(p, "Identität der Website");
		FXHorizontalFrame* r = row(g);
		label(r, "&Beschreibung:", 100);
		desc = field(r, t.site.description);
		r = row(g);
		label(r, "&IP-Adresse:", 100);
		ip = new FXComboBox(r, 24, NULL, 0, FIELD | COMBOBOX_NORMAL | LAYOUT_CENTER_Y);
		ip->appendItem("(Keine zugewiesen)");
		for (auto& a : localAddresses()) ip->appendItem(fx(a));
		ip->setNumVisible(std::min(ip->getNumItems(), 8));
		button(r, "&Erweitert...", [this] { readBinding(); if (bindingDialog(this, t.site)) showBinding(); });
		r = row(g);
		label(r, "&TCP-Anschluss:", 100);
		port = field(r, "", 6);
		label(r, "   SS&L-Anschluss:");
		ssl = field(r, "", 6);
		g = group(p, "Verbindungen");
		r = row(g);
		label(r, "&Verbindungstimeout:", 130);
		timeout = field(r, t.site.keepAliveTimeout ? std::to_string(t.site.keepAliveTimeout) : "", 6);
		label(r, "Sekunden (leer: Vorgabe des Servers)");
		keep = new FXCheckButton(g, "&HTTP-Keep-Alives aktiviert");
		keep->setCheck(t.site.keepAlive);
		log = new FXCheckButton(p, "&Protokollierung aktivieren");
		log->setCheck(t.site.log);
		r = row(p);
		r->setPadLeft(18);
		label(r, "Aktives Protokoll&format:", 135);
		format = new FXListBox(r, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_CENTER_Y);
		for (const char* f : { "combined", "common", "vhost_combined" }) format->appendItem(f);
		if (!t.site.logFormat.empty() && format->findItem(fx(t.site.logFormat)) < 0) format->appendItem(fx(t.site.logFormat));
		format->setCurrentItem(std::max(0, format->findItem(fx(t.site.logFormat))));
		format->setNumVisible(format->getNumItems());
		r = row(p);
		r->setPadLeft(18);
		label(r, "P&rotokolldatei:", 135);
		logFile = field(r, t.site.logFile);
		auto upd = [this] { setOn(logFile, log->getCheck()); setOn(format, log->getCheck()); if (log->getCheck() && logFile->getText().empty()) logFile->setText("${APACHE_LOG_DIR}/access.log"); };
		log->setTarget(on(upd));
		upd();
		showBinding();

		p = tab("Leistung");
		g = group(p, "Bandbreiteneinschränkung");
		limit = new FXCheckButton(g, "&Bandbreiteneinschränkung aktivieren");
		limit->setCheck(t.site.rateLimit > 0);
		text(g, "Beschränkt die Netzwerkbandbreite, die jeder Verbindung dieser Website zur\nVerfügung steht. (Beim Original gilt die Grenze für die ganze Site.)");
		r = row(g);
		label(r, "&Maximale Netzwerkverwendung:");
		rate = field(r, std::to_string(t.site.rateLimit ? t.site.rateLimit : 1024), 7);
		label(r, "KB/s");
		auto lim = [this] { setOn(rate, limit->getCheck()); };
		limit->setTarget(on(lim));
		lim();
	}

	void showBinding() {
		const iis::Binding b = t.site.bindings.empty() ? iis::Binding() : t.site.bindings[0];
		ip->setText(b.ip == "*" ? FXString("(Keine zugewiesen)") : fx(b.ip));
		port->setText(FXStringVal(b.port));
		ssl->setText(t.site.sslPort ? FXStringVal(t.site.sslPort) : FXString());
	}
	void readBinding() {
		if (t.site.bindings.empty()) t.site.bindings.push_back(iis::Binding());
		const std::string a = trimmed(ip->getText());
		t.site.bindings[0].ip = a.empty() || a[0] == '(' ? "*" : a;
		t.site.bindings[0].port = FXIntVal(port->getText());
		t.site.sslPort = ssl->getText().empty() ? 0 : FXIntVal(ssl->getText());
	}

	void homeTab() {
		const bool vdir = t.kind == Target::VDIR;
		FXVerticalFrame* p = tab(t.kind == Target::SITE ? "Basisverzeichnis" : vdir ? "Virtuelles Verzeichnis" : "Verzeichnis");
		text(p, "Woher soll der Inhalt dieser Ressource stammen?");
		local = new FXRadioButton(p, t.kind == Target::DIR ? "&Aus dem Verzeichnis selbst" : "&Aus einem Verzeichnis auf diesem Computer");
		redir = new FXRadioButton(p, "Aus einer &Umleitung zu einem URL");
		FXVerticalFrame* g = group(p, "Lokaler Pfad");
		FXHorizontalFrame* r = row(g);
		path = field(r, t.path);
		if (t.kind == Target::DIR) path->setEditable(FALSE);
		else button(r, "&Durchsuchen...", [this] { browseDir(this, path); });
		read = new FXCheckButton(g, "&Lesen");
		browse = new FXCheckButton(g, "&Verzeichnis durchsuchen");
		r = row(g);
		label(r, "A&usführberechtigungen:");
		exec = new FXListBox(r, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_CENTER_Y);
		exec->appendItem("Nur Skripts");
		exec->appendItem("Skripts und ausführbare Dateien");
		exec->setNumVisible(2);
		text(g, "\"Skripts\" sind Module wie PHP, \"ausführbare Dateien\" CGI-Programme (.cgi, .pl).");
		FXVerticalFrame* g2 = group(p, "Umleiten zu");
		url = field(g2, t.redirect.url);
		exact = new FXCheckButton(g2, "Der oben eingegebene &genaue URL");
		permanent = new FXCheckButton(g2, "Eine &permanente Umleitung für diese Ressource");
		read->setCheck(t.dir.read);
		browse->setCheck(t.dir.browse);
		exec->setCurrentItem(t.dir.cgi);
		exact->setCheck(t.redirect.exact);
		permanent->setCheck(t.redirect.permanent);
		if (t.dir.foreignAccess) read->disable();
		auto upd = [this, g, g2] { setOn(g, local->getCheck()); setOn(g2, redir->getCheck()); if (t.dir.foreignAccess) read->disable(); };
		radios({ local, redir }, upd);
		local->setCheck(t.redirect.url.empty());
		redir->setCheck(!t.redirect.url.empty());
		upd();
	}

	void docsTab() {
		FXVerticalFrame* p = tab("Dokumente");
		docsOn = new FXCheckButton(p, "&Standarddokument aktivieren");
		docsOn->setCheck(t.dir.docsEnabled);
		FXHorizontalFrame* h = row(p);
		h->setPadLeft(18);
		FXPacker* f = new FXPacker(h, FIELD | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,260,150, 0,0,0,0);
		docs = new FXList(f, NULL, 0, LIST_BROWSESELECT | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		for (auto& d : t.dir.docs) docs->appendItem(fx(d));
		FXVerticalFrame* b = new FXVerticalFrame(h, PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 0,6);
		button(b, "&Hinzufügen...", [this] {
			FXString v;
			if (!mmc::askText(this, "Standarddokument hinzufügen", "Standarddokumentname:", v)) return;
			if (v.find('/') >= 0 || v.find('"') >= 0) { fail("Der Dateiname enthält unzulässige Zeichen."); return; }
			if (docs->findItem(v) < 0) docs->setCurrentItem(docs->appendItem(v));
		});
		button(b, "&Entfernen", [this] { if (docs->getCurrentItem() >= 0) docs->removeItem(docs->getCurrentItem()); });
		auto move = [this](int by) { const int i = docs->getCurrentItem(), j = i + by; if (i < 0 || j < 0 || j >= docs->getNumItems()) return; docs->moveItem(j, i); docs->setCurrentItem(j); docs->killSelection(); docs->selectItem(j); };
		button(b, "Nach &oben", [move] { move(-1); });
		button(b, "Nach &unten", [move] { move(1); });
		auto upd = [this, f, b] { setOn(f, docsOn->getCheck()); setOn(b, docsOn->getCheck()); };
		docsOn->setTarget(on(upd));
		upd();
	}

	void securityTab() {
		FXVerticalFrame* p = tab("Verzeichnissicherheit");
		auto part = [&](const char* title, const char* what, const char* btn, std::function<void()> f) {
			FXVerticalFrame* g = group(p, title);
			text(g, what);
			return button(g, btn, f, LAYOUT_RIGHT);
		};
		FXButton* a = part("Steuerung des anonymen Zugriffs und der Authentifizierung",
			"Aktivieren Sie den anonymen Zugriff, und bearbeiten Sie die\nAuthentifizierungsmethoden für diese Ressource.", "&Bearbeiten...", [this] { accessDialog(this, t.dir); });
		FXButton* i = part("Einschränkungen für IP-Adressen und Domänennamen",
			"Gewähren oder verweigern Sie den Zugriff auf diese Ressource für IP-Adressen.", "Bea&rbeiten...", [this] { ipDialog(this, t.dir); });
		if (t.dir.foreignAccess) {
			a->disable();
			i->disable();
			text(p, "Für diese Ressource gelten Zugriffsregeln, die dieses Programm nicht abbilden kann.\nSie bleiben unverändert; bearbeiten Sie dafür die Konfigurationsdatei.");
		}
		if (t.kind == Target::SITE) part("Sichere Kommunikation",
			"Für den SSL-Anschluss dieser Site ist ein Serverzertifikat erforderlich.", "&Serverzertifikat...", [this] {
				if (certDialog(this, t.site.cert, t.site.key) && !t.site.cert.empty() && ssl->getText().empty()) ssl->setText("443");
			});
	}

	void fillHeaders() { headers->clearItems(); for (auto& h : t.dir.headers) headers->appendItem(fx(h.first + "\t" + h.second)); }
	bool headerDialog(std::pair<std::string, std::string>& h) {
		Dlg d(this, "Benutzerdefinierten HTTP-Header hinzufügen/bearbeiten");
		FXTextField *n, *v;
		d.okCancel([&] {
			const std::string a = trimmed(n->getText()), b = trimmed(v->getText());
			for (char c : a) if (!isalnum((unsigned char)c) && c != '-' && c != '_') return d.fail("Der Name darf nur Buchstaben, Ziffern und Bindestriche enthalten.");
			if (a.empty()) return d.fail("Geben Sie einen Headernamen ein.");
			h = { a, b };
			return true;
		});
		FXMatrix* m = new FXMatrix(&d, 2, MATRIX_BY_COLUMNS, 0,0,0,0, 0,0,0,0, 6,6);
		label(m, "&Name des benutzerdefinierten Headers:");
		n = new FXTextField(m, 34, NULL, 0, FIELD); n->setText(fx(h.first));
		label(m, "&Wert des benutzerdefinierten Headers:");
		v = new FXTextField(m, 34, NULL, 0, FIELD); v->setText(fx(h.second));
		d.focus(h.first.empty() ? n : v);
		return d.execute(PLACEMENT_OWNER);
	}

	void headerTab() {
		FXVerticalFrame* p = tab("HTTP-Header");
		expOn = new FXCheckButton(p, "&Inhaltsablauf aktivieren");
		FXVerticalFrame* g = group(p, "Inhalt soll");
		expNow = new FXRadioButton(g, "&sofort ablaufen");
		FXHorizontalFrame* r = row(g);
		expAfter = new FXRadioButton(r, "a&blaufen nach", NULL, 0, RADIOBUTTON_NORMAL | LAYOUT_CENTER_Y);
		expN = field(r, "1", 5);
		expUnit = new FXListBox(r, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_CENTER_Y);
		for (const char* u : { "Minute(n)", "Stunde(n)", "Tag(en)" }) expUnit->appendItem(u);
		expUnit->setNumVisible(3);
		expUnit->setCurrentItem(2);
		int n = 0;
		char u[32] = "";
		const std::string& e = t.dir.expires;
		if (sscanf(e.c_str(), "access plus %d %31s", &n, u) == 2 || sscanf(e.c_str(), "now plus %d %31s", &n, u) == 2) {
			const std::string x = u;
			const int unit = x.rfind("minute", 0) == 0 ? 0 : x.rfind("hour", 0) == 0 ? 1 : x.rfind("day", 0) == 0 ? 2 : -1;
			if (unit >= 0 && x.find(' ') == std::string::npos && e.find(x) + x.size() == e.size()) { expN->setText(FXStringVal(n)); expUnit->setCurrentItem(unit); }
			else if (n) expForeign = true;
		} else if (!e.empty() && e != "now" && e != "access") expForeign = true;
		auto upd = [this, g] { setOn(g, expOn->getCheck()); if (expOn->getCheck()) { setOn(expN, expAfter->getCheck()); setOn(expUnit, expAfter->getCheck()); } };
		radios({ expNow, expAfter }, [this, upd] { expForeign = false; upd(); });
		expOn->setCheck(!e.empty());
		expNow->setCheck(!e.empty() && n == 0 && !expForeign);
		expAfter->setCheck(!expNow->getCheck());
		expOn->setTarget(on(upd));
		upd();
		if (expForeign) text(p, "Eingestellt ist: " + fx(e));
		g = group(p, "Benutzerdefinierte HTTP-Header", LAYOUT_FILL_X | LAYOUT_FILL_Y);
		FXHorizontalFrame* h = row(g, LAYOUT_FILL_X | LAYOUT_FILL_Y);
		headers = listBox(h, 0, { { "Header", 140 }, { "Wert", 230 } });
		FXVerticalFrame* b = new FXVerticalFrame(h, PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 0,6);
		button(b, "&Hinzufügen...", [this] { std::pair<std::string, std::string> x; if (headerDialog(x)) { t.dir.headers.push_back(x); fillHeaders(); } });
		button(b, "Bear&beiten...", [this] { const int i = headers->currentRow(); if (i >= 0 && headerDialog(t.dir.headers[i])) fillHeaders(); });
		button(b, "&Entfernen", [this] { const int i = headers->currentRow(); if (i >= 0) { t.dir.headers.erase(t.dir.headers.begin() + i); fillHeaders(); } });
		fillHeaders();
	}

	std::vector<int> codes;
	void fillErrors() {
		std::map<int, std::string> all;
		for (auto& e : ERRORS) all[e.first] = e.second;
		for (auto& e : t.dir.errors) if (!all.count(e.first)) all[e.first] = "";
		const int cur = errors->currentRow();
		errors->clearItems();
		codes.clear();
		for (auto& e : all) {
			auto it = t.dir.errors.find(e.first);
			const bool own = it != t.dir.errors.end();
			const std::string type = !own ? "Standard" : it->second[0] == '/' || it->second.find("://") != std::string::npos ? "URL" : "Text";
			errors->appendItem(FXStringVal(e.first) + "\t" + type.c_str() + "\t" + fx(own ? it->second : e.second));
			codes.push_back(e.first);
		}
		if (cur >= 0) errors->selectRow(cur);
	}
	void editError() {
		const int i = errors->currentRow();
		if (i < 0) return;
		const int code = codes[i];
		Dlg d(this, "Eigenschaften der Fehlerzuordnung");
		FXListBox* type;
		FXTextField* v;
		auto it = t.dir.errors.find(code);
		d.okCancel([&] {
			const std::string x = trimmed(v->getText());
			if (type->getCurrentItem() == 0) { t.dir.errors.erase(code); return true; }
			if (type->getCurrentItem() == 1 && x[0] != '/' && x.find("://") == std::string::npos) return d.fail("Geben Sie einen URL ein, der mit / oder http:// beginnt.");
			if (x.empty()) return d.fail("Geben Sie einen Text ein.");
			t.dir.errors[code] = x;
			return true;
		});
		text(&d, "Fehlercode: " + FXStringVal(code));
		FXHorizontalFrame* r = row(&d);
		label(r, "&Meldungstyp:", 80);
		type = new FXListBox(r, NULL, 0, FIELD | LISTBOX_NORMAL);
		for (const char* x : { "Standard", "URL", "Text" }) type->appendItem(x);
		type->setNumVisible(3);
		r = row(&d);
		label(r, "&URL:", 80);
		v = field(r, it == t.dir.errors.end() ? "" : it->second, 46);
		type->setCurrentItem(it == t.dir.errors.end() ? 0 : it->second[0] == '/' || it->second.find("://") != std::string::npos ? 1 : 2);
		auto upd = [&] { setOn(r, type->getCurrentItem() > 0); };
		type->setTarget(d.on(upd));
		upd();
		if (d.execute(PLACEMENT_OWNER)) fillErrors();
	}
	void errorTab() {
		FXVerticalFrame* p = tab("Benutzerdefinierte Fehler");
		text(p, "Fehlermeldungen können Standardtexte, eigene Texte oder die Seite eines URLs sein.");
		errors = listBox(p, 0, { { "HTTP-Fehler", 80 }, { "Typ", 80 }, { "Inhalt", 300 } });
		errors->setTarget(on([this] { editError(); }, SEL_DOUBLECLICKED));
		FXHorizontalFrame* r = row(p, LAYOUT_RIGHT);
		button(r, "&Eigenschaften bearbeiten...", [this] { editError(); });
		button(r, "Auf &Standard setzen", [this] { const int i = errors->currentRow(); if (i >= 0) { t.dir.errors.erase(codes[i]); fillErrors(); } });
		fillErrors();
	}

	bool commit() {
		Target n = t;
		if (t.kind == Target::SITE) {
			readBinding();
			n.site = t.site;
			n.site.description = trimmed(desc->getText());
			n.site.keepAlive = keep->getCheck();
			n.site.keepAliveTimeout = FXIntVal(timeout->getText());
			n.site.log = log->getCheck();
			if (n.site.log) { n.site.logFile = trimmed(logFile->getText()); n.site.logFormat = format->getItemText(format->getCurrentItem()).text(); }
			if (n.site.log && (n.site.logFile.empty() || n.site.logFile[0] == '|')) return fail("Geben Sie eine Protokolldatei an.");
			n.site.rateLimit = limit->getCheck() ? FXIntVal(rate->getText()) : 0;
			if (limit->getCheck() && n.site.rateLimit <= 0) return fail("Geben Sie die Bandbreite als Zahl größer als 0 an.");
			if (n.site.keepAliveTimeout < 0) return fail("Das Verbindungstimeout darf nicht negativ sein.");
		}
		n.path = iis::normalPath(trimmed(path->getText()));
		if (t.kind == Target::SITE) n.site.root = n.path;
		n.redirect = iis::Redirect();
		if (redir->getCheck()) {
			n.redirect.url = trimmed(url->getText());
			n.redirect.exact = exact->getCheck();
			n.redirect.permanent = permanent->getCheck();
			if (n.redirect.url.empty() || (n.redirect.url[0] != '/' && n.redirect.url.find("://") == std::string::npos)) return fail("Geben Sie den Ziel-URL an, z.B. http://www.example.com/.");
			if (n.redirect.url[0] == '/' && !n.redirect.exact) return fail("Eine Umleitung auf demselben Server braucht den genauen URL, sonst\nleitet sie endlos auf sich selbst um.");
		}
		n.dir.read = read->getCheck();
		n.dir.browse = browse->getCheck();
		n.dir.cgi = exec->getCurrentItem() == 1;
		n.dir.docsEnabled = docsOn->getCheck();
		n.dir.docs.clear();
		for (FXint i = 0; i < docs->getNumItems(); i++) n.dir.docs.push_back(docs->getItemText(i).text());
		if (!expOn->getCheck()) n.dir.expires.clear();
		else if (!expForeign) {
			static const char* const units[] = { "minutes", "hours", "days" };
			const int c = FXIntVal(expN->getText());
			if (expAfter->getCheck() && c <= 0) return fail("Geben Sie die Zeit bis zum Ablauf als Zahl größer als 0 an.");
			n.dir.expires = expNow->getCheck() ? "access plus 0 seconds" : "access plus " + std::to_string(c) + " " + units[expUnit->getCurrentItem()];
		}
		if (t.kind == Target::SITE && !fail(iis::checkSite(n.site))) return false;
		if (n.path.empty() || n.path[0] != '/') return fail("Geben Sie einen vollständigen Pfad an.");
		if (!save(this, n)) return false;
		t = n;
		return true;
	}

public:
	Properties(FXWindow* owner, const Target& target, Save s) : Dlg(owner, "Eigenschaften von " + fx(target.name), 8), t(target), save(s) {
		FXHorizontalFrame* b = buttons();
		enter = [this] { if (commit()) finish(true); };
		button(b, "OK", enter, BUTTON_DEFAULT | BUTTON_INITIAL);
		button(b, "Abbrechen", [this] { finish(false); });
		button(b, "Ü&bernehmen", [this] { commit(); });
		tabs = new FXTabBook(this, NULL, 0, TABBOOK_TOPTABS | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
		if (t.kind == Target::SITE) siteTab();
		homeTab();
		docsTab();
		securityTab();
		headerTab();
		errorTab();
	}
	void openTab(int i) { tabs->setCurrent(i); }
};

// ---------------------------------------------------------------------
// Assistenten für neue Websites und virtuelle Verzeichnisse
// ---------------------------------------------------------------------
class SiteWizard : public ice2kui::Wizard {
public:
	struct Result { iis::Site site; std::string alias, path; bool anonymous = true, read = true, cgi = false, browse = false; };
	typedef std::function<bool(FXWindow*, Result&)> Create;
private:
	Result r;
	FXTextField *name, *port = NULL, *host = NULL, *path;
	FXComboBox* ip = NULL;
	FXCheckButton *anon = NULL, *read, *cgi, *browse;
public:
	SiteWizard(FXWindow* owner, bool site, Create create) : Wizard(owner, site ? "Assistent zum Erstellen neuer Websites" : "Assistent zum Erstellen virtueller Verzeichnisse", resico_iis_wizard, resico_iis_head) {
		if (site) outer("Willkommen", "Dieser Assistent hilft Ihnen beim Erstellen einer neuen Website\nauf diesem Computer.\n\nKlicken Sie auf \"Weiter\", um den Vorgang fortzusetzen.");
		else outer("Willkommen", "Dieser Assistent hilft Ihnen beim Erstellen eines neuen\nvirtuellen Verzeichnisses auf dieser Website.\n\nKlicken Sie auf \"Weiter\", um den Vorgang fortzusetzen.");
		FXVerticalFrame* p;
		if (site) {
			p = inner("Beschreibung der Website", "Die Beschreibung der Website hilft Administratoren, die Site zu identifizieren.");
			text(p, "Geben Sie eine Beschreibung der Website ein.");
			text(p, "&Beschreibung:");
			name = field(p, "");
			leave([this] {
				r.site.description = trimmed(name->getText());
				return r.site.description.empty() ? fail("Geben Sie eine Beschreibung für die Website ein.") : true;
			}, name);
			p = inner("IP-Adress- und Anschlusseinstellungen", "Geben Sie eine IP-Adresse und einen Anschluss für die neue Website an.");
			text(p, "&IP-Adresse für diese Website:");
			ip = new FXComboBox(p, 30, NULL, 0, FIELD | COMBOBOX_NORMAL);
			ip->appendItem("(Keine zugewiesen)");
			for (auto& a : localAddresses()) ip->appendItem(fx(a));
			ip->setNumVisible(std::min(ip->getNumItems(), 8));
			text(p, "&TCP-Anschluss für diese Website (Standard: 80):");
			port = field(p, "80", 7);
			text(p, "&Hostheader für diese Site (Standard: Keine):");
			host = field(p, "");
			text(p, "Ein SSL-Anschluss lässt sich danach in den Eigenschaften einrichten.");
			leave([this] {
				const std::string a = trimmed(ip->getText());
				iis::Binding b;
				b.ip = a.empty() || a[0] == '(' ? "*" : a;
				b.port = FXIntVal(port->getText());
				r.site.bindings = { b };
				r.site.hosts = words(host->getText().text());
				iis::Site t = r.site;
				t.root = "/";
				return fail(iis::checkSite(t));
			}, port);
		} else {
			p = inner("Alias für virtuelles Verzeichnis", "Geben Sie dem virtuellen Verzeichnis einen Kurznamen (Alias).");
			text(p, "Geben Sie den Alias ein, der für den Zugriff auf das virtuelle Verzeichnis\nverwendet werden soll. Es gelten die Benennungsregeln für Verzeichnisse.");
			text(p, "&Alias:");
			name = field(p, "");
			leave([this] {
				const std::string v = trimmed(name->getText());
				r.alias = "/" + v.substr(std::min(v.find_first_not_of('/'), v.size()));
				return fail(iis::checkAlias(r.alias));
			}, name);
		}
		p = site ? inner("Basisverzeichnis der Website", "Das Basisverzeichnis ist der Stamm der Verzeichnisstruktur für den Webinhalt.")
		         : inner("Verzeichnis für den Websiteinhalt", "Wo befindet sich der Inhalt, der auf der Website veröffentlicht werden soll?");
		text(p, site ? "Geben Sie den Pfad des Basisverzeichnisses ein." : "Geben Sie den Pfad des Verzeichnisses ein, das den Inhalt enthält.");
		text(p, site ? "&Pfad:" : "&Verzeichnis:");
		FXHorizontalFrame* h = row(p);
		path = field(h, "");
		button(h, "&Durchsuchen...", [this] { browseDir(this, path); });
		if (site) { anon = new FXCheckButton(p, "An&onymen Zugriff auf diese Website zulassen"); anon->setCheck(TRUE); }
		leave([this] {
			r.path = iis::normalPath(trimmed(path->getText()));
			if (r.path.empty() || r.path[0] != '/' || r.path == "/") return fail("Geben Sie einen vollständigen Pfad an, z.B. /var/www/intranet.");
			r.site.root = r.path;
			if (anon) r.anonymous = anon->getCheck();
			return true;
		}, path);
		p = inner("Zugriffsberechtigungen", site ? "Welche Zugriffsberechtigungen möchten Sie für das Basisverzeichnis festlegen?" : "Welche Zugriffsberechtigungen möchten Sie für das virtuelle Verzeichnis festlegen?");
		text(p, "Folgendes zulassen:");
		read = new FXCheckButton(p, "&Lesen");
		read->setCheck(TRUE);
		cgi = new FXCheckButton(p, "A&usführen (CGI-Programme mit der Endung .cgi oder .pl)");
		browse = new FXCheckButton(p, "Durch&suchen");
		leave([this, create] { r.read = read->getCheck(); r.cgi = cgi->getCheck(); r.browse = browse->getCheck(); return create(this, r); });
		outer("Der Vorgang ist abgeschlossen", site ? "Die Website wurde erfolgreich erstellt.\n\nKlicken Sie auf \"Fertig stellen\"." : "Das virtuelle Verzeichnis wurde erfolgreich erstellt.\n\nKlicken Sie auf \"Fertig stellen\".");
	}
};

// ---------------------------------------------------------------------
// Hauptfenster
// ---------------------------------------------------------------------
class InetMgr : public FXMainWindow {
	FXDECLARE(InetMgr)
	struct Node {
		enum Kind { ROOT, SERVER, SITE, VDIR, DIR, FILE } kind = ROOT;
		int site = -1;
		std::string name, url, path;
		bool loaded = false;
		bool ftp = false;          // "site" zählt dann in ftpConf.sites
	};
	struct Entry { std::string name; bool dir; };

	FXTreeList* tree = NULL;
	mmc::List* list = NULL;
	mmc::Console* console = NULL;
	FXLabel* status = NULL;
	FXTreeItem *rootItem = NULL, *serverItem = NULL;
	FXIcon *icoRoot, *icoComputer, *icoSite, *icoStopped, *icoVdir, *icoFolder, *icoFile, *icoFtp, *icoFtpStopped;
	std::vector<iis::Site> sites;
	ftp::Config ftpConf;
	bool ftpRunning = false;
	std::map<std::string, std::string> texts, paths;     // Dateiname -> Inhalt, Pfad
	std::string serverConf, portsConf, host;
	std::map<FXTreeItem*, Node> nodes;
	std::vector<Node> rows;
	bool running = false, asked = false;
protected:
	InetMgr() {}
public:
	enum { ID_TREE = FXMainWindow::ID_LAST, ID_LIST, ID_REFRESH, ID_ABOUT, ID_EXPLORE, ID_OPEN, ID_BROWSE, ID_START, ID_STOP,
	       ID_NEW_SITE, ID_NEW_VDIR, ID_NEW_FTP, ID_FTP_FOLDER, ID_DELETE, ID_RENAME, ID_PROPS, ID_BACKUP, ID_RESTART, ID_FIRST };
	InetMgr(FXApp* a);
	virtual void create();
	virtual ~InetMgr() { getApp()->removeChore(this, ID_FIRST); }

	long onTree(FXObject*, FXSelector, void*) { showList(); return 1; }
	long onExpanded(FXObject*, FXSelector, void* p) { load((FXTreeItem*)p); return 0; }
	long onTreeRight(FXObject*, FXSelector, void* p) { return console->treeRightClick(p); }
	long onListRight(FXObject*, FXSelector, void* p) { return console->listRightClick(p); }
	long onListDouble(FXObject*, FXSelector, void*);
	long onRefresh(FXObject*, FXSelector, void*) { reload(); return 1; }
	long onFirst(FXObject*, FXSelector, void*) { checkService(); return 1; }
	long onOpen(FXObject*, FXSelector, void*);
	long onStartStop(FXObject*, FXSelector, void*);
	long onUpdStartStop(FXObject*, FXSelector, void*);
	long onNewSite(FXObject*, FXSelector, void*);
	long onNewVdir(FXObject*, FXSelector, void*);
	long onNewFtp(FXObject*, FXSelector, void*);
	long onFtpFolder(FXObject*, FXSelector, void*) { const Node n = selected(); if (n.ftp && allowed(this)) { ftpUserFolder(this, ftpConf.sites[n.site]); reload(); } return 1; }
	long onDelete(FXObject*, FXSelector, void*);
	long onRename(FXObject*, FXSelector, void*);
	long onProps(FXObject*, FXSelector, void*);
	long onBackup(FXObject*, FXSelector, void*);
	long onRestart(FXObject*, FXSelector, void*);
	long onAbout(FXObject*, FXSelector, void*);

private:
	void checkService();
	void readModel();
	void reload();
	void load(FXTreeItem* item);
	std::vector<Entry> entries(const std::string& path);
	void children(const Node& n, std::vector<Node>& out, bool files);
	void showList();
	void menu(FXMenuPane* pane, const Node& n);
	bool on(const Node& n) const { return n.ftp ? ftpConf.sites[n.site].enabled && ftpRunning : sites[n.site].enabled && running; }
	bool ensureFtp(FXWindow* owner);
	bool writeFtp(FXWindow* owner, ftp::Config neu, const std::string& cert = "", const std::string& key = "");
	bool ensureFolder(FXWindow* owner, const std::string& path);
	Node treeNode() const { auto it = nodes.find(tree->getCurrentItem()); return it == nodes.end() ? Node() : it->second; }
	Node selected() { const int r = console->listSide() ? list->currentRow() : -1; return r >= 0 && r < (int)rows.size() ? rows[r] : treeNode(); }
	FXIcon* icon(const Node& n) const;
	FXString state(const iis::Site& s) const { return s.enabled && running ? "Wird ausgeführt" : "Beendet"; }
	bool write(FXWindow* owner, const std::string& file, const std::string& text, sysrun::Change c = sysrun::Change());
	bool ensureDir(FXWindow* owner, const std::string& path, sysrun::Change& c);
	bool ensureAuth(FXWindow* owner);
	bool saveTarget(FXWindow* owner, const Target& old, Target& neu);
	bool createSite(FXWindow* owner, SiteWizard::Result& r);
	bool createVdir(FXWindow* owner, int site, const std::string& base, SiteWizard::Result& r);
	bool allowed(FXWindow* owner) { if (!g_haveRoot) ice2kui::error(owner, MBOX_OK, programTitle().text(), "Ohne Root-Rechte kann nichts geändert werden."); return g_haveRoot; }
	const iis::Site* clashWith(const iis::Site& s, const std::string& file, int index) const;
	bool service(FXWindow* owner, const char* verb, bool all = false);
	std::string address(const Node& n) const;
};

FXDEFMAP(InetMgr) InetMgrMap[] = {
	FXMAPFUNC(SEL_CHANGED, InetMgr::ID_TREE, InetMgr::onTree),
	FXMAPFUNC(SEL_EXPANDED, InetMgr::ID_TREE, InetMgr::onExpanded),
	FXMAPFUNC(SEL_RIGHTBUTTONRELEASE, InetMgr::ID_TREE, InetMgr::onTreeRight),
	FXMAPFUNC(SEL_RIGHTBUTTONRELEASE, InetMgr::ID_LIST, InetMgr::onListRight),
	FXMAPFUNC(SEL_DOUBLECLICKED, InetMgr::ID_LIST, InetMgr::onListDouble),
	FXMAPFUNC(SEL_COMMAND, InetMgr::ID_REFRESH, InetMgr::onRefresh),
	FXMAPFUNC(SEL_CHORE, InetMgr::ID_FIRST, InetMgr::onFirst),
	FXMAPFUNCS(SEL_COMMAND, InetMgr::ID_EXPLORE, InetMgr::ID_BROWSE, InetMgr::onOpen),
	FXMAPFUNCS(SEL_COMMAND, InetMgr::ID_START, InetMgr::ID_STOP, InetMgr::onStartStop),
	FXMAPFUNCS(SEL_UPDATE, InetMgr::ID_START, InetMgr::ID_STOP, InetMgr::onUpdStartStop),
	FXMAPFUNC(SEL_COMMAND, InetMgr::ID_NEW_SITE, InetMgr::onNewSite),
	FXMAPFUNC(SEL_COMMAND, InetMgr::ID_NEW_VDIR, InetMgr::onNewVdir),
	FXMAPFUNC(SEL_COMMAND, InetMgr::ID_NEW_FTP, InetMgr::onNewFtp),
	FXMAPFUNC(SEL_COMMAND, InetMgr::ID_FTP_FOLDER, InetMgr::onFtpFolder),
	FXMAPFUNC(SEL_COMMAND, InetMgr::ID_DELETE, InetMgr::onDelete),
	FXMAPFUNC(SEL_COMMAND, InetMgr::ID_RENAME, InetMgr::onRename),
	FXMAPFUNC(SEL_COMMAND, InetMgr::ID_PROPS, InetMgr::onProps),
	FXMAPFUNC(SEL_COMMAND, InetMgr::ID_BACKUP, InetMgr::onBackup),
	FXMAPFUNC(SEL_COMMAND, InetMgr::ID_RESTART, InetMgr::onRestart),
	FXMAPFUNC(SEL_COMMAND, InetMgr::ID_ABOUT, InetMgr::onAbout),
};
FXIMPLEMENT(InetMgr, FXMainWindow, InetMgrMap, ARRAYNUMBER(InetMgrMap))

InetMgr::InetMgr(FXApp* a) : FXMainWindow(a, programTitle(), NULL, NULL, DECOR_ALL, 0,0, 860,540) {
	char h[256] = "";
	gethostname(h, sizeof h - 1);
	host = h;
	host = host.substr(0, host.find('.'));
	auto png = [&](const unsigned char* d) { FXIcon* i = new FXPNGIcon(a, d, 0, IMAGE_NEAREST); i->create(); return i; };
	icoRoot = png(resico_iis_root);
	icoComputer = png(resico_iis_computer);
	icoSite = png(resico_iis_site);
	icoStopped = mmc::disabledIcon(a, resico_iis_site);
	icoFtp = png(resico_iis_ftp);
	icoFtpStopped = mmc::disabledIcon(a, resico_iis_ftp);
	icoVdir = png(resico_iis_vdir);
	icoFolder = png(resico_iis_folder);
	icoFile = png(resico_iis_file);
	setMiniIcon(icoRoot);
	setIcon(new FXGIFIcon(a, resico_inetmgr_32));

	console = new mmc::Console(this, ID_REFRESH, ID_ABOUT);
	console->treeMenu = [this](FXMenuPane* m) { menu(m, treeNode()); };
	console->listMenu = [this](FXMenuPane* m) { const int r = list->currentRow(); if (r >= 0 && r < (int)rows.size()) menu(m, rows[r]); };
	console->expandNode = [this](FXTreeItem* i) { load(i); };
	FXMenuBar* bar = new FXMenuBar(this, LAYOUT_SIDE_TOP | LAYOUT_FILL_X);
	new FXMenuTitle(bar, "V&organg", NULL, console->actionMenu());
	new FXMenuTitle(bar, "&Ansicht", NULL, console->viewPane());
	FXMenuPane* help = new FXMenuPane(this);
	new FXMenuTitle(bar, "&?", NULL, help);
	new FXMenuCommand(help, "&Info", NULL, this, ID_ABOUT);
	FXToolBar* tools = new FXToolBar(this, LAYOUT_SIDE_TOP | LAYOUT_FILL_X | FRAME_RAISED);
	console->toolbar(tools);
	new FXVerticalSeparator(tools, SEPARATOR_GROOVE | LAYOUT_FILL_Y, 0,0,0,0, 3,2,2,2);
	new FXButton(tools, "\tStartet das Element.", png(resico_iis_start), this, ID_START, BUTTON_TOOLBAR | FRAME_RAISED | LAYOUT_CENTER_Y, 0,0,0,0, 2,2,2,2);
	new FXButton(tools, "\tBeendet das Element.", png(resico_iis_stop), this, ID_STOP, BUTTON_TOOLBAR | FRAME_RAISED | LAYOUT_CENTER_Y, 0,0,0,0, 2,2,2,2);
	new FXToolTip(getApp());
	status = new FXLabel(this, " ", NULL, FRAME_SUNKEN | LAYOUT_SIDE_BOTTOM | LAYOUT_FILL_X | JUSTIFY_LEFT, 0,0,0,0, 4,4,2,2);
	FXSplitter* sp = new FXSplitter(this, LAYOUT_FILL_X | LAYOUT_FILL_Y | SPLITTER_TRACKING);
	FXPacker* tf = new FXPacker(sp, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_Y, 0,0,250,0, 0,0,0,0);
	tree = new FXTreeList(tf, this, ID_TREE, LAYOUT_FILL_X | LAYOUT_FILL_Y | TREELIST_SHOWS_BOXES | TREELIST_SHOWS_LINES | TREELIST_BROWSESELECT | TREELIST_ROOT_BOXES);
	FXPacker* lf = new FXPacker(sp, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	list = new mmc::List(lf, this, ID_LIST, LAYOUT_FILL_X | LAYOUT_FILL_Y);
	console->attach(tree, tf, list);
	console->part("Standardsym&bolleiste", tools);
	console->part("&Statusleiste", status);
}

void InetMgr::create() {
	FXMainWindow::create();
	reload();
	if (serverItem) { tree->setCurrentItem(serverItem); tree->selectItem(serverItem); showList(); }
	show(PLACEMENT_SCREEN);
	getApp()->addChore(this, ID_FIRST);
}

void InetMgr::checkService() {
	if (asked) return;
	asked = true;
	svcprompt::Service s;
	s.caption = programTitle().text();
	s.what = "Der Webserver (Apache)";
	s.unit = "apache2";
	s.pkgs = { "apache2" };
	s.missingHint = "Ohne ihn gibt es keine Websites, die der Internetdienste-Manager verwalten\nkönnte.";
	const svcprompt::Outcome o = svcprompt::ensure(this, s, [](const std::vector<std::string>& a, std::string& out) { return sysrun::run(a, out, true); }, g_haveRoot, [this](const char* t) { status->setText(t); });
	if (o != svcprompt::Running) reload();
}

// ---------------------------------------------------------------------
// Bestand lesen und anzeigen
// ---------------------------------------------------------------------
static Strings confFiles(const std::string& dir) {
	Strings o;
	if (DIR* d = opendir(dir.c_str())) {
		while (dirent* e = readdir(d)) { const std::string n = e->d_name; if (n.size() > 5 && n.compare(n.size() - 5, 5, ".conf") == 0) o.push_back(n); }
		closedir(d);
	}
	std::sort(o.begin(), o.end());
	return o;
}

void InetMgr::readModel() {
	sites.clear();
	texts.clear();
	paths.clear();
	serverConf.clear();
	portsConf.clear();
	const std::string etc = ETC;
	sysrun::readFile(etc + "/apache2.conf", serverConf);
	sysrun::readFile(etc + "/ports.conf", portsConf);
	std::string t;
	// Die Vorgaben für Standarddokumente stehen im Modul
	if (sysrun::readFile(etc + "/mods-enabled/dir.conf", t)) {
		const size_t a = t.find("DirectoryIndex");
		if (a != std::string::npos) serverConf += "\n" + t.substr(a, t.find('\n', a) - a) + "\n";
	}
	const Strings on = confFiles(etc + "/sites-enabled");
	Strings all = confFiles(etc + "/sites-available");
	for (auto& f : on) if (std::find(all.begin(), all.end(), f) == all.end()) all.push_back(f);
	for (auto& f : all) {
		std::string p = etc + "/sites-available/" + f;
		if (!sysrun::readFile(p, t) && !sysrun::readFile(p = etc + "/sites-enabled/" + f, t)) continue;
		texts[f] = t;
		paths[f] = p;
		for (auto& s : iis::readSites(f, t, std::find(on.begin(), on.end(), f) != on.end())) sites.push_back(s);
	}
	running = svcprobe::unitState(svcprobe::localRunner(), "apache2").running();
	ftpConf = sysrun::readFile("/etc/ice2k/ftp.conf", t) ? ftp::parse(t) : ftp::Config();
	ftpRunning = !ftpConf.sites.empty() && svcprobe::unitState(svcprobe::localRunner(), "proftpd").running();
}

FXIcon* InetMgr::icon(const Node& n) const {
	switch (n.kind) {
	case Node::ROOT: return icoRoot;
	case Node::SERVER: return icoComputer;
	case Node::SITE: return n.ftp ? on(n) ? icoFtp : icoFtpStopped : on(n) ? icoSite : icoStopped;
	case Node::VDIR: return icoVdir;
	case Node::DIR: return icoFolder;
	default: return icoFile;
	}
}

std::vector<InetMgr::Entry> InetMgr::entries(const std::string& path) {
	std::vector<Entry> o;
	if (path.empty()) return o;
	if (DIR* d = opendir(path.c_str())) {
		while (dirent* e = readdir(d)) {
			const std::string n = e->d_name;
			if (n != "." && n != "..") o.push_back({ n, isDir(path + "/" + n) });
		}
		closedir(d);
	} else if (g_haveRoot) {
		std::string out;
		if (sysrun::run({ "find", "-H", path, "-mindepth", "1", "-maxdepth", "1", "-printf", "%Y%f\\n" }, out, true) == 0) {
			std::istringstream in(out);
			for (std::string l; std::getline(in, l); ) if (l.size() > 1) o.push_back({ l.substr(1), l[0] == 'd' });
		}
	}
	std::sort(o.begin(), o.end(), [](const Entry& a, const Entry& b) { return a.dir != b.dir ? a.dir : a.name < b.name; });
	return o;
}

void InetMgr::children(const Node& n, std::vector<Node>& out, bool files) {
	if (n.ftp && n.kind != Node::FILE) {
		const std::string base = n.url == "/" ? "" : n.url;
		std::set<std::string> taken;
		if (n.kind == Node::SITE) for (auto& v : ftpConf.sites[n.site].vdirs) {
			Node c;
			c.kind = Node::VDIR; c.ftp = true; c.site = n.site; c.name = v.alias.substr(1); c.url = v.alias; c.path = v.path;
			out.push_back(c);
			taken.insert(c.name);
		}
		for (auto& e : entries(n.path)) {
			if ((!e.dir && !files) || taken.count(e.name)) continue;
			Node c;
			c.kind = e.dir ? Node::DIR : Node::FILE; c.ftp = true; c.site = n.site; c.name = e.name; c.url = base + "/" + e.name; c.path = n.path + "/" + e.name;
			out.push_back(c);
		}
		return;
	}
	if (n.kind == Node::SITE || n.kind == Node::VDIR || n.kind == Node::DIR) {
		const std::string base = n.url == "/" ? "" : n.url;
		std::set<std::string> taken;
		for (auto& v : sites[n.site].vdirs) {
			if (v.alias.compare(0, base.size() + 1, base + "/") != 0) continue;
			const std::string rest = v.alias.substr(base.size() + 1);
			if (rest.empty()) continue;
			// "/a/b" steht unter "a", falls es das gibt, sonst direkt hier
			if (rest.find('/') != std::string::npos) {
				const std::string head = rest.substr(0, rest.find('/'));
				bool parent = isDir(n.path + "/" + head);
				for (auto& w : sites[n.site].vdirs) if (w.alias == base + "/" + head) parent = true;
				if (parent) continue;
			}
			Node c;
			c.kind = Node::VDIR; c.site = n.site; c.name = rest; c.url = v.alias; c.path = v.path;
			out.push_back(c);
			taken.insert(rest);
		}
		for (auto& e : entries(n.path)) {
			if ((!e.dir && !files) || taken.count(e.name)) continue;
			Node c;
			c.kind = e.dir ? Node::DIR : Node::FILE; c.site = n.site; c.name = e.name; c.url = base + "/" + e.name; c.path = n.path + "/" + e.name;
			out.push_back(c);
		}
	}
}

void InetMgr::load(FXTreeItem* item) {
	auto it = nodes.find(item);
	if (it == nodes.end() || it->second.loaded || it->second.kind == Node::ROOT || it->second.kind == Node::SERVER) return;
	it->second.loaded = true;
	const Node n = it->second;
	std::vector<Node> c;
	children(n, c, false);
	for (auto& x : c) {
		FXTreeItem* i = tree->appendItem(item, fx(x.name), icon(x), icon(x));
		nodes[i] = x;
		std::vector<Node> sub;
		children(x, sub, false);
		i->setHasItems(!sub.empty());
	}
	item->setHasItems(!c.empty());
}

void InetMgr::reload() {
	const mmc::Console::Path path = console->currentPath();
	// Die Beschriftung einer Site ändert sich mit ihrem Zustand; sie wird an
	// Datei und Nummer wiedererkannt.
	const Node was = treeNode();
	const int ftpId = was.ftp && was.kind == Node::SITE && was.site < (int)ftpConf.sites.size() ? ftpConf.sites[was.site].id : 0;
	const std::string file = !was.ftp && was.kind == Node::SITE && was.site < (int)sites.size() ? sites[was.site].file : "";
	const int index = file.empty() ? 0 : sites[was.site].index;
	FXTreeItem* again = NULL;
	getApp()->beginWaitCursor();
	readModel();
	tree->clearItems();
	nodes.clear();
	rootItem = tree->appendItem(0, "Internet-Informationsdienste", icoRoot, icoRoot);
	nodes[rootItem] = Node();
	Node s;
	s.kind = Node::SERVER;
	s.name = host;
	serverItem = tree->appendItem(rootItem, FXString("* ") + host.c_str(), icoComputer, icoComputer);
	nodes[serverItem] = s;
	for (size_t i = 0; i < ftpConf.sites.size(); i++) {
		Node n;
		n.kind = Node::SITE; n.ftp = true; n.site = (int)i; n.name = ftpConf.sites[i].name; n.url = "/"; n.path = ftpConf.sites[i].root;
		FXTreeItem* t = tree->appendItem(serverItem, fx(n.name) + (on(n) ? "" : " (Beendet)"), icon(n), icon(n));
		nodes[t] = n;
		load(t);
		if (ftpConf.sites[i].id == ftpId) again = t;
	}
	for (size_t i = 0; i < sites.size(); i++) {
		Node n;
		n.kind = Node::SITE; n.site = (int)i; n.name = sites[i].description; n.url = "/"; n.path = sites[i].root;
		FXTreeItem* t = tree->appendItem(serverItem, fx(n.name) + (sites[i].enabled && running ? "" : " (Beendet)"), icon(n), icon(n));
		nodes[t] = n;
		load(t);
		if (sites[i].file == file && sites[i].index == index) again = t;
	}
	tree->expandTree(rootItem);
	tree->expandTree(serverItem);
	getApp()->endWaitCursor();
	if (again) { tree->setCurrentItem(again); tree->selectItem(again); tree->makeItemVisible(again); }
	else if (!path.empty()) console->restore(path);
	showList();
}

void InetMgr::showList() {
	const Node n = treeNode();
	load(tree->getCurrentItem());
	while (list->getNumHeaders() > 0) list->removeHeader(0);
	list->clearItems();
	rows.clear();
	if (n.kind == Node::ROOT) {
		for (auto& c : { std::make_pair("Computer", 160), std::make_pair("Lokal", 80), std::make_pair("Verbindungstyp", 120), std::make_pair("Status", 200) }) list->appendHeader(c.first, NULL, c.second);
		Node s = nodes[serverItem];
		rows.push_back(s);
		list->appendItem(FXString("* ") + host.c_str() + "\tJa\tLokal\t" + (running ? "" : "Der Webserver ist beendet"), icoComputer, icoComputer);
	} else if (n.kind == Node::SERVER) {
		for (auto& c : { std::make_pair("Beschreibung", 170), std::make_pair("Zustand", 100), std::make_pair("Hostheadername", 140), std::make_pair("IP-Adresse", 130), std::make_pair("Anschluss", 70), std::make_pair("Status", 160) }) list->appendHeader(c.first, NULL, c.second);
		for (size_t i = 0; i < ftpConf.sites.size(); i++) {
			const ftp::Site& s = ftpConf.sites[i];
			Node c;
			c.kind = Node::SITE; c.ftp = true; c.site = (int)i; c.name = s.name; c.url = "/"; c.path = s.root;
			rows.push_back(c);
			list->appendItem(fx(s.name) + "\t" + (on(c) ? "Wird ausgeführt" : "Beendet") + "\t\t" + (s.ip == "*" ? FXString("* Alle unzugeordnet *") : fx(s.ip)) + "\t" + FXStringVal(s.port) + "\t", icon(c), icon(c));
		}
		for (size_t i = 0; i < sites.size(); i++) {
			const iis::Site& s = sites[i];
			const iis::Binding b = s.bindings.empty() ? iis::Binding() : s.bindings[0];
			const iis::Redirect r = iis::readRedirect(texts[s.file], s.index, "/");
			Node c;
			c.kind = Node::SITE; c.site = (int)i; c.name = s.description; c.url = "/"; c.path = s.root;
			rows.push_back(c);
			list->appendItem(fx(s.description) + "\t" + state(s) + "\t" + fx(joined(s.hosts, ", ")) + "\t" + (b.ip == "*" ? FXString("* Alle unzugeordnet *") : fx(b.ip)) + "\t" + FXStringVal(b.port) + "\t" +
				(r.url.empty() ? FXString() : "* Umleitung zu " + fx(r.url) + " *"), icon(c), icon(c));
		}
	} else {
		for (auto& c : { std::make_pair("Name", 220), std::make_pair("Pfad", 260), std::make_pair("Status", 180) }) list->appendHeader(c.first, NULL, c.second);
		children(n, rows, true);
		for (auto& c : rows) {
			const iis::Redirect r = c.ftp || c.kind == Node::FILE ? iis::Redirect() : iis::readRedirect(texts[sites[c.site].file], sites[c.site].index, c.url);
			list->appendItem(fx(c.name) + "\t" + (c.kind == Node::VDIR ? fx(c.path) : FXString()) + "\t" + (!r.url.empty() ? "* Umleitung zu " + fx(r.url) + " *" : FXString()), icon(c), icon(c));
		}
	}
	FXString t = " ";
	if (n.kind == Node::ROOT || n.kind == Node::SERVER) { const FXint c = (FXint)(sites.size() + ftpConf.sites.size()); t += FXStringVal(c) + (c == 1 ? " Site" : " Sites") + (running ? "" : ", der Webserver (Apache) ist beendet"); }
	else if (!isDir(n.path) && access(n.path.c_str(), F_OK) != 0 && errno == ENOENT) t += "Der Ordner " + fx(n.path) + " ist nicht vorhanden.";
	else t += fx(address(n)) + "  --  " + fx(n.path);
	status->setText(t);
}

std::string InetMgr::address(const Node& n) const {
	if (n.ftp) {
		const ftp::Site& s = ftpConf.sites[n.site];
		return "ftp://" + (s.ip == "*" ? "localhost" : s.ip) + (s.port == 21 ? "" : ":" + std::to_string(s.port)) + n.url;
	}
	const iis::Site& s = sites[n.site];
	const iis::Binding b = s.bindings.empty() ? iis::Binding() : s.bindings[0];
	const bool https = s.sslPort == b.port;
	std::string h = !s.hosts.empty() && s.hosts[0].find('*') == std::string::npos ? s.hosts[0] : b.ip == "*" ? "localhost" : b.ip;
	std::string u = (https ? "https://" : "http://") + h;
	if (b.port != (https ? 443 : 80)) u += ":" + std::to_string(b.port);
	for (unsigned char c : n.url) if (c <= 32 || c >= 127 || strchr("%?#\"<>", c)) { char x[4]; snprintf(x, sizeof x, "%%%02X", c); u += x; } else u += (char)c;
	return u;
}

// ---------------------------------------------------------------------
// Menüs
// ---------------------------------------------------------------------
void InetMgr::menu(FXMenuPane* m, const Node& n) {
	if (n.kind == Node::ROOT) return;
	if (n.kind == Node::SERVER) {
		FXMenuPane* neu = console->submenu(m, "&Neu");
		new FXMenuCommand(neu, "&FTP-Site...", NULL, this, ID_NEW_FTP);
		new FXMenuCommand(neu, "&Website...", NULL, this, ID_NEW_SITE);
		new FXMenuSeparator(m);
		new FXMenuCommand(m, "&Sicherungskopie erstellen/Konfiguration wiederherstellen...", NULL, this, ID_BACKUP);
		new FXMenuCommand(m, "&IIS erneut starten...", NULL, this, ID_RESTART);
		return;
	}
	if (n.kind != Node::FILE) new FXMenuCommand(m, "Im &Explorer öffnen", NULL, this, ID_EXPLORE);
	else new FXMenuCommand(m, "Öff&nen", NULL, this, ID_OPEN);
	new FXMenuCommand(m, "Im &Browser öffnen", NULL, this, ID_BROWSE);
	if (n.kind == Node::FILE || (n.ftp && n.kind == Node::DIR)) return;
	if (n.kind == Node::SITE) {
		new FXMenuSeparator(m);
		new FXMenuCommand(m, "S&tarten", NULL, this, ID_START);
		new FXMenuCommand(m, "&Beenden", NULL, this, ID_STOP);
	}
	new FXMenuSeparator(m);
	FXMenuPane* neu = console->submenu(m, "&Neu");
	if (n.kind == Node::SITE) n.ftp ? new FXMenuCommand(neu, "&FTP-Site...", NULL, this, ID_NEW_FTP) : new FXMenuCommand(neu, "&Website...", NULL, this, ID_NEW_SITE);
	if (!n.ftp || n.kind == Node::SITE) new FXMenuCommand(neu, "&Virtuelles Verzeichnis...", NULL, this, ID_NEW_VDIR);
	if (n.ftp && n.kind == Node::SITE && ftpConf.sites[n.site].isolation == ftp::Site::USERS) new FXMenuCommand(neu, "&Benutzerordner (Zusatz)...", NULL, this, ID_FTP_FOLDER);
	new FXMenuSeparator(m);
	if (n.kind != Node::DIR) new FXMenuCommand(m, "&Löschen", NULL, this, ID_DELETE);
	if (n.kind == Node::SITE) new FXMenuCommand(m, "&Umbenennen", NULL, this, ID_RENAME);
	new FXMenuCommand(m, "&Eigenschaften", NULL, this, ID_PROPS);
}

long InetMgr::onListDouble(FXObject*, FXSelector, void*) {
	const int r = list->currentRow();
	if (r < 0 || r >= (int)rows.size()) return 1;
	const Node n = rows[r];
	if (n.kind == Node::FILE) { sysrun::detach({ "xdg-open", n.path }); return 1; }
	FXTreeItem* cur = tree->getCurrentItem();
	load(cur);
	for (FXTreeItem* i = cur->getFirst(); i; i = i->getNext()) {
		const Node& c = nodes[i];
		if (c.kind == n.kind && c.ftp == n.ftp && c.site == n.site && c.url == n.url) { console->openChild(i->getText()); break; }
	}
	return 1;
}

long InetMgr::onOpen(FXObject*, FXSelector sel, void*) {
	const Node n = selected();
	if (n.site < 0) return 1;
	sysrun::detach({ "xdg-open", FXSELID(sel) == ID_BROWSE ? address(n) : n.path });
	return 1;
}

long InetMgr::onUpdStartStop(FXObject* sender, FXSelector sel, void*) {
	const Node n = selected();
	const bool can = n.kind == Node::SITE && n.site < (int)(n.ftp ? ftpConf.sites.size() : sites.size()) && on(n) == (FXSELID(sel) == ID_STOP);
	sender->handle(this, FXSEL(SEL_COMMAND, can ? FXWindow::ID_ENABLE : FXWindow::ID_DISABLE), NULL);
	return 1;
}

// ---------------------------------------------------------------------
// Ändern
// ---------------------------------------------------------------------
const iis::Site* InetMgr::clashWith(const iis::Site& s, const std::string& file, int index) const {
	for (auto& o : sites) if (o.enabled && !(o.file == file && o.index == index) && iis::clash(s, o)) return &o;
	return NULL;
}

bool InetMgr::service(FXWindow* owner, const char* verb, bool all) {
	std::string out;
	getApp()->beginWaitCursor();
	int rc = 0;
	if (all && !ftpConf.sites.empty()) rc = sysrun::run({ "systemctl", verb, "proftpd" }, out, true);
	if (rc == 0) rc = sysrun::run({ "systemctl", verb, "apache2" }, out, true);
	getApp()->endWaitCursor();
	if (rc != 0) ice2kui::error(owner, MBOX_OK, programTitle().text(), "Der Befehl \"%s\" ist fehlgeschlagen.\n\n%s", verb, svcprompt::tail(out).c_str());
	return rc == 0;
}

// Eine geänderte Site-Datei samt neuen Anschlüssen und Modulen übernehmen.
bool InetMgr::write(FXWindow* owner, const std::string& file, const std::string& text, sysrun::Change c) {
	const std::string etc = ETC;
	if (!text.empty()) c.files[paths.count(file) ? paths[file] : etc + "/sites-available/" + file] = text;
	for (auto& m : iis::neededModules(text)) if (access((etc + "/mods-enabled/" + m + ".load").c_str(), F_OK) != 0) c.modules.push_back(m);
	// Welche Anschlüsse brauchen die Sites, die danach laufen?
	const std::string base = file.substr(0, file.size() - 5);
	bool on = false;
	for (auto& s : sites) if (s.file == file) on = s.enabled;
	if (std::find(c.enable.begin(), c.enable.end(), base) != c.enable.end()) on = true;
	if (std::find(c.disable.begin(), c.disable.end(), base) != c.disable.end() || !c.remove.empty()) on = false;
	std::string p = portsConf;
	std::vector<int> used;
	auto use = [&](const iis::Site& s) { for (auto& b : s.bindings) used.push_back(b.port); if (s.sslPort) used.push_back(s.sslPort); };
	if (on) for (auto& s : iis::readSites(file, text.empty() ? texts[file] : text, true)) { p = iis::withPorts(p, s); use(s); }
	for (auto& s : sites) if (s.enabled && s.file != file) use(s);
	p = iis::dropPorts(p, used);
	if (p != portsConf) {
		// Ein belegter Anschluss würde Apache beim Neuladen beenden.
		const std::vector<int> had = iis::listenPorts(portsConf);
		if (running) for (int n : iis::listenPorts(p)) if (std::find(had.begin(), had.end(), n) == had.end()) {
			std::string out;
			sysrun::run({ "ss", "-tlnH", "sport = :" + std::to_string(n) }, out, false);
			if (!out.empty()) { ice2kui::error(owner, MBOX_OK, programTitle().text(), "Der Anschluss %d wird bereits von einem anderen Programm verwendet.", n); return false; }
		}
		c.files[etc + "/ports.conf"] = p;
	}
	std::string error;
	getApp()->beginWaitCursor();
	const bool ok = sysrun::apply(c, error);
	getApp()->endWaitCursor();
	if (!ok) ice2kui::error(owner, MBOX_OK, programTitle().text(), "%s", error.c_str());
	return ok;
}

bool InetMgr::ensureDir(FXWindow* owner, const std::string& path, sysrun::Change& c) {
	if (sysrun::run({ "test", "-d", path }, true) == 0) return true;
	if (ice2kui::question(owner, MBOX_YES_NO, programTitle().text(), "Der Ordner %s ist nicht vorhanden.\n\nSoll er angelegt werden?", path.c_str()) != MBOX_CLICKED_YES) return false;
	c.dirs.push_back(path);
	return true;
}

bool InetMgr::ensureAuth(FXWindow* owner) {
	auto have = [] { return access("/usr/lib/apache2/modules/mod_authnz_external.so", F_OK) == 0 && access("/usr/sbin/pwauth", F_OK) == 0; };
	if (have()) return true;
	if (ice2kui::question(owner, MBOX_YES_NO, programTitle().text(), "Für die Standardauthentifizierung fehlen Pakete:\n\n    libapache2-mod-authnz-external, pwauth\n\nMöchten Sie sie jetzt installieren?") != MBOX_CLICKED_YES) return false;
	std::string out;
	getApp()->beginWaitCursor();
	sysrun::run({ "env", "DEBIAN_FRONTEND=noninteractive", "apt-get", "install", "-y", "libapache2-mod-authnz-external", "pwauth" }, out, true);
	getApp()->endWaitCursor();
	if (!have()) ice2kui::error(owner, MBOX_OK, programTitle().text(), "Die Installation ist fehlgeschlagen.\n\n%s", svcprompt::tail(out).c_str());
	return have();
}

bool InetMgr::saveTarget(FXWindow* owner, const Target& old, Target& neu) {
	if (!allowed(owner)) return false;
	const std::string file = old.site.file;
	std::string t = texts[file];
	sysrun::Change c;
	const bool path = old.path != neu.path;
	if (path && !ensureDir(owner, neu.path, c)) return false;
	if (neu.dir.basic && !old.dir.basic && !ensureAuth(owner)) return false;
	if (old.kind == Target::SITE) {
		const iis::Site* other = old.site.enabled ? clashWith(neu.site, file, old.site.index) : NULL;
		if (other) { ice2kui::error(owner, MBOX_OK, programTitle().text(), "Die Site \"%s\" verwendet bereits diese Kombination aus IP-Adresse, Anschluss\nund Hostheadername.", other->description.c_str()); return false; }
		t = iis::changeSite(t, old.site, neu.site);
	} else if (old.kind == Target::VDIR && path) t = iis::addVdir(iis::removeVdir(t, old.site.index, old.url), old.site.index, old.url, neu.path);
	t = iis::changeDir(t, old.site.index, neu.path, iis::readDir(serverConf, t, old.site.index, neu.path), neu.dir);
	t = iis::changeRedirect(t, old.site.index, old.url, neu.redirect);
	if (t == texts[file]) return true;
	if (!write(owner, file, t, c)) return false;
	const std::vector<iis::Site> now = iis::readSites(file, t, old.site.enabled);
	neu.site = now[old.site.index];
	neu.dir = iis::readDir(serverConf, t, old.site.index, neu.path);
	neu.redirect = iis::readRedirect(t, old.site.index, old.url);
	readModel();
	return true;
}

long InetMgr::onProps(FXObject*, FXSelector, void*) {
	const Node n = selected();
	if (n.site < 0 || n.kind == Node::FILE) return 1;
	if (n.ftp) {
		const ftp::Config conf = ftpConf;
		if (n.kind == Node::DIR || !allowed(this)) return 1;
		if (n.kind == Node::VDIR) {
			ftp::Config neu = conf;
			for (auto& v : neu.sites[n.site].vdirs) if (v.alias == n.url && ftpVdirProperties(this, v) && ensureFolder(this, v.path)) writeFtp(this, neu);
		} else ftpProperties(this, conf.sites[n.site], sysrun::run({ "test", "-s", "/etc/proftpd/ice2k/server.crt" }, true) == 0, [this, n](FXWindow* w, FtpChange& c) {
			ftp::Config neu = ftpConf;
			neu.sites[n.site] = c.site;
			if (const ftp::Site* o = c.site.enabled ? ftp::clash(neu, c.site) : NULL) { ice2kui::error(w, MBOX_OK, programTitle().text(), "Die Site \"%s\" verwendet bereits diesen Anschluss.", o->name.c_str()); return false; }
			return ensureFolder(w, c.site.root) && writeFtp(w, neu, c.cert, c.key);
		});
		reload();
		return 1;
	}
	Target t;
	t.kind = n.kind == Node::SITE ? Target::SITE : n.kind == Node::VDIR ? Target::VDIR : Target::DIR;
	t.site = sites[n.site];
	t.name = n.name;
	t.url = n.url;
	t.path = n.path;
	t.dir = iis::readDir(serverConf, texts[t.site.file], t.site.index, n.path);
	t.redirect = iis::readRedirect(texts[t.site.file], t.site.index, n.url);
	Properties dlg(this, t, [this, &t](FXWindow* w, Target& neu) { if (!saveTarget(w, t, neu)) return false; t = neu; return true; });
	dlg.execute(PLACEMENT_OWNER);
	reload();
	return 1;
}

long InetMgr::onStartStop(FXObject*, FXSelector sel, void*) {
	const Node n = selected();
	if (n.kind != Node::SITE || !allowed(this)) return 1;
	const bool start = FXSELID(sel) == ID_START;
	if (n.ftp) {
		ftp::Config neu = ftpConf;
		if (start) if (const ftp::Site* o = ftp::clash(neu, neu.sites[n.site])) {
			ice2kui::error(this, MBOX_OK, programTitle().text(), "Die Site kann nicht gestartet werden. \"%s\" verwendet bereits diesen Anschluss.", o->name.c_str());
			return 1;
		}
		if (start && !ensureFtp(this)) return 1;
		neu.sites[n.site].enabled = start;
		if (writeFtp(this, neu) && start && !ftpRunning) ensureFtp(this);
		reload();
		return 1;
	}
	const iis::Site s = sites[n.site];
	if (start && !running) { if (!service(this, "start")) return 1; running = true; }
	if (s.enabled != start) {
		int same = 0;
		for (auto& o : sites) if (o.file == s.file) same++;
		if (same > 1 && ice2kui::question(this, MBOX_YES_NO, programTitle().text(), "Die Datei %s enthält %d Sites. Sie können nur gemeinsam %s werden.\n\nMöchten Sie den Vorgang fortsetzen?", s.file.c_str(), same, start ? "gestartet" : "beendet") != MBOX_CLICKED_YES) return 1;
		if (start) if (const iis::Site* o = clashWith(s, s.file, s.index)) {
			ice2kui::error(this, MBOX_OK, programTitle().text(), "Die Site kann nicht gestartet werden. \"%s\" verwendet bereits diese Kombination\naus IP-Adresse, Anschluss und Hostheadername.", o->description.c_str());
			return 1;
		}
		if (paths[s.file].find("/sites-available/") == std::string::npos) {
			ice2kui::error(this, MBOX_OK, programTitle().text(), "Die Datei liegt direkt in sites-enabled und lässt sich deshalb nicht beenden.\nVerschieben Sie sie nach sites-available.");
			return 1;
		}
		sysrun::Change c;
		(start ? c.enable : c.disable).push_back(s.file.substr(0, s.file.size() - 5));
		write(this, s.file, "", c);
	}
	reload();
	return 1;
}

bool InetMgr::createSite(FXWindow* owner, SiteWizard::Result& r) {
	iis::Site& s = r.site;
	sysrun::Change c;
	if (!r.anonymous && !ensureAuth(owner)) return false;
	if (!ensureDir(owner, s.root, c)) return false;
	Strings taken;
	for (auto& t : texts) taken.push_back(t.first);
	s.file = iis::fileNameFor(s, taken);
	const std::string base = s.file.substr(0, s.file.size() - 5);
	s.log = true;
	s.logFile = "${APACHE_LOG_DIR}/" + base + "-access.log";
	s.logFormat = "combined";
	std::string t = iis::newSite(s);
	iis::Dir old = iis::readDir(serverConf, t, 0, s.root), neu = old;
	neu.read = r.read; neu.browse = r.browse; neu.cgi = r.cgi;
	neu.anonymous = r.anonymous;
	neu.basic = !r.anonymous;
	if (neu.basic) neu.realm = s.description;
	t = iis::changeDir(t, 0, s.root, old, neu);
	// Wie im Original: Bei einem Konflikt entsteht die Site, bleibt aber beendet.
	const iis::Site* other = clashWith(s, s.file, 0);
	if (!other) c.enable.push_back(base);
	if (!write(owner, s.file, t, c)) return false;
	if (other) ice2kui::warning(owner, MBOX_OK, programTitle().text(), "Die Site wurde erstellt, aber nicht gestartet: \"%s\" verwendet bereits diese\nKombination aus IP-Adresse, Anschluss und Hostheadername.", other->description.c_str());
	return true;
}

bool InetMgr::createVdir(FXWindow* owner, int site, const std::string& base, SiteWizard::Result& r) {
	const iis::Site& s = sites[site];
	const std::string alias = iis::normalPath(base + r.alias);
	for (auto& v : s.vdirs) if (v.alias == alias) { ice2kui::error(owner, MBOX_OK, programTitle().text(), "Ein virtuelles Verzeichnis mit diesem Namen ist bereits vorhanden."); return false; }
	sysrun::Change c;
	if (!ensureDir(owner, r.path, c)) return false;
	std::string t = iis::addVdir(texts[s.file], s.index, alias, r.path);
	const iis::Dir old = iis::readDir(serverConf, t, s.index, r.path);
	iis::Dir neu = old;
	neu.read = r.read; neu.browse = r.browse; neu.cgi = r.cgi;
	if (!old.foreignAccess || r.path != s.root) t = iis::changeDir(t, s.index, r.path, old, neu);
	return write(owner, s.file, t, c);
}

long InetMgr::onNewSite(FXObject*, FXSelector, void*) {
	if (!allowed(this)) return 1;
	SiteWizard w(this, true, [this](FXWindow* o, SiteWizard::Result& r) { return createSite(o, r); });
	w.execute(PLACEMENT_OWNER);
	reload();
	return 1;
}

long InetMgr::onNewVdir(FXObject*, FXSelector, void*) {
	const Node n = selected();
	if (n.site < 0 || n.kind == Node::FILE || !allowed(this)) return 1;
	if (n.ftp) {
		if (n.kind != Node::SITE) return 1;
		ftpVdirWizard(this, [this, n](FXWindow* o, const ftp::Vdir& v) {
			ftp::Config neu = ftpConf;
			neu.sites[n.site].vdirs.push_back(v);
			const std::string bad = ftp::check(neu.sites[n.site]);
			if (!bad.empty()) { ice2kui::error(o, MBOX_OK, programTitle().text(), "%s", bad.c_str()); return false; }
			return ensureFolder(o, v.path) && writeFtp(o, neu);
		});
		reload();
		return 1;
	}
	SiteWizard w(this, false, [this, n](FXWindow* o, SiteWizard::Result& r) { return createVdir(o, n.site, n.url == "/" ? "" : n.url, r); });
	w.execute(PLACEMENT_OWNER);
	reload();
	return 1;
}

// ---------------------------------------------------------------------
// FTP-Sites (ProFTPD)
// ---------------------------------------------------------------------
bool InetMgr::ensureFtp(FXWindow* owner) {
	auto have = [] { return access("/usr/sbin/proftpd", X_OK) == 0; };
	std::string out;
	auto run = [&](const std::vector<std::string>& a) { getApp()->beginWaitCursor(); const int rc = sysrun::run(a, out, true); getApp()->endWaitCursor(); return rc; };
	if (!have()) {
		if (ice2kui::question(owner, MBOX_YES_NO, programTitle().text(), "Für FTP-Sites wird ProFTPD benötigt:\n\n    proftpd-core, proftpd-mod-crypto, proftpd-mod-vroot\n\nMöchten Sie die Pakete jetzt installieren?") != MBOX_CLICKED_YES) return false;
		run({ "env", "DEBIAN_FRONTEND=noninteractive", "apt-get", "install", "-y", "proftpd-core", "proftpd-mod-crypto", "proftpd-mod-vroot" });
		if (!have()) { ice2kui::error(owner, MBOX_OK, programTitle().text(), "Die Installation ist fehlgeschlagen.\n\n%s", svcprompt::tail(out).c_str()); return false; }
	}
	if (ftpConf.sites.empty()) return true;          // gestartet wird nach dem ersten Speichern
	if (svcprobe::unitState(svcprobe::localRunner(), "proftpd").running()) return true;
	if (run({ "systemctl", "enable", "--now", "proftpd" }) != 0) { ice2kui::error(owner, MBOX_OK, programTitle().text(), "Der FTP-Dienst (ProFTPD) konnte nicht gestartet werden.\n\n%s", svcprompt::tail(out).c_str()); return false; }
	return true;
}

bool InetMgr::ensureFolder(FXWindow* owner, const std::string& path) {
	sysrun::Change c;
	if (!ensureDir(owner, path, c)) return false;
	for (auto& d : c.dirs) if (sysrun::run({ "install", "-d", "-m", "755", d }, true) != 0) { ice2kui::error(owner, MBOX_OK, programTitle().text(), "Der Ordner %s konnte nicht angelegt werden.", d.c_str()); return false; }
	return true;
}

bool InetMgr::writeFtp(FXWindow* owner, ftp::Config neu, const std::string& cert, const std::string& key) {
	// Der Hauptserver aus der proftpd.conf belegt den Anschluss 21, bis man
	// ihn abschaltet.
	std::string conf;
	sysrun::readFile("/etc/proftpd/proftpd.conf", conf);
	const int port = ftp::mainPort(conf);
	if (port && !neu.replaceMain) for (auto& s : neu.sites) if (s.enabled && (s.port == port || s.sftpPort == port)) {
		if (ice2kui::question(owner, MBOX_YES_NO, programTitle().text(), "Den Anschluss %d verwendet der Hauptserver aus der /etc/proftpd/proftpd.conf.\n\nSoll er abgeschaltet werden? Die übrigen Einstellungen der Datei bleiben erhalten.\nHaben Sie dort selbst einen FTP-Server eingerichtet, wählen Sie \"Nein\" und\neinen anderen Anschluss für die Site.", port) != MBOX_CLICKED_YES) return false;
		neu.replaceMain = true;
		break;
	}
	char dir[] = "/tmp/ice2k-ftp.XXXXXX";
	if (!mkdtemp(dir)) return false;
	const std::string t = dir;
	mkdir((t + "/msg").c_str(), 0700);
	auto put = [&](const std::string& n, const std::string& x) { std::ofstream(t + "/" + n) << x; };
	std::string v6, out;
	sysrun::readFile("/proc/net/if_inet6", v6);
	put("conf", ftp::format(neu));
	put("proftpd", ftp::proftpd(neu, !v6.empty()));
	for (auto& m : ftp::messages(neu)) put("msg/" + m.first, m.second);
	getApp()->beginWaitCursor();
	int rc = 0;
	if (!cert.empty()) rc = sysrun::run({ "sh", "-c", "cat \"$1\" >\"$3/cert\" && cat \"${2:-$1}\" >\"$3/key\"", "sh", cert, key, t }, out, true);
	if (rc == 0) rc = sysrun::run({ "bash", "-c", ftp::APPLY, "bash", t }, out, true);
	sysrun::run({ "rm", "-rf", t }, true);
	getApp()->endWaitCursor();
	if (rc != 0) {
		ice2kui::error(owner, MBOX_OK, programTitle().text(), "%s\n\n%s\n\nDer vorherige Stand wurde wiederhergestellt.", rc == 1 ? "ProFTPD lehnt die Konfiguration ab:" : rc == 4 ? "ProFTPD konnte nicht neu gestartet werden:" : "Die Änderung ist fehlgeschlagen:", svcprompt::tail(out).c_str());
		return false;
	}
	ftpConf = neu;
	return true;
}

long InetMgr::onNewFtp(FXObject*, FXSelector, void*) {
	if (!allowed(this) || !ensureFtp(this)) return 1;
	ftpSiteWizard(this, [this](FXWindow* o, FtpChange& c) {
		ftp::Config neu = ftpConf;
		c.site.id = ftp::nextId(neu);
		if (!ensureFolder(o, c.site.root)) return false;
		const ftp::Site* other = ftp::clash(neu, c.site);
		const std::string name = other ? other->name : "";
		c.site.enabled = !other;
		neu.sites.push_back(c.site);
		if (!writeFtp(o, neu)) return false;
		if (other) ice2kui::warning(o, MBOX_OK, programTitle().text(), "Die Site wurde erstellt, aber nicht gestartet: \"%s\" verwendet bereits diesen\nAnschluss.", name.c_str());
		else ensureFtp(o);
		return true;
	});
	reload();
	return 1;
}

long InetMgr::onDelete(FXObject*, FXSelector, void*) {
	const Node n = selected();
	if ((n.kind != Node::SITE && n.kind != Node::VDIR) || !allowed(this)) return 1;
	if (ice2kui::question(this, MBOX_YES_NO, programTitle().text(), "Sind Sie sicher, dass Sie dieses Element löschen möchten?\n\n%s\n\nDer Ordner %s und sein Inhalt bleiben erhalten.", n.name.c_str(), n.path.c_str()) != MBOX_CLICKED_YES) return 1;
	if (n.ftp) {
		ftp::Config neu = ftpConf;
		if (n.kind == Node::SITE) neu.sites.erase(neu.sites.begin() + n.site);
		else { auto& v = neu.sites[n.site].vdirs; v.erase(std::remove_if(v.begin(), v.end(), [&](const ftp::Vdir& x) { return x.alias == n.url; }), v.end()); }
		writeFtp(this, neu);
		reload();
		return 1;
	}
	const iis::Site s = sites[n.site];
	const std::string t = n.kind == Node::VDIR ? iis::removeVdir(texts[s.file], s.index, n.url) : iis::removeSite(texts[s.file], s.index);
	sysrun::Change c;
	if (n.kind == Node::SITE && iis::isEmpty(t)) {
		if (s.enabled && paths[s.file].find("/sites-available/") != std::string::npos) c.disable.push_back(s.file.substr(0, s.file.size() - 5));
		c.remove.push_back(paths[s.file]);
		write(this, s.file, "", c);
	} else write(this, s.file, t, c);
	reload();
	return 1;
}

long InetMgr::onRename(FXObject*, FXSelector, void*) {
	const Node n = selected();
	if (n.kind != Node::SITE || !allowed(this)) return 1;
	if (n.ftp) {
		ftp::Config neu = ftpConf;
		FXString v = fx(n.name);
		if (!mmc::askText(this, "Umbenennen", "Beschreibung:", v)) return 1;
		neu.sites[n.site].name = v.text();
		const std::string bad = ftp::check(neu.sites[n.site]);
		if (!bad.empty()) ice2kui::error(this, MBOX_OK, programTitle().text(), "%s", bad.c_str());
		else { writeFtp(this, neu); reload(); }
		return 1;
	}
	const iis::Site old = sites[n.site];
	iis::Site neu = old;
	FXString v = fx(old.description);
	if (!mmc::askText(this, "Umbenennen", "Beschreibung:", v)) return 1;
	neu.description = v.text();
	for (auto& o : sites) if (o.description == neu.description) { ice2kui::error(this, MBOX_OK, programTitle().text(), "Das Element kann nicht umbenannt werden, da bereits ein Eintrag mit diesem Namen vorhanden ist."); return 1; }
	const std::string bad = iis::checkSite(neu);
	if (!bad.empty()) { ice2kui::error(this, MBOX_OK, programTitle().text(), "%s", bad.c_str()); return 1; }
	write(this, old.file, iis::changeSite(texts[old.file], old, neu));
	reload();
	return 1;
}

// ---------------------------------------------------------------------
// Sicherungskopien (Dialoge 2001 und 2002)
// ---------------------------------------------------------------------
static const char* const RESTORE = R"(
A=$1; E=/etc/apache2
N=$(mktemp -d /etc/.ice2k-apache2.XXXXXX) || exit 3
fail() { cat "$N.out" 2>/dev/null; rm -rf "$N" "$N.out"; exit 1; }
tar -xzf "$A" -C "$N" --no-same-owner >"$N.out" 2>&1 || fail
[ -f "$N/apache2/apache2.conf" ] || { echo "Die Sicherungskopie ist unvollständig."; fail; }
mv "$E" "$N/alt" && mv "$N/apache2" "$E" || fail
if ! apache2ctl configtest >"$N.out" 2>&1 || ! systemctl restart apache2 >>"$N.out" 2>&1; then
	mv "$E" "$N/apache2"; mv "$N/alt" "$E"; systemctl restart apache2; fail
fi
rm -rf "$N" "$N.out"
)";

long InetMgr::onBackup(FXObject*, FXSelector, void*) {
	if (!allowed(this)) return 1;
	struct Item { std::string file, name; int version; time_t when; };
	std::vector<Item> items;
	Dlg dlg(this, "Sicherungskopie erstellen/Konfiguration wiederherstellen");
	const FXString title = programTitle();
	dlg.button(dlg.buttons(), "Schließen", [&] { dlg.finish(true); });
	FXVerticalFrame* g = group(&dlg, "Frühere Sicherungskopien");
	text(g, "S&icherungskopien:");
	mmc::List* l = listBox(g, 150, { { "Ort", 200 }, { "#", 40 }, { "Datum/Uhrzeit", 160 } });
	new FXFrame(g, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,470,1);
	auto fill = [&] {
		items.clear();
		l->clearItems();
		std::string out;
		sysrun::run({ "sh", "-c", "find \"$1\" -maxdepth 1 -name '*.tar.gz' -printf '%T@ %f\\n' 2>/dev/null", "sh", BACKUPS }, out, true);
		std::istringstream in(out);
		for (std::string line; std::getline(in, line); ) {
			const size_t sp = line.find(' ');
			Item i;
			i.when = atol(line.c_str());
			i.file = line.substr(sp + 1);
			const std::string base = i.file.substr(0, i.file.size() - 7);
			const size_t dot = base.rfind('.');
			if (dot == std::string::npos) continue;
			i.name = base.substr(0, dot);
			i.version = atoi(base.c_str() + dot + 1);
			items.push_back(i);
		}
		std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.when > b.when; });
		for (auto& i : items) {
			char d[64];
			struct tm tm;
			strftime(d, sizeof d, "%d.%m.%Y %H:%M:%S", localtime_r(&i.when, &tm));
			l->appendItem(fx(i.name) + "\t" + FXStringVal(i.version) + "\t" + d);
		}
	};
	FXHorizontalFrame* b = row(g);
	dlg.button(b, "Sicherungskopie &erstellen...", [&] {
		FXString v;
		if (!mmc::askText(&dlg, "Sicherungskopie erstellen", "Name der Si&cherungskopie der Konfiguration:", v)) return;
		if (v.find('/') >= 0 || v[0] == '.' || v[0] == '-') { dlg.fail("Der Name der Sicherungskopie der Konfiguration enthält ungültige Zeichen."); return; }
		int n = 0;
		for (auto& i : items) if (i.name == v.text()) n = std::max(n, i.version + 1);
		std::string out;
		// Nur für root lesbar: Die Konfiguration kann Kennwörter enthalten.
		if (sysrun::run({ "sh", "-c", "umask 077; mkdir -p \"$1\" && chmod 700 \"$1\" && tar -czf \"$1/$2\" -C /etc apache2 $([ -f /etc/ice2k/ftp.conf ] && echo ice2k/ftp.conf)", "sh", BACKUPS, std::string(v.text()) + "." + std::to_string(n) + ".tar.gz" }, out, true) != 0)
			dlg.fail("Die Sicherungskopie konnte nicht erstellt werden.\n\n" + out);
		fill();
	});
	FXButton* restore = dlg.button(b, "Wiede&rherstellen", [&] {
		const int i = l->currentRow();
		if (i < 0 || ice2kui::question(&dlg, MBOX_YES_NO, title.text(), "Wiederherstellen ist ein zeitaufwendiger Prozess, der alle aktuellen Einstellungen entfernt.\nAlle Dienste werden beendet und neu gestartet. Möchten Sie den Vorgang wirklich fortsetzen?") != MBOX_CLICKED_YES) return;
		std::string out, ftpOld;
		getApp()->beginWaitCursor();
		const bool withFtp = sysrun::run({ "tar", "-xzOf", std::string(BACKUPS) + "/" + items[i].file, "ice2k/ftp.conf" }, ftpOld, true) == 0;
		const int rc = sysrun::run({ "bash", "-c", RESTORE, "bash", std::string(BACKUPS) + "/" + items[i].file }, out, true);
		getApp()->endWaitCursor();
		if (rc == 0 && withFtp && !writeFtp(&dlg, ftp::parse(ftpOld))) return;
		if (rc == 0) ice2kui::information(&dlg, MBOX_OK, title.text(), "Der Vorgang wurde erfolgreich beendet.");
		else dlg.fail("Die Konfiguration konnte nicht wiederhergestellt werden. Der vorherige Stand gilt weiter.\n\n" + svcprompt::tail(out));
	});
	FXButton* del = dlg.button(b, "&Löschen", [&] {
		const int i = l->currentRow();
		if (i < 0 || ice2kui::question(&dlg, MBOX_YES_NO, title.text(), "Sind Sie sicher, dass Sie dieses Element löschen möchten?") != MBOX_CLICKED_YES) return;
		sysrun::run({ "rm", "-f", std::string(BACKUPS) + "/" + items[i].file }, true);
		fill();
	});
	(void)restore; (void)del;
	fill();
	dlg.execute(PLACEMENT_OWNER);
	reload();
	return 1;
}

// Dialog 2003, Texte 3241 bis 3248
long InetMgr::onRestart(FXObject*, FXSelector, void*) {
	if (!allowed(this)) return 1;
	static const char* const WHAT[] = {
		"Beendet und startet alle Internetdienste neu. Alle aktuellen Sitzungen gehen\nverloren und alle Internetsites werden nicht verfügbar sein, bis Internetdienste\nneu gestartet werden.\n\nWählen Sie diese Option im Falle eines schwerwiegenden Problems. Hinweis: Sie\nmüssen den Server nicht neu starten, um Internetdienste zurückzusetzen.",
		"Beendet alle Internetdienste. Alle aktuellen Sitzungen gehen verloren und alle\nInternetsites werden nicht verfügbar sein, bis Internetdienste gestartet werden.\n\nWählen Sie diese Option, falls Sie Dateien oder Komponenten installieren\nmöchten, die gesperrt sind, solange Internetdienste ausgeführt werden.",
		"Startet Internetdienste. Um einzelne Dienste zu starten, verwenden Sie die\nAnwendung für Computermanagement in der Microsoft Management Console.\n\nWählen Sie diese Möglichkeit, falls Sie zuvor Internetdienste beendet haben und\nsie wieder starten möchten.",
		"Startet den Computer neu. Alle aktuellen Sitzungen werden verloren sein und alle\nInternetsites werden für mehrere Minuten nicht verfügbar sein, bis der Computer\nneu gestartet ist.\n\nWählen Sie diese Option nur, wenn es ein schwerwiegendes Problem gibt, das nicht\ndurch einen Neustart der Internetdienste gelöst werden kann.",
	};
	Dlg dlg(this, "Beenden/Starten/Herunterfahren...");
	FXListBox* what;
	dlg.okCancel([&] {
		const int i = what->getCurrentItem();
		if (i < 3) { static const char* const verb[] = { "restart", "stop", "start" }; return service(&dlg, verb[i], true); }
		if (ice2kui::question(&dlg, MBOX_YES_NO, programTitle().text(), "Möchten Sie den Computer %s wirklich neu starten?", host.c_str()) != MBOX_CLICKED_YES) return false;
		sysrun::run({ "systemctl", "reboot" }, true);
		return true;
	});
	FXHorizontalFrame* h = new FXHorizontalFrame(&dlg, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 12,0);
	FXPNGIcon ico(getApp(), resico_iis_restart, 0, IMAGE_NEAREST);
	new FXLabel(h, "", &ico, LAYOUT_TOP);
	FXVerticalFrame* v = new FXVerticalFrame(h, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 0,6);
	text(v, "&Welchen Befehl soll IIS ausführen?");
	what = new FXListBox(v, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_FILL_X);
	for (const char* s : { "Internetdienste neu starten auf ", "Internetdienste beenden auf ", "Internetdienste starten auf ", "Neustart von " }) what->appendItem(FXString(s) + host.c_str());
	what->setNumVisible(4);
	FXLabel* info = new FXLabel(v, WHAT[3], NULL, JUSTIFY_LEFT | JUSTIFY_TOP | LAYOUT_FIX_HEIGHT | LAYOUT_FIX_WIDTH, 0,0,420,95, 0,0,4,0);
	auto upd = [&] { info->setText(WHAT[what->getCurrentItem()]); };
	what->setTarget(dlg.on(upd));
	what->setCurrentItem(running ? 0 : 2);
	upd();
	dlg.execute(PLACEMENT_OWNER);
	reload();
	return 1;
}

long InetMgr::onAbout(FXObject*, FXSelector, void*) {
	ice2kui::information(this, MBOX_OK, "Info", "%s\n\nNachbau des Snap-Ins aus Windows 2000 Server für ice2k.\nWebsites laufen unter Apache, FTP-Sites unter ProFTPD.", programTitle().text());
	return 1;
}

int main(int argc, char* argv[]) {
	FXApp app("InetMgr", "Ice2KProj");
	app.init(argc, argv);
	dialogTitle() = programTitle();
	g_haveRoot = sysrun::run({ "true" }, true) == 0;
	InetMgr* w = new InetMgr(&app);
	app.create();
	if (!g_haveRoot) ice2kui::warning(w, MBOX_OK, "Keine Root-Rechte", "Es wurden keine Root-Rechte erlangt.\n\nDie Anzeige funktioniert, Änderungen sind nicht möglich.");
	return app.run();
}
