.PHONY: clean install install-cursors uninstall enable disable

CC = g++

CPPFLAGS = -Wall -c -O2 -std=c++17
LDFLAGS = `fox-config --libs` `pkg-config --libs liblightdm-gobject-1 gobject-2.0 glib-2.0` -lX11

PREFIX = /usr/local
SYSCONFDIR = /etc

# Mauszeiger-Thema aus dem ice2k-Quellbaum (dort nur nach ~/.icons
# installiert). Unter sudo wird das Home des aufrufenden Benutzers
# genommen; sonst mit ICE2K=/pfad/zu/ice2k angeben.
CURSOR_THEME = standard-with-shadow
ICE2K ?= $(shell h=$$(getent passwd "$${SUDO_USER:-$$USER}" | cut -d: -f6); echo "$${h:-$$HOME}/ice2k")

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
	$(MAKE) install-cursors

# Windows-Mauszeiger systemweit, damit auch der Greeter-Benutzer sie findet.
install-cursors:
	@if [ -d "$(ICE2K)/.icons/$(CURSOR_THEME)/cursors" ]; then \
		mkdir -p $(DESTDIR)/usr/share/icons && \
		rm -rf $(DESTDIR)/usr/share/icons/$(CURSOR_THEME) && \
		cp -a "$(ICE2K)/.icons/$(CURSOR_THEME)" $(DESTDIR)/usr/share/icons/ && \
		echo "Mauszeiger $(CURSOR_THEME) nach /usr/share/icons kopiert"; \
	else \
		echo "WARNUNG: $(ICE2K)/.icons/$(CURSOR_THEME) nicht gefunden -- Mauszeiger"; \
		echo "         mit 'sudo make install-cursors ICE2K=/pfad/zu/ice2k' nachholen"; \
	fi

enable:
	install -D -m 644 50-ice2k-logon.conf $(DESTDIR)$(SYSCONFDIR)/lightdm/lightdm.conf.d/50-ice2k-logon.conf

disable:
	rm -f $(DESTDIR)$(SYSCONFDIR)/lightdm/lightdm.conf.d/50-ice2k-logon.conf

uninstall: disable
	rm -f $(DESTDIR)$(PREFIX)/sbin/$(EXECUTABLE) $(DESTDIR)$(PREFIX)/sbin/ice2k-logon-extract-msgina
	rm -f $(DESTDIR)/usr/share/xgreeters/ice2k-logon.desktop

-include $(DEPS)
