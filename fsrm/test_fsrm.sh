#!/bin/bash
# test_fsrm.sh -- Dienstteil mit echtem btrfs und Samba prüfen.
# Nur auf einem Testserver: braucht root, ändert /etc/samba/smb.conf, startet smbd.
#   test_fsrm.sh VOLUME     (eingehängtes, leeres btrfs, mindestens 200 MB)
V=$1 bad=0 A="python3 $(dirname "$0")/ice2k-fsrm.py" S=/etc/samba/smb.conf
ok() { if eval "$2"; then echo "ok      $1"; else echo "FEHLER  $1"; bad=1; fi; }
smb() { smbclient //127.0.0.1/"$1" -U fsrmtest%geheim -c "$2" 2>&1; }
row() { $A state | grep -P "^U\t$1\t"; }
id fsrmtest >/dev/null 2>&1 || useradd -M fsrmtest
printf 'geheim\ngeheim\n' | smbpasswd -s -a fsrmtest >/dev/null
mkdir -p "$V/hart" "$V/voll" "$V/heim/anna" "$V/heim/bernd" "$V/daten/Unter Ordner"; echo x > "$V/voll/a"; echo x > "$V/daten/alt.MP3"
chown fsrmtest "$V/hart"; chmod 2750 "$V/hart"; chown -R fsrmtest "$V/daten"
printf '[global]\n\tveto files = /.DS_Store/\n\n[Daten]\n\tpath = %s/daten\n\tread only = no\n\n# Kommentar\n[Unter]\n\tpath = %s/daten/Unter Ordner\n\tread only = no\n\tveto files = /geheim*/\n\n[Anders]\n\tpath = %s/heim\n' "$V" "$V" "$V" > $S
cp $S /tmp/smb.fsrm; pgrep -x smbd >/dev/null || smbd -D; sleep 1
conf() { printf 'O\tmail\t\nG\tAudio\t*.mp3/*.wav\nT\tHeim\t5242880\t0\t80:log\n'; printf "$@"; }

ok "leerer Ordner kann hart" '[ "$($A check $V/hart | cut -f1)" = empty ]'
ok "voller Ordner nicht" '$A check $V/voll | grep -qP "^\t.*Untervolume"'
conf "Q\t$V/hart\t10485760\t1\t50:log,90:log\t\nQ\t$V/voll\t1048576\t1\t100:log\t\nA\t$V/heim\tHeim\nF\t$V/daten\t1\tAudio\tlog\t\nR\tWoche\t$V\tquota,big,dup,owner,group,old,recent,screen\t127\t0\t0\t1\t30\t7\t\t0\n" > /tmp/fsrm.conf
ok "übernehmen" '$A apply < /tmp/fsrm.conf'
ok "harte Grenze aktiv" 'row $V/hart | cut -f5 | grep -q hard'
ok "Besitzer und Rechte erhalten" '[ "$(stat -c "%U %a" $V/hart)" = "fsrmtest 2750" ]'
ok "voller Ordner nur überwacht, mit Grund" 'row $V/voll | cut -f5,9 | grep -q "soft.*Nur überwacht"'
ok "Vorlage für Unterordner" 'row $V/heim/anna | cut -f3,8 | grep -q "^5242880.$V/heim$"'
dd if=/dev/zero of=$V/hart/f bs=1M count=20 2>/dev/null; rc=$?; sync
ok "Schreiben über die Grenze scheitert" '[ $rc != 0 ]'
$A run; ok "Belegung gemessen" '[ "$(row $V/hart | cut -f4)" -gt 9000000 ]'
ok "beide Schwellen gemeldet" 'grep -q "\"told\": {[^}]*hart\": \[50, 90\]" /var/lib/ice2k/fsrm/state.json'
ok "gewünschte Grenze ändern" 'sed "s/hart\t10485760/hart\t31457280/" /tmp/fsrm.conf | $A apply && dd if=/dev/zero of=$V/hart/f bs=1M count=20 2>/dev/null'
ok "smb.conf gültig" 'testparm -s >/dev/null 2>&1'
echo song > /tmp/s.mp3
ok "MP3 über Samba abgewiesen" 'smb Daten "put /tmp/s.mp3 neu.Mp3" | grep -q NT_STATUS && [ ! -e $V/daten/neu.Mp3 ]'
ok "Umbenennen auch" 'smb Daten "put /tmp/s.mp3 a.txt; rename a.txt b.mp3" | grep -q NT_STATUS && [ -e $V/daten/a.txt ]'
ok "auch in der Freigabe darunter" 'smb Unter "put /tmp/s.mp3 c.mp3" | grep -q NT_STATUS'
ok "eigene und globale Muster bleiben" 'grep -qF "veto files = /geheim*/*.mp3/*.wav/" $S && grep -qF "veto files = /.DS_Store/*.mp3/*.wav/" $S'
ok "andere Freigabe unberührt" '! sed -n "/Anders/,\$p" $S | grep -q veto'
ok "vorhandene gezählt" '$A matches $V/daten "*.mp3" | grep -qP "^N\t1$"'
sleep 1; echo x > "$V/daten/Unter Ordner/lokal.wav"; sed -i 's/"cost": {/"cost": {"x": [0, 0], /' /var/lib/ice2k/fsrm/state.json; $A run
ok "lokal abgelegte Datei gefunden" 'grep -q lokal.wav /var/lib/ice2k/fsrm/state.json'
cp -p $V/voll/a $V/heim/a; head -c 3000000 /dev/urandom > "$V/daten/groß & <b>.bin"
f=$($A report Woche); ok "Bericht erstellt" '[ -s "$f" ] && [ "$(stat -c %a "$f")" = 600 ]'
ok "alle Abschnitte" '[ "$(grep -c "<h2>" "$f")" = 8 ]'
ok "große Datei, maskiert" 'grep -q "groß &amp; &lt;b&gt;.bin" "$f"'
ok "doppelte Datei" 'grep -q "$V/voll/a | $V/heim/a\|$V/heim/a | $V/voll/a" "$f"'
ok "Einheiten gültig" 'systemd-analyze verify /etc/systemd/system/ice2k-fsrm.timer /etc/systemd/system/ice2k-fsrm.service 2>&1 | (! grep fsrm)'
ok "fehlerhafte Einstellungen abgelehnt" '! printf "Q\trelativ\t1\t1\t\t\n" | $A apply 2>/dev/null && grep -q "$V/hart" /etc/ice2k/fsrm.conf'
ok "alles entfernen" 'conf "" | $A apply && cmp $S /tmp/smb.fsrm && [ ! -e /etc/systemd/system/ice2k-fsrm.timer ]'
ok "Grenze aufgehoben" 'dd if=/dev/zero of=$V/hart/f bs=1M count=40 2>/dev/null'
exit $bad
