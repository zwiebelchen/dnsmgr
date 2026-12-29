PREFIX ?= /usr/local
PYTHON ?= python3
.PHONY: all test install uninstall
all:
	$(PYTHON) -m py_compile core.py worker.py clustermgr.py
test:
	$(PYTHON) -m unittest -v
install:
	install -d "$(DESTDIR)$(PREFIX)/lib/ice2k/clustermgr" "$(DESTDIR)$(PREFIX)/bin"
	install -m 644 core.py worker.py clustermgr.py "$(DESTDIR)$(PREFIX)/lib/ice2k/clustermgr/"
	printf '%s\n' '#!/bin/sh' 'exec /usr/bin/python3 -E "$(PREFIX)/lib/ice2k/clustermgr/clustermgr.py" "$$@"' > "$(DESTDIR)$(PREFIX)/bin/clustermgr"
	chmod 755 "$(DESTDIR)$(PREFIX)/bin/clustermgr"
uninstall:
	rm -f "$(DESTDIR)$(PREFIX)/bin/clustermgr" "$(DESTDIR)$(PREFIX)/lib/ice2k/clustermgr/core.py" "$(DESTDIR)$(PREFIX)/lib/ice2k/clustermgr/worker.py" "$(DESTDIR)$(PREFIX)/lib/ice2k/clustermgr/clustermgr.py"
