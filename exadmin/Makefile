.PHONY: clean install uninstall test

CC = g++

CPPFLAGS = -Wall -c -O2 -std=c++17
LDFLAGS = `fox-config --libs`

PREFIX = /usr/local

ICONS = res/*/*.gif res/*/*.png
SOURCES = exadmin.cpp imcore.cpp excore.cpp ../common/ui/msgicons.cpp
OBJECTS = $(SOURCES:.cpp=.o)
DEPS = $(OBJECTS:.o=.d)
DEPFLAGS = -MMD -MP
EXECUTABLE = exadmin

CPPFLAGS += `fox-config --cflags`
CPPFLAGS += $(DEPFLAGS)

all: $(EXECUTABLE)

$(OBJECTS): res/foxres.h Makefile

res/foxres.h: $(ICONS)
	reswrap -s -p resico_ -z -d -o res/foxres.h $(ICONS)

$(EXECUTABLE): $(OBJECTS)
	$(CC) $(OBJECTS) -o $@ $(LDFLAGS)

# GUI-freie Kerne: imcore gegen ein echtes Prosody, excore gegen Samba-AD,
# Postfix und Dovecot (als root; sonst nur die reinen Tests)
test: test_imcore.cpp test_excore.cpp imcore.cpp excore.cpp imcore.h excore.h ../common/exchange/exchange.h
	$(CC) -Wall -std=c++17 -o test_imcore test_imcore.cpp imcore.cpp && ./test_imcore
	$(CC) -Wall -std=c++17 -o test_excore test_excore.cpp excore.cpp imcore.cpp && ./test_excore

clean:
	rm -f res/foxres.h $(OBJECTS) $(DEPS) $(EXECUTABLE) test_imcore test_excore

install:
	cp $(EXECUTABLE) $(PREFIX)/bin/$(EXECUTABLE)

uninstall:
	rm -f $(PREFIX)/bin/$(EXECUTABLE)

-include $(DEPS)
