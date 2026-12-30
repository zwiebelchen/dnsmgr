.PHONY: all test clean install install-lib uninstall

CC = g++
CPPFLAGS = -Wall -c -O2 -std=c++17 `fox-config --cflags` -MMD -MP
LDFLAGS = `fox-config --libs`
PYTHON ?= python3
PREFIX ?= /usr/local

ICONS = res/*.png ../common/mmc3/icons/*.png
SOURCES = ipamgr.cpp ../common/mmc3/mmc3.cpp ../common/mmc3/worker.cpp ../common/ui/msgicons.cpp ../common/mmc/mmc.cpp ../common/mmc/mmcicons.cpp
OBJECTS = $(SOURCES:.cpp=.o)
WORKER = core.py worker.py setupcore.py ../common/identitydeploy/deploycore.py ../common/identitydeploy/deployworker.py
EXECUTABLE = ipamgr

all: $(EXECUTABLE)

$(OBJECTS): res/foxres.h Makefile

res/foxres.h: $(wildcard $(ICONS))
	reswrap -s -p resico_ -z -d -o res/foxres.h $(ICONS)

$(EXECUTABLE): $(OBJECTS)
	$(CC) $(OBJECTS) -o $@ $(LDFLAGS) -pthread

test:
	$(PYTHON) -m unittest -v
	cd ../common/identitydeploy && $(PYTHON) -m unittest -v

clean:
	rm -rf res/foxres.h $(OBJECTS) $(OBJECTS:.o=.d) $(EXECUTABLE) __pycache__

install-lib:
	install -d "$(DESTDIR)$(PREFIX)/lib/ice2k/ipamgr"
	install -m 644 $(WORKER) "$(DESTDIR)$(PREFIX)/lib/ice2k/ipamgr/"

install: install-lib
	install -D -m 755 $(EXECUTABLE) "$(DESTDIR)$(PREFIX)/bin/$(EXECUTABLE)"

uninstall:
	rm -f "$(DESTDIR)$(PREFIX)/bin/$(EXECUTABLE)"
	rm -rf "$(DESTDIR)$(PREFIX)/lib/ice2k/ipamgr"

-include $(OBJECTS:.o=.d)
