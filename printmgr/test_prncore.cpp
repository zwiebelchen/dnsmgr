#include "prncore.h"
#include <cstdio>
using namespace prn;
static int n = 0, bad = 0;
#define CHECK(c) do { n++; if (!(c)) { bad++; printf("FEHLER Zeile %d: %s\n", __LINE__, #c); } } while (0)
int main() {
	std::string e;
	CHECK(netUri(RAW, "192.168.1.5", "", "", e) == "socket://192.168.1.5:9100" && e.empty());
	CHECK(netUri(LPR, "drucker", "", "", e).empty() && !e.empty());
	CHECK(netUri(LPR, "drucker", "", "lp 1", e) == "lpd://drucker/lp%201");
	CHECK(netUri(IPP, "fd00::5", "631", "", e) == "ipp://[fd00::5]:631/ipp/print");
	netUri(RAW, "a b", "", "", e); CHECK(!e.empty());
	netUri(RAW, "a", "70000", "", e); CHECK(!e.empty());
	netUri(RAW, "a", "9x", "", e); CHECK(!e.empty());
	CHECK(checkName("HP_4").empty() && !checkName("HP 4").empty() && !checkName("-d").empty() && !checkName("a/b").empty() && !checkName("").empty());
	CHECK(checkShare("HP Laser").empty() && !checkShare("global").empty() && !checkShare("a]b").empty() && !checkShare("print$").empty());
	CHECK(suggestName("HP LaserJet 4, hpcups 3.2") == "HP_LaserJet_4");
	CHECK(portName("socket://192.168.1.5:9100") == "IP_192.168.1.5" && portName("ipp://[fd00::5]/x") == "IP_fd00::5" && portName("smb://srv/Laser%204") == "\\\\srv\\Laser 4");
	CHECK(portName("ipps://Drucker%20im%20Flur._ipps._tcp.local/") == "Drucker im Flur");
	CHECK(parseDevices("Device: uri = serial:/dev/ttyS0\nDevice: uri = usb://HP/L\n")[0].uri == "usb://HP/L");
	auto d = parseDevices("Device: uri = socket\n        class = network\nDevice: uri = usb://HP/L?serial=1\n        class = direct\n        info = HP L\n        make-and-model = HP L\n        device-id = MFG:HP;MDL:L;\n");
	CHECK(d.size() == 1 && d[0].uri == "usb://HP/L?serial=1" && d[0].id == "MFG:HP;MDL:L;");
	auto m = parseDrivers("a.ppd Fuji Xerox DP 1\nraw Raw Queue\nb.ppd HEWLETT-PACKARD X\nc.ppd HP B\n");
	CHECK(m.size() == 4 && m[0].maker == "Fuji Xerox" && m[0].model == "DP 1" && m[2].maker == "HP" && m[2].model == "B" && m[3].model == "X");
	CHECK(parseDrivers("z.ppd 2506ci\n")[0].maker == "Sonstige");
	const std::string c = "[global]\n\tworkgroup = X\n\n[printers]\n\tpath = /tmp\n\tprintable = yes\n\n# Daten\n[daten]\n\tpath = /srv\n";
	CHECK(shares(c).empty() && sharesAll(c));
	const std::string s = setShare(c, "HP_4", "Laser", "Büro\nEG");
	CHECK(!sharesAll(s) && shares(s).size() == 1 && shares(s)["HP_4"] == "Laser" && s.find("comment = Büro EG") != std::string::npos && s.find("load printers = no") != std::string::npos);
	const std::string s2 = setShare(s, "Pdf", "Pdf", "");
	CHECK(shares(s2).size() == 2);
	std::string hand = s2; hand.insert(hand.find("\tguest ok = no\n\n[Pdf]"), "\tvalid users = anna\n");
	const std::string s3 = setShare(hand, "HP_4", "Neu", "");
	CHECK(shares(s3)["HP_4"] == "Neu" && s3.find("[Laser]") == std::string::npos && s3.find("valid users = anna") != std::string::npos);
	const std::string s4 = setShare(s3, "HP_4", "", "");
	CHECK(shares(s4).size() == 1 && hasSection(s4, "Daten") && s4.find("# Daten") != std::string::npos);
	Printer p; CHECK(statusText(p) == "Bereit"); p.reasons = "media-empty-error"; CHECK(statusText(p) == "Kein Papier"); p.state = 5; CHECK(statusText(p) == "Angehalten - Kein Papier");
	CHECK(reasonText(reasonOf("Unable to get printer status.")) == "Drucker antwortet nicht" && reasonOf("Printing.").empty());
	CHECK(sizeText(12) == "12 KB" && sizeText(1536) == "1,5 MB");
	printf("prncore: %d Prüfungen, %d Fehler\n", n, bad);
	return bad;
}
