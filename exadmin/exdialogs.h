// exdialogs.h -- Dialoge für SMTP, POP3/IMAP4 und Empfängerrichtlinien im
// Exchange System-Manager. Wird nur von exadmin.cpp eingebunden (nach den
// Hilfsfunktionen trimStr/lowerStr und den Ressourcen).
#pragma once

static const FXuint EX_BTN = BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK;

// Kopf einer Eigenschaftsseite wie im Original: Symbol, Name, Trennlinie
static void exPageHead(FXComposite* page, FXIcon* icon, const FXString& name) {
	FXHorizontalFrame* head = new FXHorizontalFrame(page, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,4, 12,0);
	new FXLabel(head, FXString::null, icon, LAYOUT_CENTER_Y);
	new FXLabel(head, name, NULL, LAYOUT_CENTER_Y | JUSTIFY_LEFT);
	new FXHorizontalSeparator(page, SEPARATOR_GROOVE | LAYOUT_FILL_X);
}

static FXVerticalFrame* exTab(FXTabBook* tabs, const char* title) {
	new FXTabItem(tabs, title, NULL);
	return new FXVerticalFrame(tabs, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10, 0,6);
}

static void exOkCancel(FXDialogBox* dlg, FXComposite* main, FXSelector okSel) {
	FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 6,0);
	new FXFrame(btnf, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
	new FXButton(btnf, "OK", NULL, dlg, okSel, EX_BTN | BUTTON_DEFAULT | BUTTON_INITIAL | LAYOUT_FIX_WIDTH, 0,0,80,0, 4,4,3,3);
	new FXButton(btnf, "Abbrechen", NULL, dlg, FXDialogBox::ID_CANCEL, EX_BTN | LAYOUT_FIX_WIDTH, 0,0,80,0, 4,4,3,3);
}

// ---------------------------------------------------------------------
// Exchange-Dienste einrichten
// ---------------------------------------------------------------------
class MailSetupDialog : public FXDialogBox {
	FXDECLARE(MailSetupDialog)
private:
	FXTextField* domainField = nullptr;
	FXCheckButton *pop3 = nullptr, *imap = nullptr;
protected:
	MailSetupDialog() {}
public:
	enum { ID_OK = FXDialogBox::ID_LAST };
	MailSetupDialog(FXWindow* owner, const exch::AdInfo& ad)
		: FXDialogBox(owner, "Exchange-Dienste einrichten", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,500,0) {
		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 12,12,12,12, 0,8);
		new FXLabel(main,
			"Richtet auf diesem Server SMTP, POP3 und IMAP4 ein. Die Postfächer gehören den\n"
			"Benutzern im Active Directory; angemeldet wird mit dem Windows-Konto.\n\n"
			"Ein Benutzer erhält ein Postfach, sobald er eine SMTP-Adresse besitzt (Reiter\n"
			"\"E-Mail-Adressen\" in \"Active Directory-Benutzer und -Computer\"). Weitere Adressen\n"
			"vergibt der Empfängeraktualisierungsdienst nach den Empfängerrichtlinien.", NULL, JUSTIFY_LEFT);
		new FXHorizontalSeparator(main, SEPARATOR_GROOVE | LAYOUT_FILL_X);
		FXMatrix* m = new FXMatrix(main, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 12,6);
		new FXLabel(m, "Active Directory-Domäne:", NULL, JUSTIFY_LEFT);
		new FXLabel(m, (ad.realm + " (" + ad.netbios + ")").c_str(), NULL, JUSTIFY_LEFT);
		new FXLabel(m, "E-Mail-&Domäne:", NULL, JUSTIFY_LEFT);
		domainField = new FXTextField(m, 30, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
		domainField->setText(ad.dnsDomain.c_str());
		pop3 = new FXCheckButton(main, "&POP3 aktivieren");
		pop3->setCheck(TRUE);
		imap = new FXCheckButton(main, "&IMAP4 aktivieren");
		imap->setCheck(TRUE);
		(new FXLabel(main,
			"Installiert werden bei Bedarf: postfix, dovecot-imapd, dovecot-pop3d,\n"
			"dovecot-lmtpd, dovecot-ldap. Postfächer liegen unter /var/vmail.", NULL, JUSTIFY_LEFT))->setTextColor(FXRGB(96,96,96));
		exOkCancel(this, main, ID_OK);
	}
	long onOk(FXObject*, FXSelector, void*) {
		if (!exch::validSmtp("x@" + domain())) {
			ice2kui::error(this, MBOX_OK, "Exchange-Dienste einrichten", "Geben Sie eine gültige E-Mail-Domäne an, z.B. firma.de.");
			return 1;
		}
		return handle(this, FXSEL(SEL_COMMAND, ID_ACCEPT), NULL);
	}
	std::string domain() const { return lowerStr(trimStr(domainField->getText().text())); }
	bool wantPop3() const { return pop3->getCheck(); }
	bool wantImap() const { return imap->getCheck(); }
	virtual ~MailSetupDialog() {}
};
FXDEFMAP(MailSetupDialog) MailSetupDialogMap[] = { FXMAPFUNC(SEL_COMMAND, MailSetupDialog::ID_OK, MailSetupDialog::onOk) };
FXIMPLEMENT(MailSetupDialog, FXDialogBox, MailSetupDialogMap, ARRAYNUMBER(MailSetupDialogMap))

