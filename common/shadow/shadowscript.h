// shadowscript.h -- das Skript, das auf dem Server die Schattenkopien anlegt.
//
// Es steckt im Programm, damit auch ein anderer Server verwaltet werden kann,
// auf dem nichts von ice2k installiert ist: Abfragen laufen als "sh -c",
// "enable" legt es unter /usr/local/lib/ice2k ab, wo systemd es zu den
// geplanten Zeiten startet. "test_shadowcore --script" gibt es aus.
#pragma once

static const char SHADOW_SCRIPT[] = R"SHADOW(#!/bin/sh
# ice2k-shadowcopy -- Schattenkopien freigegebener Ordner
# Von ice2k (Datentraegerverwaltung, Computerverwaltung) angelegt; Aenderungen
# gehen beim naechsten Speichern dort verloren.
#
#   probe                    Volumes auflisten
#   where PFAD ...           Volume je Ordner
#   enable VOLUME MAX MINFREI ZEITPLAN ...   (Skript auf der Standardeingabe)
#   disable VOLUME           ausschalten, alle Schattenkopien loeschen
#   run KENNUNG              anlegen und aufraeumen (systemd)
#   create VOLUME            dasselbe von Hand
#   delete VOLUME @GMT-...   eine Schattenkopie loeschen
#   mount                    LVM-Schattenkopien nach dem Start einhaengen
#
# Beim Loeschen steht ueberall ${X:?}: Ist ein Pfad leer, bricht das Skript ab.
export LC_ALL=C PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
umask 022
CONF=/etc/ice2k/shadowcopy
STATE=/var/lib/ice2k/shadowcopy
UNITS=/etc/systemd/system
SELF=/usr/local/lib/ice2k/ice2k-shadowcopy
TAB=$(printf '\t')

die() { echo "$*" >&2; exit 1; }
field() { findmnt -nv -o "$2" -M "$1" | tail -n 1; }
ident() { printf '%s-%s\n' "$(printf %s "$1" | tr -c 'A-Za-z0-9' '_' | cut -c1-40)" "$(printf %s "$1" | cksum | cut -d' ' -f1)"; }
setting() { sed -n "s/^$2=//p" "$CONF/$1.conf" 2>/dev/null; }

