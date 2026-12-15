.PHONY: all clean install uninstall enable disable install-ntoskrnl

# Plymouth-Theme "ice2k": Startbildschirm von Windows 2000.
#
# Welcher Startbildschirm aus der ntoskrnl.exe (siehe README.md), als
# Make- oder Umgebungsvariable (auch für packaging/build-debs.sh):
#   server       Serverfamilie, Copyright 1985-2000 (SP4)   -- Vorgabe
#   server1999   Serverfamilie, Copyright 1985-1999
#   professional Professional
#   powered      Windows Powered
EDITION ?= server

BITMAP_server = 12
BITMAP_server1999 = 4
BITMAP_professional = 1
BITMAP_powered = 9
BITMAP = res/ntoskrnl/ntoskrnl_$(BITMAP_$(EDITION)).png

PREFIX = /usr/local
# Plymouth sucht Themes nur hier, unabhängig von PREFIX
THEMEDIR = $(DESTDIR)/usr/share/plymouth/themes/ice2k
BUILD = build

# Wechselt EDITION, wird neu gebaut (build/edition merkt sich die letzte)
all:
	@[ -n "$(BITMAP_$(EDITION))" ] || { echo "Unbekannte EDITION=$(EDITION) (server, server1999, professional, powered)"; exit 1; }
	@if [ "$$(cat $(BUILD)/edition 2>/dev/null)" != "$(EDITION)" ]; then rm -rf $(BUILD); fi
	@$(MAKE) --no-print-directory $(BUILD)/ice2k.script

$(BUILD)/ice2k.script: mkassets.py ice2k.script.in $(BITMAP) Makefile
	rm -rf $(BUILD)
	python3 mkassets.py $(BITMAP) ice2k.script.in $(BUILD)
	echo "$(EDITION)" > $(BUILD)/edition

install: all
	install -d $(THEMEDIR)
	install -m 644 ice2k.plymouth $(THEMEDIR)/ice2k.plymouth
	install -m 644 $(BUILD)/*.png $(BUILD)/ice2k.script $(THEMEDIR)/
	install -D -m 755 theme-setup.sh $(DESTDIR)$(PREFIX)/lib/ice2k-plymouth/theme-setup.sh
	install -m 644 grub-quiet.cfg $(DESTDIR)$(PREFIX)/lib/ice2k-plymouth/grub-quiet.cfg
	install -m 755 06_ice2k_quiet $(DESTDIR)$(PREFIX)/lib/ice2k-plymouth/06_ice2k_quiet

# Stillen Start in GRUB einrichten, Theme setzen, initramfs neu bauen (als root)
enable:
	sh theme-setup.sh enable

disable:
	sh theme-setup.sh disable

uninstall: disable
	rm -rf $(THEMEDIR) $(DESTDIR)$(PREFIX)/lib/ice2k-plymouth

# Bitmaps aus einer anderen ntoskrnl.exe (z.B. anderer Sprache) neu
# auslesen:  make install-ntoskrnl NTOSKRNL=/pfad/ntoskrnl.exe
install-ntoskrnl:
	@if [ -z "$(NTOSKRNL)" ] || [ ! -r "$(NTOSKRNL)" ]; then \
		echo "Aufruf: make install-ntoskrnl NTOSKRNL=/pfad/zu/ntoskrnl.exe"; exit 1; \
	fi
	rm -f res/ntoskrnl/ntoskrnl_*.png
	sh extract-ntoskrnl.sh "$(NTOSKRNL)" res/ntoskrnl
	$(MAKE) all

clean:
	rm -rf $(BUILD)