// ---------------------------------------------------------------------
// Eigenschaften von Virtueller Standardserver für SMTP (Postfix)
// ---------------------------------------------------------------------
class SmtpPropsDialog : public FXDialogBox {
	FXDECLARE(SmtpPropsDialog)
private:
	std::map<std::string, std::string> orig;
	FXComboBox* ipBox = nullptr;
	FXCheckButton *limitConn = nullptr, *sasl = nullptr, *tlsRequired = nullptr, *authOnlyTls = nullptr,
	              *relaySasl = nullptr, *limitSize = nullptr;
	FXSpinner *connCount = nullptr, *timeoutMin = nullptr, *sizeKB = nullptr, *rcptLimit = nullptr,
	          *firstRetry = nullptr, *maxRetry = nullptr, *delayHours = nullptr, *expireDays = nullptr, *hops = nullptr;
	FXText* networks = nullptr;
	FXTextField *bounceCopy = nullptr, *fqdnField = nullptr, *smarthost = nullptr;
	static FXSpinner* spin(FXComposite* p, int lo, int hi, long v) {
		FXSpinner* s = new FXSpinner(p, 7, NULL, 0, FRAME_SUNKEN | FRAME_THICK | SPIN_NORMAL);
		s->setRange(lo, hi);
		s->setValue((FXint)std::max<long>(lo, std::min<long>(hi, v)));
		return s;
	}
	static FXLabel* lbl(FXComposite* p, const char* t) { return new FXLabel(p, t, NULL, JUSTIFY_LEFT | LAYOUT_CENTER_Y); }
	long num(const char* k) const { auto it = orig.find(k); return it == orig.end() ? 0 : atol(it->second.c_str()); }
	std::string str(const char* k) const { auto it = orig.find(k); return it == orig.end() ? "" : it->second; }
protected:
	SmtpPropsDialog() {}
public:
	enum { ID_OK = FXDialogBox::ID_LAST };
	static std::vector<std::string> keys() {
		return { "inet_interfaces", "smtpd_client_connection_count_limit", "smtpd_timeout", "smtpd_sasl_auth_enable",
		         "smtpd_tls_security_level", "smtpd_tls_auth_only", "mynetworks", "smtpd_relay_restrictions",
		         "message_size_limit", "smtpd_recipient_limit", "bounce_notice_recipient", "notify_classes",
		         "queue_directory", "minimal_backoff_time", "maximal_backoff_time", "delay_warning_time",
		         "maximal_queue_lifetime", "hopcount_limit", "myhostname", "relayhost" };
	}
	SmtpPropsDialog(FXWindow* owner, FXIcon* icon, const std::map<std::string, std::string>& values)
		: FXDialogBox(owner, "Eigenschaften von Virtueller Standardserver für SMTP", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,480,0),
		  orig(values) {
		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 8,8,8,8, 0,8);
		FXTabBook* tabs = new FXTabBook(main, NULL, 0, LAYOUT_FILL_X | LAYOUT_FILL_Y);

