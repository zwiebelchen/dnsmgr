#!/bin/sh
# theme-setup.sh -- Plymouth-Theme ice2k einschalten, ausschalten oder
# nach einer Aktualisierung neu ins initramfs übernehmen.
#
# Aufruf:  theme-setup.sh enable|disable|refresh
#
#   enable   "splash" in GRUB_CMDLINE_LINUX_DEFAULT ergänzen (sonst zeigt
#            Plymouth beim Start nichts), update-grub, ice2k als Theme
#            setzen und das initramfs neu bauen
#   disable  ist ice2k gesetzt: auf das Standard-Theme zurück, initramfs
#            neu bauen ("splash" bleibt stehen)
#   refresh  ist ice2k gesetzt: initramfs neu bauen, damit eine neue
#            Version des Themes auch beim Start (aus dem initramfs) gilt
#
# Wird von "make enable/disable" und vom Paket ice2k-plymouth benutzt.

set -e

GRUB_DEFAULT_FILE=${GRUB_DEFAULT_FILE:-/etc/default/grub}

current_theme() {
	plymouth-set-default-theme 2>/dev/null || true
}

rebuild_initramfs() {
	if command -v update-initramfs >/dev/null; then
		update-initramfs -u
	fi
}

add_splash() {
	[ -f "$GRUB_DEFAULT_FILE" ] || return 0
	if grep -q '^GRUB_CMDLINE_LINUX_DEFAULT=.*\bsplash\b' "$GRUB_DEFAULT_FILE"; then
		return 0
	fi
	if grep -q '^GRUB_CMDLINE_LINUX_DEFAULT=.*\bnosplash\b' "$GRUB_DEFAULT_FILE"; then
		sed -i '/^GRUB_CMDLINE_LINUX_DEFAULT=/s/\bnosplash\b/splash/' "$GRUB_DEFAULT_FILE"
	elif grep -q '^GRUB_CMDLINE_LINUX_DEFAULT="' "$GRUB_DEFAULT_FILE"; then
		sed -i 's/^\(GRUB_CMDLINE_LINUX_DEFAULT="[^"]*\)"/\1 splash"/; s/^GRUB_CMDLINE_LINUX_DEFAULT=" /GRUB_CMDLINE_LINUX_DEFAULT="/' \
			"$GRUB_DEFAULT_FILE"
	else
		echo 'GRUB_CMDLINE_LINUX_DEFAULT="quiet splash"' >> "$GRUB_DEFAULT_FILE"
	fi
	echo "\"splash\" in $GRUB_DEFAULT_FILE ergänzt"
	if command -v update-grub >/dev/null; then
		update-grub
	fi
}

case "$1" in
	enable)
		command -v plymouth-set-default-theme >/dev/null || {
			echo "plymouth-set-default-theme fehlt (apt install plymouth)" >&2; exit 1; }
		add_splash
		plymouth-set-default-theme ice2k
		rebuild_initramfs
		;;
	disable)
		if [ "$(current_theme)" = ice2k ]; then
			plymouth-set-default-theme --reset
			rebuild_initramfs
		fi
		;;
	refresh)
		if [ "$(current_theme)" = ice2k ]; then
			rebuild_initramfs
		fi
		;;
	*)
		echo "Aufruf: $0 enable|disable|refresh" >&2
		exit 1
		;;
esac
