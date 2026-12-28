// exfilter.h -- Neuerungen von Exchange 2003 im System-Manager: Nachrichten-
// filter, Warteschlangen-Anzeige, Formularanmeldung. Wird nur von
// exadmin.cpp eingebunden (nach exdialogs.h).
#pragma once
#include "../common/ui/dlg.h"
#include "../common/mmc/ask.h"
#include "spamcore.h"

using ice2kui::Dlg;

static FXVerticalFrame* exPage(FXTabBook* tabs, const char* title) {
	new FXTabItem(tabs, title);
	return new FXVerticalFrame(tabs, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10, 0,6);
}

// Liste mit Hinzufügen, Bearbeiten, Entfernen
class ExEditList {
	Dlg* dlg;
	mmc::List* list;
	std::vector<std::string>* data;
	std::string title, prompt, bad;
	std::function<bool(const std::string&)> valid;
	void fill(int sel) {
		list->clearItems();
		for (auto& s : *data) list->appendItem(s.c_str());
		if (sel >= 0 && sel < (int)data->size()) list->selectRow(sel);
	}
	void edit(int i) {
		std::string v = i < 0 ? "" : (*data)[i];
		for (;;) {
			FXString t = v.c_str();
			if (!mmc::askText(dlg, title.c_str(), prompt.c_str(), t, true)) return;
			std::string n = t.text();
			if (valid(n)) { v = n; break; }
			ice2kui::error(dlg, MBOX_OK, title.c_str(), "%s", bad.c_str());
			v = n;
		}
		if (i < 0) { data->push_back(v); i = (int)data->size() - 1; } else (*data)[i] = v;
		fill(i);
	}
public:
	ExEditList(Dlg* d, FXComposite* p, std::vector<std::string>* v, const char* column, FXint height, const std::string& title_,
	           const std::string& prompt_, const std::string& bad_, std::function<bool(const std::string&)> ok)
		: dlg(d), data(v), title(title_), prompt(prompt_), bad(bad_), valid(ok) {
		list = ice2kui::listBox(p, height, { { column, 330 } });
		FXHorizontalFrame* b = ice2kui::row(p);
		d->button(b, "&Hinzufügen...", [this] { edit(-1); });
		d->button(b, "&Bearbeiten...", [this] { if (list->currentRow() >= 0) edit(list->currentRow()); });
		d->button(b, "&Entfernen", [this] { int i = list->currentRow(); if (i >= 0) { data->erase(data->begin() + i); fill(std::min(i, (int)data->size() - 1)); } });
		fill(-1);
	}
};

