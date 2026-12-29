PREFIX ?= /usr/local
PYTHON ?= python3
.PHONY: all test install clean
all:
	$(PYTHON) -m py_compile kcapi.py pimfa.py adfs.py
test:
	$(PYTHON) -m unittest -v
	cd ../common/identitydeploy && $(PYTHON) -m unittest -v
install:
	install -d "$(DESTDIR)$(PREFIX)/lib/ice2k/adfs" "$(DESTDIR)$(PREFIX)/bin"
	install -m 644 kcapi.py pimfa.py adfs.py ../common/identitydeploy/deploycore.py ../common/identitydeploy/deployworker.py ../common/identitydeploy/deployui.py "$(DESTDIR)$(PREFIX)/lib/ice2k/adfs/"
	printf '%s\n' '#!/bin/sh' 'exec python3 "$(PREFIX)/lib/ice2k/adfs/adfs.py" "$$@"' > "$(DESTDIR)$(PREFIX)/bin/adfs"
	chmod 755 "$(DESTDIR)$(PREFIX)/bin/adfs"
clean:
	rm -rf __pycache__
