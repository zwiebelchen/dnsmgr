#!/bin/bash
# test_backup.sh -- Dienstteil mit echtem restic und btrfs prüfen.
# Nur auf einem Testserver: braucht root, legt /etc/ice2k/backup an.
#   test_backup.sh VOLUME MEDIUM   (eingehängtes, leeres btrfs; leerer Ordner)
V=$1 M=$2 bad=0 P=$(dirname "$(readlink -f "$0")")/ice2k-backup.py A="python3 $P" C=/etc/ice2k/backup/backup.conf
ok() { if eval "$2"; then echo "ok      $1"; else echo "FEHLER  $1"; bad=1; return 1; fi; }
once() { printf 'J\teinmalig\t%s\t%s\t%s\t0\t0\t0\t0\t0\t0\t%s\t0\t\n' "Test, eins" "$ID" "$1" "${2:-1}" | $A startonce && finish; }
finish() { for i in $(seq 240); do sleep .5; $A status | grep -qP '^finished\t[1-9]' && break; done; sleep .3; result; }
result() { $A status | sed -n 's/^result\t//p'; }
snap() { $A snapshots $ID | sed -n 1p | cut -f2; }
list() { (cd "$1" && find . \( -type d -printf '%p %U %G %m d\n' -o -printf '%p %U %G %m %y %s %l\n' \) | sort; cd "$1" && find . -type f -print0 | sort -z | xargs -0 sha256sum; find . ! -type l -print0 | sort -z | xargs -0 getfacl -p; find . -print0 | sort -z | xargs -0 getfattr -hdm - 2>/dev/null); }
sum() { list "$1" | sha256sum; }
back() { printf '%s\n' "${@:4}" | $A startrestore $ID "$1" "$2" "$3" && finish; }

D="$V/daten"; mkdir -p "$D/Büro & Co" "$D/leer"; btrfs -q subvolume create "$D/heim"; btrfs -q subvolume create "$D/heim/anna"
echo eins > "$D/Büro & Co/eins [1]*.txt"; echo zwei > "$D/heim/zwei"; echo drei > "$D/heim/anna/drei"; head -c 3000000 /dev/urandom > "$D/groß.bin"
ln "$D/groß.bin" "$D/hart"; ln -s "groß.bin" "$D/weich"; setfacl -m u:nobody:rwx,d:u:nobody:r-x "$D/leer"; setfattr -n security.NTACL -v Test "$D/groß.bin"
chown nobody:games "$D/heim/zwei"; chmod 2770 "$D/heim"; btrfs -q subvolume snapshot -r "$D/heim" "$D/heim/alt"; mkdir -p "$V/.shadowcopy"; echo x > "$V/.shadowcopy/x"
W=$(sum "$D"); 

ok "Ordner muss es geben" '! printf "folder\n/gibt/es/nicht\n\n\n\n\n" | $A connect 2>/dev/null'
mkdir -p "$M/voll"; touch "$M/voll/x"; ok "Ordner mit fremden Dateien abgelehnt" '! printf "folder\n$M/voll\n\n\n\n\n" | $A connect 2>/dev/null'
R=$(printf 'folder\n%s\n\n\n\nPlatte 1\n' "$M/server1" | $A connect); ID=$(cut -f1 <<<"$R") K=$(cut -f2 <<<"$R")
ok "Medium eingerichtet" '[ ${#ID} = 8 ] && [ ${#K} = 32 ] && [ "$(cut -f3 <<<"$R")" = 1 ]'
ok "Schlüssel nur für root" '[ "$(stat -c %a /etc/ice2k/backup/$ID.key)" = 600 ] && ! grep -q $K $C'
ok "vorhandene Sicherung verlangt den Schlüssel" 'printf "folder\n$M/server1\n\n\n\n\n" | $A connect 2>&1 | grep -qx SCHLUESSEL'
ok "falscher Schlüssel" 'printf "folder\n$M/server1\n\n\nfalsch\n\n" | $A connect 2>&1 | grep -q "passt nicht"'
ok "wieder verbinden" 'printf "folder\n$M/server1\n\n\n$K\nPlatte 1\n" | $A connect | grep -qP "^$ID\t$K\t0"'
ok "sichern" '[ "$(once "$D|-$D/leer/nichts")" = ok ]'
ok "keine Reste der Schattenkopie" '[ ! -e $V/.ice2k-backup ] && ! btrfs subvolume list $V | grep -q ice2k-backup && ! grep -q /run/ice2k-backup /proc/mounts'
$A log "$($A status | sed -n 's/^report\t//p')" > /tmp/bericht; ok "Bericht nennt Schattenkopie mit Untervolumes" 'grep -q "Schattenkopie erstellt (mit 2 Untervolumes)" /tmp/bericht'
S=$(snap)
ok "Name in der Liste" '$A snapshots $ID | grep >/dev/null -P "\tTest eins\t0\t-?\d+\t$D$"'
ok "Untervolume im Untervolume gesichert" '$A browse $ID $S $D/heim/anna | grep -qP "^F\tdrei\t5\t\d{10}$"'
ok "Unterordner blättern" '[ "$($A browse $ID $S / | cut -f2)" = "$(cut -d/ -f2 <<<$D)" ]'
mkdir -p /tmp/ziel; ok "in anderen Ordner wiederherstellen" '[ "$(back $S /tmp/ziel always $D)" = ok ]'
# Die alte Schattenkopie "alt" ist zu Recht nur ein leerer Ordner
btrfs -q subvolume delete "$D/heim/alt"; [ ! -d /tmp/ziel$D/heim/alt ] || rmdir /tmp/ziel$D/heim/alt
ok "Inhalt, Rechte, ACL, NTACL, Verweise gleich" '[ "$(sum $D)" = "$(sum /tmp/ziel$D)" ]'
[ $bad = 0 ] || { list $D > /tmp/l1; list /tmp/ziel$D > /tmp/l2; diff /tmp/l1 /tmp/l2 | head; }
ok "feste Verknüpfung erhalten" '[ "$(stat -c %i /tmp/ziel$D/hart)" = "$(stat -c %i /tmp/ziel$D/groß.bin)" ]'
chmod 751 $V; chown 1234 $V; echo neu > "$D/heim/zwei"; echo bleibt > "$D/heim/neu"; rm "$D/Büro & Co/eins [1]"*
ok "am ursprünglichen Ort, Sonderzeichen" '[ "$(back $S - always "$D/Büro & Co/eins [1]*.txt")" = ok ] && [ "$(cat "$D/Büro & Co/eins [1]"*)" = eins ]'
ok "nur das Gewählte" '[ "$(cat $D/heim/zwei)" = neu ]'
ok "übergeordnete Ordner unverändert" '[ "$(stat -c "%a %u" $V)" = "751 1234" ]'
if $A state | grep -qP '^P\toverwrite\t1'; then
	ok "vorhandene nicht ersetzen" '[ "$(back $S - never $D/heim)" = ok ] && [ "$(cat $D/heim/zwei)" = neu ]'
