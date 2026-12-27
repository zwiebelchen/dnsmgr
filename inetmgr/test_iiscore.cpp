// Prüfungen für iiscore; "make test". Liegt apache2 vor, prüft zusätzlich
// "apache2 -t" die erzeugten Dateien.
#include "iiscore.h"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

using namespace iis;
static int n = 0, bad = 0;
static void ok(bool c, const char* what) { n++; if (!c) { bad++; printf("FEHLER: %s\n", what); } }
static bool has(const std::string& t, const char* s) { return t.find(s) != std::string::npos; }
static int count(const std::string& t, const std::string& s) { int k = 0; for (size_t p = 0; (p = t.find(s, p)) != std::string::npos; p += s.size()) k++; return k; }

static const char* DEFAULT =
	"<VirtualHost *:80>\n"
	"\t# The ServerName directive sets the request scheme\n"
	"\t#ServerName www.example.com\n"
	"\n"
	"\tServerAdmin webmaster@localhost\n"
	"\tDocumentRoot /var/www/html\n"
	"\n"
	"\tErrorLog ${APACHE_LOG_DIR}/error.log\n"
	"\tCustomLog ${APACHE_LOG_DIR}/access.log combined\n"
	"</VirtualHost>\n";
static const char* SERVER =
	"<Directory />\n\tOptions FollowSymLinks\n\tRequire all denied\n</Directory>\n"
	"<Directory /var/www/>\n\tOptions Indexes FollowSymLinks\n\tAllowOverride None\n\tRequire all granted\n</Directory>\n"
	"<IfModule mod_dir.c>\n\tDirectoryIndex index.html\n</IfModule>\n";

