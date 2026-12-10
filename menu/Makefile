# Einträge für "Programme > Verwaltung" (Startmenü von ice2k) und andere
# Menüs, die .desktop-Dateien lesen. ice2k baut das Untermenü aus allen
# .desktop-Dateien mit der Kategorie X-Ice2k-AdminTools; NoDisplay=true
# hält sie aus den allgemeinen Programmlisten heraus.
#
#   sudo make install            alle Einträge (für "make install" der Programme)
#   sudo make install ONLY="dnsmgr dhcpmgr"   nur für diese Programme
#
# Die Debian-Pakete (packaging/build-debs.sh) bringen ihre Einträge selbst mit.
.PHONY: install uninstall

PREFIX = /usr/local
APPDIR = $(DESTDIR)$(PREFIX)/share/applications
ICONDIR = $(DESTDIR)$(PREFIX)/share/icons/hicolor/16x16/apps
ONLY =

install:
	@grep -v '^#' entries.txt | while IFS='|' read -r entry prog; do \
		if [ -n "$(ONLY)" ]; then case " $(ONLY) " in *" $$prog "*) ;; *) continue ;; esac; fi; \
		install -D -m 644 $$entry.desktop $(APPDIR)/$$entry.desktop; \
		sed -i 's|^Icon=.*|Icon=$(PREFIX)/share/icons/hicolor/16x16/apps/'$$entry'.png|' $(APPDIR)/$$entry.desktop; \
		install -D -m 644 icons/$$entry.png $(ICONDIR)/$$entry.png; \
		echo "  $$entry"; \
	done

uninstall:
	@grep -v '^#' entries.txt | while IFS='|' read -r entry prog; do \
		rm -f $(APPDIR)/$$entry.desktop $(ICONDIR)/$$entry.png; \
	done
