// prndialogs.cpp -- Assistent, Eigenschaften und Servereigenschaften
#include "prndialogs.h"
#include "res/foxres.h"
#include "../common/edition/edition.h"
#include "../common/mmc/ask.h"
#include "../common/mmc/mmc.h"
#include "../common/svcprobe/svcprompt.h"
#include "../common/sysrun/sysrun.h"
#include "../common/ui/dlg.h"
#include "../common/ui/wizard2k.h"
#include "../common/remote/remote.h"

#include <algorithm>
#include <cstdlib>
#include <dirent.h>
#include <fstream>
#include <set>
#include <sstream>
#include <unistd.h>

using namespace ice2kui;
using prn::Printer;

const char* const FORMS[][2] = {
	{ "A3", "297 x 420 mm" }, { "A4", "210 x 297 mm" }, { "A5", "148 x 210 mm" }, { "A6", "105 x 148 mm" }, { "B4 (JIS)", "257 x 364 mm" }, { "B5 (JIS)", "182 x 257 mm" },
	{ "Letter", "216 x 279 mm" }, { "Legal", "216 x 356 mm" }, { "Executive", "184 x 267 mm" }, { "Tabloid", "279 x 432 mm" }, { "Umschlag DL", "110 x 220 mm" }, { "Umschlag C4", "229 x 324 mm" },
	{ "Umschlag C5", "162 x 229 mm" }, { "Umschlag C6", "114 x 162 mm" }, { "Umschlag #10", "105 x 241 mm" },
};
const int FORM_COUNT = sizeof(FORMS) / sizeof(FORMS[0]);

bool allowed(FXWindow* w) {
	if (!g_haveRoot) ice2kui::error(w, MBOX_OK, TITLE.text(), "Ohne Root-Rechte kann nichts geändert werden.");
	return g_haveRoot;
}

bool change(FXWindow* w, const std::vector<std::string>& args, const char* what) {
	std::string out;
	w->getApp()->beginWaitCursor();
	const int rc = sysrun::run(args, out, true);
	w->getApp()->endWaitCursor();
	if (rc != 0) ice2kui::error(w, MBOX_OK, TITLE.text(), "%s\n\n%s", what, svcprompt::tail(out).c_str());
	return rc == 0;
}

std::string sambaConf() { std::string t; sysrun::readFile("/etc/samba/smb.conf", t); return t; }

// smb.conf ersetzen; testparm entscheidet, ob sie gilt
static bool writeSamba(FXWindow* w, const std::string& neu) {
	std::string out, err;
	w->getApp()->beginWaitCursor();
	const int rc = remote::run({ "i2ksudo", "bash", "-c",
		"T=$(mktemp) && cat >\"$T\" || exit 1\n"
		"if ! E=$(testparm -s \"$T\" 2>&1 >/dev/null); then rm -f \"$T\"; echo \"$E\" >&2; exit 1; fi\n"
		"install -d -m 1777 /var/spool/samba && cat \"$T\" >/etc/samba/smb.conf; R=$?; rm -f \"$T\"\n"
		"smbcontrol all reload-config >/dev/null 2>&1; exit $R" }, out, &err, false, &neu);
	w->getApp()->endWaitCursor();
	if (rc != 0) ice2kui::error(w, MBOX_OK, TITLE.text(), "Die Freigabe konnte nicht eingerichtet werden.\n\n%s", svcprompt::tail(err).c_str());
	return rc == 0;
}

static bool applyShare(FXWindow* w, const std::string& printer, const std::string& share, const std::string& comment) {
	const std::string conf = sambaConf();
	const auto now = prn::shares(conf);
	const auto i = now.find(printer);
	if ((i == now.end() ? "" : i->second) == share) return true;
	if (conf.empty()) { ice2kui::error(w, MBOX_OK, TITLE.text(), "Die Datei /etc/samba/smb.conf fehlt.\n\nFür Freigaben im Windows-Netzwerk wird Samba benötigt."); return false; }
	if (!share.empty() && prn::sharesAll(conf) &&
	    ice2kui::question(w, MBOX_YES_NO, TITLE.text(), "Samba gibt zurzeit über den Abschnitt [printers] alle Drucker pauschal frei.\n\nKünftig werden Drucker einzeln freigegeben; die pauschale Freigabe wird abgeschaltet.\nDrucker, die nur darüber erreichbar waren, müssen einzeln freigegeben werden.\n\nMöchten Sie den Vorgang fortsetzen?") != MBOX_CLICKED_YES) return false;
	return writeSamba(w, prn::setShare(conf, printer, share, comment));
}

static std::string checkShareName(const std::string& share, const std::string& printer) {
	const std::string bad = prn::checkShare(share);
	if (!bad.empty()) return bad;
	const std::string conf = sambaConf();
	const auto now = prn::shares(conf);
	const auto i = now.find(printer);
	if (!(i != now.end() && strcasecmp(i->second.c_str(), share.c_str()) == 0) && prn::hasSection(conf, share)) return "Eine Freigabe mit dem Namen \"" + share + "\" ist bereits vorhanden.";
	return "";
}

