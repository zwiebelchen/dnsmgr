.PHONY: clean test install uninstall

CC = g++

CFLAGS = -Wall -c -O2 -std=c++17
CPPFLAGS = -Wall -c -O2 -std=c++17
LDFLAGS = `fox-config --libs`

PREFIX = /usr/local

ICONS = res/*/*.png res/*.gif
SOURCES = perfmon.cpp sysmon.cpp pdcore.cpp ../common/ui/msgicons.cpp ../common/mmc/mmc.cpp ../common/mmc/mmcicons.cpp
OBJECTS = $(SOURCES:.cpp=.o)
DEPS = $(OBJECTS:.o=.d)

# Header-Abhaengigkeiten automatisch: der Compiler schreibt zu jeder .o eine
# .d mit allen eingebundenen Headern. Ohne das baut make eine .o nach einer
# Header-Aenderung nicht neu -- z.B. compmgmt.o nach der Aenderung des
# SvcPanel-Konstruktors in ../common/svc/svcpanel.h ("undefined reference").
DEPFLAGS = -MMD -MP
EXECUTABLE = perfmon

CPPFLAGS += `fox-config --cflags`
CPPFLAGS += $(DEPFLAGS)

all: $(EXECUTABLE) perflogd

# Der Dienst kommt ohne FOX aus.
perflogd: perflogd.cpp pdcore.cpp pdcore.h
	$(CC) -Wall -O2 -std=c++17 perflogd.cpp pdcore.cpp -o $@

# Makefile: geaenderte Flags (und der erste Build mit -MMD, zu dem es noch
# keine .d gibt) bauen alles neu.
$(OBJECTS): res/foxres.h Makefile

res/foxres.h: $(ICONS)
	reswrap -s -p resico_ -z -d -o res/foxres.h $(ICONS)

$(EXECUTABLE): $(OBJECTS)
	$(CC) $(OBJECTS) -o $@ $(LDFLAGS)

test:
	$(CC) -Wall -std=c++17 test_pdcore.cpp pdcore.cpp -o test_pdcore && ./test_pdcore

clean:
	rm -f res/foxres.h $(OBJECTS) $(DEPS) $(EXECUTABLE) perflogd test_pdcore

install:
	cp $(EXECUTABLE) $(PREFIX)/bin/$(EXECUTABLE)
	install -D -m 755 perflogd $(PREFIX)/lib/ice2k/perflogd

uninstall:
	rm -f $(PREFIX)/bin/$(EXECUTABLE) $(PREFIX)/lib/ice2k/perflogd

-include $(DEPS)