else
	ok "vorhandene auslassen: altes restic meldet es" '[ "$(back $S - never $D/heim)" = fail ]'
fi
ok "vorhandene ersetzen, neue behalten" '[ "$(back $S - always $D/heim)" = ok ] && [ "$(cat $D/heim/zwei $D/heim/neu)" = "zwei
bleibt" ]'
ok "/etc nicht im Ganzen" '[ "$(back $S - always /etc)" = fail ]'
ok "nicht Vorhandenes in der Sicherung" '[ "$(back $S /tmp/ziel always /gibt/es/nicht)" = fail ]'
ok "ein fehlender Ordner: Rest gesichert, Fehler gemeldet" '[ "$(once "$D/heim|$D/fehlt" 0)" = warn ] && $A browse $ID $(snap) $D/heim | grep >/dev/null zwei'
ok "Systemstatus" '[ "$(once @system)" = ok ] && $A browse $ID $(snap) /var/lib/ice2k/backup/systemstatus | grep -q pakete.txt'
ok "Abzug aufgeräumt" '[ ! -e /var/lib/ice2k/backup/systemstatus ]'
job() { printf 'O\tmail\t\nJ\tabc1\tTäglich\t%s\t%s\t%s\t23\t5\t%s\t0\t0\t1\t1\t\n' $ID "$D" "$1" "$2"; }
ok "Auftrag planen" 'job 31 2 | $A apply && grep -qx "OnCalendar=Mon,Tue,Wed,Thu,Fri \*-\*-\* 23:05:00" /etc/systemd/system/ice2k-backup@abc1.timer'
ok "Medium steht weiter in den Einstellungen" 'grep -qP "^M\t$ID\tfolder" $C'
ok "Einheiten gültig" 'systemd-analyze verify /etc/systemd/system/ice2k-backup@abc1.timer /etc/systemd/system/ice2k-backup@abc1.service 2>&1 | (! grep ice2k)'
for i in 1 2 3; do echo $i > $D/stand; $A run abc1; done
ok "aufbewahrt wird nach Plan, andere Sicherungen bleiben" '[ $($A snapshots $ID | grep -c Täglich) -le 2 ] && [ $($A snapshots $ID | grep -c "Test eins") = 3 ]' || $A snapshots $ID
ok "Verlauf" '$A state | grep -qP "^H\tabc1\t\d+\t\d+\tok"'
ok "Medium in Gebrauch" '! $A forget-medium $ID 2>/dev/null'
head -c 300000000 /dev/urandom > $D/lang; $A start abc1; sleep 4; $A cancel; ok "abbrechen räumt auf" '[ "$(finish)" = stop ] && [ ! -e $V/.ice2k-backup ]'; rm $D/lang
ok "danach geht es weiter" '$A run abc1'
mv $M/server1 $M/weg; ok "Medium fehlt: Fehler statt neuer Sicherung" '! $A run abc1 && [ ! -e $M/server1 ] && $A state | grep -qP "^H\tabc1\t.*angeschlossen"'; mv $M/weg $M/server1
ok "einzelne löschen" '$A delete $ID $S && ! $A snapshots $ID | grep >/dev/null "$S"'
ok "Auftrag entfernen" 'printf "" | $A apply && [ ! -e /etc/systemd/system/ice2k-backup@abc1.timer ] && $A forget-medium $ID && [ ! -e /etc/ice2k/backup/$ID.key ]'
rm -rf /tmp/ziel
exit $bad
