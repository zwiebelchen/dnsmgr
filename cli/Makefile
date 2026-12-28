# Kommandozeilenprogramme ohne Oberfläche: dieselben Kerne wie dnsmgr,
# dhcpmgr und hvmgr, Ausgabe als JSON. Benutzt vom Admin Center (../wac).
.PHONY: all test clean install uninstall
CC = g++
CPPFLAGS = -Wall -O2 -std=c++17
PREFIX = /usr/local

all: ice2k-dns ice2k-dhcp ice2k-hv

ice2k-dns: ice2k-dns.cpp run.h ../dnsmgr/dnscore.cpp ../dnsmgr/dnscore.h
	$(CC) $(CPPFLAGS) -o $@ ice2k-dns.cpp ../dnsmgr/dnscore.cpp

ice2k-dhcp: ice2k-dhcp.cpp run.h ../dhcpmgr/dhcpcore.h
	$(CC) $(CPPFLAGS) -o $@ ice2k-dhcp.cpp

ice2k-hv: ice2k-hv.cpp run.h ../hvmgr/hvcore.cpp ../hvmgr/hvcore.h ../hvmgr/xml.h
	$(CC) $(CPPFLAGS) -o $@ ice2k-hv.cpp ../hvmgr/hvcore.cpp

test: all
	sh test_dhcp.sh

clean:
	rm -f ice2k-dns ice2k-dhcp ice2k-hv

install: all
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 755 ice2k-dns ice2k-dhcp ice2k-hv $(DESTDIR)$(PREFIX)/bin/

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/ice2k-dns $(DESTDIR)$(PREFIX)/bin/ice2k-dhcp $(DESTDIR)$(PREFIX)/bin/ice2k-hv