// ---------------------------------------------------------------------
// Eigenschaften von Nachrichtenübermittlung
// ---------------------------------------------------------------------
class MsgDeliveryDialog : public Dlg {
	std::vector<std::unique_ptr<ExEditList> > lists;
	mmc::List* rbl = nullptr;
	FXCheckButton *blank = nullptr, *silent = nullptr, *drop = nullptr, *limitSize = nullptr, *limitRcpt = nullptr;
	FXSpinner *size = nullptr, *rcpt = nullptr;
	FXListBox *gateway = nullptr, *action = nullptr, *store = nullptr;
	void fillRbl(int sel) {
		rbl->clearItems();
		for (auto& b : cfg.blocklists) rbl->appendItem(FXString(b.name.c_str()) + "\t" + b.suffix.c_str() + "\t" + (b.code.empty() ? "(beliebig)" : b.code.c_str()));
		if (sel >= 0 && sel < (int)cfg.blocklists.size()) rbl->selectRow(sel);
	}
	void editRbl(int i) {
		excore::Blocklist b = i < 0 ? excore::Blocklist() : cfg.blocklists[i];
		Dlg d(this, "Verbindungsfilterregel");
		ice2kui::text(&d, "&Anzeigename:");
		FXTextField* name = ice2kui::field(&d, b.name, 44);
		ice2kui::text(&d, "&DNS-Suffix des Anbieters:");
		FXTextField* suffix = ice2kui::field(&d, b.suffix, 44);
		ice2kui::text(&d, "&Rückgabestatuscode (leer = jede Antwort):");
		FXTextField* code = ice2kui::field(&d, b.code, 20);
		d.focus(name);
		d.okCancel([&] {
			b.name = ice2kui::trimmed(name->getText()); b.suffix = lowerStr(ice2kui::trimmed(suffix->getText())); b.code = ice2kui::trimmed(code->getText());
			if (b.name.empty() || b.name.find('|') != std::string::npos) return d.fail("Geben Sie einen Anzeigenamen ein.");
			if (!exch::validSmtp("x@" + b.suffix)) return d.fail("Geben Sie das DNS-Suffix der Sperrliste ein, z.B. zen.spamhaus.org.");
			if (!b.code.empty() && (b.code.compare(0, 4, "127.") != 0 || !excore::validNetwork(b.code) || b.code.find('/') != std::string::npos))
				return d.fail("Der Rückgabestatuscode ist eine Adresse, die mit 127 beginnt, z.B. 127.0.0.2.");
			return true;
		});
		if (!d.execute(PLACEMENT_OWNER)) return;
		if (i < 0) { cfg.blocklists.push_back(b); i = (int)cfg.blocklists.size() - 1; } else cfg.blocklists[i] = b;
		fillRbl(i);
	}
	void listDialog(const char* title, std::vector<std::string>& data, const char* column, const char* prompt, const char* bad,
	                std::function<bool(const std::string&)> valid) {
		Dlg d(this, title);
		std::vector<std::string> copy = data;
		ExEditList l(&d, &d, &copy, column, 160, title, prompt, bad, valid);
		d.okCancel([] { return true; });
		if (d.execute(PLACEMENT_OWNER)) data = copy;
	}
public:
	excore::FilterConfig cfg;
	spamcore::Config spam;
	std::map<std::string, std::string> limits;   // geänderte Werte für Postfix
	MsgDeliveryDialog(FXWindow* owner, const excore::FilterConfig& c, const spamcore::Config& sp, std::map<std::string, std::string> pc)
		: Dlg(owner, "Eigenschaften von Nachrichtenübermittlung", 8), cfg(c), spam(sp) {
		okCancel([this] {
			cfg.blankSender = blank->getCheck(); cfg.silent = silent->getCheck(); cfg.dropConnection = drop->getCheck();
			std::map<std::string, std::string> w = { { "message_size_limit", limitSize->getCheck() ? std::to_string((long)size->getValue() * 1024) : "0" },
			                                         { "smtpd_recipient_limit", std::to_string(rcpt->getValue()) } }, ch;
			for (auto& kv : w) if (limits[kv.first] != kv.second) ch[kv.first] = kv.second;
			limits = ch;
			spam.gateway = gateway->getCurrentItem() + 1; spam.store = store->getCurrentItem() + 1; spam.action = (spamcore::Action)action->getCurrentItem();
			return fail(spam.action != spamcore::ACT_NONE && spam.gateway <= spam.store ? "Die Bewertung für die Gatewayblockierung muss höher sein als die für den Ordner \"Junk-E-Mail\"." : "");
		});
		FXTabBook* tabs = new FXTabBook(this, NULL, 0, LAYOUT_FILL_X | LAYOUT_FILL_Y);
		const char* badAddr = "Geben Sie eine E-Mail-Adresse oder eine Domäne mit vorangestelltem @ ein,\nz.B. jemand@example.com oder @example.com.";

		FXVerticalFrame* p = exPage(tabs, "Standardwerte");
		FXVerticalFrame* g = ice2kui::group(p, "Größe von Nachrichten (Senden und Empfangen)");
		FXHorizontalFrame* r = ice2kui::row(g);
		limitSize = new FXCheckButton(r, "&Maximum (KB):", NULL, 0, CHECKBUTTON_NORMAL | LAYOUT_CENTER_Y);
		size = new FXSpinner(r, 8, NULL, 0, FRAME_SUNKEN | FRAME_THICK | SPIN_NORMAL);
		size->setRange(64, 2000000);
		const long sz = atol(pc["message_size_limit"].c_str());
		size->setValue(sz > 0 ? (FXint)(sz / 1024) : 10240); limitSize->setCheck(sz > 0);
		g = ice2kui::group(p, "Empfängerbegrenzungen");
		r = ice2kui::row(g);
		ice2kui::label(r, "Ma&ximum (Empfänger):");
		rcpt = new FXSpinner(r, 8, NULL, 0, FRAME_SUNKEN | FRAME_THICK | SPIN_NORMAL);
		rcpt->setRange(1, 100000);
		const long rc = atol(pc["smtpd_recipient_limit"].c_str());
		rcpt->setValue(rc > 0 ? (FXint)rc : 5000);
		limits = pc;

		p = exPage(tabs, "Absenderfilterung");
		ice2kui::text(p, "Nachrichten blockieren, deren Absender angibt, einer der folgenden zu sein:");
		lists.emplace_back(new ExEditList(this, p, &cfg.senders, "Absender", 130, "Absender", "E-Mail-&Adresse oder Domäne:", badAddr, excore::validSenderEntry));
		blank = new FXCheckButton(p, "Nachrichten mit &leerem Absender filtern");
		blank->setCheck(cfg.blankSender);
		drop = new FXCheckButton(p, "&Verbindung trennen, wenn die Adresse dem Filter entspricht");
		silent = new FXCheckButton(p, "Nachrichten a&nnehmen, ohne den Absender über die Filterung zu benachrichtigen");
		drop->setCheck(cfg.dropConnection && !cfg.silent); silent->setCheck(cfg.silent);
		drop->setTarget(on([this] { if (drop->getCheck()) silent->setCheck(FALSE); })); drop->setSelector(0);
		silent->setTarget(on([this] { if (silent->getCheck()) drop->setCheck(FALSE); })); silent->setSelector(0);

		p = exPage(tabs, "Verbindungsfilterung");
		ice2kui::text(p, "Konfiguration des Sperrlistendienstes -- &Regeln:");
		rbl = ice2kui::listBox(p, 100, { { "Regel", 120 }, { "DNS-Suffix", 170 }, { "Status", 90 } });
		r = ice2kui::row(p);
		button(r, "Hin&zufügen...", [this] { editRbl(-1); });
		button(r, "Bea&rbeiten...", [this] { if (rbl->currentRow() >= 0) editRbl(rbl->currentRow()); });
		button(r, "En&tfernen", [this] { int i = rbl->currentRow(); if (i >= 0) { cfg.blocklists.erase(cfg.blocklists.begin() + i); fillRbl(i - 1); } });
		button(r, "Au&snahmen...", [this, badAddr] { listDialog("Ausnahmen vom Sperrlistendienst", cfg.exceptions, "Empfänger", "E-Mail-&Adresse des Empfängers:", badAddr, excore::validSenderEntry); });
		g = ice2kui::group(p, "Globale Listen für Zulassen und Verweigern");
		r = ice2kui::row(g);
		const char* badNet = "Geben Sie eine IP-Adresse oder ein Netz ein, z.B. 192.0.2.10 oder 192.0.2.0/24.";
		button(r, "Zu&lassen...", [this, badNet] { listDialog("Liste zugelassener Adressen", cfg.accept, "IP-Adresse", "&IP-Adresse oder Netz:", badNet, excore::validNetwork); });
		button(r, "Ver&weigern...", [this, badNet] { listDialog("Liste verweigerter Adressen", cfg.deny, "IP-Adresse", "&IP-Adresse oder Netz:", badNet, excore::validNetwork); });
		ice2kui::text(g, "Zugelassene Adressen umgehen alle Filter.");
		fillRbl(-1);

		p = exPage(tabs, "Empfängerfilterung");
		ice2kui::text(p, "Nachrichten blockieren, die an folgende Empfänger gesendet werden:");
		lists.emplace_back(new ExEditList(this, p, &cfg.recipients, "Empfänger", 150, "Empfänger", "E-Mail-&Adresse oder Domäne:", badAddr, excore::validSenderEntry));
		FXCheckButton* dir = new FXCheckButton(p, "Empfänger &filtern, die nicht im Verzeichnis enthalten sind");
		dir->setCheck(TRUE); dir->disable();       // Postfix nimmt unbekannte Empfänger nie an

		p = exPage(tabs, "Intelligente Nachrichtenfilterung");
		ice2kui::text(p, "Jede Nachricht von außen bekommt eine SCL-Bewertung (Spam Confidence Level)\nvon 1 bis 9. Je höher, desto wahrscheinlicher ist sie Spam.");
		auto levels = [&](FXComposite* to, int now) {
			FXListBox* b = new FXListBox(to, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LISTBOX_NORMAL);
			for (int i = 1; i <= 9; i++) b->appendItem(FXStringVal(i));
			b->setNumVisible(9); b->setCurrentItem(now - 1);
			return b;
		};
		g = ice2kui::group(p, "Gatewayblockierungskonfiguration");
		r = ice2kui::row(g);
		ice2kui::label(r, "Nachrichten &blockieren mit SCL-Bewertung ab:");
		gateway = levels(r, spam.gateway);
		r = ice2kui::row(g);
		ice2kui::label(r, "Beim Blockieren von &Nachrichten:");
		action = new FXListBox(r, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LISTBOX_NORMAL);
		for (auto a : { "Keine Aktion", "Ablehnen", "Löschen", "Archivieren (in der Warteschlange fixieren)" }) action->appendItem(a);
		action->setNumVisible(4); action->setCurrentItem(spam.action);
		g = ice2kui::group(p, "Konfiguration für Junk-E-Mail im Informationsspeicher");
		r = ice2kui::row(g);
		ice2kui::label(r, "Nach \"Junk-E-Mail\" &verschieben mit SCL-Bewertung ab:");
		store = levels(r, spam.store);
		ice2kui::text(p, "Die Bewertung liefert rspamd. Eigene Regeln für sichere und blockierte Absender\nlegt jeder Benutzer in Outlook Web Access fest.");
	}
};

