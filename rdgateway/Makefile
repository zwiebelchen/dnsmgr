PREFIX ?= /usr/local
PYTHON ?= python3
.PHONY: all test install uninstall
all:
	$(PYTHON) -m py_compile core.py rdgateway.py
test:
	$(PYTHON) -m unittest -v
install:
	install -d "$(DESTDIR)$(PREFIX)/lib/ice2k/rdgateway" "$(DESTDIR)$(PREFIX)/bin"
	install -m 644 core.py rdgateway.py "$(DESTDIR)$(PREFIX)/lib/ice2k/rdgateway/"
	printf '%s\n' '#!/bin/sh' 'exec /usr/bin/python3 -E "$(PREFIX)/lib/ice2k/rdgateway/rdgateway.py" "$$@"' > "$(DESTDIR)$(PREFIX)/bin/rdgateway"
	chmod 755 "$(DESTDIR)$(PREFIX)/bin/rdgateway"
uninstall:
	rm -f "$(DESTDIR)$(PREFIX)/bin/rdgateway"
	rm -f "$(DESTDIR)$(PREFIX)/lib/ice2k/rdgateway/core.py" "$(DESTDIR)$(PREFIX)/lib/ice2k/rdgateway/rdgateway.py"
