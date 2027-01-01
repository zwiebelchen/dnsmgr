# Kommandozeilenprogramme ohne Oberfläche: dieselben Kerne wie dnsmgr,
# dhcpmgr und hvmgr, Ausgabe als JSON. Benutzt vom Admin Center (../wac).
.PHONY: all test clean install install-ha uninstall
CC = g++
CPPFLAGS = -Wall -O2 -std=c++17
PREFIX = /usr/local

all: ice2k-dns ice2k-dhcp ice2k-hv

ice2k-dns: ice2k-dns.cpp run.h ../dnsmgr/dnscore.cpp ../dnsmgr/dnscore.h
	$(CC) $(CPPFLAGS) -o $@ ice2k-dns.cpp ../dnsmgr/dnscore.cpp

ice2k-dhcp: ice2k-dhcp.cpp run.h ../dhcpmgr/dhcpcore.h
	$(CC) $(CPPFLAGS) -o $@ ice2k-dhcp.cpp

ice2k-hv: ice2k-hv.cpp run.h ../hvmgr/hvcore.cpp ../hvmgr/shrink.cpp ../hvmgr/hvcore.h ../hvmgr/xml.h
	$(CC) $(CPPFLAGS) -o $@ ice2k-hv.cpp ../hvmgr/hvcore.cpp ../hvmgr/shrink.cpp -lz

test: all
	sh test_dhcp.sh
	cd ../common/haops && python3 -m unittest -v test_smb test_smbha test_drbd test_iscsi test_container test_jit test_migration

clean:
	rm -f ice2k-dns ice2k-dhcp ice2k-hv

install: all install-ha
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 755 ice2k-dns ice2k-dhcp ice2k-hv $(DESTDIR)$(PREFIX)/bin/

install-ha:
	install -d $(DESTDIR)$(PREFIX)/lib/ice2k/haops
	install -m 644 ../common/haops/hostops.py ../common/haops/smb_core.py ../common/haops/smb_worker.py ../common/haops/smbha.py ../common/haops/smb_guard.py ../common/haops/drbd_core.py ../common/haops/drbd_worker.py ../common/haops/iscsi_core.py ../common/haops/iscsi_worker.py ../common/haops/container_core.py ../common/haops/container_worker.py ../common/haops/jit_core.py ../common/haops/jit_worker.py ../common/haops/migration_core.py ../common/haops/migration_worker.py $(DESTDIR)$(PREFIX)/lib/ice2k/haops/
	install -m 755 ../common/haops/ctdb_lock.py $(DESTDIR)$(PREFIX)/lib/ice2k/haops/ctdb_lock.py
	install -D -m 644 ../common/haops/compat_smb_guard.py $(DESTDIR)$(PREFIX)/lib/ice2k/smbmgr/guard.py
	install -D -m 644 ../common/haops/compat_smb_worker.py $(DESTDIR)$(PREFIX)/lib/ice2k/smbmgr/worker.py
	install -D -m 644 ../common/haops/compat_drbd_worker.py $(DESTDIR)$(PREFIX)/lib/ice2k/drbdmgr/worker.py

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/ice2k-dns $(DESTDIR)$(PREFIX)/bin/ice2k-dhcp $(DESTDIR)$(PREFIX)/bin/ice2k-hv