// Hinweis aus dem Original: Filter gelten erst, wenn ein virtueller Server sie anwendet
static bool identificationDialog(FXWindow* owner, excore::FilterConfig& cfg, bool& spam) {
	Dlg d(owner, "Identifikation");
	ice2kui::text(&d, "Der virtuelle Server ist über alle IP-Adressen am TCP-Anschluss 25 erreichbar.\n"
	                  "Die Filter richten Sie unter \"Globale Einstellungen\", \"Nachrichtenübermittlung\" ein.");
	FXCheckButton* a = new FXCheckButton(&d, "&Absenderfilter anwenden");
	FXCheckButton* b = new FXCheckButton(&d, "&Empfängerfilter anwenden");
	FXCheckButton* c = new FXCheckButton(&d, "&Verbindungsfilter anwenden");
	FXCheckButton* s = new FXCheckButton(&d, "&Intelligenten Nachrichtenfilter anwenden");
	s->setCheck(spam);
	a->setCheck(cfg.useSender); b->setCheck(cfg.useRecipient); c->setCheck(cfg.useConnection);
	d.okCancel([] { return true; });
	if (!d.execute(PLACEMENT_OWNER)) return false;
	cfg.useSender = a->getCheck(); cfg.useRecipient = b->getCheck(); cfg.useConnection = c->getCheck(); spam = s->getCheck();
	return true;
}

