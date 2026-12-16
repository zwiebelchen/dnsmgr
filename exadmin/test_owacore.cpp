// Test für owacore: Dateien erzeugen; mit "--apache" zusätzlich gegen ein
// echtes Apache (als root): ice2k-exchange.inc und Sites schreiben, configtest.
//   g++ -std=c++17 test_owacore.cpp owacore.cpp excore.cpp imcore.cpp -o test_owacore && ./test_owacore
#include "owacore.h"
#include <cassert>
#include <fstream>
#include <iostream>
#include <cstring>
#include <unistd.h>

int main(int argc, char** argv) {
	exch::AdInfo ad;
	ad.isDC = true; ad.realm = "TEST.LAN"; ad.dnsDomain = "test.lan"; ad.baseDN = "DC=test,DC=lan"; ad.netbios = "TEST";
	owacore::Settings s;
	s.mailDomain = "test.lan"; s.host = "srv.test.lan"; s.dbPassword = "geheim\"x";
	s.ldapBindUser = "ice2k-exchange@TEST.LAN"; s.ldapBindPassword = "pw"; s.owaDir = "/usr/share/ice2k-owa";
	std::string sogo = owacore::renderSogoConf(ad, s);
	assert(sogo.find("postgresql://sogo:geheim\\\"x@127.0.0.1:5432/sogo/sogo_user_profile") != std::string::npos);
	assert(sogo.find("baseDN = \"DC=test,DC=lan\"") != std::string::npos);
	assert(sogo.find("UIDFieldName = sAMAccountName") != std::string::npos);
	std::string inc = owacore::renderApacheInclude(owacore::FE_OWA, s);
	assert(inc.find("ProxyPass /exchange/ http://127.0.0.1:8100/exchange/") != std::string::npos);
	assert(owacore::renderApacheInclude(owacore::FE_ROUNDCUBE, s).find("Alias /exchange") != std::string::npos);
	assert(inc.find("Require all denied") != std::string::npos);
	std::string sinc = owacore::renderApacheInclude(owacore::FE_SOGO, s);
	assert(sinc.find("Require all denied") == std::string::npos);
	assert(sinc.find("RedirectMatch ^/exchange(/.*)?$ /SOGo/") != std::string::npos);
	assert(owacore::renderOwaConf(ad, s).find("dav_calendar={base}/{user}/Calendar/personal/") != std::string::npos);
	assert(owacore::renderOwaUnit(s).find("PYTHONPATH=/usr/share/ice2k-owa") != std::string::npos);
	std::cout << "reine Tests: OK\n";
	if (argc > 1 && !strcmp(argv[1], "--apache")) {
		{ std::ofstream("/etc/apache2/ice2k-exchange.inc") << inc; }
		{ std::ofstream("/etc/apache2/sites-available/ice2k-exchange.conf") << owacore::renderApacheSites(s, false); }
		{ std::ofstream("/etc/apache2/sites-available/ice2k-exchange-ssl.conf") << owacore::renderApacheSites(s, true); }
		int rc = system("a2enmod -q proxy proxy_http headers rewrite ssl alias >/dev/null && a2dissite -q 000-default >/dev/null 2>&1;"
		                " a2ensite -q ice2k-exchange ice2k-exchange-ssl >/dev/null && apache2ctl configtest");
		assert(rc == 0);
		std::cout << "Apache configtest: OK\n";
		{ std::ofstream("/etc/apache2/ice2k-exchange.inc") << sinc; }
		assert(system("apache2ctl configtest 2>/dev/null") == 0);
		std::cout << "Apache configtest (SOGo-Oberfläche): OK\n";
	}
	return 0;
}
