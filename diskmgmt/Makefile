.PHONY: clean install uninstall

CC = g++

CFLAGS = -Wall -c -O2 -std=c++17
CPPFLAGS = -Wall -c -O2 -std=c++17
LDFLAGS = `fox-config --libs`

PREFIX = /usr/local

ICONS = res/*/*.gif res/*/*.png res/*.gif
SOURCES = diskmgmt.cpp ../common/disk/diskcore.cpp ../common/disk/diskops.cpp ../common/disk/diskpanel.cpp ../common/disk/sandlg.cpp ../common/disk/iscsicpl.cpp ../common/shadow/shadowcore.cpp ../common/shadow/shadowpanel.cpp ../common/ui/msgicons.cpp ../common/mmc/mmc.cpp ../common/mmc/mmcicons.cpp ../common/mmc3/mmc3.cpp ../common/mmc3/worker.cpp ../common/haops/console.cpp
OBJECTS = $(SOURCES:.cpp=.o)
DEPS = $(OBJECTS:.o=.d)

# Header-Abhaengigkeiten automatisch: der Compiler schreibt zu jeder .o eine
# .d mit allen eingebundenen Headern. Ohne das baut make eine .o nach einer
# Header-Aenderung nicht neu -- z.B. compmgmt.o nach der Aenderung des
# SvcPanel-Konstruktors in ../common/svc/svcpanel.h ("undefined reference").
DEPFLAGS = -MMD -MP
EXECUTABLE = diskmgmt

CPPFLAGS += `fox-config --cflags`
CPPFLAGS += $(DEPFLAGS)

all: $(EXECUTABLE)

# Makefile: geaenderte Flags (und der erste Build mit -MMD, zu dem es noch
# keine .d gibt) bauen alles neu.
$(OBJECTS): res/foxres.h Makefile

res/foxres.h: $(ICONS)
	reswrap -s -p resico_ -z -d -o res/foxres.h $(ICONS)

$(EXECUTABLE): $(OBJECTS)
	$(CC) $(OBJECTS) -o $@ $(LDFLAGS) -pthread

test_svccore: ../common/svc/test_svccore.cpp ../common/svc/svccore.cpp
	$(CC) -Wall -std=c++17 -o ../common/svc/test_svccore.cpp ../common/svc/svccore.cpp

clean:
	rm -f res/foxres.h $(OBJECTS) $(DEPS) $(EXECUTABLE)

install:
	cp $(EXECUTABLE) $(PREFIX)/bin/$(EXECUTABLE)

uninstall:
	rm -f $(PREFIX)/bin/$(EXECUTABLE)

-include $(DEPS)
