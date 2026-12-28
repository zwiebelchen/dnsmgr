// ftpdialogs.cpp -- Assistenten und Eigenschaften der FTP-Sites
//
// Register und Seiten folgen IIS 5.0, Banner und Benutzerisolierung IIS 6.0
// (Server 2003). Was beide nicht kannten, steht im Register "Sicherheit
// (Zusatz)" und ist anfangs ausgeschaltet.
#include "ftpdialogs.h"
#include "res/foxres.h"
#include "../common/edition/edition.h"
#include "../common/mmc/ask.h"
#include "../common/mmc/mmc.h"
#include "../common/svcprobe/svcprompt.h"
#include "../common/sysrun/sysrun.h"
#include "../common/ui/certdlg.h"
#include "../common/ui/dlg.h"
#include "../common/ui/wizard2k.h"

#include <algorithm>
#include <memory>
#include <sstream>
#include <unistd.h>

using namespace ice2kui;
using ftp::Site;

static bool srv03() { return ice2kedition::tools() >= ice2kedition::Srv03; }

static FXComboBox* addressBox(FXComposite* p, const std::string& now, FXuint opts = LAYOUT_CENTER_Y) {
	FXComboBox* ip = new FXComboBox(p, 24, NULL, 0, FIELD | COMBOBOX_NORMAL | opts);
	ip->appendItem("(Keine zugewiesen)");
	for (auto& a : localAddresses()) ip->appendItem(fx(a));
	ip->setNumVisible(std::min(ip->getNumItems(), 8));
	ip->setText(now == "*" ? FXString("(Keine zugewiesen)") : fx(now));
	return ip;
}
static std::string address(FXComboBox* b) { const std::string a = trimmed(b->getText()); return a.empty() || a[0] == '(' ? "*" : a; }

