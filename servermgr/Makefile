PREFIX ?= /usr/local
PYTHON ?= python3
.PHONY: all test install uninstall clean
all:
	$(PYTHON) -m py_compile catalog.py rolescore.py servermgr.py ipamcore.py ipamworker.py ipamui.py
test:
	$(PYTHON) -m unittest -v
install:
	install -d "$(DESTDIR)$(PREFIX)/lib/ice2k/servermgr" "$(DESTDIR)$(PREFIX)/bin"
	install -m 644 catalog.py rolescore.py servermgr.py ipamcore.py ipamworker.py ipamui.py "$(DESTDIR)$(PREFIX)/lib/ice2k/servermgr/"
	printf '%s\n' '#!/bin/sh' 'exec python3 "$(PREFIX)/lib/ice2k/servermgr/servermgr.py" "$$@"' > "$(DESTDIR)$(PREFIX)/bin/servermgr"
	chmod 755 "$(DESTDIR)$(PREFIX)/bin/servermgr"
uninstall:
	rm -f "$(DESTDIR)$(PREFIX)/bin/servermgr"
	rm -rf "$(DESTDIR)$(PREFIX)/lib/ice2k/servermgr"
clean:
	rm -rf __pycache__
