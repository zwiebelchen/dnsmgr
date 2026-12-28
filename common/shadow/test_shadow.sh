#!/bin/sh
# test_shadow.sh -- Schattenkopien mit echtem btrfs und echtem Samba prüfen.
# Nur auf einem Testserver: braucht root, ändert /etc/samba/smb.conf, startet smbd.
#   test_shadow.sh PROGRAMM VOLUME    (test_shadowcore, eingehängtes leeres btrfs)
set -u
T=$1 V=$2 bad=0 CONF=/etc/samba/smb.conf
ok() { if eval "$2"; then echo "ok      $1"; else echo "FEHLER  $1"; bad=1; fi; }
smb() { smbclient //127.0.0.1/"$1" -U shadowtest%geheim -c "$2" 2>&1; }
count() { ls "$V/.shadowcopy" 2>/dev/null | wc -l; }

id shadowtest >/dev/null 2>&1 || useradd -M shadowtest
printf 'geheim\ngeheim\n' | smbpasswd -s -a shadowtest >/dev/null
mkdir -p "$V/daten/Unter Ordner"; echo eins > "$V/daten/Unter Ordner/brief.txt"; echo geheim > "$V/daten/privat.txt"
chown -R shadowtest "$V/daten"; chown root "$V/daten/privat.txt"; chmod 600 "$V/daten/privat.txt"
btrfs -q subvolume create "$V/eigenes" 2>/dev/null
printf '[global]\n\tsecurity = user\n\tlog level = 1\n\n[Daten]\n\tpath = %s/daten\n\tread only = no\n\tvfs objects = %s\n\n[Ganz]\n\tpath = %s\n\n[Eigenes]\n\tpath = %s/eigenes\n\n[Woanders]\n\tpath = /tmp\n' "$V" "${VFS:-acl_xattr}" "$V" "$V" > "$CONF"
cp "$CONF" /tmp/smb.vorher
pgrep -x smbd >/dev/null || smbd -D; sleep 1

ok "einschalten" '"$T" enable "$V" 3'
ok "erste Kopie" '"$T" create "$V"'
sleep 1.2; echo zwei > "$V/daten/Unter Ordner/brief.txt"
ok "zweite Kopie" '"$T" create "$V"'
sleep 1.2; echo drei > "$V/daten/Unter Ordner/brief.txt"; smbcontrol all reload-config; sleep 1
first=$(ls "$V/.shadowcopy" | head -1)
ok "smb.conf gültig" 'testparm -s >/dev/null 2>&1'
ok "Freigabe im eigenen Untervolume bleibt außen vor" '[ "$(grep -c shadow:snapdir $CONF)" = 2 ]'
info=$(smb Daten 'allinfo "Unter Ordner/brief.txt"')
ok "Vorherige Versionen über SMB: 2" '[ "$(echo "$info" | grep -c "^@GMT")" = 2 ]'
smb Daten "get \"$first/Unter Ordner/brief.txt\" /tmp/alt.txt" >/dev/null
ok "alte Fassung lesbar" '[ "$(cat /tmp/alt.txt)" = eins ]'
ok "Volumewurzel als Freigabe" '[ "$(smb Ganz "allinfo daten" | grep -c "^@GMT")" = 2 ]'
ok "Rechte gelten auch in der Kopie" 'smb Daten "get $first/privat.txt /tmp/p.txt" | grep -q ACCESS_DENIED'
ok "Kopie ist schreibgeschützt" '! touch "$V/.shadowcopy/$first/daten/x" 2>/dev/null'
for i in 1 2 3; do "$T" create "$V"; sleep 1.1; done
ok "Höchstzahl eingehalten" '[ "$(count)" = 3 ]'
ok "älteste ist weg" '[ ! -e "$V/.shadowcopy/$first" ]'
ok "einzelne löschen" '"$T" delete "$V" "$(ls "$V/.shadowcopy" | head -1)" && [ "$(count)" = 2 ]'
ok "fremder Name wird abgelehnt" '! "$T" delete "$V" ../daten 2>/dev/null && [ -d "$V/daten" ]'
id=$(basename "$(ls /etc/ice2k/shadowcopy/*.conf)" .conf)
ok "Lauf über das abgelegte Skript" '/usr/local/lib/ice2k/ice2k-shadowcopy run "$id" && [ "$(count)" = 3 ]'
ok "systemd-Einheiten gültig" 'systemd-analyze verify "/etc/systemd/system/ice2k-shadowcopy@$id.timer" "/etc/systemd/system/ice2k-shadowcopy@$id.service" 2>&1 | grep -v "^$" | (! grep shadowcopy)'
sed -i 's/^MINFREE=.*/MINFREE=100/' /etc/ice2k/shadowcopy/*.conf
"$T" create "$V"
ok "Platzmangel: nur die neueste bleibt" '[ "$(count)" = 1 ]'
ok "ausschalten" '"$T" disable "$V" && [ ! -e "$V/.shadowcopy" ] && [ ! -e /usr/local/lib/ice2k/ice2k-shadowcopy ]'
ok "smb.conf wie vorher" 'cmp -s $CONF /tmp/smb.vorher'
exit $bad
