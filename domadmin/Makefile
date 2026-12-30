.PHONY: clean install uninstall

CC = g++

CFLAGS = -Wall -c -O2 -std=c++17
CPPFLAGS = -Wall -c -O2 -std=c++17
LDFLAGS = `fox-config --libs`

PREFIX = /usr/local

ICONS = res/*/*.gif res/*/*.png res/*.gif ../common/mmc3/icons/*.png
SOURCES = domadmin.cpp ../common/ui/msgicons.cpp ../common/mmc/mmc.cpp ../common/mmc/mmcicons.cpp ../common/mmc3/mmc3.cpp ../common/mmc3/worker.cpp
OBJECTS = $(SOURCES:.cpp=.o)
DEPS = $(OBJECTS:.o=.d)

# Header-Abhaengigkeiten automatisch: der Compiler schreibt zu jeder .o eine
# .d mit allen eingebundenen Headern. Ohne das baut make eine .o nach einer
# Header-Aenderung nicht neu -- z.B. compmgmt.o nach der Aenderung des
# SvcPanel-Konstruktors in ../common/svc/svcpanel.h ("undefined reference").
DEPFLAGS = -MMD -MP
EXECUTABLE = domadmin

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
	rm -f res/foxres.h $(OBJECTS) $(DEPS) $(EXECUTABLE) test_trustcore

install: install-adlevels
	cp $(EXECUTABLE) $(PREFIX)/bin/$(EXECUTABLE)

.PHONY: install-adlevels
install-adlevels:
	install -D -m 644 adlevels.py $(DESTDIR)$(PREFIX)/lib/ice2k/domadmin-adlevels

uninstall:
	rm -f $(PREFIX)/bin/$(EXECUTABLE) $(PREFIX)/lib/ice2k/domadmin-adlevels

-include $(DEPS)

.PHONY: test
test:
	$(CC) -Wall -Wextra -std=c++17 test_trustcore.cpp -o test_trustcore && ./test_trustcore
	python3 -m unittest -v test_adlevels.py
