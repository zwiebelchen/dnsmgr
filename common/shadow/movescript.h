// movescript.h -- zieht einen Datenordner auf eine leere Festplatte mit btrfs um.
//
// Wie shadowscript.h steckt es im Programm, damit es auch auf einem per SSH
// verwalteten Server läuft. Geprüft mit test_move.sh.
#pragma once

static const char MOVE_SCRIPT[] = R"MOVE(#!/bin/bash
# ice2k-umzug -- Datenordner auf eine eigene Festplatte mit btrfs umziehen
#
#   disks                  Festplatten: Gerät, Größe, Modell, Hindernis (leer: brauchbar)
#   check ORDNER PLATTE    darf umgezogen werden? (Grund auf stderr)
#   move ORDNER PLATTE [KOMPRIMIERUNG]
#                          umziehen; Fortschritt in /run/ice2k-umzug
#   old                    Ordner, deren alte Fassung noch als ORDNER.alt liegt
#   drop ORDNER            ORDNER.alt löschen
#
# Bis zum Umbenennen bleibt der alte Ordner unberührt. Scheitert danach etwas,
# kommen Ordner und fstab zurück. Samba läuft am Ende in jedem Fall wieder.
export LC_ALL=C.UTF-8 PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
STATUS=/run/ice2k-umzug
TMP=/run/ice2k-umzug.d

say() { printf '%s\t%s\t%s\n' "$1" "$2" "$3" > "$STATUS.neu" && mv "$STATUS.neu" "$STATUS"; }
bad() { echo "$*" >&2; exit 1; }

# Kommt das Gerät überhaupt in Frage? Nur ganze Festplatten, keine Laufwerke.
isdisk() {
	local t
	case "${1##*/}" in zram*|ram*|nbd*|sr*|fd*|dm-*|md*) return 1 ;; esac
	t=$(lsblk -dnro TYPE "$1" 2>/dev/null)
	[ "$t" = disk ] || { [ "$t" = loop ] && [ -n "$ICE2K_UMZUG_LOOP" ]; } || return 1
	[ "$(blockdev --getsize64 "$1" 2>/dev/null || echo 0)" -gt 0 ]
}
# Was spricht gegen die Festplatte? Nichts ausgeben heißt: leer. Eine
# Partitionstabelle ohne Partitionen stört nicht, sie wird ohnehin neu angelegt.
obstacle() {
	local d=$1 m f
	[ "$(lsblk -dnro RO "$d")" = 0 ] || { echo "schreibgeschützt"; return; }
	m=$(lsblk -nro MOUNTPOINT "$d" | grep . | sort | head -n 3 | paste -sd ' ')
	[ -z "$m" ] || { echo "in Benutzung: $m"; return; }
	[ -z "$(ls "/sys/block/${d##*/}/holders" 2>/dev/null)" ] || { echo "in Benutzung (RAID, LVM oder Multipath)"; return; }
	# partx liest die Tabelle selbst: Der Kernel kennt neue Partitionen nicht immer
	command -v partx >/dev/null || { echo "nicht prüfbar, partx fehlt"; return; }
	[ "$(lsblk -nro NAME "$d" | wc -l)" = 1 ] && [ -z "$(partx -g -o NR --show "$d" 2>/dev/null)" ] || { echo "enthält Partitionen"; return; }
	f=$(wipefs -n -i -O TYPE "$d" 2>&1) || { echo "nicht lesbar"; return; }
	f=$(echo "$f" | grep -vxE ' *(gpt|PMBR|dos)? *' | head -n 1)
	[ -z "$f" ] || echo "enthält Daten ($f)"
}

check() {
	local s=$1 d=$2 used size o
	case "$s" in
	*[!A-Za-z0-9/._-]*) bad "Der Ordnername enthält Leerzeichen oder Sonderzeichen. Benennen Sie ihn vorher um: $s" ;;
	*/|*//*|*/../*|*/..|*/./*) bad "Ungültiger Ordner: $s" ;;
	/srv/?*|/home/?*|/data/?*|/daten/?*|/mnt/?*|/media/?*|/var/www/?*|/opt/?*) ;;
	*) bad "Dieser Ordner gehört zum System und wird nicht umgezogen: $s" ;;
	esac
	[ -d "$s" ] && [ ! -L "$s" ] || bad "Den Ordner gibt es nicht, oder er ist eine Verknüpfung: $s"
	! findmnt -rno TARGET | grep -qE "^$(printf %s "$s" | sed 's/\./\\./g')(/|$)" || bad "In dem Ordner ist schon ein Laufwerk eingehängt: $s"
	[ ! -e "$s.alt" ] || bad "Es gibt noch alte Daten von einem früheren Umzug: $s.alt
