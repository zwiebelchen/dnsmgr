PREFIX ?= /usr/local
PYTHON ?= python3
.PHONY: all test install
all:
	$(PYTHON) -m py_compile core.py worker.py drbdmgr.py ../common/haops/hostops.py ../common/haops/gui.py
test:
	$(PYTHON) -m unittest -v
install:
	install -d "$(DESTDIR)$(PREFIX)/lib/ice2k/drbdmgr" "$(DESTDIR)$(PREFIX)/bin"
	install -m 644 core.py worker.py drbdmgr.py ../common/haops/hostops.py ../common/haops/gui.py "$(DESTDIR)$(PREFIX)/lib/ice2k/drbdmgr/"
	printf '%s\n' '#!/bin/sh' 'exec /usr/bin/python3 -E "$(PREFIX)/lib/ice2k/drbdmgr/drbdmgr.py" "$$@"' > "$(DESTDIR)$(PREFIX)/bin/drbdmgr"
	chmod 755 "$(DESTDIR)$(PREFIX)/bin/drbdmgr"
