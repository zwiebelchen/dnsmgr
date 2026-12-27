.PHONY: clean test install uninstall

CC = g++

CFLAGS = -Wall -c -O2 -std=c++17
CPPFLAGS = -Wall -c -O2 -std=c++17
LDFLAGS = `fox-config --libs` -lboost_json

PREFIX = /usr/local

ICONS = res/*/*.gif res/*/*.png res/*.gif
SOURCES = dhcpmgr.cpp ../common/ui/msgicons.cpp ../common/mmc/mmc.cpp ../common/mmc/mmcicons.cpp
OBJECTS = $(SOURCES:.cpp=.o)
DEPS = $(OBJECTS:.o=.d)

# Header-Abhaengigkeiten automatisch: der Compiler schreibt zu jeder .o eine
# .d mit allen eingebundenen Headern. Ohne das baut make eine .o nach einer
# Header-Aenderung nicht neu -- z.B. compmgmt.o nach der Aenderung des
# SvcPanel-Konstruktors in ../common/svc/svcpanel.h ("undefined reference").
DEPFLAGS = -MMD -MP
EXECUTABLE = dhcpmgr

CPPFLAGS += `fox-config --cflags`
CPPFLAGS += $(DEPFLAGS)

all: $(EXECUTABLE)

# Makefile: geaenderte Flags (und der erste Build mit -MMD, zu dem es noch
# keine .d gibt) bauen alles neu.
$(OBJECTS): res/foxres.h Makefile

# Icons als C-Resourcen einbetten, genau wie bei dnsmgr
res/foxres.h: $(ICONS)
	reswrap -s -p resico_ -z -d -o res/foxres.h $(ICONS)

$(EXECUTABLE): $(OBJECTS)
	$(CC) $(OBJECTS) -o $@ $(LDFLAGS)

test:
	$(CC) -std=c++17 -Wall test_dhcpcore.cpp -lboost_json -o test_dhcpcore && ./test_dhcpcore

clean:
	rm -f res/foxres.h $(OBJECTS) $(DEPS) $(EXECUTABLE) test_dhcpcore

install:
	cp $(EXECUTABLE) $(PREFIX)/bin/$(EXECUTABLE)

uninstall:
	rm -f $(PREFIX)/bin/$(EXECUTABLE)

-include $(DEPS)
