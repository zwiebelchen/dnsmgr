# Outlook Web Access (ice2k) -- Python-Paket ice2k_owa, kein Übersetzen nötig.
#
#   make test                 Tests ohne Dienste
#   sudo make install         nach $(PREFIX)/share/ice2k-owa (exsetup findet es dort)
#   make run                  zum Ausprobieren: python3 -m ice2k_owa --debug
.PHONY: all test install uninstall run clean

PREFIX = /usr/local
SHARE = $(DESTDIR)$(PREFIX)/share/ice2k-owa

all:

test:
	python3 -m unittest discover -s tests

install:
	mkdir -p $(SHARE)
	cp -r ice2k_owa $(SHARE)/
	find $(SHARE) -name __pycache__ -prune -exec rm -rf {} +
	find $(SHARE) -type d -exec chmod 755 {} +
	find $(SHARE) -type f -exec chmod 644 {} +

uninstall:
	rm -rf $(SHARE)

run:
	python3 -m ice2k_owa --debug

clean:
	find . -name __pycache__ -prune -exec rm -rf {} +