# Setzt fuer das Volume $1: M (Pfad), ID, KIND (btrfs, thin oder leer),
# WHY (Grund, wenn es nicht geht), DIR (Ordner der Schattenkopien), VG, LV, POOL
volume() {
	M=$1; ID=$(ident "$M"); KIND=; WHY=; VG=; LV=; POOL=
	DIR="${M%/}/.shadowcopy"
	SRC=$(field "$M" SOURCE)
	FS=$(field "$M" FSTYPE)
	[ -n "$FS" ] || { WHY=mount; return; }
	case ",$(field "$M" OPTIONS)," in *,ro,*) WHY=hidden; return ;; esac
	if [ "$FS" = btrfs ]; then
		if [ "$(stat -c %i "$M")" != 256 ]; then WHY=hidden
		elif ! command -v btrfs >/dev/null; then WHY=btrfs-progs
		else KIND=btrfs; fi
		return
	fi
	DIR="$STATE/$ID"
	[ "$(field "$M" FSROOT)" = / ] || { WHY=hidden; return; }
	command -v lvs >/dev/null || { WHY=fs; return; }
	set -- $(lvs --noheadings --separator ' ' -o vg_name,lv_name,pool_lv "$SRC" 2>/dev/null)
	[ $# -ge 2 ] || { WHY=fs; return; }
	[ $# -ge 3 ] || { WHY=thick; return; }
	VG=$1; LV=$2; POOL=$3; KIND=thin
}

need() { volume "$1"; [ -n "$KIND" ] || die "Auf dem Volume $1 sind keine Schattenkopien möglich."; }

copies() {
	if [ "$KIND" = thin ]; then
		lvs --noheadings -o lv_name "$VG" 2>/dev/null | tr -d ' ' | sed -n "s/^${LV}_sc_\([0-9]\{4\}\)\([0-9][0-9]\)\([0-9][0-9]\)\([0-9][0-9]\)\([0-9][0-9]\)\([0-9][0-9]\)\$/@GMT-\1.\2.\3-\4.\5.\6/p" | sort
	else
		# Nur Untervolumes: gewoehnliche Ordner gehoeren zu den Dateiversionen
		find "$DIR" -mindepth 1 -maxdepth 1 -inum 256 -printf '%f\n' 2>/dev/null | grep -E '^@GMT-[0-9]{4}\.[0-9]{2}\.[0-9]{2}-[0-9]{2}\.[0-9]{2}\.[0-9]{2}$' | sort
	fi
}

lvof() { echo "${LV:?}_sc_$(printf %s "${1:?}" | tr -cd 0-9)"; }

attach() {
	mountpoint -q "$DIR/$1" && return 0
	mkdir -p "$DIR/$1" || return 1
	lvchange -ay -K "$VG/$(lvof "$1")" || return 1
	o=ro; [ "$FS" = xfs ] && o=ro,nouuid
	mount -t "$FS" -o "$o" "/dev/$VG/$(lvof "$1")" "$DIR/$1"
}

make() {
	name=@GMT-$(date -u +%Y.%m.%d-%H.%M.%S)
	mkdir -p "$DIR" || return 1
	if [ "$KIND" = thin ]; then
		lvcreate -q -s -n "$(lvof "$name")" "$VG/$LV" >/dev/null || return 1
		# Eine Kopie, die sich nicht oeffnen laesst, nuetzt niemandem
		attach "$name" || { remove "$name"; return 1; }
	else
		if [ -e "$DIR/$name" ]; then
			[ "$(stat -c %i "$DIR/$name")" != 256 ] || return 0
			# Denselben Namen hat gerade eine Dateiversion bekommen
			while [ -e "$DIR/$name" ]; do sleep 1; name=@GMT-$(date -u +%Y.%m.%d-%H.%M.%S); done
		fi
		btrfs subvolume snapshot -r "$M" "$DIR/$name" >/dev/null
	fi
}

remove() {
	copy=$1
	case "$copy" in */*) copy= ;; @GMT-????.??.??-??.??.??) ;; *) copy= ;; esac
	[ -n "$copy" ] || { echo "Ungültiger Name: $1" >&2; return 1; }
	if [ "$KIND" = thin ]; then
		if mountpoint -q "${DIR:?}/${copy:?}"; then
			umount "${DIR:?}/${copy:?}" || umount -l "${DIR:?}/${copy:?}" || return 1
		fi
		rmdir "${DIR:?}/${copy:?}" 2>/dev/null
		lvremove -q -y "${VG:?}/$(lvof "$copy")" >/dev/null
	else
		btrfs subvolume delete -c "${DIR:?}/${copy:?}" >/dev/null || return 1
		# Der Platz wird erst nach und nach frei; ohne Warten loeschte das
		# Aufraeumen alles, weil sich die Belegung noch nicht geaendert hat.
		btrfs subvolume sync "$M" >/dev/null 2>&1 || true
	fi
}

# Freier Platz in Prozent; bei LVM der des Pools
freepct() {
	if [ "$KIND" = thin ]; then
		lvs --noheadings -o data_percent "$VG/$POOL" | awk '{ print int(100 - $1) }'
	else
		df -B1 --output=avail,size "$M" | awk 'NR == 2 && $2 > 0 { print int($1 * 100 / $2) }'
	fi
}

prune() {
	max=$(setting "$ID" MAX); min=$(setting "$ID" MINFREE)
	: "${max:=64}" "${min:=0}"
	while :; do
		n=$(copies | wc -l)
		# Die neueste bleibt immer stehen
		[ "$n" -gt 1 ] || break
		free=$(freepct)
		[ "$n" -gt "$max" ] || [ "${free:-100}" -lt "$min" ] || break
		remove "$(copies | head -n 1)" || return 1
	done
}

locked() { mkdir -p /run/lock; exec 9>/run/lock/ice2k-shadowcopy; flock -w 600 9 || die "Es läuft bereits ein Vorgang."; }
systemd() { [ ! -d /run/systemd/system ] || systemctl "$@"; }

cmd=${1:-}; [ $# -eq 0 ] || shift
case "$cmd" in
probe)
	findmnt -lnv -t btrfs,ext2,ext3,ext4,xfs -o TARGET | sort -u | while IFS= read -r t; do
		case "$t" in "$STATE"/*) continue ;; esac
		volume "$t"
		[ "$WHY" != hidden ] || continue
		on=0; [ ! -f "$CONF/$ID.conf" ] || on=1
		printf 'V\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' "$M" "$FS" "${KIND:--}" "${WHY:--}" "$on" "$DIR" "$(df -B1 --output=size,avail "$M" | tail -n 1 | awk '{ print $1 "\t" $2 }')"
		[ -n "$KIND" ] && copies | sed "s/^/C$TAB/"
		[ "$on" = 0 ] || sed "s/^/S$TAB/" "$CONF/$ID.conf"
	done ;;
where)
	# "-" bei Ordnern, die es nicht gibt oder die in einem eigenen
	# Untervolume liegen: Das steckt in einer btrfs-Kopie nicht mit drin.
	for p do
		t=$(findmnt -nv -o TARGET -T "$p" 2>/dev/null | tail -n 1)
		[ -n "$t" ] && [ -d "$p" ] && [ "$(stat -L -c %d "$p")" = "$(stat -c %d "$t")" ] || t=-
		printf '%s\n' "$t"
	done ;;
enable)
	need "$1"; max=$2; min=$3; shift 3
	[ $# -gt 0 ] || die "Der Zeitplan ist leer."
	mkdir -p "$CONF" "$UNITS" "${SELF%/*}" "$DIR"
	cat > "$SELF.neu" && [ -s "$SELF.neu" ] && chmod 755 "$SELF.neu" && mv "$SELF.neu" "$SELF" || die "$SELF lässt sich nicht schreiben."
	{ echo "MOUNT=$M"; echo "MAX=$max"; echo "MINFREE=$min"; for s do echo "SCHEDULE=$s"; done; } > "$CONF/$ID.conf" || exit 1
	cat > "$UNITS/ice2k-shadowcopy@.service" <<-END
		[Unit]
		Description=Schattenkopie erstellen (%i)
		ConditionPathExists=$CONF/%i.conf

		[Service]
		Type=oneshot
		ExecStart=$SELF run %i
	END
	{
		echo "[Unit]"; echo "Description=Zeitplan für Schattenkopien (%i)"; echo
		echo "[Timer]"; for s do echo "OnCalendar=$s"; done; echo "AccuracySec=1s"; echo
		echo "[Install]"; echo "WantedBy=timers.target"
	} > "$UNITS/ice2k-shadowcopy@$ID.timer"
	if [ "$KIND" = thin ]; then
		cat > "$UNITS/ice2k-shadowcopy-mount.service" <<-END
			[Unit]
			Description=Schattenkopien einhängen
			After=local-fs.target
			Before=smbd.service samba-ad-dc.service

			[Service]
			Type=oneshot
			RemainAfterExit=yes
			ExecStart=$SELF mount

			[Install]
			WantedBy=multi-user.target
		END
	fi
	systemd daemon-reload || exit 1
	if [ "$KIND" = thin ]; then systemd enable -q ice2k-shadowcopy-mount.service || exit 1; fi
	systemd enable -q "ice2k-shadowcopy@$ID.timer" && systemd restart "ice2k-shadowcopy@$ID.timer" || exit 1
	locked; prune ;;
disable)
	volume "$1"
	systemd disable -q --now "ice2k-shadowcopy@$ID.timer"
	locked
	rc=0
	if [ -n "$KIND" ]; then
		for c in $(copies); do remove "$c" || rc=1; done
		# nur wenn leer
		rmdir "${DIR:?}" 2>/dev/null
	fi
	[ $rc = 0 ] || die "Nicht alle Schattenkopien ließen sich löschen."
	rm -f "$CONF/${ID:?}.conf" "$UNITS/ice2k-shadowcopy@${ID:?}.timer"
	if ! ls "$CONF"/*.conf >/dev/null 2>&1; then
		systemd disable -q ice2k-shadowcopy-mount.service 2>/dev/null
		rm -f /etc/systemd/system/ice2k-shadowcopy@.service /etc/systemd/system/ice2k-shadowcopy-mount.service /usr/local/lib/ice2k/ice2k-shadowcopy
	fi
	systemd daemon-reload ;;
run)
	m=$(setting "$1" MOUNT); [ -n "$m" ] || die "Keine Einstellungen für $1."
	need "$m"; locked; make || die "Die Schattenkopie von $m konnte nicht erstellt werden."
	prune ;;
create)
	need "$1"; locked; make || die "Die Schattenkopie von $1 konnte nicht erstellt werden."
	prune ;;
delete)
	need "$1"; locked; remove "$2" ;;
mount)
	rc=0
	for f in "$CONF"/*.conf; do
		[ -f "$f" ] || continue
		volume "$(sed -n 's/^MOUNT=//p' "$f")"
		[ "$KIND" = thin ] || continue
		for c in $(copies); do attach "$c" || rc=1; done
	done
	exit $rc ;;
*) sed -n '2,/^export/s/^# \{0,1\}//p' "$0"; exit 2 ;;
esac
)SHADOW";
