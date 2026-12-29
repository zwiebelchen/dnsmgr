PREFIX ?= /usr/local
PYTHON ?= python3
.PHONY: all test install uninstall
all:
	$(PYTHON) -m py_compile core.py worker.py ipamgr.py setupcore.py setupui.py
test:
	$(PYTHON) -m unittest -v
	cd ../common/identitydeploy && $(PYTHON) -m unittest -v
install:
	install -d "$(DESTDIR)$(PREFIX)/lib/ice2k/ipamgr" "$(DESTDIR)$(PREFIX)/bin"
	install -m 644 core.py worker.py ipamgr.py setupcore.py setupui.py ../common/identitydeploy/deploycore.py ../common/identitydeploy/deployworker.py ../common/identitydeploy/deployui.py "$(DESTDIR)$(PREFIX)/lib/ice2k/ipamgr/"
	printf '%s\n' '#!/bin/sh' 'exec /usr/bin/python3 -E "$(PREFIX)/lib/ice2k/ipamgr/ipamgr.py" "$$@"' > "$(DESTDIR)$(PREFIX)/bin/ipamgr"
	chmod 755 "$(DESTDIR)$(PREFIX)/bin/ipamgr"
uninstall:
	rm -f "$(DESTDIR)$(PREFIX)/lib/ice2k/ipamgr/deploycore.py" "$(DESTDIR)$(PREFIX)/lib/ice2k/ipamgr/deployworker.py" "$(DESTDIR)$(PREFIX)/lib/ice2k/ipamgr/deployui.py"
	rm -f "$(DESTDIR)$(PREFIX)/bin/ipamgr"
	rm -f "$(DESTDIR)$(PREFIX)/lib/ice2k/ipamgr/core.py" "$(DESTDIR)$(PREFIX)/lib/ice2k/ipamgr/worker.py" "$(DESTDIR)$(PREFIX)/lib/ice2k/ipamgr/ipamgr.py" "$(DESTDIR)$(PREFIX)/lib/ice2k/ipamgr/setupcore.py" "$(DESTDIR)$(PREFIX)/lib/ice2k/ipamgr/setupui.py"