int main() {
	// Lesen
	std::vector<Site> v = readSites("000-default.conf", DEFAULT, true);
	ok(v.size() == 1 && v[0].description == "Standardwebsite", "Standardwebsite");
	const Site d = v[0];
	ok(d.root == "/var/www/html" && d.log && d.logFormat == "combined" && d.hosts.empty(), "Felder");
	ok(d.bindings.size() == 1 && d.bindings[0].ip == "*" && d.bindings[0].port == 80, "Bindung");
	v = readSites("x.conf", "<IfModule mod_ssl.c>\n<VirtualHost 10.0.0.1:443 [::1]:443>\nServerName https://a.de:443\nServerAlias b.de \\\n  c.de\nSSLEngine on\nSSLCertificateFile /c.pem\n</VirtualHost>\n</IfModule>\n<VirtualHost *>\nDocumentRoot \"/srv/mit leer/\"\n</VirtualHost>\n", false);
	ok(v.size() == 2, "auch in IfModule");
	ok(v[0].hosts == Strings({ "a.de", "b.de", "c.de" }), "Hostnamen, Fortsetzungszeile");
	ok(v[0].sslPort == 443 && v[0].cert == "/c.pem" && v[0].bindings[1].ip == "[::1]", "nur SSL, IPv6");
	ok(v[1].root == "/srv/mit leer" && v[1].description == "x", "Anführungszeichen");

	// Unverändert bleibt unverändert
	ok(changeSite(DEFAULT, d, d) == DEFAULT, "keine Änderung");
	Dir w = readDir(SERVER, DEFAULT, 0, "/var/www/html");
	ok(w.browse && w.read && w.anonymous && !w.foreignAccess && !w.cgi, "geerbt von /var/www");
	ok(!readDir(SERVER, DEFAULT, 0, "/srv/x").read, "geerbt von /");
	ok(!readDir(SERVER, DEFAULT, 0, "/var/wwwx").read, "Pfadgrenze");
	ok(changeDir(DEFAULT, 0, "/var/www/html", w, w) == DEFAULT, "Ordner ohne Änderung");

	// Site ändern
	Site s = d;
	s.description = "Intranet"; s.hosts = { "intra.local", "www.intra.local" }; s.bindings = { { "*", 8080 }, { "127.0.0.1", 80 } };
	s.root = "/srv/in tra"; s.keepAlive = false; s.keepAliveTimeout = 9; s.rateLimit = 400; s.log = false;
	std::string t = changeSite(DEFAULT, d, s);
	Site r = readSites("000-default.conf", t, true)[0];
	ok(r.description == s.description && r.hosts == s.hosts && r.bindings == s.bindings && r.root == s.root, "Site geändert");
	ok(!r.keepAlive && r.keepAliveTimeout == 9 && r.rateLimit == 400 && !r.log, "Leistung, Protokoll");
	ok(has(t, "webmaster@localhost") && has(t, "The ServerName directive"), "Rest erhalten");
	t = changeSite(t, r, d);
	r = readSites("000-default.conf", t, true)[0];
	ok(r.hosts.empty() && r.rateLimit == 0 && !has(t, "RATE_LIMIT") && r.log, "zurück");

	// SSL-Kopie
	s = d; s.sslPort = 443; s.cert = "/etc/c.pem"; s.key = "/etc/k.pem";
	t = changeSite(DEFAULT, d, s);
	v = readSites("a.conf", t, true);
	ok(v.size() == 1 && v[0].sslPort == 443 && v[0].cert == "/etc/c.pem" && v[0].key == "/etc/k.pem", "SSL");
	ok(count(t, "<VirtualHost") == 2 && count(t, "DocumentRoot") == 2, "Kopie");
	Dir x = w; x.browse = false;
	t = changeDir(t, 0, "/var/www/html", w, x);
	ok(count(t, "Options -Indexes") == 2, "Kopie nachgeführt");
	Site noSsl = readSites("a.conf", t, true)[0], was = noSsl;
	noSsl.sslPort = 0;
	t = changeSite(t, was, noSsl);
	ok(count(t, "<VirtualHost") == 1 && !has(t, "SSLEngine"), "SSL entfernt");
	t = changeSite(DEFAULT, d, s);
	ok(isEmpty(removeSite(t, 0)), "Löschen samt Kopie");
	ok(readSites("", removeSite(t + newSite(d), 0), true).size() == 1, "nur die eine");

	// Ordner
	x = w;
	x.browse = false; x.cgi = true; x.docs = { "start.html", "mit leer.htm" }; x.errors = { { 404, "/fehler.html" } };
	x.headers = { { "X-Test", "a \"b\" c" } }; x.expires = "access plus 3 days"; x.anonymous = false; x.basic = true; x.realm = "Intern";
	x.grantByDefault = false; x.ips = { "10.0.0.0/8", "127.0.0.1" };
	t = changeDir(DEFAULT, 0, "/var/www/html", w, x);
	Dir y = readDir(SERVER, t, 0, "/var/www/html/");
	ok(!y.browse && y.cgi && y.docs == x.docs && y.errors == x.errors && y.headers == x.headers && y.expires == x.expires, "Ordner geändert");
	ok(!y.anonymous && y.basic && y.realm == "Intern" && !y.grantByDefault && y.ips == x.ips && !y.foreignAccess, "Zugriff");
	ok(readDir(SERVER, t, 0, "/var/www/html/tief/drin").errors == x.errors, "Vererbung");
	Dir z = y; z.grantByDefault = true; z.anonymous = true; z.basic = false; z.headers.clear(); z.errors.clear(); z.expires = ""; z.docsEnabled = false;
	t = changeDir(t, 0, "/var/www/html", y, z);
	y = readDir(SERVER, t, 0, "/var/www/html");
	ok(y.grantByDefault && y.anonymous && !y.basic && y.ips == z.ips && y.headers.empty() && y.errors.empty() && y.expires.empty() && !y.docsEnabled, "Ordner zurück");
	ok(count(t, "<Directory") == 1, "ein Abschnitt");
	z = y; z.ips.clear(); z.read = false;
	y = readDir(SERVER, changeDir(t, 0, "/var/www/html", y, z), 0, "/var/www/html");
	ok(!y.read && y.ips.empty(), "Lesen aus");
	std::string f = "<VirtualHost *:80>\n<Directory /srv>\nOptions Indexes MultiViews\nRequire ldap-group cn=x\n</Directory>\n</VirtualHost>\n";
	y = readDir(SERVER, f, 0, "/srv");
	ok(y.foreignAccess && y.browse, "fremde Zugriffsregel erkannt");
	z = y; z.browse = false;
	f = changeDir(f, 0, "/srv", y, z);
	ok(has(f, "Options MultiViews") && has(f, "ldap-group"), "aufzählende Options, Regel unberührt");
	ok(readDir("", "<VirtualHost *:80>\n<Directory /srv>\nRequire ip 10.0.0.1\nRequire host x\n</Directory>\n</VirtualHost>\n", 0, "/srv").foreignAccess, "mehrere Require");

	// Umleitung
	Redirect q; q.url = "http://neu.de/a"; q.permanent = true;
	t = changeRedirect(DEFAULT, 0, "/", q);
	ok(has(t, "Redirect 301 \"/\" \"http://neu.de/a/\""), "Umleitung mit Schrägstrich");
	q.exact = true;
	t = changeRedirect(t, 0, "/", q);
	ok(readRedirect(t, 0, "/") == q && !has(t, "Redirect 301"), "genaue Adresse");
	t = changeRedirect(t, 0, "/alt.x", q);
	ok(readRedirect(t, 0, "/alt.x") == q && readRedirect(t, 0, "/altyx").url.empty(), "Punkt im Pfad");
	t = changeRedirect(changeRedirect(t, 0, "/", Redirect()), 0, "/alt.x", Redirect());
	ok(t == DEFAULT, "Umleitung entfernt");

	// Virtuelle Verzeichnisse
	t = addVdir(DEFAULT, 0, "doku", "/srv/doku/");
	t = addVdir(t, 0, "/doku/alt", "/srv/alt");
	r = readSites("", t, true)[0];
	ok(r.vdirs.size() == 2 && r.vdirs[0].alias == "/doku/alt" && r.vdirs[1].path == "/srv/doku", "längerer Alias zuerst");
	Dir a = readDir(SERVER, t, 0, "/srv/doku"), b = a; b.read = true;
	t = changeDir(t, 0, "/srv/doku", a, b);
	ok(readDir(SERVER, t, 0, "/srv/doku").read, "virtuelles Verzeichnis freigegeben");
	t = removeVdir(removeVdir(t, 0, "/doku"), 0, "/doku/alt");
	ok(t == DEFAULT, "virtuelle Verzeichnisse entfernt");

	// Anschlüsse, Module
	const std::string ports = "Listen 80\n<IfModule ssl_module>\n\tListen 443\n</IfModule>\n";
	ok(listenPorts(ports) == std::vector<int>({ 80, 443 }), "Listen");
	s = d; s.bindings = { { "*", 80 }, { "*", 8080 } }; s.sslPort = 8443;
	ok(withPorts(ports, s) == ports + "# ice2k-inetmgr\nListen 8080\n# ice2k-inetmgr\nListen 8443 https\n", "Listen ergänzt");
	ok(dropPorts(withPorts(ports, s), { 80, 8443 }) == ports + "# ice2k-inetmgr\nListen 8443 https\n", "nur eigene, unbenutzte Listen entfernt");
	ok(dropPorts(ports, {}) == ports, "fremde Listen bleiben");
	ok(withPorts(ports, d) == ports, "Listen vorhanden");

	// Prüfungen
	ok(checkSite(d).empty(), "gültige Site");
	s = d; s.root = "html"; ok(!checkSite(s).empty(), "relativer Pfad");
	s = d; s.hosts = { "a b" }; ok(!checkSite(s).empty(), "Hostname");
	s = d; s.root = "/x\nRequire all granted"; ok(!checkSite(s).empty(), "Zeilenumbruch");
	s = d; s.sslPort = 443; ok(!checkSite(s).empty(), "SSL ohne Zertifikat");
	ok(checkIp("10.0.0.0/8").empty() && checkIp("fe80::/64").empty() && !checkIp("10.0.0").empty() && !checkIp("1.2.3.4/33").empty(), "IP");
	ok(checkAlias("doku").empty() && !checkAlias("/").empty() && !checkAlias("a b").empty(), "Alias");
	s = d; ok(clash(d, s), "gleiche Bindung"); s.hosts = { "a.de" }; ok(!clash(d, s), "Hostheader trennt");
	s.description = "Größe & Co"; ok(fileNameFor(s, { "a.de.conf" }) == "a.de-2.conf", "Dateiname");
	s.hosts.clear(); ok(fileNameFor(s, {}).rfind("000-gr", 0) == 0, "Auffangsite zuerst");

	// Gegenprobe mit Apache
	if (system("command -v apache2 >/dev/null 2>&1") == 0) {
		char dir[] = "/tmp/iiscoreXXXXXX";
		if (mkdtemp(dir)) {
			const std::string base = dir;
			system(("mkdir '" + base + "/w'; openssl req -x509 -newkey rsa:2048 -nodes -keyout '" + base + "/k.pem' -out '" + base + "/c.pem' -days 2 -subj /CN=t 2>/dev/null").c_str());
			s = d; s.root = base + "/w"; s.sslPort = 8443; s.cert = base + "/c.pem"; s.key = base + "/k.pem"; s.rateLimit = 100; s.keepAliveTimeout = 3; s.log = false;
			t = newSite(s);
			t = changeSite(t, readSites("", newSite(s), true)[0], s);
			t = changeDir(t, 0, s.root, w, x);
			t = changeRedirect(t, 0, "/alt.x", q);
			t = addVdir(t, 0, "/doku", base + "/w");
			std::ofstream o(base + "/a.conf");
			for (const char* m : { "mpm_event", "authn_core", "authz_core", "authz_host", "authz_user", "auth_basic", "authnz_external", "alias", "dir", "env", "mime", "headers", "expires", "ssl", "ratelimit" })
				o << "LoadModule " << m << "_module /usr/lib/apache2/modules/mod_" << m << ".so\n";
			o << "ServerName t\nErrorLog " << base << "/e\nTypesConfig /etc/mime.types\n" << t;
			o.close();
			ok(system(("apache2 -t -f '" + base + "/a.conf' 2>'" + base + "/out'").c_str()) == 0, "apache2 -t");
			if (bad) system(("cat '" + base + "/out' '" + base + "/a.conf'").c_str());
			system(("rm -rf '" + base + "'").c_str());
		}
	}
	printf("iiscore: %d Prüfungen, %d Fehler\n", n, bad);
	return bad != 0;
}
