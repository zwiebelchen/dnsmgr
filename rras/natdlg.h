// natdlg.h -- Dialoge der Adressübersetzung (siehe natcore.h)
#pragma once
#include "../common/ui/dlg.h"
#include "natcore.h"

namespace nat {

inline bool editPort(FXWindow* owner, const Config& c, Port& p, int self) {
	using namespace ice2kui;
	Dlg d(owner, self < 0 ? "Port hinzufügen" : "Port bearbeiten");
	FXTextField *text_, *port, *target, *tport, *publicAddress;
	FXCheckButton* hairpin;
	FXRadioButton *tcp, *udp, *here, *there;
	struct Known { const char *name, *proto, *port; };
	static const Known known[] = { { "Webserver (HTTP)", "tcp", "80" }, { "Sicherer Webserver (HTTPS)", "tcp", "443" }, { "Mailserver (SMTP)", "tcp", "25" }, { "Remotedesktop", "tcp", "3389" }, { "SSH", "tcp", "22" }, { "WireGuard", "udp", "51820" }, { "OpenVPN", "udp", "1194" } };
	d.okCancel([&] {
		Port n = p;
		n.text = trimmed(text_->getText()); n.port = trimmed(port->getText()); n.proto = tcp->getCheck() ? "tcp" : "udp";
		n.target = there->getCheck() ? trimmed(target->getText()) : ""; n.targetPort = there->getCheck() ? trimmed(tport->getText()) : "";
		n.publicAddress = trimmed(publicAddress->getText()); n.hairpin = there->getCheck() && hairpin->getCheck();
		if (there->getCheck() && n.target.empty()) return d.fail("Geben Sie die Adresse des Computers im privaten Netz ein.");
		if (!d.fail(problem(c, n, self))) return false;
		p = n;
		return true;
	});
	FXComboBox* combo = NULL;
	FXHorizontalFrame* r = row(&d);
	label(r, "&Dienst:", 130);
	combo = new FXComboBox(r, 30, NULL, 0, COMBOBOX_STATIC | FIELD);
	combo->appendItem("(eigene Angabe)");
	for (auto& k : known) combo->appendItem(k.name);
	combo->setNumVisible(combo->getNumItems());
	r = row(&d); label(r, "&Beschreibung:", 130); text_ = field(r, p.text, 32);
	r = row(&d); label(r, "&Protokoll:", 130); tcp = new FXRadioButton(r, "&TCP"); udp = new FXRadioButton(r, "&UDP");
	(p.proto == "udp" ? udp : tcp)->setCheck(TRUE);
	d.radios({ tcp, udp });
	r = row(&d); label(r, "&Eingehender Port:", 130); port = field(r, p.port, 12); label(r, "einzeln oder Bereich (5000-5010)");
	r = row(&d); label(r, "Öffentliche IPv4:", 130); publicAddress = field(r, p.publicAddress, 18); label(r, "leer: schnittstellenweit");
	FXVerticalFrame* g = ice2kui::group(&d, "Ziel");
	const bool pub = c.find(p.iface) && c.find(p.iface)->kind == PUBLIC;
	here = new FXRadioButton(g, "Dieser &Server (Port in der Basisfirewall öffnen)");
	there = new FXRadioButton(g, "&Computer im privaten Netz:");
	r = row(g); label(r, "Private &Adresse:", 110); target = field(r, p.target, 18); label(r, "P&ort:"); tport = field(r, p.targetPort, 7); label(r, "(leer: derselbe)");
	hairpin = new FXCheckButton(g, "Hairpin-NAT: auch aus privaten Netzen über diese öffentliche IPv4");
	hairpin->setCheck(p.hairpin);
	auto sync = [&] { setOn(r, there->getCheck()); setOn(hairpin, there->getCheck() && pub); };
	(pub && (self < 0 || !p.target.empty()) ? there : here)->setCheck(TRUE);
	d.radios({ here, there }, sync);
	sync();
	if (!pub) there->disable();
	combo->setTarget(d.on([&] {
		const int i = combo->getCurrentItem() - 1;
		if (i < 0) return;
		text_->setText(known[i].name); port->setText(known[i].port);
		tcp->setCheck(!strcmp(known[i].proto, "tcp")); udp->setCheck(!tcp->getCheck());
	}));
	d.focus(port);
	return d.execute(PLACEMENT_OWNER);
}

// Eigenschaften einer Schnittstelle: Art, Basisfirewall, Dienste und Ports
inline bool editIface(FXWindow* owner, Config& c, const std::string& name) {
	using namespace ice2kui;
	Config now = c;
	const bool fresh = !now.find(name);
	if (fresh) { Iface i; i.name = name; now.ifaces.push_back(i); }
	Iface* i = NULL;
	for (auto& x : now.ifaces) if (x.name == name) i = &x;
	Dlg d(owner, fx("Eigenschaften von " + name));
	FXRadioButton *priv, *pub, *fire;
	FXCheckButton* guard;
	FXTextField *poolFirst, *poolLast;
	mmc::List* list;
	std::vector<int> rows;             // Zeile -> Stelle in now.ports
	auto kind = [&] { return priv->getCheck() ? PRIVATE : fire->getCheck() ? FIREWALL : PUBLIC; };
	d.okCancel([&] {
		Config candidate = now;
		Iface* edited = nullptr;
		for (auto& x : candidate.ifaces) if (x.name == name) edited = &x;
		edited->kind = kind(); edited->firewall = guard->getCheck();
		edited->poolFirst = edited->kind == PUBLIC ? trimmed(poolFirst->getText()) : "";
		edited->poolLast = edited->kind == PUBLIC ? trimmed(poolLast->getText()) : "";
		if (!d.fail(poolProblem(*edited))) return false;
		if (edited->guarded() && !(c.find(name) && c.find(name)->guarded())) {
			bool ssh = false;
			for (auto& p : candidate.ports) ssh = ssh || (p.iface == name && p.on && p.target.empty() && p.proto == "tcp" && p.port == "22");
			if (!ssh) {
				const FXuint a = question(&d, MBOX_YES_NO_CANCEL, dialogTitle().text(), "Die Basisfirewall sperrt auf %s alle Verbindungen von außen, auch SSH.\nVerwalten Sie diesen Server über %s, verlieren Sie sonst den Zugriff.\n\nSoll SSH (TCP-Port 22) offen bleiben?", name.c_str(), name.c_str());
				if (a == MBOX_CLICKED_CANCEL) return false;
				if (a == MBOX_CLICKED_YES) { Port p; p.iface = name; p.port = "22"; p.text = "SSH"; if (!d.fail(problem(candidate, p))) return false; candidate.ports.push_back(p); }
			}
		}
		if (edited->kind == PRIVATE) for (size_t k = candidate.ports.size(); k-- > 0; ) { if (candidate.ports[k].iface == name) candidate.ports.erase(candidate.ports.begin() + k); }
		if (!d.fail(configProblem(candidate))) return false;
		now = candidate;
		return true;
	});
	FXVerticalFrame* g = ice2kui::group(&d, "Schnittstellentyp");
	priv = new FXRadioButton(g, "&Private Schnittstelle, mit dem privaten Netzwerk verbunden");
	pub = new FXRadioButton(g, "&Öffentliche Schnittstelle, mit dem Internet verbunden (NAT)");
	FXHorizontalFrame* sub = new FXHorizontalFrame(g, 0, 0,0,0,0, 20,0,0,0);
	guard = new FXCheckButton(sub, "Basis&firewall auf dieser Schnittstelle aktivieren");
	fire = new FXRadioButton(g, "&Nur Basisfirewall");
	guard->setCheck(i->firewall);
	(i->kind == PRIVATE ? priv : i->kind == FIREWALL ? fire : pub)->setCheck(TRUE);
	FXVerticalFrame* pool = ice2kui::group(&d, "Öffentlicher IPv4-Adresspool (SNAT)");
	text(pool, "Leer: dynamisches Masquerading. Die Adressen müssen bereits auf diesen Router geroutet sein.");
	FXHorizontalFrame* pr = row(pool); label(pr, "Erste Adresse:", 110); poolFirst = field(pr, i->poolFirst, 18);
	label(pr, "Letzte (optional):"); poolLast = field(pr, i->poolLast, 18);
	FXVerticalFrame* p = ice2kui::group(&d, "Dienste und Ports");
	text(p, "Verbindungen aus dem Internet an einen Computer im privaten Netz weiterleiten:");
	list = listBox(p, 130, { { "Beschreibung", 120 }, { "Port", 95 }, { "Öffentliche IPv4", 115 }, { "Ziel", 115 }, { "Hairpin", 55 }, { "Status", 45 } });
	auto fill = [&](int row) {
		list->clearItems(); rows.clear();
		for (size_t k = 0; k < now.ports.size(); k++) {
			const Port& q = now.ports[k];
			if (q.iface != name) continue;
			std::string P = q.proto == "udp" ? "UDP " : "TCP ";
			list->appendItem(fx(q.text + "\t" + P + q.port + "\t" + (q.publicAddress.empty() ? "*" : q.publicAddress) + "\t" + (q.target.empty() ? "dieser Server" : q.target + (q.targetPort.empty() ? "" : ":" + q.targetPort)) + "\t" + (q.hairpin ? "ja" : "nein") + "\t" + (q.on ? "an" : "aus")));
			rows.push_back((int)k);
		}
		if (row >= 0 && row < (int)rows.size()) list->selectRow(row);
	};
	auto edit = [&] { const int k = list->currentRow(); i->kind = kind(); if (k >= 0 && editPort(&d, now, now.ports[rows[k]], rows[k])) fill(k); };
	list->setTarget(d.on(edit, SEL_DOUBLECLICKED));
	FXHorizontalFrame* r = row(p);
	d.button(r, "&Hinzufügen...", [&] { Port q; q.iface = name; i->kind = kind(); if (editPort(&d, now, q, -1)) { now.ports.push_back(q); fill((int)rows.size()); } });
	d.button(r, "&Bearbeiten...", edit);
	d.button(r, "&Ein/Aus", [&] { const int k = list->currentRow(); if (k >= 0) { now.ports[rows[k]].on = !now.ports[rows[k]].on; fill(k); } });
	d.button(r, "Ent&fernen", [&] { const int k = list->currentRow(); if (k >= 0) { now.ports.erase(now.ports.begin() + rows[k]); fill(std::max(0, k - 1)); } });
	auto sync = [&] { setOn(p, !priv->getCheck()); setOn(pool, pub->getCheck()); if (pub->getCheck()) guard->enable(); else guard->disable(); };
	d.radios({ priv, pub, fire }, sync);
	fill(0);
	sync();
	if (!d.execute(PLACEMENT_OWNER)) return false;
	c = now;
	return true;
}

// Assistent "Internetverbindungsserver": Welche Schnittstelle führt ins Internet?
struct Choice { std::string name, address; };
inline bool chooseInternet(FXWindow* owner, const std::vector<Choice>& ifaces, const std::string& preferred, std::string& name, bool& firewall) {
	using namespace ice2kui;
	Dlg d(owner, "Internetverbindungsserver");
	mmc::List* list;
	FXCheckButton* guard;
	d.okCancel([&] {
		const int i = list->currentRow();
		if (i < 0) return d.fail("Wählen Sie die Schnittstelle, die mit dem Internet verbunden ist.");
		name = ifaces[i].name; firewall = guard->getCheck();
		return true;
	});
	text(&d, "Welche Schnittstelle ist mit dem Internet verbunden? Alle übrigen gelten als privates Netz.\nDessen Computer brauchen diesen Server als Standardgateway.");
	list = listBox(&d, 130, { { "Schnittstelle", 170 }, { "IP-Adresse", 200 } });
	int row = 0;
	for (size_t i = 0; i < ifaces.size(); i++) { list->appendItem(fx(ifaces[i].name + "\t" + ifaces[i].address)); if (ifaces[i].name == preferred) row = (int)i; }
	if (!ifaces.empty()) list->selectRow(row);
	guard = new FXCheckButton(&d, "&Basisfirewall: Verbindungen aus dem Internet zu diesem Server sperren");
	return d.execute(PLACEMENT_OWNER);
}

} // namespace nat