Löschen Sie sie zuerst."
	! awk '$1 !~ /^#/ { print $2 }' /etc/fstab | grep -qxF "$s" || bad "In der /etc/fstab steht schon ein Eintrag für $s."
	isdisk "$d" || bad "Das ist keine Festplatte: $d"
	o=$(obstacle "$d"); [ -z "$o" ] || bad "Die Festplatte $d ist nicht leer: $o."
	used=$(du -sxB1 "$s" | cut -f1); size=$(blockdev --getsize64 "$d")
	[ "$size" -ge 268435456 ] || bad "Die Festplatte ist zu klein. Nötig sind mindestens 256 MB."
	[ $((used + used / 5)) -lt "$size" ] || bad "Die Festplatte ist zu klein: Der Ordner belegt $((used / 1048576)) MB, die Platte hat $((size / 1048576)) MB. Ein Fünftel muss frei bleiben."
}

stopped= moved= target=
finish() {
	local rc=$? svc
	trap - EXIT
	[ -z "$watch" ] || kill "$watch" 2>/dev/null
	if [ $rc -ne 0 ] && [ -n "$moved" ]; then
		umount "$SRC" 2>/dev/null; rmdir "$SRC" 2>/dev/null
		[ -e "$SRC" ] || mv "$SRC.alt" "$SRC"
		cp -p /etc/fstab.ice2k-umzug /etc/fstab
		[ ! -d /run/systemd/system ] || systemctl daemon-reload
	fi
	if mountpoint -q "$TMP"; then umount "$TMP" || umount -l "$TMP"; fi
	rmdir "$TMP" 2>/dev/null
	for svc in $stopped; do
		systemctl start "$svc" || { [ $rc -ne 0 ] || { rc=2; WHY="Die Daten sind umgezogen, aber der Dienst $svc startet nicht. Grund: journalctl -u $svc -b"; }; }
	done
	if [ $rc -eq 0 ]; then say fertig 100 "Der Ordner $SRC liegt jetzt auf einer eigenen Festplatte mit btrfs."
	elif [ $rc -eq 2 ]; then say fehler 100 "$WHY"
	else say fehler 0 "${WHY:-Der Umzug wurde abgebrochen.} Die Daten liegen unverändert in $SRC."; fi
	exit $rc
}
fail() { WHY=$1; exit 1; }

