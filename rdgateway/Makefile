.PHONY: all test clean install install-lib uninstall

CC = g++
CPPFLAGS = -Wall -c -O2 -std=c++17 `fox-config --cflags` -MMD -MP
LDFLAGS = `fox-config --libs`
PYTHON ?= python3
PREFIX ?= /usr/local

ICONS = res/*.png ../common/mmc3/icons/*.png
SOURCES = rdgateway.cpp ../common/mmc3/mmc3.cpp ../common/mmc3/worker.cpp ../common/ui/msgicons.cpp ../common/mmc/mmc.cpp ../common/mmc/mmcicons.cpp
OBJECTS = $(SOURCES:.cpp=.o)
WORKER = core.py brokercore.py broker.py worker.py
EXECUTABLE = rdgateway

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
	install -d "$(DESTDIR)$(PREFIX)/lib/ice2k/rdgateway"
	install -m 644 $(WORKER) "$(DESTDIR)$(PREFIX)/lib/ice2k/rdgateway/"
	install -d "$(DESTDIR)$(PREFIX)/bin"
	printf '%s\n' '#!/bin/sh' 'exec /usr/bin/python3 -E "$(PREFIX)/lib/ice2k/rdgateway/broker.py" "$$@"' > "$(DESTDIR)$(PREFIX)/bin/rdgateway-broker"
	chmod 755 "$(DESTDIR)$(PREFIX)/bin/rdgateway-broker"
	install -D -m 644 ice2k-rdbroker@.service "$(DESTDIR)$(PREFIX)/lib/systemd/user/ice2k-rdbroker@.service"
	sed -i 's|/usr/bin/rdgateway-broker|$(PREFIX)/bin/rdgateway-broker|' "$(DESTDIR)$(PREFIX)/lib/systemd/user/ice2k-rdbroker@.service"

install: install-lib
	install -D -m 755 $(EXECUTABLE) "$(DESTDIR)$(PREFIX)/bin/$(EXECUTABLE)"

uninstall:
	rm -f "$(DESTDIR)$(PREFIX)/bin/$(EXECUTABLE)" "$(DESTDIR)$(PREFIX)/bin/rdgateway-broker" "$(DESTDIR)$(PREFIX)/lib/systemd/user/ice2k-rdbroker@.service"
	rm -rf "$(DESTDIR)$(PREFIX)/lib/ice2k/rdgateway"

-include $(OBJECTS:.o=.d)
