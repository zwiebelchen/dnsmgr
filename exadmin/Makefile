.PHONY: clean install uninstall test

CC = g++

CPPFLAGS = -Wall -c -O2 -std=c++17
LDFLAGS = `fox-config --libs`

PREFIX = /usr/local

ICONS = res/*/*.gif res/*/*.png
SOURCES = exadmin.cpp imcore.cpp ../common/ui/msgicons.cpp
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

# GUI-freier Kern gegen ein echtes Prosody (als root; ohne Prosody nur die reinen Tests)
test: test_imcore.cpp imcore.cpp imcore.h
	$(CC) -Wall -std=c++17 -o test_imcore test_imcore.cpp imcore.cpp && ./test_imcore

clean:
	rm -f res/foxres.h $(OBJECTS) $(DEPS) $(EXECUTABLE) test_imcore

install:
	cp $(EXECUTABLE) $(PREFIX)/bin/$(EXECUTABLE)

uninstall:
	rm -f $(PREFIX)/bin/$(EXECUTABLE)

-include $(DEPS)
