#include "railcore.h"
#include <cstdio>
using namespace rail;
static int fails = 0, checks = 0;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FEHLER Zeile %d: %s\n", __LINE__, #c); } } while (0)
int main() {
	const std::string t = "# Kopf\n[workspace]\nname=Büro\nrdp=a:i:1\n\n# Browser\n[app]\nname=firefox\ntitle=Firefox\ncommand=/usr/bin/firefox\nsonst=x\nclient-arguments=true\n\n[app]\nname=b\ncommand=/b\n";
	AppsFile f(t);
	CHECK(f.text() == t && f.apps.size() == 2 && f.workspaceName == "Büro" && f.apps[0].clientArguments && !f.apps[1].clientArguments);
	App a = f.apps[0];
	a.title = "Netz";
	a.clientArguments = false;
	f.replace(0, a);
	CHECK(f.apps[0].title == "Netz" && f.text().find("sonst=x") != std::string::npos && f.text().find("# Browser\n[app]") != std::string::npos && f.apps[1].name == "b");
	f.remove(0);
	CHECK(f.apps.size() == 1 && f.apps[0].name == "b" && f.text().find("firefox") == std::string::npos && f.workspaceName == "Büro");
	App n;
	n.name = "neu"; n.command = "/n x";
	f.add(n);
	CHECK(f.has("neu") && f.apps.size() == 2 && f.apps[1].command == "/n x");
	f.setWorkspace("address", "h:3390");
	CHECK(f.address == "h:3390" && f.workspaceName == "Büro");
	f.setWorkspace("address", "h");
	CHECK(f.address == "h" && f.text().find("h:3390") == std::string::npos);
	AppsFile e("");
	e.add(n);
	e.setWorkspace("name", "X");
	CHECK(e.apps.size() == 1 && e.workspaceName == "X");
	CHECK(checkApp(n).empty());
	n.command = "firefox"; CHECK(!checkApp(n).empty());
	n.command = "/x"; n.name = "a b"; CHECK(!checkApp(n).empty());
	CHECK(makeName("Mein Büro (2)") == "mein-buero-2");

	// Access rules round-trip, including explicit deny (empty value), and
	// are not lost on app edits or workspace updates.
	AppsFile acl(t);
	acl.setAccess(true, "RemoteApp Users", true, {{"office", "Office Users"}, {"it", "*"}});
	CHECK(acl.restrictWeb && acl.webGroups == "RemoteApp Users" && acl.requireAppGroups && acl.groups.size() == 2);
	App restricted = acl.apps[0];
	restricted.group = "office"; restricted.restrictGroups = true; restricted.allowedGroups = "";
	acl.replace(0, restricted);
	CHECK(acl.apps[0].group == "office" && acl.apps[0].restrictGroups && acl.apps[0].allowedGroups.empty());
	CHECK(acl.text().find("allowed-groups=\n") != std::string::npos && acl.text().find("sonst=x") != std::string::npos);
	acl.setWorkspace("address", "server:3390");
	AppsFile loaded(acl.text());
	CHECK(loaded.apps[0].group == "office" && loaded.apps[0].restrictGroups && loaded.groups[0].allowedGroups == "Office Users");
	CHECK(loaded.policyConfigured() && loaded.has("FIREFOX"));
	CHECK(!loaded.restrictRdp && loaded.text().find("rdp-groups") == std::string::npos);
	loaded.restrictRdp = true; loaded.rdpGroups = "Remote Desktop Users";
	loaded.setAccess(false, "", true, loaded.groups);
	CHECK(loaded.restrictRdp && loaded.rdpGroups == "Remote Desktop Users");
	loaded.setAccess(loaded.restrictWeb, loaded.webGroups, true, loaded.groups);
	CHECK(AppsFile(loaded.text()).rdpGroups == "Remote Desktop Users");
	{ AppsFile only(t); only.restrictRdp = true; only.setAccess(false, "", false, {}); CHECK(AppsFile(only.text()).restrictRdp && only.policyConfigured() && only.text().find("rdp-groups=\n") != std::string::npos); }
	CHECK(!loaded.restrictWeb && loaded.requireAppGroups && loaded.groups.size() == 2);

	App d;
	CHECK(parseDesktop("[Desktop Entry]\nType=Application\nName=Text Editor\nName[de]=Texteditor\nExec=gedit %U\n[Desktop Action x]\nExec=boese\n", d) && d.command == "gedit" && d.title == "Texteditor" && d.name == "text-editor");
	CHECK(!parseDesktop("[Desktop Entry]\nType=Application\nName=X\nExec=x\nNoDisplay=true\n", d));

	CHECK(portFromArgs("") == 3389 && portFromArgs("--name=x --port=3390") == 3390 && portFromArgs("-p 4000 -v") == 4000);
	CHECK(argsWithPort("--name=x --port 1 -v", 3390) == "--name=x -v --port=3390" && argsWithPort("--port=3390", 3389).empty());
	CHECK(brokerArgs("Environment=HOME=/root \"BROKER_ARGS=--name=r --port=5\"\n") == "--name=r --port=5");
	CHECK(brokerArgs("Environment=BROKER_ARGS=--name=r HOME=/root\n") == "--name=r" && brokerArgs("Environment=HOME=/root\n").empty());
	CHECK(adjustAddress("", "srv", 3389, 3390) == "srv:3390" && adjustAddress("", "srv", 3390, 3389).empty());
	CHECK(adjustAddress("rdp.x.de:3390", "srv", 3390, 3389) == "rdp.x.de" && adjustAddress("rdp.x.de", "srv", 3389, 3391) == "rdp.x.de:3391");
	CHECK(adjustAddress("rdp.x.de:443", "srv", 3389, 3390).empty());
	const std::string ss = "LISTEN 0 2 0.0.0.0:3389 0.0.0.0:* users:((\"xrdp\",pid=1,fd=1))\nLISTEN 0 2 [::]:13390 [::]:*\n";
	CHECK(listener(ss, 3389) == "xrdp" && listener(ss, 3390).empty() && listener(ss, 13390) == "unbekannt");
	CHECK(rdpFile(AppsFile(t).apps[0], "h", 3390).find("full address:s:h:3390\r\n") == 0);
	WebSite w, r;
	w.host = "apps.firma.example"; w.cert = "/etc/x y/a.crt"; w.key = "/k"; w.backend = 8085;
	CHECK(w.url() == "https://apps.firma.example/" && readWebSite(webSite(w), r) && r.host == w.host && r.cert == w.cert && r.key == w.key && r.backend == 8085 && r.port == 443 && r.redirect);
	w.port = 8443; w.redirect = false;
	CHECK(w.url() == "https://apps.firma.example:8443/" && readWebSite("Listen 8443\n" + webSite(w), r) && r.port == 8443 && !r.redirect);
	CHECK(webSite(w).find("ProxyPass /ws ") < webSite(w).find("ProxyPass / ") && !readWebSite("", r));
	CHECK(checkHost("apps.x-y.de").empty() && !checkHost("apps").empty() && !checkHost("a b.de").empty() && !checkHost("192.168.1.2").empty() && !checkHost("-a.de").empty() && !checkHost("a..de").empty() && !checkHost("a.de.").empty() && !checkHost("a.de\nX").empty());
	CHECK(backendPort("ExecStart={ argv[]=/x.py --listen 127.0.0.1 --port 8099 --shell kiosk ; }") == 8099 && backendPort("") == 8081);
	printf("railcore: %d Prüfungen, %d Fehler\n", checks, fails);
	return fails != 0;
}