		// Allgemein
		FXVerticalFrame* p = exTab(tabs, "Allgemein");
		exPageHead(p, icon, "Virtueller Standardserver für SMTP");
		FXMatrix* m = new FXMatrix(p, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 12,6);
		lbl(m, "&IP-Adresse:");
		ipBox = new FXComboBox(m, 24, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | COMBOBOX_NORMAL);
		ipBox->appendItem("(Alle nicht zugewiesen)");
		ipBox->appendItem("127.0.0.1");
		ipBox->setNumVisible(2);
		std::string ii = str("inet_interfaces");
		ipBox->setText(ii == "all" || ii.empty() ? "(Alle nicht zugewiesen)" : ii.c_str());
		limitConn = new FXCheckButton(m, "&Verbindungen begrenzen auf:");
		connCount = spin(m, 1, 100000, num("smtpd_client_connection_count_limit") > 0 ? num("smtpd_client_connection_count_limit") : 50);
		limitConn->setCheck(num("smtpd_client_connection_count_limit") > 0);
		lbl(m, "Verbindungs&timeout (Minuten):");
		timeoutMin = spin(m, 1, 120, std::max(1L, excore::timeValue(str("smtpd_timeout"), 'm')));
		(new FXLabel(p, "Der Dienst dahinter ist Postfix; die Werte stehen in /etc/postfix/main.cf.", NULL, JUSTIFY_LEFT))
			->setTextColor(FXRGB(96,96,96));

		// Zugriff
		p = exTab(tabs, "Zugriff");
		FXGroupBox* g = new FXGroupBox(p, "Zugriffssteuerung", GROUPBOX_TITLE_LEFT | FRAME_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 8,8,6,8, 0,4);
		sasl = new FXCheckButton(g, "&Standardauthentifizierung (Active Directory-Konto) zulassen");
		sasl->setCheck(str("smtpd_sasl_auth_enable") == "yes");
		authOnlyTls = new FXCheckButton(g, "Anmeldung nur über eine &verschlüsselte Verbindung (TLS)");
		authOnlyTls->setCheck(str("smtpd_tls_auth_only") == "yes");
		tlsRequired = new FXCheckButton(g, "TLS-Verschlüsselung für alle Verbindungen &erforderlich");
		tlsRequired->setCheck(str("smtpd_tls_security_level") == "encrypt");
		FXGroupBox* r = new FXGroupBox(p, "Relaybeschränkungen", GROUPBOX_TITLE_LEFT | FRAME_GROOVE | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 8,8,6,8, 0,4);
		new FXLabel(r, "Weiterleiten &nur für die Computer in der folgenden Liste (Netze):", NULL, JUSTIFY_LEFT);
		FXPacker* nf = new FXPacker(r, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,70, 0,0,0,0);
		networks = new FXText(nf, NULL, 0, LAYOUT_FILL_X | LAYOUT_FILL_Y);
		std::string nets;
		for (char c : str("mynetworks")) nets += (c == ' ' || c == ',') ? '\n' : c;
		while (nets.find("\n\n") != std::string::npos) nets.replace(nets.find("\n\n"), 2, "\n");
		networks->setText(trimStr(nets).c_str());
		relaySasl = new FXCheckButton(r, "&Allen Computern, die sich erfolgreich authentifizieren, das Weiterleiten gestatten");
		relaySasl->setCheck(str("smtpd_relay_restrictions").find("permit_sasl_authenticated") != std::string::npos);

