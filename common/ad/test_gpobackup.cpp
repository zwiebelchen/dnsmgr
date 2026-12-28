// g++ -std=c++17 -o test_gpobackup test_gpobackup.cpp && ./test_gpobackup
#include "gpobackup.h"
#include <iostream>
using namespace gpobackup;
static int n = 0, bad = 0;
#define OK(x) do { n++; if (!(x)) { bad++; std::cout << "FEHLER Zeile " << __LINE__ << ": " #x "\n"; } } while (0)
int main() {
	const std::string g = "CN={AAAA},CN=Policies,DC=x";
	auto v = parse("# record 1\ndn: CN=Class Store,CN=Machine," + g + "\ncn: Class Store\nobjectGUID: 1\nmsiScript:: QUJD\n\n"
	               "dn: CN=Machine," + g + "\ncn: Machine\n\ndn: CN={AAAA},CN=Poli\n cies,DC=x\ndisplayName: Tes\n t\nnTSecurityDescriptor: O:DAG:DAD:(A;;RP;;;AU)\n\n# returned 3 records\n");
	OK(v.size() == 3 && v[0].dn == g && first(v[0], "displayname") == "Test" && v[2].dn.find("Class Store") != std::string::npos);
	OK(!isPayload(v[0], g) && !isPayload(v[1], g) && isPayload(v[2], g));
	OK(addRecord(v[2]) == "dn: CN=Class Store,CN=Machine," + g + "\nchangetype: add\ncn: Class Store\nmsiScript:: QUJD\n\n");
	OK(first(v[2], "msiScript").empty() && rawLine(v[2], "msiscript") == "msiScript:: QUJD\n");
	OK(replaceAll("x{aaaa}y{AAAA}", "{AAAA}", "{BB}") == "x{BB}y{BB}" && replaceAll("{a}", "{A}", "{a}") == "{a}");
	OK(depth("CN=a\\,b,DC=x") == 2);
	OK(nextVersion(0x00020005, 0x00070001) == 0x00080006);
	std::cout << n - bad << " von " << n << " Prüfungen bestanden\n";
	return bad != 0;
}
