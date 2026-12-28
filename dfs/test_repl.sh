#!/bin/bash
# test_repl.sh -- Replikation zwischen zwei Instanzen auf einem Rechner prüfen
# (root, Paket syncthing; ändert nichts außerhalb des Arbeitsordners)
PY=${PY:-/usr/bin/python3} W=$(mktemp -d) bad=0 HERE=$(cd "$(dirname "$0")" && pwd)
ok() { if eval "$2"; then echo "ok      $1"; else echo "FEHLER  $1"; bad=1; fi; }
on() { n=$1; shift; ICE2K_DFSR_HOME=$W/h$n ICE2K_DFSR_CONF=$W/c$n $PY "$HERE/ice2k-dfs.py" "$@"; }
warte() { for i in $(seq 60); do eval "$1" && return 0; sleep .5; done; return 1; }
mkdir -p $W/a $W/b; echo x > $W/a/alt.txt
ok "leer und belegt erkannt" '[ $(on 1 repl-check $W/a) = 1 ] && [ $(on 2 repl-check $W/b) = 0 ]'
I1=$(on 1 repl-id | cut -f2) I2=$(on 2 repl-id | cut -f2)
G="G\tDaten\tdaten-1\t*.tmp/~*\t0\nM\tDaten\tsrv1\t$I1\t127.0.0.1:22101\t$W/a\t\nM\tDaten\tsrv2\t$I2\t127.0.0.1:22102\t$W/b\t\n"
ok "Gruppe übernehmen" 'printf "$G" | on 1 repl-set && printf "$G" | on 2 repl-set'
ok "Dienst steht" 'on 1 repl-state | grep -q "stopped"'
STNOUPGRADE=1 syncthing serve --no-browser --no-restart --home=$W/h1 > $W/l1 2>&1 & P1=$!
STNOUPGRADE=1 syncthing serve --no-browser --no-restart --home=$W/h2 > $W/l2 2>&1 & P2=$!
ok "Bestand kommt an" 'warte "[ -e $W/b/alt.txt ]"'
echo neu > $W/b/zurueck.txt; mkdir $W/a/Ordner; echo y > "$W/a/Ordner/tief ä.txt"; chown 1234:1235 "$W/a/Ordner/tief ä.txt"; chmod 640 "$W/a/Ordner/tief ä.txt"
setfattr -n security.NTACL -v 0x0102 "$W/a/Ordner/tief ä.txt"; setfacl -m u:1300:r "$W/a/Ordner/tief ä.txt"
mkdir -p $W/a/.shadowcopy/alt; echo s > $W/a/.shadowcopy/alt/x; echo t > $W/a/weg.tmp
ok "beide Richtungen" 'warte "[ -e $W/a/zurueck.txt ] && [ -e \"$W/b/Ordner/tief ä.txt\" ]"'; sleep 1
f="$W/b/Ordner/tief ä.txt"
ok "Besitzer und Rechte" '[ "$(stat -c "%u:%g %a" "$f")" = "1234:1235 640" ]'
ok "NT-ACL und POSIX-ACL" 'getfattr -n security.NTACL -e hex "$f" 2>/dev/null | grep -q 0x0102 && getfacl -n "$f" 2>/dev/null | grep -q "user:1300:r"'
ok "Filter und Schattenkopien bleiben hier" '[ ! -e $W/b/weg.tmp ] && [ ! -e $W/b/.shadowcopy ]'
rm $W/a/alt.txt
ok "Löschen wird übertragen, Kopie bleibt" 'warte "[ ! -e $W/b/alt.txt ]" && [ -e $W/b/.stversions/alt.txt ]'
ok "Stand abrufbar" 'warte "on 1 repl-state | grep -qP \"^P\tDaten\tsrv2\ton\t100\t0\""'
on 1 repl-state
kill $P2; wait $P2 2>/dev/null; echo hier > $W/a/streit.txt; sleep 1.1; echo dort > $W/b/streit.txt
ok "Partner nicht erreichbar" 'warte "on 1 repl-state | grep -qP \"^P\tDaten\tsrv2\toff\""'
STNOUPGRADE=1 syncthing serve --no-browser --no-restart --home=$W/h2 >> $W/l2 2>&1 & P2=$!
ok "Konflikt: neuere gewinnt, ältere bleibt als Kopie" 'warte "ls $W/a | grep -q sync-conflict" && warte "[ \"\$(cat $W/a/streit.txt)\" = dort ]"'
ok "Konflikt wird gezählt" 'warte "on 1 repl-state | grep -P \"^S\t\" | cut -f7 | grep -q 1"'
ok "nur eigener Port, kein Rundruf" '! ss -ulnp | grep -q syncthing && ! grep -qiE "relay|discovery.*(global|http)" $W/l1'
kill $P1 $P2; wait 2>/dev/null
ok "Gruppe löschen" 'on 1 repl-delete Daten && [ -z "$(on 1 repl-state | grep ^G)" ] && [ -e $W/a/zurueck.txt ]'
[ $bad = 0 ] && rm -rf "${W:?}" || echo "Arbeitsordner: $W"
exit $bad