		// Nachrichten
		p = exTab(tabs, "Nachrichten");
		m = new FXMatrix(p, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 12,6);
		limitSize = new FXCheckButton(m, "&Nachrichtengröße begrenzen auf (KB):");
		long sz = num("message_size_limit");
		sizeKB = spin(m, 64, 2000000, sz > 0 ? sz / 1024 : 10240);
		limitSize->setCheck(sz > 0);
		lbl(m, "Anzahl der &Empfänger pro Nachricht begrenzen auf:");
		rcptLimit = spin(m, 1, 100000, num("smtpd_recipient_limit") > 0 ? num("smtpd_recipient_limit") : 1000);
		new FXLabel(p, "&Unzustellbarkeitsbericht in Kopie senden an:", NULL, JUSTIFY_LEFT);
		bounceCopy = new FXTextField(p, 30, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
		if (str("notify_classes").find("bounce") != std::string::npos) bounceCopy->setText(str("bounce_notice_recipient").c_str());
		new FXLabel(p, "Warteschlangenverzeichnis:", NULL, JUSTIFY_LEFT);
		FXTextField* qd = new FXTextField(p, 30, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | TEXTFIELD_READONLY);
		qd->setText(str("queue_directory").c_str());
		qd->setBackColor(getApp()->getBaseColor());

		// Übermittlung
		p = exTab(tabs, "Übermittlung");
		g = new FXGroupBox(p, "Ausgehend", GROUPBOX_TITLE_LEFT | FRAME_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 8,8,6,8, 0,4);
		m = new FXMatrix(g, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 12,6);
		lbl(m, "&Erster Wiederholungsversuch nach (Minuten):");
		firstRetry = spin(m, 1, 1440, std::max(1L, excore::timeValue(str("minimal_backoff_time"), 'm')));
		lbl(m, "&Längster Abstand zwischen Versuchen (Minuten):");
		maxRetry = spin(m, 1, 1440, std::max(1L, excore::timeValue(str("maximal_backoff_time"), 'm')));
		lbl(m, "&Verzögerungsbenachrichtigung nach (Stunden, 0 = nie):");
		delayHours = spin(m, 0, 720, excore::timeValue(str("delay_warning_time"), 'h'));
		lbl(m, "&Ablauftimeout (Tage):");
		expireDays = spin(m, 1, 100, std::max(1L, excore::timeValue(str("maximal_queue_lifetime"), 'd')));
		g = new FXGroupBox(p, "Erweiterte Übermittlung", GROUPBOX_TITLE_LEFT | FRAME_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 8,8,6,8, 0,4);
		m = new FXMatrix(g, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 12,6);
		lbl(m, "Maximale &Hopanzahl:");
		hops = spin(m, 5, 255, num("hopcount_limit") > 0 ? num("hopcount_limit") : 50);
		lbl(m, "Vollqualifizierter &Domänenname:");
		fqdnField = new FXTextField(m, 26, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
		fqdnField->setText(str("myhostname").c_str());
		lbl(m, "&Smarthost:");
		smarthost = new FXTextField(m, 26, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
		smarthost->setText(str("relayhost").c_str());

		exOkCancel(this, main, ID_OK);
	}
	long onOk(FXObject*, FXSelector, void*) {
		std::string b = trimStr(bounceCopy->getText().text());
		if (!b.empty() && !exch::validSmtp(b)) {
			ice2kui::error(this, MBOX_OK, "SMTP", "Die Adresse für die Kopie der Unzustellbarkeitsberichte ist ungültig.");
			return 1;
		}
		if (trimStr(fqdnField->getText().text()).empty()) {
			ice2kui::error(this, MBOX_OK, "SMTP", "Geben Sie einen vollqualifizierten Domänennamen an.");
			return 1;
		}
		return handle(this, FXSEL(SEL_COMMAND, ID_ACCEPT), NULL);
	}
	// Nur geänderte Werte
	std::map<std::string, std::string> changes() const {
		std::map<std::string, std::string> w;
		std::string ip = trimStr(ipBox->getText().text());
		w["inet_interfaces"] = (ip.empty() || ip[0] == '(') ? "all" : ip;
		w["smtpd_client_connection_count_limit"] = limitConn->getCheck() ? std::to_string(connCount->getValue()) : "0";
		w["smtpd_timeout"] = std::to_string(timeoutMin->getValue() * 60) + "s";
		w["smtpd_sasl_auth_enable"] = sasl->getCheck() ? "yes" : "no";
		w["smtpd_tls_auth_only"] = authOnlyTls->getCheck() ? "yes" : "no";
		w["smtpd_tls_security_level"] = tlsRequired->getCheck() ? "encrypt" : "may";
		std::string nets;
		for (auto& l : exch::lines(networks->getText().text())) { std::string t = trimStr(l); if (!t.empty()) nets += (nets.empty() ? "" : " ") + t; }
		w["mynetworks"] = nets.empty() ? "127.0.0.0/8" : nets;
		w["smtpd_relay_restrictions"] = std::string("permit_mynetworks ") + (relaySasl->getCheck() ? "permit_sasl_authenticated " : "") +
		                                "defer_unauth_destination";
		w["message_size_limit"] = limitSize->getCheck() ? std::to_string((long)sizeKB->getValue() * 1024) : "0";
		w["smtpd_recipient_limit"] = std::to_string(rcptLimit->getValue());
		std::string b = trimStr(bounceCopy->getText().text());
		std::string nc = str("notify_classes"), ncNew;
		for (auto& c : exch::lines([&]{ std::string t; for (char ch : nc) t += (ch == ',' || ch == ' ') ? '\n' : ch; return t; }()))
			if (!trimStr(c).empty() && trimStr(c) != "bounce") ncNew += (ncNew.empty() ? "" : ", ") + trimStr(c);
		if (!b.empty()) { ncNew = ncNew.empty() ? "bounce" : ncNew + ", bounce"; w["bounce_notice_recipient"] = b; }
		if (ncNew.empty()) ncNew = "resource, software";
		w["notify_classes"] = ncNew;
		w["minimal_backoff_time"] = std::to_string(firstRetry->getValue()) + "m";
		w["maximal_backoff_time"] = std::to_string(std::max(firstRetry->getValue(), maxRetry->getValue())) + "m";
		w["delay_warning_time"] = std::to_string(delayHours->getValue()) + "h";
		w["maximal_queue_lifetime"] = std::to_string(expireDays->getValue()) + "d";
		w["hopcount_limit"] = std::to_string(hops->getValue());
		w["myhostname"] = trimStr(fqdnField->getText().text());
		w["relayhost"] = trimStr(smarthost->getText().text());
		std::map<std::string, std::string> diff;
		static const std::set<std::string> times = { "smtpd_timeout", "minimal_backoff_time", "maximal_backoff_time",
		                                             "delay_warning_time", "maximal_queue_lifetime" };
		for (auto& kv : w) {
			std::string o = str(kv.first.c_str());
			if (o == kv.second) continue;
			// "300s" und "5m" sind dasselbe
			if (times.count(kv.first) && excore::timeValue(o, 's') == excore::timeValue(kv.second, 's')) continue;
			diff[kv.first] = kv.second;
		}
		return diff;
	}
	virtual ~SmtpPropsDialog() {}
};
FXDEFMAP(SmtpPropsDialog) SmtpPropsDialogMap[] = { FXMAPFUNC(SEL_COMMAND, SmtpPropsDialog::ID_OK, SmtpPropsDialog::onOk) };
FXIMPLEMENT(SmtpPropsDialog, FXDialogBox, SmtpPropsDialogMap, ARRAYNUMBER(SmtpPropsDialogMap))

// ---------------------------------------------------------------------
// Eigenschaften von Virtueller Standardserver für POP3/IMAP4 (Dovecot)
// Texte nach exadmin.dll, Dialoge 21760/21761.
// ---------------------------------------------------------------------
class ProtoPropsDialog : public FXDialogBox {
	FXDECLARE(ProtoPropsDialog)
private:
	FXCheckButton *enabledCheck = nullptr, *tlsOnly = nullptr;
	FXLabel* certLabel = nullptr;
	bool renewCert = false;
protected:
	ProtoPropsDialog() {}
public:
	enum { ID_OK = FXDialogBox::ID_LAST, ID_RENEW };
	ProtoPropsDialog(FXWindow* owner, FXIcon* icon, const std::string& proto, bool enabled, bool cleartextOnlyTls,
	                 const exch::AdInfo& ad)
		: FXDialogBox(owner, ("Eigenschaften von Virtueller Standardserver für " + proto).c_str(),
		              DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,440,0) {
		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 8,8,8,8, 0,8);
		FXTabBook* tabs = new FXTabBook(main, NULL, 0, LAYOUT_FILL_X | LAYOUT_FILL_Y);
		FXVerticalFrame* p = exTab(tabs, "Allgemein");
		exPageHead(p, icon, ("Virtueller Standardserver für " + proto).c_str());
		enabledCheck = new FXCheckButton(p, "&Protokoll aktivieren");
		enabledCheck->setCheck(enabled);
		FXGroupBox* g = new FXGroupBox(p, "Identifikation des virtuellen Servers", GROUPBOX_TITLE_LEFT | FRAME_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 8,8,6,8, 0,4);
		FXMatrix* m = new FXMatrix(g, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 12,4);
		new FXLabel(m, "IP-Adresse:", NULL, JUSTIFY_LEFT);
		new FXLabel(m, "(Alle nicht zugewiesen)", NULL, JUSTIFY_LEFT);
		new FXLabel(m, "TCP-Anschluss:", NULL, JUSTIFY_LEFT);
		new FXLabel(m, proto == "POP3" ? "110" : "143", NULL, JUSTIFY_LEFT);
		new FXLabel(m, "SSL-Anschluss:", NULL, JUSTIFY_LEFT);
		new FXLabel(m, proto == "POP3" ? "995" : "993", NULL, JUSTIFY_LEFT);
		(new FXLabel(p, "Der Dienst dahinter ist Dovecot (gemeinsam für POP3 und IMAP4).", NULL, JUSTIFY_LEFT))
			->setTextColor(FXRGB(96,96,96));

		p = exTab(tabs, "Zugriff");
		g = new FXGroupBox(p, "Authentifizierung", GROUPBOX_TITLE_LEFT | FRAME_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 8,8,6,8, 0,4);
		new FXLabel(g, ("Standardauthentifizierung mit dem Active Directory-Konto\n(" + ad.netbios +
		                "\\Benutzer bzw. Benutzer@" + ad.dnsDomain + ")").c_str(), NULL, JUSTIFY_LEFT);
		tlsOnly = new FXCheckButton(g, "&Klartextanmeldung nur über eine verschlüsselte Verbindung (TLS)");
		tlsOnly->setCheck(cleartextOnlyTls);
		(new FXLabel(g, "Diese Einstellung gilt für POP3 und IMAP4 gemeinsam.", NULL, JUSTIFY_LEFT))->setTextColor(FXRGB(96,96,96));
		g = new FXGroupBox(p, "Sichere Kommunikation", GROUPBOX_TITLE_LEFT | FRAME_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 8,8,6,8, 0,4);
		certLabel = new FXLabel(g, "/etc/ice2k/exchange/mail.crt", NULL, JUSTIFY_LEFT);
		new FXButton(g, "Zertifikat &neu ausstellen", NULL, this, ID_RENEW, EX_BTN | LAYOUT_RIGHT, 0,0,0,0, 10,10,3,3);
		exOkCancel(this, main, ID_OK);
	}
	long onOk(FXObject*, FXSelector, void*) { return handle(this, FXSEL(SEL_COMMAND, ID_ACCEPT), NULL); }
	long onRenew(FXObject*, FXSelector, void*) {
		renewCert = true;
		certLabel->setText("/etc/ice2k/exchange/mail.crt (wird mit OK neu ausgestellt)");
		return 1;
	}
	bool enabled() const { return enabledCheck->getCheck(); }
	bool cleartextOnlyTls() const { return tlsOnly->getCheck(); }
	bool renew() const { return renewCert; }
	virtual ~ProtoPropsDialog() {}
};
FXDEFMAP(ProtoPropsDialog) ProtoPropsDialogMap[] = {
	FXMAPFUNC(SEL_COMMAND, ProtoPropsDialog::ID_OK, ProtoPropsDialog::onOk),
	FXMAPFUNC(SEL_COMMAND, ProtoPropsDialog::ID_RENEW, ProtoPropsDialog::onRenew),
};
FXIMPLEMENT(ProtoPropsDialog, FXDialogBox, ProtoPropsDialogMap, ARRAYNUMBER(ProtoPropsDialogMap))

// ---------------------------------------------------------------------
// Eine Zeile eingeben (Adressvorlage, Name ...)
// ---------------------------------------------------------------------
class LineInputDialog : public FXDialogBox {
	FXDECLARE(LineInputDialog)
private:
	FXTextField* field = nullptr;
protected:
	LineInputDialog() {}
public:
	LineInputDialog(FXWindow* owner, const FXString& title, const FXString& label, const FXString& value, const FXString& hint)
		: FXDialogBox(owner, title, DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,420,0) {
		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 12,12,12,12, 0,6);
		FXHorizontalFrame* row = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 8,0);
		new FXLabel(row, label, NULL, LAYOUT_CENTER_Y);
		field = new FXTextField(row, 30, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
		field->setText(value);
		if (!hint.empty()) (new FXLabel(main, hint, NULL, JUSTIFY_LEFT))->setTextColor(FXRGB(96,96,96));
		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,6,0, 6,0);
		new FXFrame(btnf, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
		new FXButton(btnf, "OK", NULL, this, FXDialogBox::ID_ACCEPT, EX_BTN | BUTTON_DEFAULT | BUTTON_INITIAL | LAYOUT_FIX_WIDTH, 0,0,80,0, 4,4,3,3);
		new FXButton(btnf, "Abbrechen", NULL, this, FXDialogBox::ID_CANCEL, EX_BTN | LAYOUT_FIX_WIDTH, 0,0,80,0, 4,4,3,3);
	}
	std::string value() const { return trimStr(field->getText().text()); }
	virtual ~LineInputDialog() {}
};
FXIMPLEMENT(LineInputDialog, FXDialogBox, NULL, 0)