void testPage(FXWindow* w, const std::string& printer) {
	std::string out;
	const int rc = sysrun::run({ "sh", "-c", "for f in default-testpage.pdf testprint; do [ -f /usr/share/cups/data/$f ] && exec lp -d \"$1\" -t Testseite /usr/share/cups/data/$f; done; echo 'Es ist keine Testseite installiert (Paket cups-filters).'; exit 1", "sh", printer }, out, false);
	if (rc == 0) ice2kui::information(w, MBOX_OK, TITLE.text(), "Eine Testseite wurde an den Drucker \"%s\" gesendet.\n\nWird sie nicht gedruckt, zeigt die Warteschlange den Grund.", printer.c_str());
	else if (out.find("Not allowed to print") != std::string::npos) ice2kui::error(w, MBOX_OK, TITLE.text(), "Die Testseite konnte nicht gedruckt werden.\n\nIhr Konto darf auf diesem Drucker nicht drucken. Wer das darf, steht in den\nEigenschaften des Druckers im Register \"Sicherheitseinstellungen\".");
	else ice2kui::error(w, MBOX_OK, TITLE.text(), "Die Testseite konnte nicht gedruckt werden.\n\n%s", svcprompt::tail(out).c_str());
}

// ---------------------------------------------------------------------
// Treiberauswahl (Hersteller | Drucker)
// ---------------------------------------------------------------------
static const std::vector<prn::Driver>& drivers(FXWindow* w) {
	static std::vector<prn::Driver> v;
	if (v.empty()) {
		std::string out;
		w->getApp()->beginWaitCursor();
		sysrun::run({ "lpinfo", "-m" }, out, true);
		w->getApp()->endWaitCursor();
		v = prn::parseDrivers(out);
	}
	return v;
}

class DriverPick {
	Dlg* dlg;
	mmc::List *makers, *models;
	std::vector<std::string> names;
	std::vector<const prn::Driver*> shown;
	void fill() {
		const int i = makers->currentRow();
		models->clearItems();
		shown.clear();
		if (i < 0) return;
		for (auto& d : drivers(dlg)) if (d.maker == names[i]) { shown.push_back(&d); models->appendItem(fx(d.model)); }
	}
public:
	DriverPick(Dlg* d, FXComposite* p, FXint height) : dlg(d) {
		FXHorizontalFrame* r = row(p);
		makers = listBox(r, height, { { "Hersteller", 130 } }, LAYOUT_FIX_WIDTH);
		makers->getParent()->setWidth(155);
		models = listBox(r, height, { { "Drucker", 400 } });
		makers->setTarget(d->on([this] { fill(); }, SEL_CHANGED));
	}
	void load() {
		if (!names.empty()) return;
		for (auto& d : drivers(dlg)) if (names.empty() || names.back() != d.maker) names.push_back(d.maker);
		for (auto& n : names) makers->appendItem(fx(n));
	}
	void select(const std::string& id) {
		load();
		for (auto& d : drivers(dlg)) if (d.id == id) {
			const int i = (int)(std::find(names.begin(), names.end(), d.maker) - names.begin());
			makers->selectRow(i);
			fill();
			for (size_t k = 0; k < shown.size(); k++) if (shown[k] == &d) models->selectRow((int)k);
			return;
		}
	}
	const prn::Driver* get() const { const int i = models->currentRow(); return i < 0 || i >= (int)shown.size() ? NULL : shown[i]; }
};

// ---------------------------------------------------------------------
// TCP/IP-Anschluss
// ---------------------------------------------------------------------
class NetPort {
	FXComboBox* proto;
	FXTextField *host, *port, *queue;
public:
	NetPort(Dlg* d, FXComposite* p, const std::string& uri = "") {
		FXMatrix* m = new FXMatrix(p, 2, MATRIX_BY_COLUMNS, 0,0,0,0, 0,0,0,0, 6,6);
		label(m, "Druckername oder -&IP-Adresse:");
		host = new FXTextField(m, 32, NULL, 0, FIELD);
		label(m, "&Protokoll:");
		proto = new FXComboBox(m, 30, NULL, 0, FIELD | COMBOBOX_STATIC);
		for (const char* t : { "RAW (Anschluss 9100)", "LPR", "IPP", "IPP, verschlüsselt" }) proto->appendItem(t);
		proto->setNumVisible(4);
		label(m, "Port&nummer (leer: Vorgabe):");
		port = new FXTextField(m, 8, NULL, 0, FIELD);
		label(m, "Warte&schlange bzw. Pfad:");
		queue = new FXTextField(m, 32, NULL, 0, FIELD);
		auto upd = [this] { setOn(queue, proto->getCurrentItem() > 0); };
		proto->setTarget(d->on(upd));
		static const char* const S[] = { "socket://", "lpd://", "ipp://", "ipps://" };
		for (int i = 0; i < 4; i++) if (uri.rfind(S[i], 0) == 0) {
			proto->setCurrentItem(i);
			std::string r = uri.substr(strlen(S[i]));
			const size_t s = r.find('/');
			if (s != std::string::npos) { queue->setText(fx(prn::decode(r.substr(s + 1)))); r = r.substr(0, s); }
			const size_t c = r.rfind(':');
			if (c != std::string::npos && r.back() != ']') { port->setText(fx(r.substr(c + 1))); r = r.substr(0, c); }
			if (!r.empty() && r[0] == '[') r = r.substr(1, r.size() - 2);
			host->setText(fx(r));
		}
		upd();
	}
	FXWindow* first() const { return host; }
	std::string get(std::string& error) const { return prn::netUri((prn::Protocol)proto->getCurrentItem(), trimmed(host->getText()), trimmed(port->getText()), trimmed(queue->getText()), error); }
	void enable(bool on) { setOn(host, on); setOn(proto, on); setOn(port, on); setOn(queue, on && proto->getCurrentItem() > 0); }
};