// ---------------------------------------------------------------------
// Assistenten
// ---------------------------------------------------------------------
class SiteWizardFtp : public Wizard {
	FtpChange r;
	FXTextField *name, *port, *path;
	FXComboBox* ip;
	FXRadioButton *plain = NULL, *isolate = NULL;
	FXCheckButton *read, *write;
public:
	SiteWizardFtp(FXWindow* owner, FtpSave create) : Wizard(owner, "Assistent zum Erstellen neuer FTP-Sites", resico_iis_wizard, resico_iis_head) {
		outer("Willkommen", "Dieser Assistent hilft Ihnen beim Erstellen einer neuen FTP-Site\nauf diesem Computer.\n\nKlicken Sie auf \"Weiter\", um den Vorgang fortzusetzen.");
		FXVerticalFrame* p = inner("Beschreibung der FTP-Site", "Die Beschreibung der FTP-Site hilft Administratoren, die Site zu identifizieren.");
		text(p, "Geben Sie eine Beschreibung der FTP-Site ein.");
		text(p, "&Beschreibung:");
		name = field(p, "");
		leave([this] { r.site.name = trimmed(name->getText()); Site t = r.site; t.root = "/srv/x"; return fail(ftp::check(t)); }, name);

		p = inner("IP-Adresse und Anschlusseinstellungen", "Geben Sie eine IP-Adresse und einen Anschluss für die FTP-Site an.");
		text(p, "&IP-Adresse für diese FTP-Site:");
		ip = addressBox(p, "*", 0);
		text(p, "&TCP-Anschluss für diese FTP-Site (Standard: 21):");
		port = field(p, "21", 7);
		leave([this] { r.site.ip = address(ip); r.site.port = FXIntVal(port->getText()); Site t = r.site; t.root = "/srv/x"; return fail(ftp::check(t)); }, port);

		if (srv03()) {
			p = inner("FTP-Benutzerisolierung", "Beschränken Sie Benutzer auf ihr eigenes FTP-Basisverzeichnis.");
			text(p, "Die Benutzerisolierung verhindert, dass Benutzer auf das FTP-Basisverzeichnis eines\nanderen Benutzers zugreifen. Sie lässt sich später nicht mehr ändern.");
			plain = new FXRadioButton(p, "Benutzer &nicht isolieren");
			text(p, "Benutzer können auf die Ordner anderer Benutzer zugreifen.")->setPadLeft(18);
			isolate = new FXRadioButton(p, "&Benutzer isolieren");
			text(p, "Jeder Benutzer braucht einen Ordner unter dem Stammverzeichnis der Site:\nLocalUser/Name, in einer Domäne DOMÄNE/Name, für anonyme LocalUser/Public.")->setPadLeft(18);
			radios({ plain, isolate });
			plain->setCheck(TRUE);
			leave([this] { r.site.isolation = isolate->getCheck() ? Site::USERS : Site::NONE; return true; });
		}

		p = inner("Basisverzeichnis der FTP-Site", "Das Basisverzeichnis ist der Stamm der Verzeichnisstruktur für den FTP-Inhalt.");
		text(p, "Geben Sie den Pfad des Basisverzeichnisses ein.");
		text(p, "&Pfad:");
		FXHorizontalFrame* h = row(p);
		path = field(h, "/srv/ftp");
		button(h, "&Durchsuchen...", [this] { browseDir(this, path); });
		leave([this] { r.site.root = iis::normalPath(trimmed(path->getText())); return fail(ftp::check(r.site)); }, path);

		p = inner("Zugriffsberechtigungen für die FTP-Site", "Welche Zugriffsberechtigungen möchten Sie für das Basisverzeichnis festlegen?");
		text(p, "Folgendes zulassen:");
		read = new FXCheckButton(p, "&Lesen");
		read->setCheck(TRUE);
		write = new FXCheckButton(p, "&Schreiben");
		text(p, "Zusätzlich gelten die Dateirechte unter Linux.");
		leave([this, create] {
			r.site.read = read->getCheck();
			r.site.write = write->getCheck();
			if (r.site.write && ice2kui::warning(this, MBOX_YES_NO, dialogTitle().text(), "Die Site lässt anonyme Verbindungen zu. Mit \"Schreiben\" kann jeder Dateien ablegen,\nder die Site erreicht, soweit es die Dateirechte erlauben.\n\nSollen anonyme Verbindungen ausgeschaltet werden?") == MBOX_CLICKED_YES) r.site.anonymous = false;
			return create(this, r);
		});
		outer("Der Vorgang ist abgeschlossen", "Die FTP-Site wurde erfolgreich erstellt.\n\nKlicken Sie auf \"Fertig stellen\".");
	}
};
void ftpSiteWizard(FXWindow* owner, FtpSave create) { SiteWizardFtp(owner, create).execute(PLACEMENT_OWNER); }

class VdirWizardFtp : public Wizard {
	ftp::Vdir v;
	FXTextField *name, *path;
	FXCheckButton *read, *write;
public:
	VdirWizardFtp(FXWindow* owner, std::function<bool(FXWindow*, const ftp::Vdir&)> create) : Wizard(owner, "Assistent zum Erstellen virtueller Verzeichnisse", resico_iis_wizard, resico_iis_head) {
		outer("Willkommen", "Dieser Assistent hilft Ihnen beim Erstellen eines neuen\nvirtuellen Verzeichnisses auf dieser FTP-Site.\n\nKlicken Sie auf \"Weiter\", um den Vorgang fortzusetzen.");
		FXVerticalFrame* p = inner("Alias für virtuelles Verzeichnis", "Geben Sie dem virtuellen Verzeichnis einen Kurznamen (Alias).");
		text(p, "&Alias:");
		name = field(p, "");
		leave([this] { v.alias = "/" + trimmed(name->getText()); ftp::Vdir t = v; t.path = "/srv/x"; return fail(ftp::checkVdir(t)); }, name);
		p = inner("Verzeichnis für den FTP-Siteinhalt", "Wo befindet sich der Inhalt, der auf der FTP-Site veröffentlicht werden soll?");
		text(p, "&Pfad:");
		FXHorizontalFrame* h = row(p);
		path = field(h, "");
		button(h, "&Durchsuchen...", [this] { browseDir(this, path); });
		leave([this] { v.path = iis::normalPath(trimmed(path->getText())); return fail(ftp::checkVdir(v)); }, path);
		p = inner("Zugriffsberechtigungen", "Welche Zugriffsberechtigungen möchten Sie für das virtuelle Verzeichnis festlegen?");
		text(p, "Folgendes zulassen:");
		read = new FXCheckButton(p, "&Lesen");
		read->setCheck(TRUE);
		write = new FXCheckButton(p, "&Schreiben");
		leave([this, create] { v.read = read->getCheck(); v.write = write->getCheck(); return create(this, v); });
		outer("Der Vorgang ist abgeschlossen", "Das virtuelle Verzeichnis wurde erfolgreich erstellt.\n\nKlicken Sie auf \"Fertig stellen\".");
	}
};
void ftpVdirWizard(FXWindow* owner, std::function<bool(FXWindow*, const ftp::Vdir&)> create) { VdirWizardFtp(owner, create).execute(PLACEMENT_OWNER); }

