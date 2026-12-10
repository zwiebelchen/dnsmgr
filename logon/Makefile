.PHONY: clean deps install install-msgina install-cursors install-session install-skel install-mkhomedir uninstall enable disable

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

# Pakete zum Bauen und Betreiben (einmalig, vor "make"):
# LightDM, polkitd (sonst verweigert logind dem Greeter das Herunterfahren)
# und die Entwicklungsdateien von liblightdm.
deps:
	apt-get install -y --no-install-recommends lightdm polkitd liblightdm-gobject-dev pkgconf \
		icoutils imagemagick python3

$(OBJECTS): res/foxres.h Makefile

res/foxres.h: $(ICONS)
	reswrap -s -p resico_ -z -d -o res/foxres.h $(ICONS)

$(EXECUTABLE): $(OBJECTS)
	$(CC) $(OBJECTS) -o $@ $(LDFLAGS)

clean:
	rm -f res/foxres.h $(OBJECTS) $(DEPS) $(EXECUTABLE)

# Greeter, Eintrag fuer LightDM, Beispielkonfiguration, Mauszeiger,
# Sitzung "ice2k", /etc/skel-Vorlage und pam_mkhomedir. Als Greeter
# aktiviert wird er erst mit "make enable".
install: $(EXECUTABLE)
	install -D -m 755 $(EXECUTABLE) $(DESTDIR)$(PREFIX)/sbin/$(EXECUTABLE)
	install -D -m 644 ice2k-logon.desktop $(DESTDIR)/usr/share/xgreeters/ice2k-logon.desktop
	sed -i 's|^Exec=.*|Exec=$(PREFIX)/sbin/$(EXECUTABLE)|' $(DESTDIR)/usr/share/xgreeters/ice2k-logon.desktop
	test -e $(DESTDIR)$(SYSCONFDIR)/lightdm/ice2k-logon.conf || \
		install -D -m 644 ice2k-logon.conf $(DESTDIR)$(SYSCONFDIR)/lightdm/ice2k-logon.conf
	install -D -m 755 extract-msgina.sh $(DESTDIR)$(PREFIX)/sbin/ice2k-logon-extract-msgina
	install -D -m 755 avi2strip.py $(DESTDIR)$(PREFIX)/lib/ice2k-logon/avi2strip.py
	$(MAKE) install-cursors install-session install-skel install-mkhomedir
	@if [ -n "$(MSGINA)" ]; then $(MAKE) install-msgina; else \
		rm -rf $(MSGINA_DIR) && mkdir -p $(MSGINA_DIR) && \
		cp res/msgina/* $(MSGINA_DIR)/ && echo "Banner und Animation aus msgina.dll nach $(MSGINA_DIR) kopiert"; \
	fi

# Banner, Farbband und Tastatur-Animation liegen -- aus der deutschen
# msgina.dll (Windows 2000 SP4) ausgelesen -- in res/msgina und werden von
# "make install" kopiert. Aus einer anderen msgina.dll (z.B. anderer
# Sprache) neu auslesen:  sudo make install-msgina MSGINA=/pfad/msgina.dll
MSGINA_DIR = $(DESTDIR)/usr/share/ice2k-logon/msgina
install-msgina:
	@if [ -z "$(MSGINA)" ] || [ ! -r "$(MSGINA)" ]; then \
		echo "Aufruf: sudo make install-msgina MSGINA=/pfad/zu/msgina.dll"; exit 1; \
	fi
	rm -rf $(MSGINA_DIR)
	sh extract-msgina.sh "$(MSGINA)" $(MSGINA_DIR)

# Sitzung "ice2k" für LightDM: startet ~/.Xsession, ergänzt fehlende
# ice2k-Dateien aus /etc/skel.
install-session:
	install -D -m 755 ice2k-session $(DESTDIR)$(PREFIX)/bin/ice2k-session
	install -D -m 644 ice2k.desktop $(DESTDIR)/usr/share/xsessions/ice2k.desktop
	sed -i 's|^Exec=.*|Exec=$(PREFIX)/bin/ice2k-session|' $(DESTDIR)/usr/share/xsessions/ice2k.desktop

# ice2k-Vorlage für neue Homes (weitere lokale Benutzer, Domänenkonten):
# dieselben Dateien, die installer.sh ins eigene Home kopiert. Die großen
# Symbolthemen (LinXP, SE98, je ~45 MB) liegen einmal in /usr/share/icons;
# ~/.icons enthält nur Verweise darauf (ice2k greift über
# ~/.icons/LinXP/... auf sie zu). ~/.themes bleibt eine Kopie, weil
# ice2k das Farbschema dort je Benutzer umschreibt.
SKEL = $(DESTDIR)/etc/skel
ICONDIR = $(DESTDIR)/usr/share/icons
install-skel:
	@if [ -e "$(ICE2K)/.Xsession" ] && [ -d "$(ICE2K)/icewm-dir" ]; then \
		set -e; \
		rm -rf $(SKEL)/.icewm $(SKEL)/.icons $(SKEL)/.themes $(SKEL)/.idesktop $(SKEL)/.config/dunst; \
		mkdir -p $(SKEL)/.config $(SKEL)/.icons $(ICONDIR); \
		cp -a "$(ICE2K)/icewm-dir" $(SKEL)/.icewm; \
		cp -a "$(ICE2K)/.config/." $(SKEL)/.config/; \
		cp -a "$(ICE2K)/dunstcfg" $(SKEL)/.config/dunst; \
		for f in .foxrc .idesktop .themes .ideskrc .Xresources .gtkrc-2.0 .Xsession; do \
			cp -a "$(ICE2K)/$$f" $(SKEL)/; \
		done; \
		for t in "$(ICE2K)"/.icons/*; do \
			n=$$(basename "$$t"); \
			if [ "$$n" = default ]; then cp -a "$$t" $(SKEL)/.icons/; continue; fi; \
			rm -rf $(ICONDIR)/$$n; cp -a "$$t" $(ICONDIR)/; \
			ln -sfn /usr/share/icons/$$n $(SKEL)/.icons/$$n; \
		done; \
		chmod 755 $(SKEL)/.Xsession; \
		ln -sfn .Xsession $(SKEL)/.xinitrc; \
		{ git -C "$(ICE2K)" log -1 --format='%ct %h' 2>/dev/null || date +%s; } > $(SKEL)/.icewm/ice2k-stamp; \
		echo "ice2k-Vorlage nach $(SKEL) kopiert, Symbolthemen nach $(ICONDIR)"; \
	else \
		echo "WARNUNG: kein ice2k-Quellbaum unter $(ICE2K) -- /etc/skel nicht befüllt;"; \
		echo "         mit 'sudo make install-skel ICE2K=/pfad/zu/ice2k' nachholen"; \
	fi

# Home-Verzeichnis bei der ersten Anmeldung anlegen (Domänenkonten).
install-mkhomedir:
	@if [ -z "$(DESTDIR)" ]; then \
		if [ ! -f /usr/share/pam-configs/mkhomedir ]; then \
			install -D -m 644 pam-mkhomedir /usr/share/pam-configs/ice2k-mkhomedir; \
			DEBIAN_FRONTEND=noninteractive pam-auth-update --package; \
		else \
			DEBIAN_FRONTEND=noninteractive pam-auth-update --enable mkhomedir; \
		fi; \
		echo "pam_mkhomedir aktiviert"; \
	fi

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

# Greeter und Sitzung eintragen, LightDM beim Systemstart starten.
# Strg+Alt+Entf auf der Textkonsole löst dann keinen Neustart mehr aus.
enable:
	install -D -m 644 50-ice2k-logon.conf $(DESTDIR)$(SYSCONFDIR)/lightdm/lightdm.conf.d/50-ice2k-logon.conf
	systemctl enable lightdm
	systemctl set-default graphical.target
	systemctl mask ctrl-alt-del.target

disable:
	rm -f $(DESTDIR)$(SYSCONFDIR)/lightdm/lightdm.conf.d/50-ice2k-logon.conf
	-systemctl unmask ctrl-alt-del.target

uninstall: disable
	rm -f $(DESTDIR)$(PREFIX)/sbin/$(EXECUTABLE) $(DESTDIR)$(PREFIX)/sbin/ice2k-logon-extract-msgina
	rm -f $(DESTDIR)/usr/share/xgreeters/ice2k-logon.desktop
	rm -f $(DESTDIR)$(PREFIX)/bin/ice2k-session $(DESTDIR)/usr/share/xsessions/ice2k.desktop
	rm -rf $(DESTDIR)$(PREFIX)/lib/ice2k-logon

-include $(DEPS)
