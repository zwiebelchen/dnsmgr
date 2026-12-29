.PHONY: clean test install uninstall

CC = g++

CFLAGS = -Wall -c -O2 -std=c++17
CPPFLAGS = -Wall -c -O2 -std=c++17
LDFLAGS = `fox-config --libs`

PREFIX = /usr/local

ICONS = res/*/*.png res/*.gif
SOURCES = ntbackup.cpp backupcore.cpp ../common/sysrun/sysrun.cpp ../common/ui/msgicons.cpp ../common/mmc/mmc.cpp ../common/mmc/mmcicons.cpp
OBJECTS = $(SOURCES:.cpp=.o)
DEPS = $(OBJECTS:.o=.d)

# Header-Abhaengigkeiten automatisch: der Compiler schreibt zu jeder .o eine
# .d mit allen eingebundenen Headern. Ohne das baut make eine .o nach einer
# Header-Aenderung nicht neu -- z.B. compmgmt.o nach der Aenderung des
# SvcPanel-Konstruktors in ../common/svc/svcpanel.h ("undefined reference").
DEPFLAGS = -MMD -MP
EXECUTABLE = ntbackup

CPPFLAGS += `fox-config --cflags`
CPPFLAGS += $(DEPFLAGS)

all: $(EXECUTABLE)

# Makefile: geaenderte Flags (und der erste Build mit -MMD, zu dem es noch
# keine .d gibt) bauen alles neu.
$(OBJECTS): res/foxres.h Makefile

# Der Dienstteil steckt im Programm
agent.h: ice2k-backup.py Makefile
	(printf 'static const char AGENT[] = R"PYTHON('; cat ice2k-backup.py; printf ')PYTHON";\n') > $@
backupcore.o: agent.h

res/foxres.h: $(ICONS)
	reswrap -s -p resico_ -z -d -o res/foxres.h $(ICONS)

$(EXECUTABLE): $(OBJECTS)
	$(CC) $(OBJECTS) -o $@ $(LDFLAGS)

test: agent.h
	python3 -m unittest -v test_ad_recovery.py
	$(CC) -Wall -std=c++17 test_backupcore.cpp backupcore.cpp -o test_backupcore && ./test_backupcore

clean:
	rm -f agent.h res/foxres.h $(OBJECTS) $(DEPS) $(EXECUTABLE) test_backupcore

install:
	cp $(EXECUTABLE) $(PREFIX)/bin/$(EXECUTABLE)

uninstall:
	rm -f $(PREFIX)/bin/$(EXECUTABLE)

-include $(DEPS)