bool ftpVdirProperties(FXWindow* owner, ftp::Vdir& v) {
	Dlg dlg(owner, "Eigenschaften von " + fx(v.alias.substr(1)));
	FXTextField* path;
	FXCheckButton *read, *write;
	dlg.okCancel([&] {
		ftp::Vdir n = v;
		n.path = iis::normalPath(trimmed(path->getText()));
		n.read = read->getCheck();
		n.write = write->getCheck();
		if (!dlg.fail(ftp::checkVdir(n))) return false;
		v = n;
		return true;
	});
	FXVerticalFrame* g = group(&dlg, "Virtuelles Verzeichnis");
	text(g, "Lokaler &Pfad:");
	FXHorizontalFrame* r = row(g);
	path = field(r, v.path);
	dlg.button(r, "&Durchsuchen...", [&] { browseDir(&dlg, path); });
	read = new FXCheckButton(g, "&Lesen");
	write = new FXCheckButton(g, "&Schreiben");
	read->setCheck(v.read);
	write->setCheck(v.write);
	new FXFrame(g, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,400,1);
	return dlg.execute(PLACEMENT_OWNER);
}

// ---------------------------------------------------------------------
// FTP-Benutzersitzungen
// ---------------------------------------------------------------------
static void sessionsDialog(FXWindow* owner, const Site& s) {
	Dlg dlg(owner, "FTP-Benutzersitzungen");
	std::vector<ftp::Session> v;
	mmc::List* l;
	FXLabel* count;
	FXHorizontalFrame* b = dlg.buttons();
	dlg.button(b, "Schließen", [&] { dlg.finish(true); }, BUTTON_DEFAULT | BUTTON_INITIAL);
	l = listBox(&dlg, 170, { { "Verbundene Benutzer", 180 }, { "Von", 130 }, { "Zeit", 80 }, { "Protokoll", 70 } });
	new FXFrame(&dlg, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,480,1);
	count = text(&dlg, " ");
	auto fill = [&] {
		std::string out;
		sysrun::run({ "ftpwho", "-o", "json" }, out, true);
		v = ftp::sessions(out, s);
		l->clearItems();
		for (auto& x : v) {
			const long t = std::max(0L, (long)(time(NULL) - x.since));
			char d[32];
			snprintf(d, sizeof d, "%ld:%02ld:%02ld", t / 3600, t / 60 % 60, t % 60);
			l->appendItem((x.user.empty() ? FXString("(Anmeldung läuft)") : fx(x.user)) + "\t" + fx(x.from) + "\t" + d + "\t" + (x.sftp ? "SFTP" : "FTP"));
		}
		if (!v.empty()) l->selectRow(0);
		count->setText(fx(std::to_string(v.size())) + " Benutzer verbunden");
	};
	FXHorizontalFrame* r = new FXHorizontalFrame(&dlg, PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 6,0);
	auto cut = [&](const std::vector<ftp::Session>& w) {
		// Die Nummer könnte inzwischen einem anderen Prozess gehören
		for (auto& x : w) sysrun::run({ "sh", "-c", "[ \"$(cat /proc/$1/comm)\" = proftpd ] && kill \"$1\"", "sh", std::to_string(x.pid) }, true);
		usleep(1200000);
		fill();
	};
	dlg.button(r, "&Aktualisieren", fill);
	dlg.button(r, "&Trennen", [&] { const int i = l->currentRow(); if (i >= 0) cut({ v[i] }); });
	dlg.button(r, "A&lle trennen", [&] { if (!v.empty() && ice2kui::question(&dlg, MBOX_YES_NO, dialogTitle().text(), "Möchten Sie alle Benutzer trennen?\n\nLaufende Übertragungen brechen ab.") == MBOX_CLICKED_YES) cut(v); });
	fill();
	dlg.execute(PLACEMENT_OWNER);
}

