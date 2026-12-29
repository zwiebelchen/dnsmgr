PREFIX ?= /usr/local
PYTHON ?= python3
.PHONY: all test install
all:
	$(PYTHON) -m py_compile core.py worker.py guard.py smbmgr.py ../common/haops/hostops.py ../common/haops/gui.py
test:
	$(PYTHON) -m unittest -v
install:
	install -d "$(DESTDIR)$(PREFIX)/lib/ice2k/smbmgr" "$(DESTDIR)$(PREFIX)/bin"
	install -m 644 core.py worker.py guard.py smbmgr.py ../common/haops/hostops.py ../common/haops/gui.py "$(DESTDIR)$(PREFIX)/lib/ice2k/smbmgr/"
	printf '%s\n' '#!/bin/sh' 'exec /usr/bin/python3 -E "$(PREFIX)/lib/ice2k/smbmgr/smbmgr.py" "$$@"' > "$(DESTDIR)$(PREFIX)/bin/smbmgr"
	chmod 755 "$(DESTDIR)$(PREFIX)/bin/smbmgr"
