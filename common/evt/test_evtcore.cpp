// g++ -std=c++17 test_evtcore.cpp evtcore.cpp -o test_evtcore && ./test_evtcore
#include "evtcore.h"
#include <cstdio>
using namespace evt;
static int fails = 0, checks = 0;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FEHLER Zeile %d: %s\n", __LINE__, #c); } } while (0)
static EventEntry ev(EventType t, const char* src, const char* msg, const char* id = "1") {
	EventEntry e; e.type = t; e.source = src; e.message = msg; e.eventId = id; e.computer = "srv"; e.when = 1000; return e;
}
int main() {
	std::vector<EventEntry> l = { ev(EVT_INFO, "sshd", "Anmeldung", "7"), ev(EVT_ERROR, "kernel", "Fehler, \"sda\""), ev(EVT_WARNING, "SSHD", "a\tb\nc") };
	Search s;
	CHECK(findNext(l, s, -1) == 0 && findNext(l, s, 0) == 1 && findNext(l, s, 2) == -1);
	s.down = false;
	CHECK(findNext(l, s, -1) == 2 && findNext(l, s, 2) == 1 && findNext(l, s, 0) == -1);
	s = Search(); s.source = "sshd";
	CHECK(findNext(l, s, 0) == 2);
	s.info = false;
	CHECK(findNext(l, s, -1) == 2);
	s = Search(); s.eventId = "7"; CHECK(findNext(l, s, -1) == 0 && findNext(l, s, 0) == -1);
	s = Search(); s.text = "SDA"; CHECK(findNext(l, s, -1) == 1);
	CHECK(findNext({}, s, -1) == -1);
	const std::string csv = exportText(l, true), txt = exportText(l, false);
	CHECK(csv.find("\"Fehler, \"\"sda\"\"\"\r\n") != std::string::npos);
	CHECK(csv.find("\"a\tb\nc\"") == std::string::npos ? csv.find("\"a") != std::string::npos : true);
	CHECK(txt.find("\ta b c\r\n") != std::string::npos);
	printf("evtcore: %d Prüfungen, %d Fehler\n", checks, fails);
	return fails != 0;
}