case "$1" in
disks)
	for h in /sys/class/scsi_host/*/scan; do [ ! -w "$h" ] || echo '- - -' > "$h"; done 2>/dev/null
	! command -v udevadm >/dev/null || udevadm settle -t 5 2>/dev/null
	lsblk -dnpro NAME | while read -r d; do
		! isdisk "$d" || printf '%s\t%s\t%s\t%s\n' "$d" "$(blockdev --getsize64 "$d")" "$(lsblk -dno MODEL "$d" | sed 's/ *$//')" "$(obstacle "$d")"
	done
	exit 0 ;;
check) check "$2" "$3" ;;
old)
	findmnt -rnt btrfs -o TARGET | while read -r t; do [ ! -d "$t.alt" ] || printf '%s\t%s\n' "$t" "$(du -sxB1 "$t.alt" | cut -f1)"; done ;;
drop)
	[ -n "$2" ] && [ "$(findmnt -rno FSTYPE -M "$2")" = btrfs ] && [ -d "$2.alt" ] && [ ! -L "$2.alt" ] && ! mountpoint -q "$2.alt" || bad "Zu $2 gibt es keine alten Daten."
	rm -rf --one-file-system -- "${2:?}.alt" ;;
move)
	SRC=$2 DISK=$3 OPT=$4
	case "$OPT" in ''|compress=zstd:[0-9]|compress-force=zstd:[0-9]|compress=zstd:1[0-5]|compress-force=zstd:1[0-5]) ;; *) bad "Unbekannte Komprimierung: $OPT" ;; esac
	exec 9>/run/lock/ice2k-umzug; flock -n 9 || bad "Es läuft bereits ein Umzug."
	say laeuft 0 "Ordner und Festplatte werden geprüft."
	trap finish EXIT
	trap 'exit 1' HUP INT TERM
	e=$(check "$SRC" "$DISK" 2>&1) || fail "$e"
	need=
	command -v mkfs.btrfs >/dev/null || need="btrfs-progs"
	command -v sfdisk >/dev/null || need="$need fdisk"
	if [ -n "$need" ]; then
		say laeuft 1 "Fehlende Pakete werden installiert: $need"
		DEBIAN_FRONTEND=noninteractive apt-get install -y $need >/dev/null 2>&1 || fail "Diese Pakete ließen sich nicht installieren: $need."
	fi
	say laeuft 2 "Die Festplatte $DISK wird mit btrfs formatiert."
	echo ',,L' | sfdisk -q --label gpt "$DISK" >/dev/null 2>&1 || fail "Auf $DISK ließ sich keine Partition anlegen."
	! command -v partprobe >/dev/null || partprobe "$DISK" 2>/dev/null
	! command -v udevadm >/dev/null || udevadm settle -t 10 2>/dev/null
	for i in 1 2 3 4 5 6 7 8 9 10; do PART=$(lsblk -nrpo NAME,TYPE "$DISK" | awk '$2 == "part" { print $1; exit }'); [ -z "$PART" ] || [ ! -b "$PART" ] || break; sleep 0.5; done
	[ -b "$PART" ] || fail "Die neue Partition auf $DISK erscheint nicht."
	mkfs.btrfs -q -f -L "$(basename "$SRC" | cut -c1-30)" "$PART" >/dev/null 2>&1 || fail "$PART ließ sich nicht mit btrfs formatieren."
	mkdir -p "$TMP" && mount -t btrfs -o "defaults${OPT:+,$OPT}" "$PART" "$TMP" || fail "$PART ließ sich nicht einhängen."
	UUID=$(blkid -s UUID -o value "$PART"); [ -n "$UUID" ] || fail "$PART hat keine Kennung."

	say laeuft 4 "Samba wird angehalten."
	if [ -d /run/systemd/system ]; then
		for s in samba-ad-dc smbd nfs-server; do
			if systemctl is-active -q $s; then stopped="$stopped $s"; systemctl stop $s || fail "Der Dienst $s ließ sich nicht anhalten."; fi
		done
	fi
	used=$(du -sxB1 "$SRC" | cut -f1); [ "$used" -gt 0 ] || used=1
	say laeuft 5 "Die Dateien werden kopiert."
	( while sleep 2; do
		n=$(df -B1 --output=used "$TMP" | tail -n 1); p=$((5 + n * 85 / used)); [ $p -le 90 ] || p=90
		say laeuft $p "Die Dateien werden kopiert: $((n / 1048576)) von $((used / 1048576)) MB."
	done ) 9>&- & watch=$!
	e=$(cp -a -x "$SRC/." "$TMP/" 2>&1) || fail "Beim Kopieren ist ein Fehler aufgetreten: $(printf %s "$e" | head -n 1)"
	kill $watch; wait $watch 2>/dev/null; watch=
	say laeuft 91 "Alt und neu werden verglichen."
	list() { (cd "$1" && find . -xdev -printf '%P\t%y\t%s\t%U:%G\t%m\t%T@\n' | awk -F'\t' 'BEGIN { OFS = "\t" } $2 == "d" { $3 = "" } { print }' | sort | sha256sum); }
	sync -f "$TMP"
	[ "$(list "$SRC")" = "$(list "$TMP")" ] || fail "Die Kopie stimmt nicht mit dem Original überein. Hat gerade jemand etwas geändert?"
	acl() { ! command -v getfacl >/dev/null || (cd "$1" && find . -xdev -print0 | sort -z | xargs -0r getfacl -n -P 2>/dev/null | sha256sum); }
	[ "$(acl "$SRC")" = "$(acl "$TMP")" ] || fail "Die Zugriffsrechte der Kopie stimmen nicht mit dem Original überein."
	umount "$TMP" || fail "Die neue Festplatte ließ sich nicht aushängen."

	say laeuft 96 "Die neue Festplatte wird eingehängt."
	cp -p /etc/fstab /etc/fstab.ice2k-umzug || fail "Die /etc/fstab ließ sich nicht sichern."
	moved=1
	mv "$SRC" "$SRC.alt" && mkdir "$SRC" || fail "$SRC ließ sich nicht umbenennen. Ist dort noch etwas geöffnet?"
	[ -z "$(tail -c 1 /etc/fstab)" ] || echo >> /etc/fstab
	printf 'UUID=%s %s btrfs defaults%s 0 0\n' "$UUID" "$SRC" "${OPT:+,$OPT}" >> /etc/fstab || fail "Die /etc/fstab ließ sich nicht schreiben."
	[ ! -d /run/systemd/system ] || systemctl daemon-reload
	mount "$SRC" && [ "$(findmnt -rno FSTYPE -M "$SRC")" = btrfs ] || fail "Die neue Festplatte ließ sich nicht unter $SRC einhängen."
	exit 0 ;;
*) sed -n '2,/^export/s/^# \{0,1\}//p' "$0"; exit 2 ;;
esac
)MOVE";