// ---------------------------------------------------------------------
// Eigenschaften einer Empfängerrichtlinie
// ---------------------------------------------------------------------
class PolicyDialog : public FXDialogBox {
	FXDECLARE(PolicyDialog)
private:
	exch::Policy pol;
	std::vector<std::string> otherNames;
	FXTextField *nameField = nullptr, *groupField = nullptr;
	FXint filterMode = 0;
	FXDataTarget filterTarget;
	FXIconList* list = nullptr;
	FXIcon* icon = nullptr;
	void refill() {
		list->clearItems();
		for (auto& a : pol.addresses) {
			exch::Proxy px; px.type = a.type; px.address = a.address; px.primary = a.primary;
			list->appendItem(FXString(a.primary ? (a.type).c_str() : exch::lower(a.type).c_str()) + "\t" + a.address.c_str(), icon, icon);
		}
	}
protected:
	PolicyDialog() {}
public:
	enum { ID_OK = FXDialogBox::ID_LAST, ID_NEW, ID_EDIT, ID_REMOVE, ID_PRIMARY };
	PolicyDialog(FXWindow* owner, FXIcon* ic, const exch::Policy& p, const std::vector<std::string>& others)
		: FXDialogBox(owner, ("Eigenschaften von " + (p.name.empty() ? std::string("Neue Richtlinie") : p.name)).c_str(),
		              DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,460,420),
		  pol(p), otherNames(others), filterTarget(filterMode), icon(ic) {
		filterMode = pol.group.empty() ? 0 : 1;
		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 8,8,8,8, 0,8);
		FXTabBook* tabs = new FXTabBook(main, NULL, 0, LAYOUT_FILL_X | LAYOUT_FILL_Y);

