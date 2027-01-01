#!/bin/bash
# test_versions.sh SKRIPT -- Dateiversionen mit echtem btrfs prüfen (root, Testserver mit Samba).
T=$1 bad=0 V=/srv/versionstest; export LC_ALL=C.UTF-8
ok() { if eval "$2"; then echo "ok      $1"; else echo "FEHLER  $1"; bad=1; fi; }
n() { find $V/.shadowcopy -type f -path "*/$1" -not -path '*/@GMT-2020*' | wc -l; }
stop() { [ -z "$P" ] || { kill $P; wait $P 2>/dev/null; P=; }; }
start() { $T enable $V "$@" < $T || return 1; stop; $T run $ID >/tmp/vt.log 2>&1 & P=$!; sleep 1; }
cp -p /etc/samba/smb.conf /tmp/vt.conf; truncate -s 600M /tmp/vt.img; L=$(losetup -f --show /tmp/vt.img); mkfs.btrfs -q "$L"; mkdir -p $V; mount "$L" $V
ID=_srv_versionstest-$(printf %s $V | cksum | cut -d' ' -f1); P=
mkdir -p "$V/frei/Ordner ä" $V/privat $V/.shadowcopy; echo alt > $V/frei/alt; chmod 750 "$V/frei/Ordner ä"; chown nobody "$V/frei/Ordner ä"; setfacl -m u:mail:rx "$V/frei/Ordner ä"
btrfs subvolume snapshot -r $V $V/.shadowcopy/@GMT-2020.01.01-00.00.00 >/dev/null
printf '\n[VersionsTest]\n\tpath = %s/frei\n' $V >> /etc/samba/smb.conf
F="$V/frei/Ordner ä/a.txt"
ok "einschalten" 'start 14 64 10 oder 1 "~\$*;*.tmp"'
ok "Schattenkopie bleibt, Ordner ist ein Untervolume" '[ "$(stat -c %i $V/.shadowcopy)" = 256 ] && [ -f $V/.shadowcopy/@GMT-2020.01.01-00.00.00/frei/alt ] && [ "$(btrfs property get -ts $V/.shadowcopy/@GMT-2020.01.01-00.00.00 ro)" = ro=true ]'
for i in 1 2 3; do echo "Fassung $i" > "$F"; sleep 3; done; setfacl -m u:mail:r "$F"; chown nobody "$F"; echo vier > "$F"; sleep 3
ok "jede Änderung archiviert" '[ $(n a.txt) = 4 ] && cat $V/.shadowcopy/@GMT-202[1-9]*/frei/Ordner*/a.txt | grep -q "Fassung 2"'
N=$(ls -d $V/.shadowcopy/@GMT-202[1-9]* | tail -n 1)
ok "Rechte wie das Original" '[ "$(cd "$N/frei"; getfacl -p "Ordner ä" "Ordner ä/a.txt")" = "$(cd $V/frei; getfacl -p "Ordner ä" "Ordner ä/a.txt")" ] && [ "$(stat -c %Y "$F")" = "$(stat -c %Y "$N/frei/Ordner ä/a.txt")" ]'
echo fuenf > "$V/frei/Ordner ä/x.tmp"; mv "$V/frei/Ordner ä/x.tmp" "$F"; sleep 3
ok "Zwischendatei und Umbenennen (Word)" '[ $(n a.txt) = 5 ] && [ $(n x.tmp) = 0 ]'
echo x > $V/privat/b; echo x > $V/frei/c.tmp; head -c 2000000 /dev/zero > $V/frei/gross; echo x > $V/frei/weg; rm $V/frei/weg; sleep 3
ok "nicht freigegeben, ausgenommen, zu groß, gelöscht: nichts" '[ $(n b) = 0 ] && [ $(n c.tmp) = 0 ] && [ $(n gross) = 0 ] && [ $(n weg) = 0 ]'
exec 8> $V/frei/offen; echo teil >&8; sleep 12
ok "offene Datei nach 10 Sekunden Ruhe" '[ $(n offen) = 1 ]'; exec 8>&-
touch "$F"; cat "$F" >/dev/null; sleep 3
ok "Lesen ist keine Änderung" '[ $(n a.txt) -le 6 ]'
head -c 900000 /dev/urandom > $V/frei/r; sync; A=$(btrfs fi usage -b $V | awk '/Used:/ { print $2; exit }'); sleep 4; sync; B=$(btrfs fi usage -b $V | awk '/Used:/ { print $2; exit }')
ok "Kopie belegt keinen eigenen Platz" '[ $(n r) = 1 ] && [ $((B - A)) -lt 400000 ]'
btrfs subvolume snapshot -r $V $V/.shadowcopy/@GMT-2020.02.01-00.00.00 >/dev/null
ok "Versionen stecken nicht in neuen Schattenkopien" '[ -z "$(ls -A $V/.shadowcopy/@GMT-2020.02.01-00.00.00/.shadowcopy)" ]'
# Verwaltung: zurückholen, löschen
D="frei/Ordner ä/a.txt"; Z=$($T versions $V "$D" | sed -n '/^V/p' | tail -n 1 | cut -f2)
R="$(stat -c %U:%a "$F"; getfacl -p "$F")"; $T restore $V $Z "$D"; sleep 3
ok "Stand zurückgeholt, Rechte wie vorher" 'grep -q "Fassung 1" "$F" && [ "$(stat -c %U:%a "$F"; getfacl -p "$F")" = "$R" ]'
ok "zurückgeholter Stand steht nur einmal da" '[ "$($T versions $V "$D" | cut -f3,4,7 | grep -c "1$")" = 1 ]'
rm -r "$V/frei/Ordner ä"; $T files $V | grep -q "a.txt.*	0	" ; ok "gelöschte Datei wird als gelöscht gemeldet" '[ $? = 0 ]'
$T restore $V $($T versions $V "$D" | head -n 1 | cut -f2) "$D"; sleep 3; ok "gelöschte Datei samt Ordner zurück" '[ -s "$F" ] && [ "$(stat -c "%U %a" "$V/frei/Ordner ä")" = "nobody 750" ]'
ok "Pfade nach draußen abgelehnt" '! $T restore $V $Z ../../etc/passwd 2>/dev/null && ! $T versions $V ../x 2>/dev/null'
mv "$V/frei/Ordner ä" "$V/frei/weg"; mkdir -p /tmp/vt.fremd; ln -s /tmp/vt.fremd "$V/frei/Ordner ä"; X=$($T versions $V "$D" 2>/dev/null | head -n 1 | cut -f2); ok "Verknüpfung im Weg: abgelehnt" '! $T restore $V "$X" "$D" trotzdem 2>/dev/null && [ -z "$(ls -A /tmp/vt.fremd)" ]'; rm "$V/frei/Ordner ä"; mv "$V/frei/weg" "$V/frei/Ordner ä"
M=$(n a.txt); Z=$($T versions $V "$D" | grep "^V.*0$" | tail -n 1 | cut -f2); printf '%s\t%s\n' $Z "$D" | $T delete $V >/dev/null; ok "eine Version gelöscht, nur diese" '[ $(n a.txt) = $((M - 1)) ] && [ ! -e "$V/.shadowcopy/$Z/$D" ] && [ -s "$F" ]'
start 14 2 10 oder 1 ""; for i in 1 2 3; do echo $i$i > "$F"; sleep 3; done; start 14 2 10 oder 1 ""; sleep 1
ok "höchstens 2 Kopien je Datei, die neuesten" '[ $(n a.txt) = 2 ] && cat $V/.shadowcopy/@GMT-202[1-9]*/frei/Ordner*/a.txt | sort | tr "\n" " " | grep -q "22 33"'
stop; O=$V/.shadowcopy/@GMT-2021.01.01-00.00.00; mkdir -p $O/frei; for f in alt1 alt2; do echo x > $O/frei/$f; done; for m in 2 3; do mkdir -p $V/.shadowcopy/@GMT-2021.0$m.01-00.00.00/frei; echo $m > $V/.shadowcopy/@GMT-2021.0$m.01-00.00.00/frei/alt1; done
start 14 2 0 und 1 ""; sleep 1
ok "und: erst, wenn beide Grenzen überschritten sind" '[ $(n alt1) = 2 ] && [ $(n alt2) = 1 ]'
start 14 2 0 oder 1 ""; sleep 1
ok "oder: nach 14 Tagen weg, leere Ordner auch" '[ $(n alt1) = 0 ] && [ $(n alt2) = 0 ] && [ ! -e $O ] && [ $(n a.txt) = 2 ]'
ok "Status" '$T status $V | grep -q "^DAYS	14" && $T status $V | grep -q "^ON	1" && [ $($T status $V | sed -n "s/^VERSIONS\t//p") = $(n "*") ]'
ok "ungültige Angaben abgelehnt" '! $T enable $V 14 x 0 oder 1 "" < $T 2>/dev/null && ! $T enable / 1 1 1 oder 1 "" < $T 2>/dev/null'
stop; ok "ausschalten löscht Versionen, nicht die Schattenkopien" '$T disable $V && [ $(n "*") = 0 ] && [ -f $V/.shadowcopy/@GMT-2020.01.01-00.00.00/frei/alt ] && [ -f "$F" ] && [ ! -e /etc/ice2k/shadowcopy/$ID.versions ]'
umount $V; rmdir $V; losetup -d "$L"; rm -f /tmp/vt.img; cp -p /tmp/vt.conf /etc/samba/smb.conf
exit $bad
