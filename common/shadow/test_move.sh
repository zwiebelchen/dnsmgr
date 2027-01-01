#!/bin/bash
# test_move.sh SKRIPT -- Umzug auf btrfs mit Loop-Platten prüfen (root, Testserver).
T=$1 bad=0; export ICE2K_UMZUG_LOOP=1
ok() { if eval "$2"; then echo "ok      $1"; else echo "FEHLER  $1"; bad=1; fi; }
S=/srv/umzugtest; rm -rf $S $S.alt; mkdir -p "$S/a b/c"; echo eins > "$S/a b/c/Übersicht.txt"; ln -s c "$S/a b/l"; ln "$S/a b/c/Übersicht.txt" $S/hart
head -c 30000000 /dev/urandom > $S/gross; setfacl -m u:nobody:rx "$S/a b"; setfattr -n user.DOSATTRIB -v 0x01 $S/gross; chown nobody $S/gross; touch -d 2020-01-01 $S/gross
cp -p /etc/fstab /tmp/fstab.vor
truncate -s 400M /tmp/um1.img; truncate -s 60M /tmp/um2.img; truncate -s 400M /tmp/um3.img
A=$(losetup -fP --show /tmp/um1.img) K=$(losetup -fP --show /tmp/um2.img) V=$(losetup -fP --show /tmp/um3.img); mkfs.ext4 -q "$V"
ok "leere Platten gefunden" '$T disks | grep -qP "^$A\t\d+\t.*\t$" && $T disks | grep -qP "^$V\t.*\tenthält Daten \(ext4\)$"'
# Datenträgerverwaltung: nur initialisiert, oder mit Partition
echo 'label: gpt' | sfdisk -q $A; ok "leere GPT-Tabelle stört nicht" '$T check $S $A'
echo 'label: dos' | sfdisk -q $A; ok "leere MBR-Tabelle stört nicht" '$T check $S $A'
echo ',,L' | sfdisk -q --label gpt $K; ok "Partition wird gemeldet" '$T disks | grep -qP "^$K\t.*\tenthält Partitionen$"'; wipefs -qa $K >/dev/null; partx -d $K 2>/dev/null
ok "volle Platte abgelehnt" '! $T move $S $V 2>/dev/null; grep -q "nicht leer" /run/ice2k-umzug'
ok "zu kleine Platte abgelehnt" '! $T move $S $K 2>/dev/null; grep -q "zu klein" /run/ice2k-umzug'
ok "Systemordner abgelehnt" '! $T check /etc $A 2>/dev/null && ! $T check /srv/../etc $A 2>/dev/null && ! $T check /var/lib/samba $A 2>/dev/null'
ok "nichts verändert" 'cmp -s /etc/fstab /tmp/fstab.vor && [ -f $S/hart ] && [ ! -e $S.alt ]'
# Scheitern nach dem Umbenennen: mount verweigert den Dienst
mkdir -p /tmp/umbin; printf '#!/bin/sh\n[ $# -gt 1 ] && exec /usr/bin/mount "$@"\nexit 1\n' > /tmp/umbin/mount; chmod 755 /tmp/umbin/mount
sed 's#^export LC_ALL=C.UTF-8 PATH=#&/tmp/umbin:#' $T > /tmp/umzug-kaputt; chmod 755 /tmp/umzug-kaputt
ok "Fehler beim Einhängen: alles zurück" '! /tmp/umzug-kaputt move $S $A 2>/dev/null; cmp -s /etc/fstab /tmp/fstab.vor && [ -f $S/hart ] && [ ! -e $S.alt ] && ! mountpoint -q $S && grep -q ^fehler /run/ice2k-umzug'
truncate -s 400M /tmp/um4.img; A=$(losetup -fP --show /tmp/um4.img)
ok "Umzug" '$T move $S $A compress-force=zstd:3'
ok "Meldung fertig" 'grep -q "^fertig	100" /run/ice2k-umzug'
ok "liegt auf btrfs" '[ "$(findmnt -rno FSTYPE -M $S)" = btrfs ]'
ok "mit Komprimierung, auch in der fstab" 'findmnt -rno OPTIONS -M $S | grep -q compress-force=zstd:3 && grep -q "$S btrfs defaults,compress-force=zstd:3 0 0" /etc/fstab'
ok "unbekannte Option abgelehnt" '! $T move $S $K "exec,suid" 2>/dev/null'
ok "Inhalt gleich" 'diff -r $S $S.alt'
ok "Rechte, ACL, Attribute, Zeit" '[ "$(cd $S; getfacl -nR . | sort; getfattr -d gross; stat -c %Y%U gross)" = "$(cd $S.alt; getfacl -nR . | sort; getfattr -d gross; stat -c %Y%U gross)" ]'
ok "feste Verknüpfung bleibt" '[ "$(stat -c %h $S/hart)" = 2 ]'
ok "fstab hängt es wieder ein" 'umount $S && mount $S && [ -f $S/hart ]'
ok "zweiter Umzug abgelehnt" '! $T check $S $K 2>/dev/null'
ok "alte Daten gemeldet" '$T old | grep -q "^$S	"'
ok "alte Daten löschen" '$T drop $S && [ ! -e $S.alt ] && [ -f $S/hart ]'
ok "nicht noch einmal löschen" '! $T drop $S 2>/dev/null && [ -f $S/hart ]'
umount $S; rmdir $S; cp -p /tmp/fstab.vor /etc/fstab; losetup -D; rm -rf /tmp/um?.img /tmp/umbin /tmp/umzug-kaputt /etc/fstab.ice2k-umzug
exit $bad