		FXVerticalFrame* g = exTab(tabs, "Allgemein");
		FXHorizontalFrame* row = new FXHorizontalFrame(g, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,4, 12,0);
		new FXLabel(row, FXString::null, icon, LAYOUT_CENTER_Y);
		nameField = new FXTextField(row, 30, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_CENTER_Y);
		nameField->setText(pol.name.c_str());
		new FXHorizontalSeparator(g, SEPARATOR_GROOVE | LAYOUT_FILL_X);
		new FXLabel(g, "Filterregeln -- für wen diese Richtlinie gilt:", NULL, JUSTIFY_LEFT);
		FXRadioButton* r1 = new FXRadioButton(g, "&Alle Postfächer", &filterTarget, FXDataTarget::ID_OPTION + 0);
		FXRadioButton* r2 = new FXRadioButton(g, "&Mitglieder der Gruppe:", &filterTarget, FXDataTarget::ID_OPTION + 1);
		groupField = new FXTextField(g, 30, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X, 0,0,0,0, 20,2,2,2);
		groupField->setText(pol.group.c_str());
		if (pol.isDefault()) {
			nameField->disable(); r1->disable(); r2->disable(); groupField->disable();
			new FXLabel(g, "Die Standardrichtlinie gilt für alle Postfächer, für die keine andere\n"
			               "Richtlinie zutrifft. Sie hat immer die niedrigste Priorität.", NULL, JUSTIFY_LEFT);
		}