static std::vector<prn::Device> findDevices(FXWindow* w) {
	std::string out;
	w->getApp()->beginWaitCursor();
	sysrun::run({ "lpinfo", "-l", "--timeout", "6", "-v" }, out, true);
	w->getApp()->endWaitCursor();
	return prn::parseDevices(out);
}
static FXString deviceRow(const prn::Device& d) { return fx(prn::portName(d.uri)) + "\t" + fx(prn::portType(d.uri)) + "\t" + fx(d.info.empty() ? d.model : d.info); }

// ---------------------------------------------------------------------
// Druckerinstallations-Assistent
// ---------------------------------------------------------------------
class PrinterWizard : public Wizard {
	std::vector<prn::Device> devices;
	bool searched = false;
	mmc::List* ports;
	FXRadioButton *found, *net, *share, *noShare, *testYes, *testNo, *defYes, *defNo;
	std::unique_ptr<NetPort> netPort;
	std::unique_ptr<DriverPick> pick;
	std::string suggestedFor = "?";
	FXTextField *name, *shareName, *location, *comment;
	FXLabel* summary;
public:
	std::string uri, id, created;
	PrinterWizard(FXWindow* w, const std::vector<Printer>& all) : Wizard(w, "Druckerinstallations-Assistent", resico_prn_wizard, resico_prn_head) {
		outer("Willkommen", "Mit diesem Assistenten können Sie einen Drucker an diesem\nServer einrichten und im Netzwerk freigeben.\n\nKlicken Sie auf \"Weiter\", um den Vorgang fortzusetzen.");

		FXVerticalFrame* f = inner("Druckeranschluss auswählen", "Computer kommunizieren mit Druckern über Anschlüsse.");
		found = new FXRadioButton(f, "&Folgenden Anschluss verwenden:");
		ports = listBox(f, 72, { { "Anschluss", 90 }, { "Typ", 150 }, { "Beschreibung", 160 } });
		net = new FXRadioButton(f, "&Einen neuen Standard-TCP/IP-Anschluss erstellen:");
		netPort.reset(new NetPort(this, f));
		radios({ found, net }, [this] { netPort->enable(net->getCheck()); });
		found->setCheck(TRUE);
		netPort->enable(false);
		entering([this] {
			if (searched) return;
			searched = true;
			devices = findDevices(this);
			for (auto& d : devices) ports->appendItem(deviceRow(d));
			if (devices.empty()) { found->setCheck(FALSE); net->setCheck(TRUE); netPort->enable(true); } else ports->selectRow(0);
		});
		leave([this] {
			if (net->getCheck()) {
				std::string e;
				uri = netPort->get(e);
				id.clear();
				return fail(e);
			}
			const int i = ports->currentRow();
			if (i < 0) return fail("Wählen Sie einen Anschluss aus.");
			uri = devices[i].uri;
			id = devices[i].id;
			return true;
		});

		f = inner("Druckertreiber installieren", "Hersteller und Modell bestimmen, welcher Treiber verwendet wird.");
		pick.reset(new DriverPick(this, f, 190));
		text(f, "Netzwerkdrucker seit etwa 2012 brauchen meist keinen eigenen Treiber: Wählen Sie\n\"Generic\" und \"IPP Everywhere\" (nur mit einem IPP-Anschluss).");
		entering([this] {
			pick->load();
			if (suggestedFor == uri) return;
			suggestedFor = uri;
			if (!id.empty()) {
				std::string out;
				sysrun::run({ "lpinfo", "--device-id", id, "-m" }, out, true);
				if (!out.empty() && out.rfind("lpinfo", 0) != 0) pick->select(out.substr(0, out.find(' ')));
			} else if (uri.rfind("ipp", 0) == 0) pick->select("everywhere");
		});
		leave([this] {
			const prn::Driver* d = pick->get();
			if (!d) return fail("Wählen Sie den Hersteller und das Modell aus.");
			if (d->id == "everywhere" && uri.rfind("ipp", 0) != 0 && uri.rfind("dnssd", 0) != 0) return fail("\"IPP Everywhere\" setzt einen IPP-Anschluss voraus.");
			if (name->getText().empty()) name->setText(fx(prn::suggestName(d->id == "raw" || d->id == "everywhere" ? "Drucker" : d->maker + " " + d->model)));
			return true;
		});

		f = inner("Drucker benennen", "Dieser Drucker muss einen Namen zugewiesen bekommen.");
		text(f, "&Druckername (ohne Leerzeichen):");
		name = field(f, "");
		text(f, "Soll dieser Drucker als Standarddrucker verwendet werden?");
		defYes = new FXRadioButton(f, "&Ja");
		defNo = new FXRadioButton(f, "&Nein");
		radios({ defYes, defNo });
		(all.empty() ? defYes : defNo)->setCheck(TRUE);
		leave([this, &all] {
			const std::string n = trimmed(name->getText()), bad = prn::checkName(n);
			if (!bad.empty()) return fail(bad);
			for (auto& p : all) if (strcasecmp(p.name.c_str(), n.c_str()) == 0) return fail("Ein Drucker mit diesem Namen ist bereits vorhanden.");
			if (shareName->getText().empty()) shareName->setText(fx(n));
			return true;
		}, name);

		f = inner("Druckerfreigabe", "Geben Sie diesen Drucker für andere Netzwerkbenutzer frei.");
		noShare = new FXRadioButton(f, "Drucker &nicht freigeben");
		share = new FXRadioButton(f, "&Freigeben als:");
		shareName = field(f, "");
		radios({ noShare, share }, [this] { setOn(shareName, share->getCheck()); });
		noShare->setCheck(TRUE);
		setOn(shareName, false);
		text(f, "Die Freigabe übernimmt Samba. Windows-Clients verbinden sich mit\n\\\\Server\\Freigabename und verwenden ihren eigenen Druckertreiber.");
		leave([this] { return noShare->getCheck() ? true : fail(checkShareName(trimmed(shareName->getText()), "")); });

		f = inner("Standort und Kommentar", "Sie können den Standort und die Funktion dieses Druckers angeben.");
		text(f, "&Standort:");
		location = field(f, "");
		text(f, "&Kommentar:");
		comment = field(f, "");
		leave(nullptr, location);

		f = inner("Testseite drucken", "Mit einer Testseite prüfen Sie, ob der Drucker richtig installiert ist.");
		text(f, "Möchten Sie eine Testseite drucken?");
		testYes = new FXRadioButton(f, "&Ja");
		testNo = new FXRadioButton(f, "&Nein");
		radios({ testYes, testNo });
		testNo->setCheck(TRUE);
		text(f, "Der Drucker wird mit \"Weiter\" angelegt.");
		leave([this] { return createPrinter(); });

		f = outer("Fertigstellen des Assistenten", "Der Druckerinstallations-Assistent wurde erfolgreich\nabgeschlossen.");
		summary = text(f, " ");
		summary->setBackColor(FXRGB(255, 255, 255));
	}
	bool createPrinter() {
		const std::string n = trimmed(name->getText()), info = trimmed(comment->getText());
		const prn::Driver* d = pick->get();
		std::vector<std::string> a = { "lpadmin", "-p", n, "-v", uri, "-D", info, "-L", trimmed(location->getText()), "-o", "printer-is-shared=false", "-E" };
		if (d->id != "raw") { a.push_back("-m"); a.push_back(d->id); }
		if (!change(this, a, "Der Drucker konnte nicht angelegt werden.")) { sysrun::run({ "lpadmin", "-x", n }, true); return false; }
		created = n;
		// Viele Treiber geben US Letter vor
		for (auto& o : prn::options(n)) if (o.key == "PageSize" && o.value == "Letter") for (auto& c : o.choices) if (c.key == "A4") sysrun::run({ "lpadmin", "-p", n, "-o", "PageSize=A4" }, true);
		if (defYes->getCheck()) change(this, { "lpadmin", "-d", n }, "Der Drucker ist angelegt, konnte aber nicht als Standard festgelegt werden.");
		const std::string s = share->getCheck() ? trimmed(shareName->getText()) : "";
		const bool shared = !s.empty() && applyShare(this, n, s, info);
		if (testYes->getCheck()) testPage(this, n);
		summary->setText("Name:\t" + fx(n) + "\nFreigabename:\t" + (shared ? fx(s) : FXString("<Nicht freigegeben>")) + "\nAnschluss:\t" + fx(prn::portName(uri)) + "\nModell:\t" + fx(d->maker + " " + d->model) + "\nStandard:\t" + (defYes->getCheck() ? "Ja" : "Nein"));
		FXString t = summary->getText();
		t.substitute('\t', ' ');
		summary->setText(t);
		return true;
	}
};

