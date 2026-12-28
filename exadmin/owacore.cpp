// owacore.cpp -- siehe owacore.h
#include "owacore.h"
#include "../common/edition/edition.h"
#include "excore.h"
#include "../common/svcprobe/svcprobe.h"
#include <unistd.h>
#include <random>
#include <sstream>
#include <cstring>

namespace owacore {

using exch::trim;
using exch::lower;

// ---------------------------------------------------------------------
// Hilfsfunktionen
// ---------------------------------------------------------------------
static bool writeTemp(const std::string& content, std::string& path) {
	char tmpl[] = "/tmp/ice2k-owacore-XXXXXX";
	int fd = mkstemp(tmpl);
	if (fd < 0) return false;
	bool ok = write(fd, content.data(), content.size()) == (ssize_t)content.size();
	close(fd);
	path = tmpl;
	if (!ok) unlink(tmpl);
	return ok;
}

static bool writeFile(const Runner& root, const std::string& path, const std::string& content, std::string& error,
                      const std::string& mode = "644", const std::string& group = "") {
	std::string tmp, out;
	if (!writeTemp(content, tmp)) { error = "Temporäre Datei konnte nicht angelegt werden."; return false; }
	std::vector<std::string> args = { "install", "-D", "-m", mode };
	if (!group.empty()) { args.push_back("-g"); args.push_back(group); }
	args.push_back(tmp);
	args.push_back(path);
	bool ok = root(args, out) == 0;
	unlink(tmp.c_str());
	if (!ok) error = "Die Datei konnte nicht geschrieben werden:\n" + path + "\n\n" + trim(out);
	return ok;
}

static std::string readFile(const Runner& root, const std::string& path) {
	std::string out;
	if (root({ "cat", path }, out) != 0) return "";
	return out;
}

static std::string kvGet(const std::string& text, const std::string& key) {
	for (auto& l : exch::lines(text)) {
		std::string t = trim(l);
		size_t eq = t.find('=');
		if (!t.empty() && t[0] != '#' && eq != std::string::npos && trim(t.substr(0, eq)) == key)
			return trim(t.substr(eq + 1));
	}
	return "";
}

static std::string kvSet(const std::string& text, const std::string& key, const std::string& value,
                         const std::string& header) {
	std::string out;
	bool found = false;
	for (auto& l : exch::lines(text)) {
		std::string t = trim(l);
		size_t eq = t.find('=');
		if (!t.empty() && t[0] != '#' && eq != std::string::npos && trim(t.substr(0, eq)) == key) {
			out += key + "=" + value + "\n";
			found = true;
		} else out += l + "\n";
	}
	if (text.empty()) out = header;
	if (!found) out += key + "=" + value + "\n";
	return out;
}

static bool setConf(const Runner& root, const std::string& key, const std::string& value, std::string& error) {
	return writeFile(root, exch::confFile(),
	                 kvSet(readFile(root, exch::confFile()), key, value, "# Exchange System-Manager (ice2k)\n"), error);
}

static std::string randomSecret(int n = 24) {
	static const char* chars = "ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnpqrstuvwxyz23456789";
	std::random_device rd;
	std::string s;
	for (int i = 0; i < n; i++) s += chars[rd() % strlen(chars)];
	return s;
}

static std::string fqdn(const Runner& root) {
	std::string out;
	root({ "hostname", "-f" }, out);
	out = lower(trim(out));
	if (out.empty()) {
		char host[256] = { 0 };
		gethostname(host, sizeof(host) - 1);
		out = lower(host);
	}
	return out;
}

static std::string systemTimezone(const Runner& root) {
	std::string tz = trim(readFile(root, "/etc/timezone"));
	if (!tz.empty()) return tz;
	std::string out;
	if (root({ "readlink", "/etc/localtime" }, out) == 0) {
		size_t p = out.find("zoneinfo/");
		if (p != std::string::npos) return trim(out.substr(p + 9));
	}
	return "Europe/Berlin";
}

// GNUstep-Plist: Zeichenkette in Anführungszeichen
static std::string pq(const std::string& s) {
	std::string o = "\"";
	for (char c : s) {
		if (c == '"' || c == '\\') o += '\\';
		o += c;
	}
	return o + "\"";
}

// ---------------------------------------------------------------------
const char* frontendName(Frontend fe) { return fe == FE_ROUNDCUBE ? "roundcube" : fe == FE_SOGO ? "sogo" : "owa"; }
const char* frontendTitle(Frontend fe) {
	return fe == FE_ROUNDCUBE ? "Roundcube (Skin \"owa2000\")" : fe == FE_SOGO ? "SOGo-Weboberfläche"
	                                                                     : "Outlook Web Access 2000 (ice2k)";
}
bool frontendAvailable(Frontend fe) { return fe == FE_OWA || fe == FE_SOGO; }

bool isSetUp(const Runner& root, const Paths& p) {
	std::string out;
	return root({ "test", "-f", p.owaConf }, out) == 0 &&
	       !kvGet(readFile(root, exch::confFile()), "owa_frontend").empty();
}

Frontend currentFrontend(const Runner& root) {
	std::string v = kvGet(readFile(root, exch::confFile()), "owa_frontend");
	return v == "roundcube" ? FE_ROUNDCUBE : v == "sogo" ? FE_SOGO : FE_OWA;
}

std::string findOwaDir(const Runner& root, const std::string& selfDir) {
	std::vector<std::string> cands = { "/usr/share/ice2k-owa", "/usr/local/share/ice2k-owa" };
	if (!selfDir.empty()) cands.push_back(selfDir + "/../owa");     // Quellbaum
	for (auto& d : cands) {
		std::string out;
		if (root({ "test", "-f", d + "/ice2k_owa/web.py" }, out) == 0) {
			out.clear();
			if (root({ "realpath", d }, out) == 0) return trim(out);
			return d;
		}
	}
	return "";
}

std::vector<std::string> packages(const Runner& root, Frontend fe, const std::string& owaDir) {
	std::vector<std::string> p = { "sogo", "sogo-activesync", "postgresql", "memcached", "apache2", "ldap-utils" };
	(void)root;
	(void)fe;
	// Die ice2k-Oberfläche wird immer eingerichtet, damit sich später ohne
	// Neuinstallation umschalten lässt.
	for (auto& k : { "python3-flask", "python3-waitress", "python3-ldap3", "python3-dateutil" }) p.push_back(k);
	if (owaDir.empty()) p.push_back("ice2k-owa");
	return p;
}

// ---------------------------------------------------------------------
// Dateien
// ---------------------------------------------------------------------
std::string renderSogoConf(const exch::AdInfo& ad, const Settings& s) {
	const std::string db = "postgresql://sogo:" + s.dbPassword + "@127.0.0.1:5432/sogo/";
	std::ostringstream o;
	o << "/* SOGo -- Groupware im Hintergrund des Exchange-Nachbaus (ice2k).\n"
	     "   Erzeugt vom Installations-Assistenten (exsetup); wird bei erneuter\n"
	     "   Einrichtung überschrieben. */\n"
	     "{\n"
	     "  SOGoProfileURL = " << pq(db + "sogo_user_profile") << ";\n"
	     "  OCSFolderInfoURL = " << pq(db + "sogo_folder_info") << ";\n"
	     "  OCSSessionsFolderURL = " << pq(db + "sogo_sessions_folder") << ";\n"
	     "  OCSEMailAlarmsFolderURL = " << pq(db + "sogo_alarms_folder") << ";\n"
	     "  OCSStoreURL = " << pq(db + "sogo_store") << ";\n"
	     "  OCSAclURL = " << pq(db + "sogo_acl") << ";\n"
	     "  OCSCacheFolderURL = " << pq(db + "sogo_cache_folder") << ";\n"
	     "  OCSAdminURL = " << pq(db + "sogo_admin") << ";\n"
	     "\n"
	     "  SOGoLanguage = German;\n"
	     "  SOGoTimeZone = " << pq(s.timezone) << ";\n"
	     "  SOGoMailDomain = " << pq(s.mailDomain) << ";\n"
	     "  SOGoFirstDayOfWeek = 1;\n"
	     "  SOGoDayStartTime = 8;\n"
	     "  SOGoDayEndTime = 17;\n"
	     "  SOGoPageTitle = \"Outlook Web Access\";\n"
	     "\n"
	     "  /* Mail: Dovecot und Postfix auf diesem Server */\n"
	     "  SOGoIMAPServer = \"imap://127.0.0.1:143\";\n"
	     "  SOGoSMTPServer = \"smtp://127.0.0.1:25\";\n"
	     "  SOGoMailingMechanism = smtp;\n"
	     "  SOGoAppointmentSendEMailNotifications = YES;\n"
	     "  SOGoMemcachedHost = \"127.0.0.1\";\n"
	     "  WOPort = \"127.0.0.1:20000\";\n"
	     "  WOWorkersCount = 5;\n"
	     "  SOGoMaximumPingInterval = 3540;\n"
	     "  SOGoMaximumSyncInterval = 3540;\n"
	     "  SOGoInternalSyncInterval = 30;\n"
	     "\n"
	     "  /* Benutzer und globales Adressbuch: Active Directory (Samba) */\n"
	     "  SOGoUserSources = (\n"
	     "    {\n"
	     "      type = ldap;\n"
	     "      id = ad;\n"
	     "      displayName = \"Globales Adressbuch\";\n"
	     "      hostname = \"ldaps://127.0.0.1:636\";\n"
	     "      baseDN = " << pq(ad.baseDN) << ";\n"
	     "      bindDN = " << pq(s.ldapBindUser) << ";\n"
	     "      bindPassword = " << pq(s.ldapBindPassword) << ";\n"
	     "      bindAsCurrentUser = YES;\n"
	     "      canAuthenticate = YES;\n"
	     "      isAddressBook = YES;\n"
	     "      scope = SUB;\n"
	     "      filter = \"objectClass='user' AND mail='*'\";\n"
	     "      CNFieldName = displayName;\n"
	     "      IDFieldName = sAMAccountName;\n"
	     "      UIDFieldName = sAMAccountName;\n"
	     "      bindFields = (sAMAccountName);\n"
	     "      MailFieldNames = (mail);\n"
	     "      SearchFieldNames = (displayName, sAMAccountName, mail, givenName, sn);\n"
	     "    }\n"
	     "  );\n"
	     "}\n";
	return o.str();
}

std::string renderApacheInclude(Frontend fe, const Settings& s) {
	std::ostringstream o;
	o << "# Exchange-Nachbau (ice2k): Webdienste wie IIS bei Exchange 2000.\n"
	     "# Erzeugt von exsetup/exadmin -- wird beim Umschalten der Weboberfläche neu geschrieben.\n"
	     "\n"
	     "# --- SOGo im Hintergrund: CalDAV/CardDAV und ActiveSync ---\n"
	     "Alias /SOGo.woa/WebServerResources/ /usr/lib/GNUstep/SOGo/WebServerResources/\n"
	     "Alias /SOGo/WebServerResources/ /usr/lib/GNUstep/SOGo/WebServerResources/\n"
	     "<Directory /usr/lib/GNUstep/SOGo/>\n"
	     "    AllowOverride None\n"
	     "    Require all granted\n"
	     "</Directory>\n"
	     "ProxyRequests Off\n"
	     "ProxyPreserveHost On\n"
	     "SetEnv proxy-nokeepalive 1\n"
	     "<Proxy http://127.0.0.1:20000/SOGo>\n"
	     "    RequestHeader set \"x-webobjects-server-port\" \"expr=%{SERVER_PORT}\"\n"
	     "    RequestHeader set \"x-webobjects-server-name\" \"expr=%{HTTP_HOST}\"\n"
	     "    RequestHeader set \"x-webobjects-server-url\" \"expr=%{REQUEST_SCHEME}://%{HTTP_HOST}\"\n"
	     "    RequestHeader set \"x-webobjects-server-protocol\" \"HTTP/1.0\"\n"
	     "    AddDefaultCharset UTF-8\n"
	     "    Require all granted\n"
	     "</Proxy>\n"
	     "ProxyPass /Microsoft-Server-ActiveSync http://127.0.0.1:20000/SOGo/Microsoft-Server-ActiveSync retry=60 connectiontimeout=5 timeout=3600\n"
	     "ProxyPass /SOGo http://127.0.0.1:20000/SOGo retry=0\n"
	     "ProxyPassReverse /SOGo http://127.0.0.1:20000/SOGo\n"
	     "Redirect permanent /.well-known/caldav /SOGo/dav\n"
	     "Redirect permanent /.well-known/carddav /SOGo/dav\n"
	     "\n"
	     "# --- Weboberfläche unter /exchange: " << frontendTitle(fe) << " ---\n";
	if (fe != FE_SOGO) {
		o << "# SOGos eigene Weboberfläche bleibt zu -- SOGo arbeitet nur im Hintergrund.\n"
		     "<LocationMatch \"^/SOGo/?$|^/SOGo/so(/|$)\">\n"
		     "    Require all denied\n"
		     "</LocationMatch>\n";
	}
	if (fe == FE_SOGO) {
		o << "RedirectMatch ^/exchange(/.*)?$ /SOGo/\n";
	} else if (fe == FE_ROUNDCUBE) {
		o << "Alias /exchange /var/lib/roundcube/public_html\n"
		     "RedirectMatch ^/exchange$ /exchange/\n";
	} else {
		o << "RedirectMatch ^/exchange$ /exchange/\n"
		     "ProxyPass /exchange/ http://127.0.0.1:" << s.owaPort << "/exchange/\n"
		     "ProxyPassReverse /exchange/ http://127.0.0.1:" << s.owaPort << "/exchange/\n"
		     "<Location /exchange/>\n"
		     "    RequestHeader set X-Forwarded-Proto \"expr=%{REQUEST_SCHEME}\"\n"
		     "</Location>\n";
	}
	o << (fe == FE_SOGO ? "RedirectMatch ^/$ /SOGo/\n" : "RedirectMatch ^/$ /exchange/\n");
	return o.str();
}

std::string renderApacheSites(const Settings& s, bool ssl) {
	std::ostringstream o;
	if (!ssl) {
		o << "# Exchange-Nachbau (ice2k): Standardwebsite (HTTP)\n"
		     "<VirtualHost *:80>\n"
		     "    ServerName " << s.host << "\n"
		     "    DocumentRoot /var/www/html\n"
		  // Die Anmeldeseite von Exchange 2003 verlangt SSL, sonst ginge das Kennwort lesbar durchs Netz
		  << (ice2kedition::exchange() >= 2003 ? "    RedirectMatch ^(/exchange(/.*)?)$ https://" + s.host + "$1\n" : std::string())
		  << "    Include /etc/apache2/ice2k-exchange.inc\n"
		     "    ErrorLog ${APACHE_LOG_DIR}/ice2k-exchange-error.log\n"
		     "    CustomLog ${APACHE_LOG_DIR}/ice2k-exchange-access.log combined\n"
		     "</VirtualHost>\n";
	} else {
		o << "# Exchange-Nachbau (ice2k): Standardwebsite (HTTPS) -- Zertifikat wie für SMTP/IMAP4\n"
		     "<IfModule mod_ssl.c>\n"
		     "<VirtualHost *:443>\n"
		     "    ServerName " << s.host << "\n"
		     "    DocumentRoot /var/www/html\n"
		     "    SSLEngine on\n"
		     "    SSLCertificateFile /etc/ice2k/exchange/mail.crt\n"
		     "    SSLCertificateKeyFile /etc/ice2k/exchange/mail.key\n"
		     "    Include /etc/apache2/ice2k-exchange.inc\n"
		     "    ErrorLog ${APACHE_LOG_DIR}/ice2k-exchange-error.log\n"
		     "    CustomLog ${APACHE_LOG_DIR}/ice2k-exchange-access.log combined\n"
		     "</VirtualHost>\n"
		     "</IfModule>\n";
	}
	return o.str();
}

std::string renderOwaConf(const exch::AdInfo& ad, const Settings& s) {
	std::ostringstream o;
	o << "# Outlook Web Access (ice2k) -- erzeugt von exsetup\n"
	     "listen=127.0.0.1\n"
	     "port=" << s.owaPort << "\n"
	     "prefix=/exchange\n"
	     "imap_host=127.0.0.1\n"
	     "smtp_host=127.0.0.1\n"
	     "dav_base=http://127.0.0.1:20000/SOGo/dav\n"
	     "dav_calendar={base}/{user}/Calendar/personal/\n"
	     "dav_contacts={base}/{user}/Contacts/personal/\n"
	     "ldap_url=ldaps://127.0.0.1:636\n"
	     "realm=" << ad.realm << "\n"
	     "base_dn=" << ad.baseDN << "\n"
	     "maildomain=" << s.mailDomain << "\n"
	     "timezone=" << s.timezone << "\n"
	     "prefs_dir=/var/lib/ice2k-owa\n";
	return o.str();
}

std::string renderOwaUnit(const Settings& s) {
	std::ostringstream o;
	o << "[Unit]\n"
	     "Description=Outlook Web Access (ice2k)\n"
	     "After=network.target dovecot.service sogo.service samba-ad-dc.service\n\n"
	     "[Service]\n"
	     "User=ice2k-owa\n"
	     "Group=ice2k-owa\n"
	     "Environment=PYTHONPATH=" << s.owaDir << "\n"
	     "Environment=LDAPTLS_REQCERT=never\n"
	     "ExecStart=/usr/bin/python3 -m ice2k_owa\n"
	     "StateDirectory=ice2k-owa\n"
	     "Restart=on-failure\n"
	     "NoNewPrivileges=yes\n"
	     "ProtectSystem=strict\n"
	     "ProtectHome=yes\n"
	     "PrivateTmp=yes\n\n"
	     "[Install]\n"
	     "WantedBy=multi-user.target\n";
	return o.str();
}

// ---------------------------------------------------------------------
// Einrichten
// ---------------------------------------------------------------------
static bool sh(const Runner& root, const std::string& script, std::string& out) {
	return root({ "sh", "-c", script }, out) == 0;
}

static std::string sqlQuote(const std::string& s) {
	std::string o = "'";
	for (char c : s) { if (c == '\'') o += '\''; o += c; }
	return o + "'";
}

static bool setupDatabase(const Runner& root, const std::string& password, std::string& log, std::string& error) {
	std::string out;
	if (!sh(root, "systemctl enable --now postgresql >/dev/null 2>&1; true", out)) {}
	// Rolle und Datenbank -- SQL über stdin, damit das Kennwort nicht in der Prozessliste steht
	std::string sql =
		"DO $$ BEGIN\n"
		"  IF NOT EXISTS (SELECT 1 FROM pg_roles WHERE rolname = 'sogo') THEN\n"
		"    CREATE ROLE sogo LOGIN PASSWORD " + sqlQuote(password) + ";\n"
		"  ELSE\n"
		"    ALTER ROLE sogo LOGIN PASSWORD " + sqlQuote(password) + ";\n"
		"  END IF;\n"
		"END $$;\n";
	std::string tmp;
	if (!writeTemp(sql, tmp)) { error = "Temporäre Datei konnte nicht angelegt werden."; return false; }
	out.clear();
	bool ok = sh(root, "runuser -u postgres -- psql -q -v ON_ERROR_STOP=1 -f - < '" + tmp + "'", out);
	unlink(tmp.c_str());
	if (!ok) { error = "Die Datenbankrolle für SOGo konnte nicht angelegt werden:\n" + trim(out); return false; }
	out.clear();
	if (!sh(root, "runuser -u postgres -- psql -tAc \"SELECT 1 FROM pg_database WHERE datname='sogo'\" | grep -q 1 || "
	              "runuser -u postgres -- createdb -O sogo sogo", out)) {
		error = "Die Datenbank für SOGo konnte nicht angelegt werden:\n" + trim(out);
		return false;
	}
	log += "PostgreSQL: Datenbank \"sogo\" mit Rolle \"sogo\"\n";
	return true;
}

static Settings gather(const Runner& root, const std::string& mailDomain, const std::string& owaDir) {
	Settings s;
	s.mailDomain = mailDomain;
	s.timezone = systemTimezone(root);
	s.host = fqdn(root);
	s.owaDir = owaDir;
	return s;
}

static bool writeApache(const Runner& root, Frontend fe, const Settings& s, std::string& error, const Paths& p) {
	if (!writeFile(root, p.apacheDir + "/ice2k-exchange.inc", renderApacheInclude(fe, s), error)) return false;
	return true;
}

bool setup(const Runner& root, const exch::AdInfo& ad, const std::string& mailDomain, Frontend fe,
           const std::string& selfDir, std::string& log, std::string& error, const Paths& p) {
	if (!ad.isDC) { error = "Dieser Server ist kein Domänencontroller. Exchange setzt Active Directory voraus."; return false; }
	if (!frontendAvailable(fe)) { error = std::string(frontendTitle(fe)) + " steht noch nicht zur Verfügung."; return false; }
	std::string out;
	std::string owaDir = findOwaDir(root, selfDir);
	if (owaDir.empty()) { error = "Die Weboberfläche (Paket ice2k-owa) wurde nicht gefunden."; return false; }
	Settings s = gather(root, mailDomain, owaDir);

	// 1. Kennwörter: Datenbank (eigene Datei, nur root) und Dienstkonto im AD
	std::string secret = readFile(root, p.secret);
	s.dbPassword = kvGet(secret, "dbpassword");
	if (s.dbPassword.empty()) {
		s.dbPassword = randomSecret();
		if (!writeFile(root, p.secret, "# SOGo-Datenbank (ice2k)\ndbpassword=" + s.dbPassword + "\n", error, "600"))
			return false;
	}
	if (!excore::ensureServiceAccount(root, ad, s.ldapBindUser, s.ldapBindPassword, error)) return false;
	log += "Dienstkonto für die Adressbuchsuche: " + s.ldapBindUser + "\n";

	// 2. Datenbank
	if (p.services && !setupDatabase(root, s.dbPassword, log, error)) return false;

	// 3. SOGo
	if (!writeFile(root, p.sogoConf, renderSogoConf(ad, s), error, "640", p.services ? "sogo" : "")) return false;
	log += "SOGo: " + p.sogoConf + " (Active Directory, Dovecot, Postfix)\n";
	// Sambas LDAP-Zertifikat ist selbstsigniert; SOGo verbindet sich nur mit 127.0.0.1.
	if (!writeFile(root, p.systemdDir + "/sogo.service.d/ice2k.conf",
	               "[Service]\nEnvironment=LDAPTLS_REQCERT=never\n", error))
		return false;

	// 4. Weboberfläche (ice2k-owa)
	if (!sh(root, "getent passwd ice2k-owa >/dev/null || useradd --system --user-group --home-dir /var/lib/ice2k-owa "
	              "--shell /usr/sbin/nologin ice2k-owa", out)) {
		error = "Das Konto \"ice2k-owa\" konnte nicht angelegt werden:\n" + trim(out);
		return false;
	}
	if (!writeFile(root, p.owaConf, renderOwaConf(ad, s), error)) return false;
	if (!writeFile(root, p.systemdDir + "/ice2k-owa.service", renderOwaUnit(s), error)) return false;
	log += "Outlook Web Access: " + p.owaConf + ", ice2k-owa.service (" + owaDir + ")\n";

	// 5. Apache
	if (!writeApache(root, fe, s, error, p)) return false;
	if (!writeFile(root, p.apacheDir + "/sites-available/ice2k-exchange.conf", renderApacheSites(s, false), error)) return false;
	if (!writeFile(root, p.apacheDir + "/sites-available/ice2k-exchange-ssl.conf", renderApacheSites(s, true), error)) return false;
	if (p.services) {
		out.clear();
		if (!sh(root, "a2enmod -q proxy proxy_http headers rewrite ssl alias >/dev/null && "
		              "a2dissite -q 000-default >/dev/null 2>&1; "
		              "a2ensite -q ice2k-exchange ice2k-exchange-ssl >/dev/null", out)) {
			error = "Apache konnte nicht eingerichtet werden:\n" + trim(out);
			return false;
		}
		out.clear();
		if (root({ "apache2ctl", "configtest" }, out) != 0) {
			error = "Die Apache-Konfiguration ist fehlerhaft:\n" + trim(out);
			return false;
		}
	}
	log += "Apache: /exchange, /SOGo/dav, /Microsoft-Server-ActiveSync (HTTP und HTTPS)\n";

	// 6. Wahl merken, Dienste starten
	if (!setConf(root, "owa_frontend", frontendName(fe), error)) return false;
	if (p.services) {
		out.clear();
		root({ "systemctl", "daemon-reload" }, out);
		for (auto& unit : { "memcached", "sogo", "ice2k-owa", "apache2" }) {
			out.clear();
			if (root({ "systemctl", "enable", unit }, out) != 0 || root({ "systemctl", "restart", unit }, out) != 0) {
				error = std::string("Der Dienst \"") + unit + "\" konnte nicht gestartet werden:\n" + trim(out);
				return false;
			}
		}
		log += "Dienste gestartet: memcached, sogo, ice2k-owa, apache2\n";
	}
	log += "Weboberfläche: " + std::string(frontendTitle(fe)) + " unter http://" + s.host +
	       (fe == FE_SOGO ? "/SOGo (auch /exchange)\n" : "/exchange\n");
	return true;
}

bool setFrontend(const Runner& root, Frontend fe, std::string& error, const Paths& p) {
	if (!frontendAvailable(fe)) { error = std::string(frontendTitle(fe)) + " steht noch nicht zur Verfügung."; return false; }
	Settings s = gather(root, "", "");
	std::string port = kvGet(readFile(root, p.owaConf), "port");
	if (!port.empty()) s.owaPort = atoi(port.c_str());
	if (!writeApache(root, fe, s, error, p)) return false;
	if (!setConf(root, "owa_frontend", frontendName(fe), error)) return false;
	if (p.services) {
		std::string out;
		if (root({ "systemctl", "reload", "apache2" }, out) != 0) {
			error = "Apache konnte nicht neu geladen werden:\n" + trim(out);
			return false;
		}
	}
	return true;
}

bool formsLogon(const Runner& root, const Paths& p) { return kvGet(readFile(root, p.owaConf), "logon") != "basic"; }

bool setFormsLogon(const Runner& root, bool on, std::string& error, const Paths& p) {
	std::string text;
	for (auto& l : exch::lines(readFile(root, p.owaConf))) if (exch::trim(l.substr(0, l.find('='))) != "logon") text += l + "\n";
	if (text.empty()) { error = p.owaConf + " fehlt. Outlook Web Access ist nicht eingerichtet."; return false; }
	text += std::string("logon=") + (on ? "forms" : "basic") + "\n";
	if (!writeFile(root, p.owaConf, text, error)) return false;
	std::string out;
	if (p.services && root({ "systemctl", "try-restart", "ice2k-owa" }, out) != 0) { error = "Outlook Web Access konnte nicht neu gestartet werden:\n" + exch::trim(out); return false; }
	return true;
}

} // namespace owacore
