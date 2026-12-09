.PHONY: clean install uninstall enable disable

CC = g++

CPPFLAGS = -Wall -c -O2 -std=c++17
LDFLAGS = `fox-config --libs` `pkg-config --libs liblightdm-gobject-1 gobject-2.0 glib-2.0` -lX11

PREFIX = /usr/local
SYSCONFDIR = /etc

ICONS = res/icons/*.png
SOURCES = logon.cpp ../common/ui/msgicons.cpp
OBJECTS = $(SOURCES:.cpp=.o)
DEPS = $(OBJECTS:.o=.d)

DEPFLAGS = -MMD -MP
EXECUTABLE = ice2k-logon

CPPFLAGS += `fox-config --cflags` `pkg-config --cflags liblightdm-gobject-1`
CPPFLAGS += $(DEPFLAGS)

all: $(EXECUTABLE)

$(OBJECTS): res/foxres.h Makefile

res/foxres.h: $(ICONS)
	reswrap -s -p resico_ -z -d -o res/foxres.h $(ICONS)

$(EXECUTABLE): $(OBJECTS)
	$(CC) $(OBJECTS) -o $@ $(LDFLAGS)

clean:
	rm -f res/foxres.h $(OBJECTS) $(DEPS) $(EXECUTABLE)

# Greeter, Eintrag fuer LightDM und Beispielkonfiguration. Als Greeter
# aktiviert wird er erst mit "make enable" (bzw. von Hand, siehe README).
install: $(EXECUTABLE)
	install -D -m 755 $(EXECUTABLE) $(DESTDIR)$(PREFIX)/sbin/$(EXECUTABLE)
	install -D -m 644 ice2k-logon.desktop $(DESTDIR)/usr/share/xgreeters/ice2k-logon.desktop
	sed -i 's|^Exec=.*|Exec=$(PREFIX)/sbin/$(EXECUTABLE)|' $(DESTDIR)/usr/share/xgreeters/ice2k-logon.desktop
	test -e $(DESTDIR)$(SYSCONFDIR)/lightdm/ice2k-logon.conf || \
		install -D -m 644 ice2k-logon.conf $(DESTDIR)$(SYSCONFDIR)/lightdm/ice2k-logon.conf
	install -D -m 755 extract-msgina.sh $(DESTDIR)$(PREFIX)/sbin/ice2k-logon-extract-msgina

enable:
	install -D -m 644 50-ice2k-logon.conf $(DESTDIR)$(SYSCONFDIR)/lightdm/lightdm.conf.d/50-ice2k-logon.conf

disable:
	rm -f $(DESTDIR)$(SYSCONFDIR)/lightdm/lightdm.conf.d/50-ice2k-logon.conf

uninstall: disable
	rm -f $(DESTDIR)$(PREFIX)/sbin/$(EXECUTABLE) $(DESTDIR)$(PREFIX)/sbin/ice2k-logon-extract-msgina
	rm -f $(DESTDIR)/usr/share/xgreeters/ice2k-logon.desktop

-include $(DEPS)