// ---------------------------------------------------------------------
// "Nachrichten suchen": Nachrichten einer Warteschlange
// ---------------------------------------------------------------------
class QueueMessagesDialog : public Dlg {
	std::string queue;
	std::vector<std::string> local;
	std::vector<excore::QueueItem> items;
	mmc::List* list = nullptr;
	FXTextField *from = nullptr, *to = nullptr;
	FXLabel* found = nullptr;
	static bool has(const std::string& s, const std::string& part) { return part.empty() || lowerStr(s).find(lowerStr(part)) != std::string::npos; }
	void search() {
		getApp()->beginWaitCursor();
		std::vector<excore::QueueItem> all = excore::listQueue(rootRunner);
		std::set<size_t> pick;
		for (auto& g : excore::groupQueue(all, local)) if (queue.empty() || g.name == queue) pick.insert(g.items.begin(), g.items.end());
		getApp()->endWaitCursor();
		items.clear(); list->clearItems();
		for (size_t i : pick) {
			const excore::QueueItem& q = all[i];
			if (!has(q.sender, ice2kui::trimmed(from->getText())) || !has(q.recipients, ice2kui::trimmed(to->getText()))) continue;
			items.push_back(q);
			char when[32] = ""; time_t t = (time_t)q.arrival; struct tm lt; localtime_r(&t, &lt); strftime(when, sizeof(when), "%d.%m.%Y %H:%M", &lt);
			list->appendItem(FXString(q.sender.empty() ? "<>" : q.sender.c_str()) + "\t" + (q.queue == "hold" ? "Fixiert" : q.queue == "deferred" ? "Wiederholung" : "In Warteschlange") +
			                 "\t" + FXStringVal((FXint)((q.size + 1023) / 1024)) + "\t" + when + "\t" + q.recipients.c_str() + "\t" + q.reason.c_str());
		}
		found->setText(FXStringVal((FXint)items.size()) + " Nachricht(en) gefunden");
	}
	void act(std::function<bool(const std::string&, std::string&)> f, const char* ask = nullptr) {
		std::vector<int> rows = list->selectedRows();
		if (rows.empty()) { ice2kui::information(this, MBOX_OK, "Nachrichten suchen", "Markieren Sie zuerst eine oder mehrere Nachrichten."); return; }
		if (ask && ice2kui::question(this, MBOX_YES_NO, "Nachrichten suchen", "%d Nachricht(en) löschen?\n\n%s", (int)rows.size(), ask) != MBOX_CLICKED_YES) return;
		std::string error;
		for (int r : rows) if (!f(items[r].id, error)) { ice2kui::error(this, MBOX_OK, "Nachrichten suchen", "%s", error.c_str()); break; }
		usleep(300000);
		search();
	}
public:
	QueueMessagesDialog(FXWindow* owner, const std::string& name, const std::vector<std::string>& localDomains)
		: Dlg(owner, FXString("Nachrichten suchen") + (name.empty() ? "" : " - ") + name.c_str()), queue(name), local(localDomains) {
		using namespace excore;
		FXHorizontalFrame* r = ice2kui::row(this);
		ice2kui::label(r, "&Absender:"); from = ice2kui::field(r, "", 22);
		ice2kui::label(r, "Em&pfänger:"); to = ice2kui::field(r, "", 22);
		button(r, "&Suche starten", [this] { search(); }, BUTTON_DEFAULT);
		enter = [this] { search(); };
		list = ice2kui::listBox(this, 240, { { "Absender", 170 }, { "Status", 100 }, { "Größe (KB)", 70 }, { "Eingang", 110 }, { "Empfänger", 180 }, { "Letzter Fehler", 240 } });
		list->setMultiSelect(true);
		found = ice2kui::text(this, " ");
		r = ice2kui::row(this);
		button(r, "&Fixieren", [this] { act([](const std::string& id, std::string& e) { return queueFreeze(rootRunner, id, true, e); }); });
		button(r, "Fi&xierung aufheben", [this] { act([](const std::string& id, std::string& e) { return queueFreeze(rootRunner, id, false, e); }); });
		button(r, "&Löschen (mit Bericht)", [this] { act([](const std::string& id, std::string& e) { return queueExpire(rootRunner, id, e); }, "Der Absender erhält einen Unzustellbarkeitsbericht."); });
		button(r, "Löschen (&ohne Bericht)", [this] { act([](const std::string& id, std::string& e) { return queueDelete(rootRunner, id, e); }, "Der Absender erhält keinen Unzustellbarkeitsbericht."); });
		button(r, "S&chließen", [this] { finish(false); });
	}
	virtual void create() { Dlg::create(); search(); }
};