// ---------------------------------------------------------------------
// Benutzerordner (Zusatz)
// ---------------------------------------------------------------------
void ftpUserFolder(FXWindow* owner, const Site& site) {
	FXString n;
	if (!mmc::askText(owner, "Benutzerordner anlegen", "Benutzername (für anonyme Benutzer: Public):", n)) return;
	const std::string name = n.text();
	std::string out;
	if (name.find('/') != std::string::npos || name[0] == '-' || name[0] == '.') { ice2kui::error(owner, MBOX_OK, dialogTitle().text(), "Der Benutzername ist ungültig."); return; }
	// Domänenkonten heißen bei winbind "DOMÄNE\Name". Der Ordner liegt wie im
	// Original unter DOMÄNE/Name; ProFTPD findet ihn über einen Verweis.
	const int rc = sysrun::run({ "bash", "-c", R"SH(
R=$1; N=$2
if [ "$N" = Public ]; then install -d -m 755 "$R/LocalUser/Public" && echo "$R/LocalUser/Public"; exit; fi
E=$(getent passwd "$N") || { echo "Das Konto \"$N\" ist nicht vorhanden."; exit 1; }
IFS=: read -r C _ U G _ <<<"$E"
D=${C%%\\*}; S=${C##*\\}
install -d -m 755 "$R/LocalUser" || exit 1
if [ "$D" = "$C" ]; then P=$R/LocalUser/$S; else
	P=$R/$D/$S
	install -d -m 755 "$R/$D" && ln -sfn "../$D/$S" "$R/LocalUser/$C" || exit 1
fi
[ -e "$P" ] || install -d -m 700 -o "$U" -g "$G" "$P" || exit 1
echo "$P")SH", "bash", site.root, name }, out, true);
	out = trimmed(fx(out));
	if (rc != 0) ice2kui::error(owner, MBOX_OK, dialogTitle().text(), "Der Ordner konnte nicht angelegt werden.\n\n%s", svcprompt::tail(out).c_str());
	else ice2kui::information(owner, MBOX_OK, dialogTitle().text(), "Der Ordner ist eingerichtet:\n\n%s", out.c_str());
}

// ---------------------------------------------------------------------
// Eigenschaften einer FTP-Site
// ---------------------------------------------------------------------
class PropertiesFtp : public Dlg {
	FtpChange t;
	FtpSave save;
	bool haveCert;
	FXTabBook* tabs;
	FXTextField *name, *port, *max, *timeout, *full, *banner = NULL, *root, *sftp, *pasvA, *pasvB, *external;
	FXText *welcome, *goodbye;
	FXComboBox* ip;
	FXRadioButton *unlimited, *limited, *tlsOff, *tlsAllow, *tlsRequire;
	FXCheckButton *log, *anon, *onlyAnon, *read, *write, *logAccess, *sftpOn, *noShell, *pasv;
	FXLabel *certInfo, *ipInfo;

	FXVerticalFrame* tab(const char* n) {
		new FXTabItem(tabs, n, NULL, TAB_TOP_NORMAL, 0,0,0,0, 6,6,2,3);
		return new FXVerticalFrame(tabs, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10, 0,8);
	}
	FXText* area(FXComposite* p, const std::string& v, FXint h) {
		FXPacker* f = new FXPacker(p, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,h, 0,0,0,0);
		FXText* x = new FXText(f, NULL, 0, LAYOUT_FILL_X | LAYOUT_FILL_Y);
		x->setText(fx(v));
		return x;
	}
	void showIps() {
		const Site& s = t.site;
		ipInfo->setText(s.ips.empty() ? s.grantByDefault ? "Zurzeit hat jeder Computer Zugriff." : "Zurzeit hat kein Computer Zugriff."
			: (s.grantByDefault ? "Zugriff für alle, ausgenommen: " : "Zugriff nur für: ") + fx(joined(s.ips, ", ")));
	}
	bool commit() {
		FtpChange n = t;
		Site& s = n.site;
		s.name = trimmed(name->getText());
		s.ip = address(ip);
		s.port = FXIntVal(port->getText());
		s.maxClients = limited->getCheck() ? FXIntVal(max->getText()) : 0;
		if (limited->getCheck() && s.maxClients < 1) return fail("Die Anzahl der Verbindungen muss zwischen 1 und 100000 liegen.");
		s.timeout = FXIntVal(timeout->getText());
		s.log = log->getCheck();
		s.anonymous = anon->getCheck();
		s.onlyAnonymous = anon->getCheck() && onlyAnon->getCheck();
		if (banner) s.banner = trimmed(banner->getText());
		s.welcome = trimmed(welcome->getText());
		s.goodbye = trimmed(goodbye->getText());
		s.full = trimmed(full->getText());
		s.root = iis::normalPath(trimmed(root->getText()));
		s.read = read->getCheck();
		s.write = write->getCheck();
		s.logAccess = logAccess->getCheck();
		s.tls = tlsRequire->getCheck() ? Site::REQUIRE : tlsAllow->getCheck() ? Site::ALLOW : Site::OFF;
		s.sftpPort = sftpOn->getCheck() ? FXIntVal(sftp->getText()) : 0;
		if (sftpOn->getCheck() && s.sftpPort < 1) return fail("Geben Sie den SFTP-Anschluss an.");
		s.noShell = noShell->getCheck();
		s.passiveFrom = pasv->getCheck() ? FXIntVal(pasvA->getText()) : 0;
		s.passiveTo = pasv->getCheck() ? FXIntVal(pasvB->getText()) : 0;
		if (pasv->getCheck() && !s.passiveFrom) return fail("Geben Sie den Bereich für passive Verbindungen an.");
		s.external = trimmed(external->getText());
		if (!fail(ftp::check(s))) return false;
		if (s.tls != Site::OFF && !haveCert && n.cert.empty()) return fail("FTPS braucht ein Zertifikat. Wählen Sie unter \"Sicherheit (Zusatz)\" eins aus.");
		if (s.anonymous && s.write && !(t.site.anonymous && t.site.write) &&
		    ice2kui::warning(this, MBOX_YES_NO, dialogTitle().text(), "Mit anonymen Verbindungen und \"Schreiben\" kann jeder Dateien ablegen, der die Site\nerreicht, soweit es die Dateirechte erlauben.\n\nMöchten Sie den Vorgang fortsetzen?") != MBOX_CLICKED_YES) return false;
		if (!save(this, n)) return false;
		if (!n.cert.empty()) haveCert = true;
		n.cert.clear();
		n.key.clear();
		t = n;
		return true;
	}
public:
	PropertiesFtp(FXWindow* owner, const Site& site, bool cert, FtpSave s) : Dlg(owner, "Eigenschaften von " + fx(site.name), 8), save(s), haveCert(cert) {
		t.site = site;
		FXHorizontalFrame* b = buttons();
		enter = [this] { if (commit()) finish(true); };
		button(b, "OK", enter, BUTTON_DEFAULT | BUTTON_INITIAL);
		button(b, "Abbrechen", [this] { finish(false); });
		button(b, "Ü&bernehmen", [this] { commit(); });
		tabs = new FXTabBook(this, NULL, 0, TABBOOK_TOPTABS | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);

		FXVerticalFrame* p = tab("FTP-Site"), *g = group(p, "Identifikation");
		FXHorizontalFrame* r = row(g);
		label(r, "&Beschreibung:", 100);
		name = field(r, site.name);
		r = row(g);
		label(r, "&IP-Adresse:", 100);
		ip = addressBox(r, site.ip);
		r = row(g);
		label(r, "&TCP-Anschluss:", 100);
		port = field(r, std::to_string(site.port), 6);
		g = group(p, "Verbindung");
		unlimited = new FXRadioButton(g, "&Unbegrenzt");
		r = row(g);
		limited = new FXRadioButton(r, "Beschränkt a&uf:", NULL, 0, RADIOBUTTON_NORMAL | LAYOUT_CENTER_Y);
		max = field(r, std::to_string(site.maxClients ? site.maxClients : 100), 7);
		label(r, "Verbindungen");
		auto lim = [this] { setOn(max, limited->getCheck()); };
		radios({ unlimited, limited }, lim);
		unlimited->setCheck(!site.maxClients);
		limited->setCheck(site.maxClients > 0);
		lim();
		r = row(g);
		label(r, "&Verbindungstimeout:", 130);
		timeout = field(r, std::to_string(site.timeout), 7);
		label(r, "Sekunden");
		log = new FXCheckButton(p, "&Protokollierung aktivieren");
		log->setCheck(site.log);
		text(p, "/var/log/proftpd/ice2k-" + fx(std::to_string(site.id)) + ".log (Zeit, Adresse, Benutzer, Befehl, Ziel, Ergebnis)")->setPadLeft(18);
		r = row(p, LAYOUT_RIGHT | LAYOUT_SIDE_BOTTOM);
		button(r, "&Aktuelle Sitzungen...", [this] { sessionsDialog(this, t.site); });

		p = tab("Sicherheitskonten");
		anon = new FXCheckButton(p, "Anonyme &Verbindungen zulassen");
		anon->setCheck(site.anonymous);
		text(p, "Anonyme Benutzer melden sich mit \"anonymous\" oder \"ftp\" an und greifen als\nLinux-Benutzer \"ftp\" auf Dateien zu.")->setPadLeft(18);
		onlyAnon = new FXCheckButton(p, "&Nur anonyme Verbindungen zulassen");
		onlyAnon->setCheck(site.onlyAnonymous);
		text(p, "Andere Benutzer melden sich mit ihrem Konto dieses Computers oder der Domäne an.\nFTP überträgt Kennwörter unverschlüsselt, wenn unter \"Sicherheit (Zusatz)\" kein\nFTPS verlangt wird.");
		auto an = [this] { setOn(onlyAnon, anon->getCheck()); };
		anon->setTarget(on(an));
		an();

		p = tab("Meldungen");
		if (srv03()) { text(p, "&Banner:"); banner = field(p, site.banner); }
		text(p, "&Willkommen:");
		welcome = area(p, site.welcome, 90);
		text(p, "B&eenden:");
		goodbye = area(p, site.goodbye, 45);
		text(p, "&Maximale Anzahl Verbindungen:");
		full = field(p, site.full);

		p = tab("Basisverzeichnis");
		g = group(p, "FTP-Siteverzeichnis");
		r = row(g);
		label(r, "&Lokaler Pfad:");
		root = field(r, site.root);
		button(r, "&Durchsuchen...", [this] { browseDir(this, root); });
		read = new FXCheckButton(g, "L&esen");
		write = new FXCheckButton(g, "&Schreiben");
		logAccess = new FXCheckButton(g, "&Zugriff protokollieren");
		read->setCheck(site.read);
		write->setCheck(site.write);
		logAccess->setCheck(site.logAccess);
		if (srv03()) text(g, site.isolation == Site::USERS ? "Benutzerisolierung: Benutzer sind isoliert." : "Benutzerisolierung: Benutzer sind nicht isoliert.");
		g = group(p, "Verzeichnisformat");
		FXRadioButton* unixStyle = new FXRadioButton(g, "UNI&X");
		FXRadioButton* dos = new FXRadioButton(g, "MS-DOS (kennt ProFTPD nicht)");
		unixStyle->setCheck(TRUE);
		radios({ unixStyle });
		dos->disable();

		p = tab("Verzeichnissicherheit");
		g = group(p, "TCP/IP-Zugriffsbeschränkungen");
		ipInfo = text(g, " ");
		showIps();
		button(g, "&Bearbeiten...", [this] {
			iis::Dir d;
			d.grantByDefault = t.site.grantByDefault;
			d.ips = t.site.ips;
			if (ipDialog(this, d)) { t.site.grantByDefault = d.grantByDefault; t.site.ips = d.ips; showIps(); }
		});

		p = tab("Sicherheit (Zusatz)");
		g = group(p, "FTPS (FTP über TLS)");
		tlsOff = new FXRadioButton(g, "&Aus (wie im Original)");
		tlsAllow = new FXRadioButton(g, "&Zulassen: Der Client entscheidet");
		tlsRequire = new FXRadioButton(g, "&Verlangen: Verbindungen ohne TLS werden abgelehnt");
		radios({ tlsOff, tlsAllow, tlsRequire });
		tlsOff->setCheck(site.tls == Site::OFF);
		tlsAllow->setCheck(site.tls == Site::ALLOW);
		tlsRequire->setCheck(site.tls == Site::REQUIRE);
		r = row(g);
		button(r, "Ze&rtifikat...", [this] { if (certDialog(this, t.cert, t.key) && !t.cert.empty()) certInfo->setText("Neu: " + fx(t.cert)); });
		certInfo = label(r, cert ? "Ein Zertifikat ist eingerichtet, es gilt für alle FTP-Sites." : "Kein Zertifikat eingerichtet.");
		g = group(p, "SFTP (Dateiübertragung über SSH)");
		r = row(g);
		sftpOn = new FXCheckButton(r, "SFTP auf Ans&chluss:", NULL, 0, CHECKBUTTON_NORMAL | LAYOUT_CENTER_Y);
		sftp = field(r, std::to_string(site.sftpPort ? site.sftpPort : 2222), 7);
		label(r, "(22 gehört meist OpenSSH)");
		sftpOn->setCheck(site.sftpPort > 0);
		auto sf = [this] { setOn(sftp, sftpOn->getCheck()); };
		sftpOn->setTarget(on(sf));
		sf();
		g = group(p, "Firewall und NAT");
		r = row(g);
		pasv = new FXCheckButton(r, "&Passive Verbindungen nur über Anschluss", NULL, 0, CHECKBUTTON_NORMAL | LAYOUT_CENTER_Y);
		pasvA = field(r, std::to_string(site.passiveFrom ? site.passiveFrom : 49152), 6);
		label(r, "bis");
		pasvB = field(r, std::to_string(site.passiveTo ? site.passiveTo : 49252), 6);
		pasv->setCheck(site.passiveFrom > 0);
		auto ps = [this] { setOn(pasvA, pasv->getCheck()); setOn(pasvB, pasv->getCheck()); };
		pasv->setTarget(on(ps));
		ps();
		r = row(g);
		label(r, "&Externe Adresse (leer: keine):");
		external = field(r, site.external);
		noShell = new FXCheckButton(p, "Auch Konten &ohne Anmeldeshell zulassen (reine FTP-Benutzer)");
		noShell->setCheck(site.noShell);
	}
};
void ftpProperties(FXWindow* owner, const Site& site, bool haveCert, FtpSave save) { PropertiesFtp(owner, site, haveCert, save).execute(PLACEMENT_OWNER); }
