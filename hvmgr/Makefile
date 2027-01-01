.PHONY: clean test install uninstall

CC = g++

CFLAGS = -Wall -c -O2 -std=c++17
CPPFLAGS = -Wall -c -O2 -std=c++17
LDFLAGS = `fox-config --libs` -lboost_json -lvncclient `pkg-config --libs spice-client-glib-2.0` -lX11 -lz -lpthread

PREFIX = /usr/local

ICONS = res/*/*.png res/*.gif
SOURCES = hvmgr.cpp hvdialogs.cpp vmconnect.cpp spicelink.cpp pvedialogs.cpp shareddisk.cpp shrink.cpp movedialogs.cpp transfer.cpp hvcore.cpp ../common/sysrun/sysrun.cpp ../common/ui/msgicons.cpp ../common/mmc/mmc.cpp ../common/mmc/mmcicons.cpp
OBJECTS = $(SOURCES:.cpp=.o)
DEPS = $(OBJECTS:.o=.d)

# Header-Abhaengigkeiten automatisch: der Compiler schreibt zu jeder .o eine
# .d mit allen eingebundenen Headern. Ohne das baut make eine .o nach einer
# Header-Aenderung nicht neu -- z.B. compmgmt.o nach der Aenderung des
# SvcPanel-Konstruktors in ../common/svc/svcpanel.h ("undefined reference").
DEPFLAGS = -MMD -MP
EXECUTABLE = hvmgr

CPPFLAGS += `fox-config --cflags` `pkg-config --cflags spice-client-glib-2.0`
CPPFLAGS += $(DEPFLAGS)

all: $(EXECUTABLE)

# Makefile: geaenderte Flags (und der erste Build mit -MMD, zu dem es noch
# keine .d gibt) bauen alles neu.
$(OBJECTS): res/foxres.h Makefile

res/foxres.h: $(ICONS)
	reswrap -s -p resico_ -z -d -o res/foxres.h $(ICONS)

$(EXECUTABLE): $(OBJECTS)
	$(CC) $(OBJECTS) -o $@ $(LDFLAGS)

test_transfer: test_transfer.cpp transfer.o hvcore.o shrink.o
	$(CC) -Wall -std=c++17 $^ -lboost_json -lz -o $@

test:
	$(CC) -Wall -std=c++17 test_hvcore.cpp hvcore.cpp shrink.cpp -lboost_json -lz -o test_hvcore && ./test_hvcore

clean:
	rm -f res/foxres.h $(OBJECTS) $(DEPS) $(EXECUTABLE) test_hvcore test_transfer

install:
	cp $(EXECUTABLE) $(PREFIX)/bin/$(EXECUTABLE)

uninstall:
	rm -f $(PREFIX)/bin/$(EXECUTABLE)

-include $(DEPS)
