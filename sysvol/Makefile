PREFIX ?= /usr/local
SYSTEMDDIR ?= /etc/systemd/system
PYTHON ?= python3
.PHONY: all test install uninstall clean
all:
	$(PYTHON) -m py_compile core.py ctl.py gui.py
test:
	$(PYTHON) -m unittest -v
install:
	install -d "$(DESTDIR)$(PREFIX)/lib/ice2k/sysvol" "$(DESTDIR)$(PREFIX)/bin"
	install -m 644 core.py ctl.py gui.py "$(DESTDIR)$(PREFIX)/lib/ice2k/sysvol/"
	printf '%s\n' '#!/bin/sh' 'exec /usr/bin/python3 -Es "$(PREFIX)/lib/ice2k/sysvol/ctl.py" "$$@"' > "$(DESTDIR)$(PREFIX)/bin/sysvolctl"
	printf '%s\n' '#!/bin/sh' 'exec /usr/bin/python3 -Es "$(PREFIX)/lib/ice2k/sysvol/gui.py" "$$@"' > "$(DESTDIR)$(PREFIX)/bin/sysvolmgr"
	chmod 755 "$(DESTDIR)$(PREFIX)/bin/sysvolctl" "$(DESTDIR)$(PREFIX)/bin/sysvolmgr"
	install -D -m 644 ice2k-sysvol.service "$(DESTDIR)$(SYSTEMDDIR)/ice2k-sysvol.service"
	sed -i 's|@PREFIX@|$(PREFIX)|g' "$(DESTDIR)$(SYSTEMDDIR)/ice2k-sysvol.service"
	install -D -m 644 ice2k-sysvol.timer "$(DESTDIR)$(SYSTEMDDIR)/ice2k-sysvol.timer"
	@if [ -z "$(DESTDIR)" ]; then systemctl daemon-reload; fi
uninstall:
	systemctl disable --now ice2k-sysvol.timer 2>/dev/null || true
	rm -f "$(DESTDIR)$(PREFIX)/bin/sysvolctl" "$(DESTDIR)$(PREFIX)/bin/sysvolmgr" "$(DESTDIR)$(SYSTEMDDIR)/ice2k-sysvol.service" "$(DESTDIR)$(SYSTEMDDIR)/ice2k-sysvol.timer"
	rm -rf "$(DESTDIR)$(PREFIX)/lib/ice2k/sysvol"
clean:
	rm -rf __pycache__