bool addPrinter(FXWindow* w, const std::vector<Printer>& all, std::string& name) {
	if (!allowed(w)) return false;
	PrinterWizard z(w, all);
	z.execute(PLACEMENT_OWNER);
	name = z.created;
	return !name.empty();
}

// ---------------------------------------------------------------------
// Löschen und Umbenennen
// ---------------------------------------------------------------------
bool deletePrinter(FXWindow* w, const Printer& p) {
	if (!allowed(w)) return false;
	const std::string jobs = p.jobs ? "\n\nIn der Warteschlange stehen noch " + std::to_string(p.jobs) + " Aufträge; sie gehen verloren." : "";
	if (ice2kui::question(w, MBOX_YES_NO, TITLE.text(), "Sind Sie sicher, dass Sie den Drucker \"%s\" löschen möchten?%s", p.name.c_str(), jobs.c_str()) != MBOX_CLICKED_YES) return false;
	if (!p.share.empty() && !applyShare(w, p.name, "", "")) return false;
	return change(w, { "lpadmin", "-x", p.name }, "Der Drucker konnte nicht gelöscht werden.");
}

static std::string joined(const prn::Strings& v) { std::string r; for (auto& x : v) r += (r.empty() ? "" : ",") + x; return r; }   // lpadmin kennt keine Anführungszeichen