		FXVerticalFrame* e = exTab(tabs, "E-Mail-Adressen");
		// Texte nach exadmin.dll, Dialog 4014
		new FXLabel(e, "Zu jedem E-Mail-Adresstyp gibt es eine Standardantwortadresse. Um diese\n"
		               "Standardeinstellung zu ändern, wählen Sie einen Eintrag in der Liste aus\n"
		               "und klicken dann auf 'Hauptadresse'.", NULL, JUSTIFY_LEFT);
		new FXLabel(e, "&Erstellungsregeln für E-Mail-Adressen:", NULL, JUSTIFY_LEFT);
		FXPacker* lf = new FXPacker(e, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
		list = new FXIconList(lf, NULL, 0, ICONLIST_DETAILED | ICONLIST_BROWSESELECT | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		list->appendHeader("Typ", NULL, 70);
		list->appendHeader("Adresse", NULL, 300);
		FXHorizontalFrame* b = new FXHorizontalFrame(e, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 4,0);
		new FXButton(b, "&Neu...", NULL, this, ID_NEW, EX_BTN, 0,0,0,0, 8,8,2,2);
		new FXButton(b, "Bea&rbeiten...", NULL, this, ID_EDIT, EX_BTN, 0,0,0,0, 8,8,2,2);
		new FXButton(b, "&Entfernen", NULL, this, ID_REMOVE, EX_BTN, 0,0,0,0, 8,8,2,2);
		new FXButton(b, "&Hauptadresse", NULL, this, ID_PRIMARY, EX_BTN | LAYOUT_RIGHT, 0,0,0,0, 8,8,2,2);
		refill();
		exOkCancel(this, main, ID_OK);
	}
	static const char* hint() {
		return "@domäne = Alias (Windows-Benutzername), %g = Vorname, %s = Nachname,\n"
		       "%1g = erster Buchstabe des Vornamens. Beispiel: %g.%s@firma.de";
	}
	bool validTemplate(const std::string& t) {
		exch::UserFields u{ "alias", "Vorname", "Nachname", "Anzeige" };
		if (!exch::validSmtp(exch::expandTemplate(t, u))) {
			ice2kui::error(this, MBOX_OK, "SMTP-Adressvorlage", "Die Adressvorlage \"%s\" ist ungültig.", t.c_str());
			return false;
		}
		return true;
	}
	long onNew(FXObject*, FXSelector, void*) {
		LineInputDialog d(this, "SMTP-Adressvorlage", "&E-Mail-Adresse:", "@", hint());
		if (!d.execute(PLACEMENT_OWNER) || !validTemplate(d.value())) return 1;
		exch::AddressTemplate a;
		a.address = d.value();
		a.primary = pol.addresses.empty();
		pol.addresses.push_back(a);
		refill();
		return 1;
	}
	long onEdit(FXObject*, FXSelector, void*) {
		int i = list->getCurrentItem();
		if (i < 0 || i >= (int)pol.addresses.size()) return 1;
		LineInputDialog d(this, "SMTP-Adressvorlage", "&E-Mail-Adresse:", pol.addresses[i].address.c_str(), hint());
		if (!d.execute(PLACEMENT_OWNER) || !validTemplate(d.value())) return 1;
		pol.addresses[i].address = d.value();
		refill();
		return 1;
	}
	long onRemove(FXObject*, FXSelector, void*) {
		int i = list->getCurrentItem();
		if (i < 0 || i >= (int)pol.addresses.size()) return 1;
		if (pol.addresses[i].primary) {
			ice2kui::error(this, MBOX_OK, "Empfängerrichtlinie", "Die Hauptadresse kann nicht entfernt werden. Legen Sie zuerst\neine andere Adresse als Hauptadresse fest.");
			return 1;
		}
		pol.addresses.erase(pol.addresses.begin() + i);
		refill();
		return 1;
	}
	long onPrimary(FXObject*, FXSelector, void*) {
		int i = list->getCurrentItem();
		if (i < 0 || i >= (int)pol.addresses.size()) return 1;
		for (auto& a : pol.addresses) if (a.type == pol.addresses[i].type) a.primary = false;
		pol.addresses[i].primary = true;
		refill();
		return 1;
	}
	long onOk(FXObject*, FXSelector, void*) {
		std::string n = trimStr(nameField->getText().text());
		if (n.empty() || n.find_first_of("[]") != std::string::npos) {
			ice2kui::error(this, MBOX_OK, "Empfängerrichtlinie", "Geben Sie einen Namen ohne eckige Klammern ein.");
			return 1;
		}
		if (!pol.isDefault() && (n == "Default Policy" || std::find(otherNames.begin(), otherNames.end(), n) != otherNames.end())) {
			ice2kui::error(this, MBOX_OK, "Empfängerrichtlinie", "Eine Empfängerrichtlinie mit dem Namen \"%s\" ist bereits vorhanden.", n.c_str());
			return 1;
		}
		if (filterMode == 1 && trimStr(groupField->getText().text()).empty()) {
			ice2kui::error(this, MBOX_OK, "Empfängerrichtlinie", "Geben Sie den Namen der Gruppe an.");
			return 1;
		}
		bool primary = false;
		for (auto& a : pol.addresses) if (a.type == "SMTP" && a.primary) primary = true;
		if (!primary) {
			ice2kui::error(this, MBOX_OK, "Empfängerrichtlinie", "Die Richtlinie braucht eine SMTP-Hauptadresse (Reiter \"E-Mail-Adressen\").");
			return 1;
		}
		return handle(this, FXSEL(SEL_COMMAND, ID_ACCEPT), NULL);
	}
	exch::Policy result() const {
		exch::Policy r = pol;
		if (!pol.isDefault()) {
			r.name = trimStr(nameField->getText().text());
			r.group = filterMode == 1 ? trimStr(groupField->getText().text()) : "";
		}
		return r;
	}
	virtual ~PolicyDialog() {}
};
FXDEFMAP(PolicyDialog) PolicyDialogMap[] = {
	FXMAPFUNC(SEL_COMMAND, PolicyDialog::ID_OK, PolicyDialog::onOk),
	FXMAPFUNC(SEL_COMMAND, PolicyDialog::ID_NEW, PolicyDialog::onNew),
	FXMAPFUNC(SEL_COMMAND, PolicyDialog::ID_EDIT, PolicyDialog::onEdit),
	FXMAPFUNC(SEL_COMMAND, PolicyDialog::ID_REMOVE, PolicyDialog::onRemove),
	FXMAPFUNC(SEL_COMMAND, PolicyDialog::ID_PRIMARY, PolicyDialog::onPrimary),
};
FXIMPLEMENT(PolicyDialog, FXDialogBox, PolicyDialogMap, ARRAYNUMBER(PolicyDialogMap))
