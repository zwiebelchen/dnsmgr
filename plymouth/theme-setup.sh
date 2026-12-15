#!/bin/sh
# theme-setup.sh -- Plymouth-Theme ice2k einschalten, ausschalten oder
# nach einer Aktualisierung neu ins initramfs übernehmen.
#
# Aufruf:  theme-setup.sh enable|disable|refresh
#
#   enable   stillen Start einrichten (GRUB ohne Menü und Meldungen, siehe
#            grub-quiet.cfg und 06_ice2k_quiet), update-grub, ice2k als
#            Theme setzen und das initramfs neu bauen
#   disable  GRUB-Einstellungen wieder entfernen; ist ice2k gesetzt, auf
#            das Standard-Theme zurück und initramfs neu bauen
#   refresh  ist ice2k gesetzt: GRUB-Dateien auf den neuen Stand bringen
#            und das initramfs neu bauen, damit eine neue Version des
#            Themes auch beim Start (aus dem initramfs) gilt
#
# Wird von "make enable/disable" und vom Paket ice2k-plymouth benutzt.
# grub-quiet.cfg und 06_ice2k_quiet liegen neben diesem Skript.

set -e

HERE=$(dirname -- "$(readlink -f -- "$0")")
GRUB_CFG_DROPIN=${GRUB_CFG_DROPIN:-/etc/default/grub.d/ice2k-plymouth.cfg}
GRUB_SCRIPT=${GRUB_SCRIPT:-/etc/grub.d/06_ice2k_quiet}

current_theme() {
	plymouth-set-default-theme 2>/dev/null || true
}

rebuild_initramfs() {
	if command -v update-initramfs >/dev/null; then
		update-initramfs -u
	fi
}

run_update_grub() {
	if command -v update-grub >/dev/null && [ -d /boot/grub ]; then
		update-grub
	fi
}

# GRUB-Dateien anlegen bzw. aktualisieren; Rückgabe 0, wenn sich etwas
# geändert hat
install_grub_files() {
	changed=1
	[ -d "$(dirname "$GRUB_SCRIPT")" ] || return 1
	mkdir -p "$(dirname "$GRUB_CFG_DROPIN")"
	if ! cmp -s "$HERE/grub-quiet.cfg" "$GRUB_CFG_DROPIN"; then
		install -m 644 "$HERE/grub-quiet.cfg" "$GRUB_CFG_DROPIN"
		changed=0
	fi
	if ! cmp -s "$HERE/06_ice2k_quiet" "$GRUB_SCRIPT"; then
		install -m 755 "$HERE/06_ice2k_quiet" "$GRUB_SCRIPT"
		changed=0
	fi
	return $changed
}

remove_grub_files() {
	changed=1
	for f in "$GRUB_CFG_DROPIN" "$GRUB_SCRIPT"; do
		if [ -e "$f" ]; then rm -f "$f"; changed=0; fi
	done
	return $changed
}

case "$1" in
	enable)
		command -v plymouth-set-default-theme >/dev/null || {
			echo "plymouth-set-default-theme fehlt (apt install plymouth)" >&2; exit 1; }
		if install_grub_files; then run_update_grub; fi
		plymouth-set-default-theme ice2k
		rebuild_initramfs
		;;
	disable)
		if remove_grub_files; then run_update_grub; fi
		if [ "$(current_theme)" = ice2k ]; then
			plymouth-set-default-theme --reset
			rebuild_initramfs
		fi
		;;
	refresh)
		if [ "$(current_theme)" = ice2k ]; then
			if install_grub_files; then run_update_grub; fi
			rebuild_initramfs
		fi
		;;
	*)
		echo "Aufruf: $0 enable|disable|refresh" >&2
		exit 1
		;;
esac