// CUPS kann nicht umbenennen: Drucker mit allen Einstellungen neu anlegen
bool renamePrinter(FXWindow* w, const Printer& p, const std::vector<Printer>& all, const std::string& name) {
	if (!allowed(w)) return false;
	std::string bad = prn::checkName(name);
	for (auto& x : all) if (strcasecmp(x.name.c_str(), name.c_str()) == 0) bad = "Ein Drucker mit diesem Namen ist bereits vorhanden.";
	if (p.jobs) bad = "Solange Aufträge in der Warteschlange stehen, kann der Drucker nicht umbenannt werden.";
	if (!bad.empty()) { ice2kui::error(w, MBOX_OK, TITLE.text(), "%s", bad.c_str()); return false; }
	prn::Extra x;
	if (!prn::extra(p.name, x)) { ice2kui::error(w, MBOX_OK, TITLE.text(), "Die Einstellungen des Druckers konnten nicht gelesen werden."); return false; }
	const std::string users = !x.allow.empty() ? "allow:" + joined(x.allow) : !x.deny.empty() ? "deny:" + joined(x.deny) : "allow:all";
	if (!change(w, { "bash", "-c",
		"P=(); [ -f \"/etc/cups/ppd/$1.ppd\" ] && P=(-P \"/etc/cups/ppd/$1.ppd\")\n"
		"lpadmin -p \"$2\" -v \"$3\" -D \"$4\" -L \"$5\" -o printer-is-shared=$6 -o \"printer-error-policy=$7\" -o \"job-sheets-default=$8\" -u \"$9\" -E \"${P[@]}\" || { lpadmin -x \"$2\" 2>/dev/null; exit 1; }\n"
		"[ \"${10}\" = 1 ] && lpadmin -d \"$2\"\n[ \"${11}\" = 1 ] && cupsdisable \"$2\"\n[ \"${12}\" = 1 ] && cupsreject \"$2\"\nlpadmin -x \"$1\"", "bash",
		p.name, name, p.uri, p.comment, p.location, p.ipp ? "true" : "false", x.errorPolicy, x.startBanner + "," + x.endBanner, users, p.standard ? "1" : "0", p.state == 5 ? "1" : "0", p.accepting ? "0" : "1" }, "Der Drucker konnte nicht umbenannt werden.")) return false;
	if (p.share.empty()) return true;
	// Freigabe behält ihren Namen
	std::string c = prn::setShare(sambaConf(), p.name, "", "");
	return writeSamba(w, prn::setShare(c, name, p.share, p.comment));
}

// ---------------------------------------------------------------------
// Druckeinstellungen (Optionen des Treibers)
// ---------------------------------------------------------------------
class OptionList {
	std::vector<prn::Option> v;
	std::vector<std::pair<int, FXComboBox*> > boxes;
public:
	OptionList(FXComposite* p, const std::string& printer, bool installable, FXint height) : v(prn::options(printer)) {
		FXVerticalFrame* f = new FXVerticalFrame(p, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,height, 0,0,0,0);
		FXScrollWindow* s = new FXScrollWindow(f, LAYOUT_FILL_X | LAYOUT_FILL_Y);
		FXVerticalFrame* in = new FXVerticalFrame(s, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 8,8,8,8, 0,4);
		int n = 0;
		std::string group;
		FXMatrix* m = NULL;
		for (size_t i = 0; i < v.size(); i++) {
			if (v[i].installable != installable || v[i].choices.size() < 2) continue;
			if (!m || v[i].group != group) { group = v[i].group; if (!installable) text(in, fx(group == "General" ? "Allgemein" : group)); m = new FXMatrix(in, 2, MATRIX_BY_COLUMNS, 0,0,0,0, 12,0,0,6, 6,4); }
			label(m, fx(v[i].text) + ":", 170);
			FXComboBox* b = new FXComboBox(m, 30, NULL, 0, FIELD | COMBOBOX_STATIC);
			for (auto& c : v[i].choices) b->appendItem(fx(c.text));
			for (size_t k = 0; k < v[i].choices.size(); k++) if (v[i].choices[k].key == v[i].value) b->setCurrentItem((FXint)k);
			b->setNumVisible(std::min<FXint>((FXint)v[i].choices.size(), 10));
			boxes.push_back({ (int)i, b });
			n++;
		}
		if (!n) text(in, v.empty() ? "Für diesen Drucker ist kein Treiber installiert, deshalb gibt es keine Einstellungen." : "Der Treiber bietet hier keine Einstellungen an.");
	}
	void changed(std::vector<std::string>& args) const {
		for (auto& b : boxes) {
			const prn::Option& o = v[b.first];
			const int i = b.second->getCurrentItem();
			if (i >= 0 && o.choices[i].key != o.value) { args.push_back("-o"); args.push_back(o.key + "=" + o.choices[i].key); }
		}
	}
};

bool printerDefaults(FXWindow* w, const std::string& printer) {
	if (!allowed(w)) return false;
	Dlg dlg(w, "Druckeinstellungen für " + fx(printer));
	std::unique_ptr<OptionList> o;
	dlg.okCancel([&] {
		std::vector<std::string> a = { "lpadmin", "-p", printer };
		o->changed(a);
		return a.size() == 3 || change(&dlg, a, "Die Einstellungen konnten nicht gespeichert werden.");
	});
	text(&dlg, "Diese Vorgaben gelten für alle Aufträge, die nichts anderes verlangen.");
	o.reset(new OptionList(&dlg, printer, false, 300));
	new FXFrame(&dlg, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,460,1);
	return dlg.execute(PLACEMENT_OWNER);
}

