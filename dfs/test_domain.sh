#!/bin/bash
# test_domain.sh -- domänenbasierte Stämme auf einem Domänencontroller prüfen.
# Nur für Testdomänen: legt den Stamm "dfstest" an und löscht ihn wieder.
#   test_domain.sh BENUTZER%KENNWORT FREIGABE     (vorhandene Freigabe dieses Servers)
A="${PY:-/usr/bin/python3} $(cd "$(dirname "$0")" && pwd)/ice2k-dfs.py" U=$1 F=$2 N=dfstest bad=0
ok() { if eval "$2"; then echo "ok      $1"; else echo "FEHLER  $1"; bad=1; fi; }
H=$($A state | awk -F'\t' '$1=="D"{print $3}') R=$($A state | awk -F'\t' '$1=="D"{print $2}') D=/var/lib/ice2k/dfs/$N
cp /etc/samba/smb.conf /tmp/smb.dfs
ok "Stamm anlegen" '$A ns-create $N "Test & <mehr>"'
ok "doppelt abgelehnt" '! $A ns-create $N "" 2>/dev/null'
ok "Name sysvol abgelehnt" '! $A ns-create sysvol "" 2>/dev/null'
ok "Verknüpfung in Unterordner" '$A link-set $N "abt/eins" "Ä" "\\\\$H\\$F" && [ "$(readlink $D/abt/eins)" = "msdfs:$H\\$F" ]'
ok "nicht unter einer Verknüpfung" '! $A link-set $N "abt/eins/zwei" "" "\\\\$H\\$F" 2>/dev/null'
ok "ungültiges Ziel abgelehnt" '! $A link-set $N x "" "$H" 2>/dev/null && ! $A link-set $N ../x "" "\\\\$H\\$F" 2>/dev/null'
smbcontrol all reload-config; sleep 1
ok "Zugriff über den Domänennamen" 'smbclient "//$R/$N" -U "$U" -c "cd abt/eins; ls" 2>&1 | grep -q "blocks available"'
ok "Ziel offline" '$A link-set $N "abt/eins" "" "-\\\\$H\\$F" && [ ! -e $D/abt ]'
ok "Stand" '$A state | grep -qP "^KT\t.*\t0$"'
ok "letzter Namespaceserver bleibt" '! $A ns-leave $N 2>/dev/null'
ok "löschen" '$A ns-delete $N && [ ! -e $D ] && cmp -s <(sort /etc/samba/smb.conf) <(sort /tmp/smb.dfs)'
exit $bad
