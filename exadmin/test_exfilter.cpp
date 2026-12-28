// Reine Tests für Filter, Warteschlangen und abfragebasierte Gruppen
#include "excore.h"
#include "../common/exchange/dynlist.h"
#include <iostream>
#include <regex.h>
static int bad = 0, n = 0;
#define OK(x) do { n++; if (!(x)) { bad++; std::cout << "FEHLER Zeile " << __LINE__ << ": " #x "\n"; } } while (0)

// Wendet eine Tabelle wie Postfix (regexp:) an
static std::string look(const std::string& table, const std::string& key) {
	for (auto& l : exch::lines(table)) {
		if (l.empty() || l[0] != '/') continue;
		size_t e = l.rfind("/ ");
		regex_t r;
		if (regcomp(&r, l.substr(1, e - 1).c_str(), REG_EXTENDED | REG_ICASE | REG_NOSUB)) return "KAPUTT";
		bool hit = regexec(&r, key.c_str(), 0, nullptr, 0) == 0;
		regfree(&r);
		if (hit) return l.substr(e + 2);
	}
	return "";
}

int main() {
	using namespace excore;
	FilterConfig c;
	c.senders = { "Boese@spam.example", "@werbung.example", "*@*.kette.example", "a+b@x.example" };
	c.recipients = { "alt@firma.example" };
	c.blocklists = { { "Spamhaus", "zen.spamhaus.org", "" }, { "Eigene", "bl.example", "127.0.0.2" } };
	c.exceptions = { "postmaster@firma.example" };
	c.accept = { "192.0.2.0/24" }; c.deny = { "198.51.100.7", "2001:db8::/32" };
	OK(renderFilterFiles(c).restrictions.empty());           // erst der virtuelle Server wendet sie an
	c.useSender = c.useRecipient = c.useConnection = c.blankSender = true;
	FilterFiles f = renderFilterFiles(c);
	OK(look(f.sender, "boese@spam.example").compare(0, 3, "521") == 0);
	OK(look(f.sender, "gut@spam.example").empty());
	OK(look(f.sender, "x.boese@spam.example").empty());
	OK(!look(f.sender, "irgendwer@werbung.example").empty());
	OK(look(f.sender, "x@sub.werbung.example").empty());
	OK(look(f.sender, "x@werbungXexample").empty());
	OK(!look(f.sender, "x@a.b.kette.example").empty() && look(f.sender, "x@kette.example").empty());
	OK(!look(f.sender, "a+b@x.example").empty() && look(f.sender, "aab@x.example").empty());
	OK(!look(f.sender, "<>").empty());
	OK(look(f.recipient, "ALT@firma.example").compare(0, 6, "REJECT") == 0);
	OK(f.network.find("192.0.2.0/24 OK") < f.network.find("198.51.100.7 REJECT"));
	size_t a = f.restrictions.find("permit_sasl"), b = f.restrictions.find("cidr:"), d = f.restrictions.find("filter-sender"),
	       e = f.restrictions.find("filter-exceptions"), g = f.restrictions.find("reject_rbl_client zen.spamhaus.org reject_rbl_client bl.example=127.0.0.2");
	OK(a < b && b < d && d < e && e < g && g != std::string::npos);
	c.silent = true;
	OK(look(renderFilterFiles(c).sender, "boese@spam.example").compare(0, 7, "DISCARD") == 0);
	OK(renderFilter(parseFilter(renderFilter(c))) == renderFilter(c));
	OK(validNetwork("10.0.0.0/8") && !validNetwork("10.0.0.1/8") && validNetwork("10.0.0.1") && !validNetwork("10.0.0.0/33") &&
	   validNetwork("2001:db8::/32") && !validNetwork("firma") && !validNetwork("10.0.0.0/"));
	OK(validSenderEntry("@x.de") && validSenderEntry("*@*.x.de") && !validSenderEntry("x") && !validSenderEntry("a b@x.de"));

	std::vector<QueueItem> q(5);
	q[0] = { "deferred", "A1", "a@firma.example", "x@fern.example; y@fern.example; z@nah.example", "Timeout", 100, 50 };
	q[1] = { "deferred", "A2", "a@firma.example", "w@fern.example", "", 200, 40 };
	q[2] = { "hold", "A3", "a@firma.example", "w@fern.example", "", 1, 60 };
	q[3] = { "active", "A4", "", "a@extern.example", "", 1, 60 };
	q[4] = { "active", "A5", "x@y.example", "anna@Firma.example", "", 1, 60 };
	auto gs = groupQueue(q, { "firma.example" });
	auto find = [&](const char* name, const char* st) { for (auto& x : gs) if (x.name == name && x.state == st) return x; return QueueGroup(); };
	OK(find("fern.example", "Wiederholung").count == 2 && find("fern.example", "Wiederholung").size == 300 && find("fern.example", "Wiederholung").oldest == 40);
	OK(find("nah.example", "Wiederholung").count == 1 && find("fern.example", "Fixiert").count == 1);
	OK(find("DSN-Nachrichten mit ausstehender Übermittlung", "Aktiv").count == 1 && find("Lokale Übermittlung", "Aktiv").count == 1);

	int bits; std::string extra;
	for (int i = 1; i <= dynlist::ALL; i++) OK(dynlist::parseFilter(dynlist::buildFilter(i), bits, extra) && bits == i && extra.empty());
	OK(dynlist::parseFilter(dynlist::buildFilter(9, "(l=Essen)"), bits, extra) && bits == 9 && extra == "(l=Essen)");
	OK(!dynlist::parseFilter("(cn=*)", bits, extra));
	OK(dynlist::validFilter("(cn=a\\29b)") && !dynlist::validFilter("(cn=a)(b=c)") && !dynlist::validFilter("(cn=a") && !dynlist::validFilter("cn=a"));
	std::cout << n - bad << " von " << n << " Prüfungen bestanden\n";
	return bad != 0;
}
