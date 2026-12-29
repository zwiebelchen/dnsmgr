# Admin Center: reines HTML/CSS/JavaScript, es gibt nichts zu übersetzen
.PHONY: all check install uninstall clean
PREFIX = /usr/local
# Cockpit sucht seine Pakete unter /usr/share und /usr/local/share
DEST = $(DESTDIR)$(PREFIX)/share/cockpit/ice2k-wac

all:

check:
	node tests/test_core.js
	node tests/test_ha.js

install:
	install -d $(DEST) $(DESTDIR)$(PREFIX)/sbin
	install -m 644 ice2k-wac/* $(DEST)/
	install -m 755 ice2k-wac-setup $(DESTDIR)$(PREFIX)/sbin/ice2k-wac-setup

uninstall:
	rm -rf $(DEST) $(DESTDIR)$(PREFIX)/sbin/ice2k-wac-setup

clean:
