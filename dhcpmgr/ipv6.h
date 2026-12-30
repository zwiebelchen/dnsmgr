// ipv6.h -- Knoten "IPv6" im DHCP-Manager, nach dhcpsnap.dll aus Windows
// Server 2008 R2 (Dialoge 65100 bis 65171). Die Kea-Konfiguration liest und
// schreibt keaops.py; hier stehen nur Anzeige und Eingabe.
#pragma once
#include "../common/ui/wizard2k.h"
#include <ctime>
#include <map>

namespace dhcp6 {
using namespace ice2kui;
using dhcp::str;

inline json::object g_state;               // letzter Stand von "v6-status"
inline bool g_read = false;
inline std::vector<std::string> g_changed; // was sich beim Schreiben ergeben hat

inline bool on(const char* k) { auto* v = g_state.if_contains(k); return v && v->is_bool() && v->as_bool(); }
inline bool installed() { return on("installed"); }
inline const json::array& list(const json::object& o, const char* k) {
	static const json::array none;
	auto* v = o.if_contains(k);
	return v && v->is_array() ? v->as_array() : none;
}
inline std::string num(const json::object& o, const char* k) { auto* v = o.if_contains(k); return v ? (v->is_string() ? std::string(v->as_string().c_str()) : json::serialize(*v)) : ""; }
inline std::string option(const json::object& scope, const char* name) {
	for (auto& v : list(scope, "option-data")) if (v.is_object() && str(v.as_object(), "name") == name) return str(v.as_object(), "data");
	return "";
}
inline std::string span(long s) { return std::to_string(s / 86400) + " Tage " + std::to_string(s % 86400 / 3600) + " Stunden " + std::to_string(s % 3600 / 60) + " Minuten"; }
inline bool load(FXWindow* w) {
	json::object s;
	if (!keaWorker(w, { "v6-status" }, s)) { g_state = {}; g_read = false; return false; }
	g_state = std::move(s);
	return g_read = true;
}
inline bool ask(FXWindow* w, const char* t) { return question(w, MBOX_YES_NO, "DHCP", "%s", t) == MBOX_CLICKED_YES; }

// Kea übernimmt Änderungen an DHCPv6 nur im angehaltenen Zustand. Läuft der
// Dienst, wird er dafür kurz beendet und danach wieder gestartet.
inline bool change(FXWindow* w, std::vector<FXString> args) {
	auto call = [&](std::vector<FXString> a) {
		a.insert(a.begin() + 1, fx(str(g_state, "revision")));
		json::object r;
		if (!keaWorker(w, a, r)) return false;
		if (r.if_contains("installed")) g_state = std::move(r);
		return true;
	};
	const bool running = on("running");
	if (running && !ask(w, "Der DHCPv6-Dienst wird dafür kurz angehalten. Möchten Sie den Vorgang fortsetzen?")) return false;
	w->getApp()->beginWaitCursor();
	bool ok = !running || call({ "v6-service", "stop" });
	if (ok) {
		ok = call(args);
		if (running && !call({ "v6-service", "start" })) { load(w); ok = false; }
	}
	w->getApp()->endWaitCursor();
	return ok;
}
inline bool service(FXWindow* w, const char* verb) {
	json::object r;
	w->getApp()->beginWaitCursor();
	const bool ok = keaWorker(w, { "v6-service", fx(str(g_state, "revision")), verb }, r);
	w->getApp()->endWaitCursor();
	if (ok) g_state = std::move(r);
	return ok;
}
inline bool install(FXWindow* w) {
	if (!ask(w, "Der DHCPv6-Dienst (Kea) ist auf diesem Server nicht installiert. Möchten Sie ihn jetzt installieren?")) return false;
	json::object plan, r;
	w->getApp()->beginWaitCursor();
	const bool ok = keaWorker(w, { "v6-install-plan" }, plan) && keaWorker(w, { "v6-install", fx(str(plan, "revision")) }, r);
	w->getApp()->endWaitCursor();
	if (ok) g_state = std::move(r);
	return ok;
}

// Tage, Stunden, Minuten
struct Span {
	FXTextField *d, *h, *m;
	void build(FXComposite* p, const char* title, long s) {
		FXVerticalFrame* g = group(p, title);
		FXMatrix* x = new FXMatrix(g, 3, MATRIX_BY_COLUMNS, 0,0,0,0, 0,0,0,0, 14,2);
		label(x, "&Tage:"); label(x, "&Stunden:"); label(x, "&Minuten:");
		d = field(x, std::to_string(s / 86400), 5); h = field(x, std::to_string(s % 86400 / 3600), 5); m = field(x, std::to_string(s % 3600 / 60), 5);
	}
	long get() const { return atol(d->getText().text()) * 86400 + atol(h->getText().text()) * 3600 + atol(m->getText().text()) * 60; }
};

// Bereichserstellungs-Assistent (65107, 65100, 65103, 65101, 65102)
inline bool newScope(FXWindow* owner) {
	Wizard w(owner, "Bereichserstellungs-Assistent", resico_dhcp_wizard, resico_dhcp_head);
	w.pending = true;
	w.outer("Willkommen", "Dieser Assistent unterstützt Sie beim Einrichten eines Bereichs\nzum Verteilen von IPv6-Adressen an Computer im Netzwerk.\n\nKlicken Sie auf \"Weiter\", um den Vorgang fortzusetzen.");
	auto line = [](FXComposite* p, const char* t, const char* v, FXint cols) { FXHorizontalFrame* r = row(p); label(r, t, 150); return field(r, v, cols); };

	FXVerticalFrame* p = w.inner("Bereichspräfix", "Zum Erstellen des Bereichs müssen Sie ein Präfix angeben.");
	text(p, "Geben Sie das IPv6-Präfix für die vom Bereich verteilten\nAdressen ein, zum Beispiel 2001:db8:1::/64.");
	FXTextField* prefix = line(p, "&Präfix:", "", 30);
	w.leave([&] {
		if (trimmed(prefix->getText()).find('/') == std::string::npos) return w.fail("Geben Sie das Präfix mit seiner Länge ein, zum Beispiel 2001:db8:1::/64.");
		return true;
	}, prefix);

	p = w.inner("Adresspool", "Aus diesen Adressen wählt der Server aus.");
	text(p, "Geben Sie die erste und die letzte Adresse ein, die der Server\nverteilen darf. Adressen für Reservierungen müssen außerhalb liegen.");
	FXTextField* first = line(p, "&Start-IPv6-Adresse:", "", 30);
	FXTextField* last = line(p, "&End-IPv6-Adresse:", "", 30);
	text(p, "Sollen nachgeschaltete Router eigene Präfixe bekommen, geben Sie\nauch einen Präfixpool ein. Er muss außerhalb des Bereichs liegen.");
	FXTextField* pd = line(p, "P&räfixpool:", "", 30);
	FXTextField* len = line(p, "&Delegierte Präfixlänge:", "", 5);
	w.entering([&] {
		// Vorschlag: ::1000 bis ::ffff im Präfix
		const std::string n = trimmed(prefix->getText());
		const std::string base = n.substr(0, n.find('/'));
		if (first->getText().empty() && last->getText().empty() && pd->getText().empty() && base.size() > 2 && base.compare(base.size() - 2, 2, "::") == 0) { first->setText(fx(base + "1000")); last->setText(fx(base + "ffff")); }
	});
	w.leave([&] {
		if (first->getText().empty() != last->getText().empty() || (first->getText().empty() && pd->getText().empty())) return w.fail("Geben Sie Start- und Endadresse ein oder einen Präfixpool.");
		if (pd->getText().empty() != len->getText().empty()) return w.fail("Geben Sie Präfixpool und delegierte Präfixlänge zusammen ein.");
		return true;
	}, first);

	p = w.inner("Bereichslease", "Wie lange ein Client eine IPv6-Adresse aus diesem Bereich verwenden kann.");
	text(p, "Die Leasedauer sollte normalerweise mit der durchschnittlichen Zeit\nübereinstimmen, die der Computer mit dem gleichen physikalischen Netzwerk verbunden ist.");
	Span valid;
	valid.build(p, "Gültigkeitsdauer", 12 * 86400);
	text(p, "Die bevorzugte Gültigkeitsdauer ist die Hälfte davon.");
	w.leave([&] { return valid.get() >= 60 && valid.get() <= 31536000 ? true : w.fail("Die Gültigkeitsdauer muss zwischen einer Minute und 365 Tagen liegen."); });

	p = w.inner("Domänenname und DNS-Server", "Mit diesen Angaben lösen die Clients Namen auf.");
	FXTextField* dns = line(p, "&DNS-Server:", "", 36);
	FXTextField* search = line(p, "D&omänensuchliste:", "", 36);
	text(p, "Mehrere Einträge mit Komma trennen.\n\nEin Standardgateway verteilt DHCPv6 nicht. Das machen die Router mit\nRouterankündigungen (Router Advertisements).");

	FXVerticalFrame* end = w.outer("Fertigstellen des Assistenten", "Die Bereichszusammenfassung lautet wie folgt:");
	FXLabel* sum = text(end, " ");
	sum->setBackColor(FXRGB(255, 255, 255));
	w.entering([&] {
		std::string s = "Präfix: " + trimmed(prefix->getText());
		if (!first->getText().empty()) s += "\nAdressen: " + trimmed(first->getText()) + " bis\n   " + trimmed(last->getText());
		if (!pd->getText().empty()) s += "\nPräfixpool: " + trimmed(pd->getText()) + ", delegiert /" + trimmed(len->getText());
		s += "\nGültigkeitsdauer: " + span(valid.get()) + "\nBevorzugte Gültigkeitsdauer:\n   " + span(valid.get() / 2);
		sum->setText(fx(s + "\n\nKlicken Sie auf \"Fertig stellen\", um den Vorgang\nabzuschließen."));
	});
	w.leave([&] {
		std::vector<FXString> a = { "v6-add" };
		for (FXTextField* f : { prefix, first, last, pd, len, dns, search }) a.push_back(fx(trimmed(f->getText())));
		a.push_back(fx(std::to_string(valid.get())));
		return change(&w, a);
	});
	return w.execute(PLACEMENT_OWNER) != 0;
}

// Eigenschaften eines Bereichs (65162, 65163) samt DNS-Optionen
inline bool scopeProps(FXWindow* owner, const json::object& s, int page) {
	Dlg d(owner, fx("Eigenschaften von Bereich [" + str(s, "subnet") + "]"));
	FXHorizontalFrame* b = d.buttons();
	FXTabBook* t = new FXTabBook(&d, NULL, 0, TABBOOK_NORMAL | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	auto tab = [&](const char* n) { new FXTabItem(t, n, NULL, TAB_TOP_NORMAL, 0,0,0,0, 8,8,2,2); return new FXVerticalFrame(t, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10, 0,6); };
	FXVerticalFrame* p = tab("Allgemein");
	FXMatrix* m = new FXMatrix(p, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 10,6);
	label(m, "Präfix:"); label(m, fx(str(s, "subnet")));
	for (auto& x : list(s, "pools")) {
		const std::string r = str(x.as_object(), "pool");
		const size_t c = r.find('-');
		label(m, "Start:"); label(m, fx(trimmed(fx(r.substr(0, c)))));
		if (c != std::string::npos) { label(m, "Ende:"); label(m, fx(trimmed(fx(r.substr(c + 1))))); }
	}
	for (auto& x : list(s, "pd-pools")) {
		auto& o = x.as_object();
		label(m, "Präfixpool:"); label(m, fx(str(o, "prefix") + "/" + num(o, "prefix-len") + ", delegiert /" + num(o, "delegated-len")));
	}
	p = tab("Lease");
	text(p, "Die Leasedauer bestimmt, für wie lange ein Client eine IPv6-Adresse\naus diesem Bereich verwenden kann.");
	Span valid;
	valid.build(p, "Gültigkeitsdauer", s.if_contains("valid-lifetime") ? atol(num(s, "valid-lifetime").c_str()) : 86400);
	text(p, "Die bevorzugte Gültigkeitsdauer ist die Hälfte davon.");
	p = tab("Optionen");
	text(p, "Mehrere Einträge mit Komma trennen.");
	text(p, "00023 &DNS-Server:");       FXTextField* dns = field(p, option(s, "dns-servers"), 44);
	text(p, "00024 D&omänensuchliste:"); FXTextField* search = field(p, option(s, "domain-search"), 44);
	t->setCurrent(page);
	const long before = valid.get();
	auto save = [&] {
		if (trimmed(dns->getText()) == option(s, "dns-servers") && trimmed(search->getText()) == option(s, "domain-search") && valid.get() == before) return true;
		return change(&d, { "v6-options", fx(num(s, "id")), fx(trimmed(dns->getText())), fx(trimmed(search->getText())), fx(std::to_string(valid.get())) });
	};
	d.button(b, "OK", [&] { if (save()) d.finish(true); }, BUTTON_DEFAULT | BUTTON_INITIAL);
	d.button(b, "Abbrechen", [&] { d.finish(false); });
	return d.execute(PLACEMENT_OWNER) != 0;
}

// "Neue Reservierung" (65154)
inline bool newReservation(FXWindow* owner, const json::object& s) {
	Dlg d(owner, "Neue Reservierung");
	text(&d, fx("Geben Sie Informationen für einen reservierten Client innerhalb dieses\nBereichs mit Präfix an: " + str(s, "subnet")));
	FXMatrix* m = new FXMatrix(&d, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,4, 10,6);
	const std::string n = str(s, "subnet"), base = n.substr(0, n.find('/'));
	label(m, "&IPv6-Adresse:"); FXTextField* a = field(m, base, 40);
	label(m, "&DUID:");         FXTextField* u = field(m, "", 40);
	text(&d, "Die DUID zeigt unter Windows \"ipconfig /all\", unter Linux die Leaseliste.\nMehrere Zeichenpaare mit Doppelpunkt oder Bindestrich trennen.");
	bool any = false;
	FXHorizontalFrame* b = d.buttons();
	d.button(b, "&Hinzufügen", [&] {
		std::string id = trimmed(u->getText());
		for (char& c : id) if (c == '-') c = ':';
		if (change(&d, { "v6-reserve", fx(num(s, "id")), fx(id), fx(trimmed(a->getText())) })) { any = true; u->setText(""); a->setText(fx(base)); a->setFocus(); }
	}, BUTTON_DEFAULT | BUTTON_INITIAL);
	d.button(b, "&Schließen", [&] { d.finish(true); });
	d.execute(PLACEMENT_OWNER);
	return any;
}

// "Bindungen" (65170)
inline bool bindings(FXWindow* owner) {
	Dlg d(owner, "Bindungen");
	text(&d, "Wählen Sie die Verbindungen, die der DHCP-Server für Serverdienste für Clients unterstützt.\nJede braucht eine statische IPv6-Adresse.");
	text(&d, "&Verbindungen und Serverbindungen:");
	FXVerticalFrame* f = new FXVerticalFrame(&d, FIELD | LAYOUT_FILL_X, 0,0,0,0, 6,6,6,6, 0,2);
	f->setBackColor(d.getApp()->getBackColor());
	std::vector<FXCheckButton*> c;
	std::map<std::string, bool> bound;
	for (auto& v : list(g_state, "interfaces")) if (v.is_string()) { std::string n = v.as_string().c_str(); bound[n.substr(0, n.find('/'))] = true; }
	for (auto& v : list(g_state, "links")) {
		c.push_back(new FXCheckButton(f, v.as_string().c_str()));
		c.back()->setCheck(bound.count(v.as_string().c_str()) > 0);
		c.back()->setBackColor(d.getApp()->getBackColor());
	}
	d.okCancel([&] {
		std::string s;
		for (auto* x : c) if (x->getCheck()) s += (s.empty() ? "" : ",") + std::string(x->getText().text());
		if (s.empty()) return d.fail("Wählen Sie mindestens eine Verbindung aus.");
		return change(&d, { "v6-interfaces", fx(s) });
	});
	return d.execute(PLACEMENT_OWNER) != 0;
}

struct Lease { std::string address, duid, type; long expire = 0; };
// Die Leasedatei ist ein fortlaufendes Protokoll: Je Adresse zählt der letzte Eintrag
inline std::vector<Lease> leases(FXWindow* w, const std::string& id) {
	json::object r;
	std::vector<Lease> out;
	if (!keaWorker(w, { "v6-history" }, r)) return out;
	std::map<std::string, json::object> latest;
	for (auto& v : list(r, "records")) latest[str(v.as_object(), "address")] = v.as_object();
	for (auto& kv : latest) {
		const json::object& o = kv.second;
		Lease l;
		l.expire = atol(str(o, "expire").c_str());
		if (str(o, "subnet_id") != id || l.expire <= time(NULL) || str(o, "valid_lifetime") == "0") continue;
		l.type = str(o, "lease_type") == "2" ? "Präfix (IA_PD)" : str(o, "state") == "1" ? "Wird bereits verwendet" : "Adresse (IANA)";
		l.address = kv.first + (str(o, "lease_type") == "2" ? "/" + str(o, "prefix_len") : "");
		l.duid = str(o, "duid");
		out.push_back(l);
	}
	return out;
}
}
