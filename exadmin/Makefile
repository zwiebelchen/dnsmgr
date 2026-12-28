.PHONY: clean install uninstall test

CC = g++

CPPFLAGS = -Wall -c -O2 -std=c++17
LDFLAGS = `fox-config --libs`

PREFIX = /usr/local

ICONS = res/*/*.gif res/*/*.png
SOURCES = exadmin.cpp imcore.cpp excore.cpp spamcore.cpp owacore.cpp ../common/ui/msgicons.cpp ../common/mmc/mmc.cpp ../common/mmc/mmcicons.cpp
OBJECTS = $(SOURCES:.cpp=.o)
# Exchange 2000-Installations-Assistent (exsetup /forestprep, /domainprep)
SETUP_SOURCES = exsetup.cpp setupcore.cpp excore.cpp imcore.cpp owacore.cpp ../common/ui/msgicons.cpp
SETUP_OBJECTS = $(SETUP_SOURCES:.cpp=.o)
DEPS = $(sort $(OBJECTS:.o=.d) $(SETUP_OBJECTS:.o=.d))
DEPFLAGS = -MMD -MP
EXECUTABLE = exadmin

CPPFLAGS += `fox-config --cflags`
CPPFLAGS += $(DEPFLAGS)

all: $(EXECUTABLE) exsetup

$(OBJECTS) $(SETUP_OBJECTS): res/foxres.h Makefile

res/foxres.h: $(ICONS)
	reswrap -s -p resico_ -z -d -o res/foxres.h $(ICONS)

$(EXECUTABLE): $(OBJECTS)
	$(CC) $(OBJECTS) -o $@ $(LDFLAGS)

exsetup: $(SETUP_OBJECTS)
	$(CC) $(SETUP_OBJECTS) -o $@ $(LDFLAGS) -pthread

# GUI-freie Kerne: imcore gegen ein echtes Prosody, excore gegen Samba-AD,
# Postfix und Dovecot (als root; sonst nur die reinen Tests)
test: test_imcore.cpp test_excore.cpp test_setupcore.cpp test_owacore.cpp imcore.cpp excore.cpp setupcore.cpp owacore.cpp imcore.h excore.h setupcore.h owacore.h ../common/exchange/exchange.h
	$(CC) -Wall -std=c++17 -o test_imcore test_imcore.cpp imcore.cpp && ./test_imcore
	$(CC) -Wall -std=c++17 -o test_excore test_excore.cpp excore.cpp imcore.cpp && ./test_excore
	$(CC) -Wall -std=c++17 -o test_setupcore test_setupcore.cpp setupcore.cpp excore.cpp imcore.cpp owacore.cpp && ./test_setupcore
	$(CC) -Wall -std=c++17 -o test_exfilter test_exfilter.cpp excore.cpp imcore.cpp && ./test_exfilter
	$(CC) -Wall -std=c++17 -o test_owacore test_owacore.cpp owacore.cpp excore.cpp imcore.cpp && ./test_owacore

clean:
	rm -f res/foxres.h $(OBJECTS) $(SETUP_OBJECTS) $(DEPS) $(EXECUTABLE) exsetup test_imcore test_excore test_setupcore test_owacore test_exfilter

install:
	cp $(EXECUTABLE) exsetup $(PREFIX)/bin/

uninstall:
	rm -f $(PREFIX)/bin/$(EXECUTABLE) $(PREFIX)/bin/exsetup

-include $(DEPS)
