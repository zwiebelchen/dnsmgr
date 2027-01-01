.PHONY: clean install install-boot install-demotion uninstall

CC = g++

CFLAGS = -Wall -c -O2 -std=c++17
CPPFLAGS = -Wall -c -O2 -std=c++17
LDFLAGS = `fox-config --libs`

PREFIX = /usr/local

ICONS = res/*/*.gif res/*/*.png res/*.gif
SOURCES = dcpromo.cpp ../common/ui/msgicons.cpp
OBJECTS = $(SOURCES:.cpp=.o)
DEPS = $(OBJECTS:.o=.d)

# Header-Abhaengigkeiten automatisch: der Compiler schreibt zu jeder .o eine
# .d mit allen eingebundenen Headern. Ohne das baut make eine .o nach einer
# Header-Aenderung nicht neu -- z.B. compmgmt.o nach der Aenderung des
# SvcPanel-Konstruktors in ../common/svc/svcpanel.h ("undefined reference").
DEPFLAGS = -MMD -MP
EXECUTABLE = dcpromo

CPPFLAGS += `fox-config --cflags`
CPPFLAGS += $(DEPFLAGS)

all: $(EXECUTABLE)

# Makefile: geaenderte Flags (und der erste Build mit -MMD, zu dem es noch
# keine .d gibt) bauen alles neu.
$(OBJECTS): res/foxres.h Makefile

res/foxres.h: $(ICONS)
	reswrap -s -p resico_ -z -d -o res/foxres.h $(ICONS)

$(EXECUTABLE): $(OBJECTS)
	$(CC) $(OBJECTS) -o $@ $(LDFLAGS)

clean:
	rm -f res/foxres.h $(OBJECTS) $(DEPS) $(EXECUTABLE)

install: install-boot install-demotion
	cp $(EXECUTABLE) $(PREFIX)/bin/$(EXECUTABLE)

# Startreihenfolge auf einem Domaenencontroller (siehe README): samba-ad-dc
# wartet auf die eigene IP-Adresse, der Anmeldebildschirm darauf, dass
# Samba Anmeldungen annimmt. Auf Rechnern ohne DC wirkungslos. Das Paket
# legt die Drop-ins nach /usr/lib/systemd/system (SYSTEMDDIR).
LIBDIR = $(PREFIX)/lib/ice2k
SYSTEMDDIR = /etc/systemd/system
install-boot:
	install -D -m 755 boot/ice2k-wait-own-ip $(DESTDIR)$(LIBDIR)/ice2k-wait-own-ip
	install -D -m 755 boot/ice2k-wait-dc $(DESTDIR)$(LIBDIR)/ice2k-wait-dc
	install -D -m 755 boot/zeitdienst $(DESTDIR)$(LIBDIR)/dcpromo/zeitdienst
	install -D -m 644 boot/samba-ad-dc-ice2k-wait-ip.conf $(DESTDIR)$(SYSTEMDDIR)/samba-ad-dc.service.d/ice2k-wait-ip.conf
	install -D -m 644 boot/lightdm-ice2k-wait-dc.conf $(DESTDIR)$(SYSTEMDDIR)/lightdm.service.d/ice2k-wait-dc.conf
	sed -i 's|@LIBDIR@|$(LIBDIR)|' $(DESTDIR)$(SYSTEMDDIR)/samba-ad-dc.service.d/ice2k-wait-ip.conf \
		$(DESTDIR)$(SYSTEMDDIR)/lightdm.service.d/ice2k-wait-dc.conf
	@if [ -z "$(DESTDIR)" ]; then systemctl daemon-reload 2>/dev/null || true; fi

install-demotion:
	install -D -m 644 demotion/demote.py $(DESTDIR)$(LIBDIR)/dcpromo/demote.py
	install -D -m 644 demotion/removedead.py $(DESTDIR)$(LIBDIR)/dcpromo/removedead.py

uninstall:
	rm -f $(LIBDIR)/dcpromo/zeitdienst $(LIBDIR)/dcpromo/demote.py $(LIBDIR)/dcpromo/removedead.py
	rm -f $(PREFIX)/bin/$(EXECUTABLE) $(LIBDIR)/ice2k-wait-own-ip $(LIBDIR)/ice2k-wait-dc
	rm -f $(SYSTEMDDIR)/samba-ad-dc.service.d/ice2k-wait-ip.conf $(SYSTEMDDIR)/lightdm.service.d/ice2k-wait-dc.conf

-include $(DEPS)

.PHONY: test
test:
	$(CC) -Wall -Wextra -std=c++17 test_joincore.cpp -o test_joincore && ./test_joincore
	python3 -m unittest discover -s demotion -v
