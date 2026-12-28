// exfilter.h -- Neuerungen von Exchange 2003 im System-Manager: Nachrichten-
// filter, Warteschlangen-Anzeige, Formularanmeldung. Wird nur von
// exadmin.cpp eingebunden (nach exdialogs.h).
#pragma once
#include "../common/ui/dlg.h"
#include "../common/mmc/ask.h"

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
	std::map<std::string, std::string> limits;   // geänderte Werte für Postfix
	MsgDeliveryDialog(FXWindow* owner, const excore::FilterConfig& c, std::map<std::string, std::string> pc)
		: Dlg(owner, "Eigenschaften von Nachrichtenübermittlung", 8), cfg(c) {
		okCancel([this] {
			cfg.blankSender = blank->getCheck(); cfg.silent = silent->getCheck(); cfg.dropConnection = drop->getCheck();
			std::map<std::string, std::string> w = { { "message_size_limit", limitSize->getCheck() ? std::to_string((long)size->getValue() * 1024) : "0" },
			                                         { "smtpd_recipient_limit", std::to_string(rcpt->getValue()) } }, ch;
			for (auto& kv : w) if (limits[kv.first] != kv.second) ch[kv.first] = kv.second;
			limits = ch;
			return true;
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
	}
};

// Hinweis aus dem Original: Filter gelten erst, wenn ein virtueller Server sie anwendet
static bool identificationDialog(FXWindow* owner, excore::FilterConfig& cfg) {
	Dlg d(owner, "Identifikation");
	ice2kui::text(&d, "Der virtuelle Server ist über alle IP-Adressen am TCP-Anschluss 25 erreichbar.\n"
	                  "Die Filter richten Sie unter \"Globale Einstellungen\", \"Nachrichtenübermittlung\" ein.");
	FXCheckButton* a = new FXCheckButton(&d, "&Absenderfilter anwenden");
	FXCheckButton* b = new FXCheckButton(&d, "&Empfängerfilter anwenden");
	FXCheckButton* c = new FXCheckButton(&d, "&Verbindungsfilter anwenden");
	a->setCheck(cfg.useSender); b->setCheck(cfg.useRecipient); c->setCheck(cfg.useConnection);
	d.okCancel([] { return true; });
	if (!d.execute(PLACEMENT_OWNER)) return false;
	cfg.useSender = a->getCheck(); cfg.useRecipient = b->getCheck(); cfg.useConnection = c->getCheck();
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