// ---------------------------------------------------------------------
// Postfachspeicher: Vorgaben für die Größe der Postfächer
// ---------------------------------------------------------------------
class StorePropsDialog : public Dlg {
	FXCheckButton* on[3];
	FXSpinner* kb[3];
	void sync() { for (int i = 0; i < 3; i++) ice2kui::setOn(kb[i], on[i]->getCheck()); }
public:
	mbxopt::Limits limits;
	StorePropsDialog(FXWindow* owner, FXIcon* icon, const FXString& name, const mbxopt::Limits& l) : Dlg(owner, FXString("Eigenschaften von ") + name, 8), limits(l) {
		okCancel([this] {
			mbxopt::Limits n;
			long* to[3] = { &n.warn, &n.send, &n.receive };
			for (int i = 0; i < 3; i++) *to[i] = on[i]->getCheck() ? kb[i]->getValue() : 0;
			if (!fail(mbxopt::problem(n))) return false;
			limits = n;
			return true;
		});
		FXTabBook* tabs = new FXTabBook(this, NULL, 0, LAYOUT_FILL_X | LAYOUT_FILL_Y);
		FXVerticalFrame* p = exPage(tabs, "Grenzwerte");
		exPageHead(p, icon, name);
		FXVerticalFrame* g = ice2kui::group(p, "Speichergrenzwerte");
		FXMatrix* m = new FXMatrix(g, 2, MATRIX_BY_COLUMNS, 0,0,0,0, 0,0,0,0, 12,6);
		static const char* const names[] = { "&Warnmeldung ausgeben ab (KB):", "&Senden verbieten ab (KB):", "Senden und &Empfangen verbieten ab (KB):" };
		const long v[3] = { l.warn, l.send, l.receive }, preset[3] = { 900 * 1024, 1000 * 1024, 1100 * 1024 };
		for (int i = 0; i < 3; i++) {
			on[i] = new FXCheckButton(m, names[i], Dlg::on([this] { sync(); }), 0, CHECKBUTTON_NORMAL | LAYOUT_CENTER_Y);
			kb[i] = new FXSpinner(m, 10, NULL, 0, FRAME_SUNKEN | FRAME_THICK | SPIN_NORMAL);
			kb[i]->setRange(1, 2000000000); kb[i]->setIncrement(1024);
			kb[i]->setValue((FXint)(v[i] > 0 ? v[i] : preset[i]));
			on[i]->setCheck(v[i] > 0);
		}
		sync();
		ice2kui::text(p, "Gilt für alle Postfächer ohne eigene Grenzwerte. Eigene legen Sie in\n\"Active Directory-Benutzer und -Computer\" fest, Register \"Exchange Allgemein\".\nWarnungen gehen höchstens einmal am Tag an den Benutzer.");
	}
};