// ---------------------------------------------------------------------
// Eigenschaften
// ---------------------------------------------------------------------
bool printerProperties(FXWindow* w, Printer p, const std::vector<Printer>& all, int first) {
	if (!allowed(w)) return false;
	prn::Extra was;
	if (!prn::extra(p.name, was)) { ice2kui::error(w, MBOX_OK, TITLE.text(), "Die Einstellungen des Druckers konnten nicht gelesen werden."); return false; }
	Dlg dlg(w, "Eigenschaften von " + fx(p.name), 8);
	FXTextField *location, *comment, *share;
	FXRadioButton *noShare, *yesShare, *everyone, *some;
	FXCheckButton* ipp;
	FXComboBox *policy, *start, *end;
	mmc::List *ports, *users;
	std::vector<std::string> uris;
	std::string driver;
	prn::Strings names = was.allow;
	std::unique_ptr<OptionList> devices;
	static const char* const POL[][2] = { { "retry-job", "Auftrag später erneut versuchen" }, { "retry-current-job", "Auftrag sofort erneut versuchen" }, { "abort-job", "Auftrag verwerfen, mit dem nächsten fortfahren" }, { "stop-printer", "Drucker anhalten" } };
	std::vector<std::string> banners = { "none" };
	std::vector<remote::Entry> files;
	remote::list("/usr/share/cups/banners", files);
	for (auto& e : files) if (e.name[0] != '.') banners.push_back(e.name);
	std::sort(banners.begin() + 1, banners.end());

	dlg.okCancel([&] {
		const std::string s = yesShare->getCheck() ? trimmed(share->getText()) : "", info = trimmed(comment->getText());
		if (yesShare->getCheck() && !dlg.fail(checkShareName(s, p.name))) return false;
		if (some->getCheck() && names.empty()) return dlg.fail("Fügen Sie mindestens einen Benutzer oder eine Gruppe hinzu.");
		std::vector<std::string> a = { "lpadmin", "-p", p.name };
		auto add = [&](const std::string& x, const std::string& y) { a.push_back(x); a.push_back(y); };
		if (info != p.comment) add("-D", info);
		if (trimmed(location->getText()) != p.location) add("-L", trimmed(location->getText()));
		const int i = ports->currentRow();
		if (i >= 0 && uris[i] != p.uri) add("-v", uris[i]);
		if (!driver.empty()) add("-m", driver);
		if ((bool)ipp->getCheck() != p.ipp) add("-o", std::string("printer-is-shared=") + (ipp->getCheck() ? "true" : "false"));
		if (POL[policy->getCurrentItem()][0] != was.errorPolicy) add("-o", std::string("printer-error-policy=") + POL[policy->getCurrentItem()][0]);
		const std::string sheets = banners[start->getCurrentItem()] + "," + banners[end->getCurrentItem()];
		if (sheets != was.startBanner + "," + was.endBanner) add("-o", "job-sheets-default=" + sheets);
		if (some->getCheck() ? names != was.allow : !was.allow.empty() || !was.deny.empty()) add("-u", some->getCheck() ? "allow:" + joined(names) : "allow:all");
		if (driver.empty()) devices->changed(a);
		if (ipp->getCheck() && !p.ipp) {
			std::string out;
			sysrun::run({ "cupsctl" }, out, true);
			if (out.find("_share_printers=0") != std::string::npos) {
				if (ice2kui::question(&dlg, MBOX_YES_NO, TITLE.text(), "Der Druckdienst nimmt zurzeit nur Aufträge von diesem Computer an.\n\nSoll er sich für das lokale Netzwerk öffnen (TCP-Anschluss 631)?") != MBOX_CLICKED_YES) return false;
				if (!change(&dlg, { "cupsctl", "--share-printers" }, "Der Druckdienst konnte nicht geöffnet werden.")) return false;
			}
		}
		if (a.size() > 3 && !change(&dlg, a, "Die Eigenschaften konnten nicht gespeichert werden.")) return false;
		return applyShare(&dlg, p.name, s, info);
	});
	FXTabBook* tabs = new FXTabBook(&dlg, NULL, 0, TABBOOK_TOPTABS | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	auto tab = [&](const char* n) {
		new FXTabItem(tabs, n, NULL, TAB_TOP_NORMAL, 0,0,0,0, 6,6,2,3);
		return new FXVerticalFrame(tabs, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10, 0,8);
	};
	// Allgemein
	FXVerticalFrame* f = tab("Allgemein");
	FXPNGIcon icon(dlg.getApp(), resico_prn32);
	FXHorizontalFrame* r = row(f);
	new FXLabel(r, FXString::null, &icon, 0, 0,0,0,0, 0,6,0,0);
	label(r, fx(p.name));
	FXMatrix* m = new FXMatrix(f, 2, MATRIX_BY_COLUMNS, 0,0,0,0, 0,0,0,0, 6,6);
	label(m, "&Standort:");
	location = new FXTextField(m, 46, NULL, 0, FIELD);
	location->setText(fx(p.location));
	label(m, "&Kommentar:");
	comment = new FXTextField(m, 46, NULL, 0, FIELD);
	comment->setText(fx(p.comment));
	label(m, "Modell:");
	label(m, fx(p.model.empty() ? "(ohne Treiber)" : p.model));
	label(m, "Status:");
	label(m, fx(prn::statusText(p)) + (p.jobs ? ", " + fx(std::to_string(p.jobs)) + " Aufträge" : FXString()));
	r = new FXHorizontalFrame(f, LAYOUT_SIDE_BOTTOM | LAYOUT_RIGHT, 0,0,0,0, 0,0,0,0, 6,0);
	dlg.button(r, "Druck&einstellungen...", [&] { printerDefaults(&dlg, p.name); });
	dlg.button(r, "&Testseite drucken", [&] { testPage(&dlg, p.name); });

	// Freigabe
	f = tab("Freigabe");
	noShare = new FXRadioButton(f, "Drucker &nicht freigeben");
	yesShare = new FXRadioButton(f, "&Freigegeben als:");
	share = field(f, p.share.empty() ? p.name : p.share);
	noShare->setCheck(p.share.empty());
	yesShare->setCheck(!p.share.empty());
	auto upd = [&] { setOn(share, yesShare->getCheck()); };
	dlg.radios({ noShare, yesShare }, upd);
	upd();
	text(f, "Windows-Clients verbinden sich mit \\\\Server\\Freigabename. Ihren Druckertreiber\nbringen sie selbst mit; der Server verteilt keine Treiber.");
	new FXHorizontalSeparator(f, SEPARATOR_GROOVE | LAYOUT_FILL_X);
	ipp = new FXCheckButton(f, "Zusatz: auch über &IPP freigeben (Linux, macOS, Windows 10 und neuer, AirPrint)");
	ipp->setCheck(p.ipp);
	char host[256] = "server";
	snprintf(host, sizeof(host), "%s", remote::hostname().c_str());
	text(f, FXString("Adresse: http://") + host + ":631/printers/" + fx(p.name));

	// Anschlüsse
	f = tab("Anschlüsse");
	text(f, "Dokumente werden auf dem markierten Anschluss gedruckt.");
	ports = listBox(f, 170, { { "Anschluss", 120 }, { "Beschreibung", 190 }, { "Drucker", 130 } });
	auto addPort = [&](const std::string& u, bool sel) {
		size_t i = std::find(uris.begin(), uris.end(), u) - uris.begin();
		if (i == uris.size()) {
			std::string by;
			for (auto& q : all) if (q.uri == u) by += (by.empty() ? "" : ", ") + q.name;
			uris.push_back(u);
			ports->appendItem(fx(prn::portName(u)) + "\t" + fx(prn::portType(u)) + "\t" + fx(by));
		}
		if (sel) ports->selectRow((int)i);
	};
	addPort(p.uri, false);
	for (auto& q : all) addPort(q.uri, false);
	addPort(p.uri, true);
	r = new FXHorizontalFrame(f, PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 6,0);
	auto netDialog = [&](const std::string& u) {
		Dlg d(&dlg, "Standard-TCP/IP-Anschluss");
		std::unique_ptr<NetPort> n;
		std::string neu;
		d.okCancel([&] { std::string e; neu = n->get(e); return d.fail(e); });
		n.reset(new NetPort(&d, &d, u));
		d.focus(n->first());
		if (d.execute(PLACEMENT_OWNER)) addPort(neu, true);
	};
	dlg.button(r, "&Hinzufügen...", [&] { netDialog(""); });
	dlg.button(r, "Kon&figurieren...", [&] { const int i = ports->currentRow(); if (i >= 0) netDialog(uris[i]); });
	dlg.button(r, "Geräte &suchen", [&] { for (auto& d : findDevices(&dlg)) addPort(d.uri, false); });

	// Erweitert
	f = tab("Erweitert");
	r = row(f);
	label(r, "T&reiber:");
	FXLabel* model = label(r, fx(p.model.empty() ? "(ohne Treiber)" : p.model));
	model->setLayoutHints(LAYOUT_FILL_X | LAYOUT_CENTER_Y);
	dlg.button(r, "&Neuer Treiber...", [&] {
		Dlg d(&dlg, "Druckertreiber auswählen");
		std::unique_ptr<DriverPick> k;
		d.okCancel([&] {
			const prn::Driver* x = k->get();
			if (!x) return d.fail("Wählen Sie den Hersteller und das Modell aus.");
			if (x->id == "everywhere" && p.uri.rfind("ipp", 0) != 0 && p.uri.rfind("dnssd", 0) != 0) return d.fail("\"IPP Everywhere\" setzt einen IPP-Anschluss voraus.");
			driver = x->id;
			model->setText(fx(x->maker + " " + x->model));
			return true;
		});
		k.reset(new DriverPick(&d, &d, 220));
		new FXFrame(&d, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,460,1);
		k->load();
		d.execute(PLACEMENT_OWNER);
	});
	m = new FXMatrix(f, 2, MATRIX_BY_COLUMNS, 0,0,0,0, 0,0,0,0, 6,6);
	auto combo = [&](const char* t) { label(m, t); FXComboBox* b = new FXComboBox(m, 40, NULL, 0, FIELD | COMBOBOX_STATIC); return b; };
	start = combo("Trennseite &davor:");
	end = combo("Trennseite dan&ach:");
	for (FXComboBox* b : { start, end }) {
		const std::string& now = b == start ? was.startBanner : was.endBanner;
		for (size_t i = 0; i < banners.size(); i++) { b->appendItem(i ? fx(banners[i]) : FXString("(keine)")); if (banners[i] == now) b->setCurrentItem((FXint)i); }
		b->setNumVisible(std::min<FXint>((FXint)banners.size(), 9));
	}
	policy = combo("Bei einem Druck&fehler:");
	for (int i = 0; i < 4; i++) { policy->appendItem(POL[i][1]); if (was.errorPolicy == POL[i][0]) policy->setCurrentItem(i); }
	policy->setNumVisible(4);

	// Sicherheit
	f = tab("Sicherheitseinstellungen");
	text(f, "Drucken dürfen:");
	everyone = new FXRadioButton(f, "&Jeder");
	some = new FXRadioButton(f, "N&ur diese Benutzer und Gruppen (Gruppen mit @ davor):");
	users = listBox(f, 120, { { "Name", 300 } });
	auto fill = [&] { users->clearItems(); for (auto& n : names) users->appendItem(fx(n)); };
	r = new FXHorizontalFrame(f, PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 6,0);
	FXButton* plus = dlg.button(r, "&Hinzufügen...", [&] {
		FXString n;
		if (!mmc::askText(&dlg, "Benutzer oder Gruppe hinzufügen", "Name (bei Gruppen mit @ davor, Domänenkonten ohne Domäne):", n)) return;
		// Samba meldet CUPS die Benutzer ohne Domäne
		const FXint bs = n.rfind('\\');
		if (bs >= 0) n = (n[0] == '@' ? "@" : "") + n.mid(bs + 1, n.length());
		if (!dlg.fail(prn::checkPrincipal(n.text()))) return;
		std::string out;
		const bool g = n[0] == '@';
		if (sysrun::run({ "getent", g ? "group" : "passwd", n.text() + (g ? 1 : 0) }, out, false) != 0 && ice2kui::question(&dlg, MBOX_YES_NO, TITLE.text(), "\"%s\" wurde nicht gefunden.\n\nMöchten Sie den Eintrag trotzdem verwenden?", n.text()) != MBOX_CLICKED_YES) return;
		names.push_back(n.text());
		fill();
	});
	FXButton* minus = dlg.button(r, "&Entfernen", [&] { const int i = users->currentRow(); if (i >= 0) { names.erase(names.begin() + i); fill(); } });
	if (!was.deny.empty()) text(f, "Hinweis: Zurzeit sind einzelne Benutzer gesperrt (DenyUser). \"Jeder\" hebt das auf.");
	auto upd2 = [&] { setOn(users, some->getCheck()); setOn(plus, some->getCheck()); setOn(minus, some->getCheck()); };
	dlg.radios({ everyone, some }, upd2);
	everyone->setCheck(names.empty());
	some->setCheck(!names.empty());
	fill();
	upd2();

	// Geräteeinstellungen
	f = tab("Geräteeinstellungen");
	text(f, "Ausstattung des Geräts, zum Beispiel zusätzliche Papierfächer:");
	devices.reset(new OptionList(f, p.name, true, 190));
	icon.create();
	tabs->setCurrent(first);
	return dlg.execute(PLACEMENT_OWNER);
}

// ---------------------------------------------------------------------
// Servereigenschaften
// ---------------------------------------------------------------------
void serverProperties(FXWindow* w, const std::vector<Printer>& all) {
	if (!allowed(w)) return;
	std::string out;
	sysrun::run({ "cupsctl" }, out, true);
	auto flag = [&](const char* k) { return out.find(std::string(k) + "=1") != std::string::npos; };
	Dlg dlg(w, "Eigenschaften von Druckserver", 8);
	struct { const char* key; const char* opt; const char* text; FXCheckButton* b; bool was; } F[] = {
		{ "_share_printers", "share-printers", "Drucker mit &IPP-Freigabe im lokalen Netzwerk anbieten (TCP 631)", NULL, false },
		{ "_remote_admin", "remote-admin", "&Verwaltung über das Netzwerk zulassen (Weboberfläche von CUPS)", NULL, false },
		{ "_user_cancel_any", "user-cancel-any", "Benutzer dürfen auch &fremde Aufträge abbrechen", NULL, false },
		{ "_debug_logging", "debug-logging", "&Ausführliches Protokoll für die Fehlersuche (/var/log/cups/error_log)", NULL, false },
	};
	dlg.okCancel([&] {
		std::vector<std::string> a = { "cupsctl" };
		for (auto& f : F) if ((bool)f.b->getCheck() != f.was) a.push_back(std::string(f.b->getCheck() ? "--" : "--no-") + f.opt);
		return a.size() == 1 || change(&dlg, a, "Die Einstellungen konnten nicht gespeichert werden.");
	});
	FXTabBook* tabs = new FXTabBook(&dlg, NULL, 0, TABBOOK_TOPTABS | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	auto tab = [&](const char* n) {
		new FXTabItem(tabs, n, NULL, TAB_TOP_NORMAL, 0,0,0,0, 6,6,2,3);
		return new FXVerticalFrame(tabs, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10, 0,8);
	};
	FXVerticalFrame* f = tab("Formulare");
	mmc::List* l = listBox(f, 200, { { "Formular", 180 }, { "Papiergröße", 200 } });
	for (auto& x : FORMS) l->appendItem(FXString(x[0]) + "\t" + x[1]);
	text(f, "Welche Formate ein Drucker anbietet, bestimmt sein Treiber.");
	f = tab("Anschlüsse");
	l = listBox(f, 200, { { "Anschluss", 130 }, { "Beschreibung", 190 }, { "Drucker", 120 } });
	std::map<std::string, std::string> by, drv;
	for (auto& p : all) { by[p.uri] += (by[p.uri].empty() ? "" : ", ") + p.name; drv[p.model] += (drv[p.model].empty() ? "" : ", ") + p.name; }
	for (auto& x : by) l->appendItem(fx(prn::portName(x.first)) + "\t" + fx(prn::portType(x.first)) + "\t" + fx(x.second));
	f = tab("Treiber");
	l = listBox(f, 200, { { "Name", 290 }, { "Drucker", 150 } });
	for (auto& x : drv) l->appendItem(fx(x.first.empty() ? "(ohne Treiber)" : x.first) + "\t" + fx(x.second));
	f = tab("Erweiterte Optionen");
	for (auto& x : F) { x.was = flag(x.key); x.b = new FXCheckButton(f, x.text); x.b->setCheck(x.was); }
	text(f, "Beim Übernehmen startet der Druckdienst kurz neu.");
	dlg.execute(PLACEMENT_OWNER);
}
