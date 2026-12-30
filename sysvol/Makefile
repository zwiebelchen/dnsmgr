.PHONY: all test clean install install-lib uninstall

CC = g++
CPPFLAGS = -Wall -c -O2 -std=c++17 `fox-config --cflags` -MMD -MP
LDFLAGS = `fox-config --libs`
PYTHON ?= python3
PREFIX ?= /usr/local
SYSTEMDDIR ?= /etc/systemd/system

ICONS = res/*.png ../common/mmc3/icons/*.png
SOURCES = sysvolmgr.cpp ../common/mmc3/mmc3.cpp ../common/mmc3/worker.cpp ../common/ui/msgicons.cpp ../common/mmc/mmc.cpp ../common/mmc/mmcicons.cpp
OBJECTS = $(SOURCES:.cpp=.o)
WORKER = core.py ctl.py worker.py
EXECUTABLE = sysvolmgr

all: $(EXECUTABLE)

$(OBJECTS): res/foxres.h Makefile

res/foxres.h: $(wildcard $(ICONS))
	reswrap -s -p resico_ -z -d -o res/foxres.h $(ICONS)

$(EXECUTABLE): $(OBJECTS)
	$(CC) $(OBJECTS) -o $@ $(LDFLAGS) -pthread

test:
	$(PYTHON) -m unittest -v

clean:
	rm -rf res/foxres.h $(OBJECTS) $(OBJECTS:.o=.d) $(EXECUTABLE) __pycache__

install-lib:
	install -d "$(DESTDIR)$(PREFIX)/lib/ice2k/sysvol"
	install -m 644 $(WORKER) "$(DESTDIR)$(PREFIX)/lib/ice2k/sysvol/"
	install -d "$(DESTDIR)$(PREFIX)/bin"
	printf '%s\n' '#!/bin/sh' 'exec /usr/bin/python3 -Es "$(PREFIX)/lib/ice2k/sysvol/ctl.py" "$$@"' > "$(DESTDIR)$(PREFIX)/bin/sysvolctl"
	chmod 755 "$(DESTDIR)$(PREFIX)/bin/sysvolctl"
	install -D -m 644 ice2k-sysvol.service "$(DESTDIR)$(SYSTEMDDIR)/ice2k-sysvol.service"
	sed -i 's|@PREFIX@|$(PREFIX)|g' "$(DESTDIR)$(SYSTEMDDIR)/ice2k-sysvol.service"
	install -D -m 644 ice2k-sysvol.timer "$(DESTDIR)$(SYSTEMDDIR)/ice2k-sysvol.timer"
	@if [ -z "$(DESTDIR)" ] && [ -d /run/systemd/system ]; then systemctl daemon-reload; fi

install: install-lib
	install -D -m 755 $(EXECUTABLE) "$(DESTDIR)$(PREFIX)/bin/$(EXECUTABLE)"

uninstall:
	systemctl disable --now ice2k-sysvol.timer 2>/dev/null || true
	rm -f "$(DESTDIR)$(PREFIX)/bin/sysvolctl" "$(DESTDIR)$(SYSTEMDDIR)/ice2k-sysvol.service" "$(DESTDIR)$(SYSTEMDDIR)/ice2k-sysvol.timer"
	rm -f "$(DESTDIR)$(PREFIX)/bin/$(EXECUTABLE)"
	rm -rf "$(DESTDIR)$(PREFIX)/lib/ice2k/sysvol"

-include $(OBJECTS:.o=.d)