// ---------------------------------------------------------------------
// DKIM-Signatur (Zusatz, kennt das Original nicht)
// ---------------------------------------------------------------------
class DkimDialog : public Dlg {
	std::vector<std::string> domains;
	std::vector<spamcore::Key> keys;
	mmc::List* list = nullptr;
	FXText* text = nullptr;
	void load(int sel) {
		keys = spamcore::keys(rootRunner, domains);
		list->clearItems();
		for (auto& k : keys) list->appendItem((k.domain + "\t" + (k.selector.empty() ? "Nicht signiert" : "Signiert") + "\t" + k.selector).c_str());
		if (!keys.empty()) list->selectRow(std::max(0, std::min(sel, (int)keys.size() - 1)));
		show();
	}
	void show() {
		const int i = list->currentRow();
		std::string t;
		if (i >= 0 && i < (int)keys.size()) {
			const spamcore::Key& k = keys[i];
			if (k.selector.empty()) t = "Für " + k.domain + " gibt es noch keinen Schlüssel.";
			else t = "Tragen Sie beim Anbieter Ihrer Domäne diesen TXT-Eintrag ein:\n\nName:\n" + k.name() + "\n\nWert:\n" + k.record;
		}
		text->setText(t.c_str());
	}
	void change(bool create) {
		const int i = list->currentRow();
		if (i < 0 || !g_haveRoot) return;
		const spamcore::Key k = keys[i];
		if (!create && k.selector.empty()) return;
		if (!k.selector.empty() && ice2kui::question(this, MBOX_YES_NO, "DKIM-Signatur", create ? "Für %s gibt es schon einen Schlüssel.\nMit einem neuen müssen Sie auch den DNS-Eintrag ersetzen, sonst sind die Signaturen ungültig.\n\nMöchten Sie einen neuen Schlüssel erstellen?"
		        : "Sollen Nachrichten von %s nicht mehr signiert werden?\nDer Schlüssel wird gelöscht.", k.domain.c_str()) != MBOX_CLICKED_YES) return;
		std::string e;
		getApp()->beginWaitCursor();
		const bool ok = (create ? spamcore::createKey(rootRunner, k.domain, e) : spamcore::removeKey(rootRunner, k.domain, e)) && spamcore::applyMilter(rootRunner, e);
		getApp()->endWaitCursor();
		if (!ok) fail(e);
		load(i);
	}
public:
	DkimDialog(FXWindow* owner, const std::vector<std::string>& d) : Dlg(owner, "DKIM-Signatur (Zusatz)"), domains(d) {
		FXHorizontalFrame* b = buttons();
		button(b, "Schließen", [this] { finish(true); }, BUTTON_DEFAULT | BUTTON_INITIAL);
		new FXFrame(this, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,540,1);
		ice2kui::text(this, "Ausgehende Nachrichten werden je Absenderdomäne signiert. Andere Mailserver prüfen\ndie Signatur mit einem Schlüssel, den sie im DNS nachschlagen.");
		list = ice2kui::listBox(this, 90, { { "Domäne", 240 }, { "Status", 110 }, { "Selektor", 140 } });
		list->setTarget(on([this] { show(); }, SEL_CHANGED));
		FXHorizontalFrame* r = ice2kui::row(this);
		button(r, "Schlüssel &erstellen", [this] { change(true); });
		button(r, "Schlüssel &löschen", [this] { change(false); });
		FXPacker* f = new FXPacker(this, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,210, 0,0,0,0);
		text = new FXText(f, NULL, 0, TEXT_READONLY | TEXT_WORDWRAP | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		load(0);
	}
};

// Paket rspamd: Der Befehl läuft sichtbar im Terminal des Benutzers, nicht im Hintergrund
static bool needRspamd(FXWindow* owner) {
	if (spamcore::installed(rootRunner)) return true;
	ice2kui::information(owner, MBOX_OK, "Exchange System-Manager", "Dafür wird das Paket rspamd gebraucht. Installieren Sie es und öffnen Sie den Dialog dann noch einmal:\n\napt install rspamd dovecot-sieve");
	return false;
}
long SmtpPropsDialog::onDkim(FXObject*, FXSelector, void*) {
	if (needRspamd(this)) DkimDialog(this, domains).execute(PLACEMENT_OWNER);
	return 1;
}
