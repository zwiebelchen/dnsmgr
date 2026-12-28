// setupcore.cpp -- siehe setupcore.h
#include "setupcore.h"
#include "../common/edition/edition.h"
#include "../common/svcprobe/svcprobe.h"
#include <unistd.h>
#include <cstdlib>
#include <cstring>

namespace exsetup {

using exch::trim;
using exch::lower;
using exch::upper;

// ---------------------------------------------------------------------
// Hilfsfunktionen
// ---------------------------------------------------------------------
static bool writeTemp(const std::string& content, std::string& path) {
	char tmpl[] = "/tmp/ice2k-exsetup-XXXXXX";
	int fd = mkstemp(tmpl);
	if (fd < 0) return false;
	bool ok = write(fd, content.data(), content.size()) == (ssize_t)content.size();
	close(fd);
	path = tmpl;
	if (!ok) unlink(tmpl);
	return ok;
}

static bool ldbAdd(const Runner& root, const std::string& ldif, std::string& error) {
	std::string tmp, out;
	if (!writeTemp(ldif, tmp)) { error = "Temporäre Datei konnte nicht angelegt werden."; return false; }
	bool ok = root({ "ldbadd", "-H", exch::samLdb(), tmp }, out) == 0;
	unlink(tmp.c_str());
	if (!ok) error = "Active Directory konnte nicht geändert werden:\n" + trim(out);
	return ok;
}

static bool dnExists(const Runner& root, const std::string& dn) {
	return !exch::ldapiSearch(root, dn, "(objectClass=*)", { "cn" }, "base").empty();
}

// Legt einen Container an, falls er fehlt. created: ob er neu ist.
static bool ensureContainer(const Runner& root, const std::string& dn, const std::string& description, bool& created,
                            std::string& error) {
	created = false;
	if (dnExists(root, dn)) return true;
	std::string ldif = exch::ldifLine("dn", dn) + "objectClass: container\n";
	if (!description.empty()) ldif += exch::ldifLine("description", description);
	if (!ldbAdd(root, ldif, error)) return false;
	created = true;
	return true;
}

// Setzt einen Schlüssel in /etc/ice2k/exchange.conf, andere bleiben erhalten.
static bool setConf(const Runner& root, const std::string& key, const std::string& value, std::string& error) {
	std::string text, out;
	if (root({ "cat", exch::confFile() }, text) != 0) text.clear();   // fehlt: neu anlegen
	bool found = false;
	for (auto& l : exch::lines(text)) {
		std::string t = trim(l);
		size_t eq = t.find('=');
		if (!t.empty() && t[0] != '#' && eq != std::string::npos && trim(t.substr(0, eq)) == key) {
			out += key + "=" + value + "\n";
			found = true;
		} else out += l + "\n";
	}
	if (text.empty()) out = "# Exchange System-Manager (ice2k)\n";
	if (!found) out += key + "=" + value + "\n";
	std::string tmp, o;
	if (!writeTemp(out, tmp)) { error = "Temporäre Datei konnte nicht angelegt werden."; return false; }
	bool ok = root({ "install", "-D", "-m", "644", tmp, exch::confFile() }, o) == 0;
	unlink(tmp.c_str());
	if (!ok) error = std::string("Die Datei konnte nicht geschrieben werden:\n") + exch::confFile() + "\n\n" + trim(o);
	return ok;
}

static std::string accountName(const std::string& account) {
	std::string a = trim(account);
	size_t bs = a.find('\\');
	if (bs != std::string::npos) a = a.substr(bs + 1);
	size_t at = a.find('@');
	if (at != std::string::npos) a = a.substr(0, at);
	return a;
}

static const std::string ADMIN_PREFIX = "Exchange-Administrator: ";

// ---------------------------------------------------------------------
// Distinguished Names
// ---------------------------------------------------------------------
std::string configDN(const exch::AdInfo& ad) { return "CN=Configuration," + ad.baseDN; }
std::string exchangeDN(const exch::AdInfo& ad) { return "CN=Microsoft Exchange,CN=Services," + configDN(ad); }
std::string serversDN(const std::string& orgDN) {
	return std::string("CN=Servers,CN=") + ADMIN_GROUP + ",CN=Administrative Groups," + orgDN;
}

OrgState readState(const Runner& root, const exch::AdInfo& ad, const std::string& host) {
	OrgState st;
	if (!ad.isDC) return st;
	st.reachable = !exch::ldapiSearch(root, ad.baseDN, "(objectClass=*)", { "dn" }, "base").empty();
	if (!st.reachable) return st;
	auto orgs = exch::ldapiSearch(root, exchangeDN(ad), "(objectClass=container)", { "cn", "description" }, "one");
	if (!orgs.empty()) {
		st.forestPrepped = true;
		st.orgName = exch::first(orgs[0], "cn");
		st.orgDN = exch::first(orgs[0], "dn");
		std::string d = exch::first(orgs[0], "description");
		size_t p = d.find(ADMIN_PREFIX);
		if (p != std::string::npos) st.adminAccount = d.substr(p + ADMIN_PREFIX.size());
	}
	auto groups = exch::ldapiSearch(root, ad.baseDN,
		std::string("(&(objectClass=group)(|(cn=") + DOMAIN_SERVERS + ")(cn=" + ENTERPRISE_SERVERS + ")))", { "cn" });
	st.domainPrepped = groups.size() >= 2;
	if (st.forestPrepped && !host.empty())
		st.serverRegistered = !exch::ldapiSearch(root, serversDN(st.orgDN), "(cn=" + host + ")", { "cn" }, "one").empty();
	return st;
}

std::string legacyOrgName(const Runner& root) {
	std::string text, out;
	if (root({ "cat", exch::confFile() }, text) != 0) text.clear();
	for (auto& l : exch::lines(text)) {
		std::string t = trim(l);
		if (t.compare(0, 13, "organisation=") == 0 && t.size() > 13) return trim(t.substr(13));
	}
	// wie organisationName() in exadmin.cpp
	root({ "hostname", "-f" }, out);
	std::string f = lower(trim(out));
	size_t dot = f.find('.');
	if (dot != std::string::npos) {
		std::string rest = f.substr(dot + 1);
		size_t d2 = rest.find('.');
		return d2 == std::string::npos ? rest : rest.substr(0, d2);
	}
	return "Erste Organisation";
}

bool validOrgName(const std::string& name, std::string& why) {
	std::string n = trim(name);
	if (n.empty()) { why = "Geben Sie einen Organisationsnamen ein."; return false; }
	if (n.size() > 64) { why = "Der Organisationsname darf höchstens 64 Zeichen lang sein."; return false; }
	for (unsigned char c : n) {
		if (c < 32 || strchr("~!@#$%^&*|=+[]{}\\:;\"<>,/?", c)) {
			why = "Der Organisationsname enthält ungültige Zeichen.\n\n"
			      "Nicht erlaubt sind: ~ ! @ # $ % ^ & * | = + [ ] { } \\ : ; \" < > , / ?";
			return false;
		}
	}
	return true;
}

// ---------------------------------------------------------------------
// Komponenten
// ---------------------------------------------------------------------
const char* componentName(Component c) {
	switch (c) {
	case C_MAIL: return "Microsoft Exchange Messaging and Collaboration Services";
	case C_TOOLS: return "Microsoft Exchange System Management Tools";
	case C_IM: return "Microsoft Exchange Instant Messaging Service";
	case C_OWA: return "Microsoft Outlook Web Access";
	default: return "";
	}
}

std::vector<std::string> componentPackages(Component c) {
	switch (c) {
	case C_MAIL: return { "postfix", "dovecot-imapd", "dovecot-pop3d", "dovecot-lmtpd", "dovecot-ldap", "dovecot-sieve", "dovecot-managesieved", "ldap-utils", "ldb-tools" };
	case C_TOOLS: return { "ice2k-exadmin", "ice2k-dsadmin" };
	case C_IM: return { "prosody", "lua-ldap", "ldap-utils" };
	case C_OWA: return owacore::packages(nullptr, owacore::FE_OWA, "");
	default: return {};
	}
}

static bool haveCommand(const Runner& root, const std::string& cmd) {
	std::string out;
	return root({ "sh", "-c", "command -v " + cmd + " >/dev/null" }, out) == 0;
}

bool componentInstalled(const Runner& root, Component c, const excore::Paths& p) {
	switch (c) {
	case C_MAIL: return excore::isSetUp(root, p);
	case C_TOOLS: return haveCommand(root, "exadmin") && haveCommand(root, "dsadmin");
	case C_IM: return svcprobe::packageInstalled(root, "prosody");
	case C_OWA: return owacore::isSetUp(root);
	default: return false;
	}
}

// ---------------------------------------------------------------------
// ForestPrep, DomainPrep, Server
// ---------------------------------------------------------------------
bool forestPrep(const Runner& root, const exch::AdInfo& ad, const std::string& orgName, const std::string& admin,
                std::string& log, std::string& error) {
	if (!ad.isDC) { error = "Dieser Server ist kein Domänencontroller. Exchange setzt Active Directory voraus."; return false; }
	std::string why;
	if (!validOrgName(orgName, why)) { error = why; return false; }
	OrgState st = readState(root, ad, "");
	if (st.forestPrepped && st.orgName != trim(orgName)) {
		error = "In dieser Gesamtstruktur ist bereits die Exchange-Organisation \"" + st.orgName + "\" vorhanden.";
		return false;
	}
	// Das Administratorkonto muss im AD stehen (Benutzer oder Gruppe).
	std::string acc = accountName(admin), out;
	if (!acc.empty() && root({ "samba-tool", "user", "show", acc }, out) != 0) {
		out.clear();
		if (root({ "samba-tool", "group", "show", acc }, out) != 0) {
			error = "Das Konto \"" + admin + "\" wurde im Active Directory nicht gefunden.";
			return false;
		}
	}
	std::string orgDN = "CN=" + trim(orgName) + "," + exchangeDN(ad);
	bool created = false;
	struct { std::string dn, desc; } chain[] = {
		{ exchangeDN(ad), "" },
		{ orgDN, "Exchange-Organisation (ice2k)" + (acc.empty() ? std::string() : "; " + ADMIN_PREFIX + ad.netbios + "\\" + acc) },
		{ "CN=Administrative Groups," + orgDN, "" },
		{ std::string("CN=") + ADMIN_GROUP + ",CN=Administrative Groups," + orgDN, "" },
		{ serversDN(orgDN), "" },
		{ "CN=Global Settings," + orgDN, "" },
		{ "CN=Recipient Policies," + orgDN, "" },
	};
	for (auto& c : chain) {
		if (!ensureContainer(root, c.dn, c.desc, created, error)) return false;
		if (created) log += "Angelegt: " + c.dn + "\n";
	}
	if (!setConf(root, "organisation", trim(orgName), error)) return false;
	log += "Organisation \"" + trim(orgName) + "\" in " + exch::confFile() + " eingetragen\n";
	return true;
}

bool domainPrep(const Runner& root, const exch::AdInfo& ad, std::string& log, std::string& error) {
	if (!ad.isDC) { error = "Dieser Server ist kein Domänencontroller. Exchange setzt Active Directory voraus."; return false; }
	struct { const char* name; const char* scope; const char* desc; } groups[] = {
		{ DOMAIN_SERVERS, "Global", "Exchange-Server dieser Domäne (ice2k)" },
		{ ENTERPRISE_SERVERS, "Domain", "Exchange-Server der Gesamtstruktur (ice2k)" },
	};
	for (auto& g : groups) {
		std::string out;
		if (root({ "samba-tool", "group", "show", g.name }, out) == 0) continue;
		out.clear();
		if (root({ "samba-tool", "group", "add", g.name, std::string("--group-scope=") + g.scope,
		           "--group-type=Security", std::string("--description=") + g.desc }, out) != 0) {
			error = std::string("Die Gruppe \"") + g.name + "\" konnte nicht angelegt werden:\n" + trim(out);
			return false;
		}
		log += std::string("Gruppe \"") + g.name + "\" angelegt\n";
	}
	std::string out;
	root({ "samba-tool", "group", "addmembers", ENTERPRISE_SERVERS, DOMAIN_SERVERS }, out);   // schon Mitglied: egal
	return true;
}

bool registerServer(const Runner& root, const exch::AdInfo& ad, const std::string& host, std::string& log,
                    std::string& error) {
	OrgState st = readState(root, ad, host);
	if (!st.forestPrepped) { error = "Die Exchange-Organisation fehlt (ForestPrep wurde nicht ausgeführt)."; return false; }
	bool created = false;
	if (!ensureContainer(root, "CN=" + host + "," + serversDN(st.orgDN), "Exchange-Server (ice2k)", created, error))
		return false;
	if (created) log += "Server \"" + host + "\" in die Organisation \"" + st.orgName + "\" aufgenommen\n";
	std::string out;
	root({ "samba-tool", "group", "addmembers", DOMAIN_SERVERS, host + "$" }, out);           // schon Mitglied: egal
	if (!setConf(root, "organisation", st.orgName, error)) return false;
	return true;
}

// ---------------------------------------------------------------------
// Ablauf
// ---------------------------------------------------------------------
std::vector<Step> buildSteps(const Runner& root, const exch::AdInfo& ad, const std::string& host, const Plan& plan,
                             const excore::Paths& p) {
	std::vector<Step> steps;
	const std::string top = ice2kedition::exchange() >= 2003 ? "Microsoft Exchange Server 2003" : "Microsoft Exchange 2000";
	if (plan.forestPrep)
		steps.push_back({ top, "ForestPrep: Exchange-Organisation wird im Active Directory angelegt",
			[=](std::string& log, std::string& err) { return forestPrep(root, ad, plan.orgName, plan.adminAccount, log, err); } });
	if (plan.domainPrep)
		steps.push_back({ top, "DomainPrep: Gruppen der Exchange-Server werden angelegt",
			[=](std::string& log, std::string& err) { return domainPrep(root, ad, log, err); } });
	if (plan.server)
		steps.push_back({ top, "Server wird in die Organisation aufgenommen",
			[=](std::string& log, std::string& err) { return registerServer(root, ad, host, log, err); } });

	for (int i = 0; i < C_COUNT; i++) {
		if (!plan.install[i]) continue;
		Component c = (Component)i;
		std::vector<std::string> pkgs = c == C_OWA ? owacore::packages(root, plan.frontend, owacore::findOwaDir(root, plan.selfDir))
		                                           : componentPackages(c);
		steps.push_back({ componentName(c), "Dateien werden kopiert (apt-get)",
			[=](std::string& log, std::string& err) {
				std::vector<std::string> missing;
				for (auto& k : pkgs) if (!svcprobe::packageInstalled(root, k)) missing.push_back(k);
				if (missing.empty()) { log += "Pakete schon vorhanden\n"; return true; }
				std::string out;
				if (!svcprobe::installPackages(root, missing, out)) {
					std::string list;
					for (auto& k : missing) list += (list.empty() ? "" : " ") + k;
					err = "Die Pakete konnten nicht installiert werden:\n    " + list + "\n\n" + trim(out);
					return false;
				}
				for (auto& k : missing) log += "Installiert: " + k + "\n";
				return true;
			} });
		if (c == C_MAIL)
			steps.push_back({ componentName(c), "SMTP, POP3, IMAP4 und Empfängeraktualisierungsdienst werden eingerichtet",
				[=](std::string& log, std::string& err) {
					return excore::setup(root, plan.mail, ad, plan.exadminPath, log, err, p);
				} });
		if (c == C_OWA)
			steps.push_back({ componentName(c), "SOGo, Apache und die Weboberfläche werden eingerichtet",
				[=](std::string& log, std::string& err) {
					excore::MailConfig mc = plan.mail;
					if (!plan.install[C_MAIL]) excore::loadConfig(root, mc);
					if (mc.mailDomain.empty()) mc.mailDomain = ad.dnsDomain;
					owacore::Paths op;
					op.services = p.services;
					return owacore::setup(root, ad, mc.mailDomain, plan.frontend, plan.selfDir, log, err, op);
				} });
		if (c == C_IM)
			steps.push_back({ componentName(c), "Instant Messaging-Dienst (Prosody) wird gestartet",
				[=](std::string& log, std::string& err) {
					std::string out;
					if (p.services && root({ "systemctl", "enable", "--now", "prosody" }, out) != 0) {
						err = "Prosody konnte nicht gestartet werden:\n" + trim(out);
						return false;
					}
					log += "Prosody läuft. Virtuelle Server legt der Exchange System-Manager an\n"
					       "(Protokolle -> Instant Messaging (RVP) -> Neu).\n";
					return true;
				} });
	}
	return steps;
}

} // namespace exsetup
