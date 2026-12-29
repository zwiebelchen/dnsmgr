PREFIX ?= /usr/local
PYTHON ?= python3
.PHONY: all test install uninstall
all:
	$(PYTHON) -m py_compile core.py rdgateway.py brokercore.py broker.py
test:
	$(PYTHON) -m unittest -v
install:
	install -d "$(DESTDIR)$(PREFIX)/lib/ice2k/rdgateway" "$(DESTDIR)$(PREFIX)/bin"
	install -m 644 core.py rdgateway.py brokercore.py broker.py "$(DESTDIR)$(PREFIX)/lib/ice2k/rdgateway/"
	printf '%s\n' '#!/bin/sh' 'exec /usr/bin/python3 -E "$(PREFIX)/lib/ice2k/rdgateway/rdgateway.py" "$$@"' > "$(DESTDIR)$(PREFIX)/bin/rdgateway"
	chmod 755 "$(DESTDIR)$(PREFIX)/bin/rdgateway"
	printf '%s\n' '#!/bin/sh' 'exec /usr/bin/python3 -E "$(PREFIX)/lib/ice2k/rdgateway/broker.py" "$$@"' > "$(DESTDIR)$(PREFIX)/bin/rdgateway-broker"
	chmod 755 "$(DESTDIR)$(PREFIX)/bin/rdgateway-broker"
	install -D -m 644 ice2k-rdbroker@.service "$(DESTDIR)$(PREFIX)/lib/systemd/user/ice2k-rdbroker@.service"
	sed -i 's|/usr/bin/rdgateway-broker|$(PREFIX)/bin/rdgateway-broker|' "$(DESTDIR)$(PREFIX)/lib/systemd/user/ice2k-rdbroker@.service"
uninstall:
	rm -f "$(DESTDIR)$(PREFIX)/bin/rdgateway" "$(DESTDIR)$(PREFIX)/bin/rdgateway-broker" "$(DESTDIR)$(PREFIX)/lib/systemd/user/ice2k-rdbroker@.service"
	rm -f "$(DESTDIR)$(PREFIX)/lib/ice2k/rdgateway/core.py" "$(DESTDIR)$(PREFIX)/lib/ice2k/rdgateway/rdgateway.py" "$(DESTDIR)$(PREFIX)/lib/ice2k/rdgateway/brokercore.py" "$(DESTDIR)$(PREFIX)/lib/ice2k/rdgateway/broker.py"
