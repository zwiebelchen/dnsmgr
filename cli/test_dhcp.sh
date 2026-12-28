#!/bin/sh
# Prüft ice2k-dhcp an einer eigenen Datei, ohne den Dienst des Systems anzufassen
D=$(mktemp -d); trap 'rm -rf "$D"' EXIT
mkdir "$D/bin"; printf '#!/bin/sh\necho "$@" >> %s/log\ncase $1 in is-active) echo active;; esac\n' "$D" > "$D/bin/systemctl"; chmod +x "$D/bin/systemctl"
export PATH="$D/bin:$PATH" ICE2K_KEA_CONF="$D/k.conf" ICE2K_KEA_LEASES="$D/l.csv"
B=./ice2k-dhcp; bad=0; n=0
ok() { n=$((n+1)); if [ "$1" -ne 0 ]; then bad=$((bad+1)); echo "FEHLER: $2"; fi; }
has() { $B show | grep -qF "$1"; ok $? "$1"; }
no() { "$@" >/dev/null 2>"$D/e"; [ $? -eq 1 ] && [ -s "$D/e" ]; ok $? "sollte scheitern: $*"; }
cat > "$D/k.conf" <<'X'
// Kommentar
# noch einer
{ "Dhcp4": { "valid-lifetime": 600, /* bleibt */ "fremd-hooks": [], "subnet4": [ { "id": 7, "subnet": "10.1.0.0/16", "pools": [ { "pool": "10.1.0.10-10.1.0.19" } ], "option-data": [ { "name": "ntp-servers", "data": "10.1.0.1" } ] }, ] } }
X
sed -i 's/"fremd-hooks": \[\], //' "$D/k.conf"
has '"pools":["10.1.0.10 - 10.1.0.19"]'
$B add-scope 192.168.5.0/24 192.168.5.100 192.168.5.200 "Büro \"A\"" 192.168.5.1 "192.168.5.2, 192.168.5.3" firma.example 24; ok $? add-scope
has '"id":8'; has '"total":101'; has '"hours":24'; has '"dns":"192.168.5.2, 192.168.5.3"'
no $B add-scope 192.168.5.128/25 192.168.5.130 192.168.5.140 x "" "" "" 1
no $B add-scope 192.168.6.0/24 192.168.7.1 192.168.6.9 x "" "" "" 1
no $B add-scope 192.168.6.1/24 192.168.6.2 192.168.6.9 x "" "" "" 1
no $B add-scope 192.168.6.0/24 192.168.6.2 192.168.6.9 x router "" "" 1
$B add-reservation 192.168.5.0/24 192.168.5.10 00-11-22-AA-bb-CC drucker; ok $? reservierung
has '"mac":"00:11:22:aa:bb:cc"'
no $B add-reservation 192.168.5.0/24 192.168.5.10 001122aabbcd x
no $B add-reservation 192.168.5.0/24 192.168.5.11 001122aabbcc x
no $B add-reservation 192.168.5.0/24 192.168.9.11 001122aabbcd x
no $B add-reservation 192.168.5.0/24 192.168.5.255 001122aabbcd x
$B deactivate 192.168.5.0/24; ok $? aus; has '"active":false'
$B activate 192.168.5.0/24; ok $? an; ! $B show | grep -q '"active":false'; ok $? wieder-an
$B set-scope 10.1.0.0/16 Alt "" 10.1.0.2 "" 2; ok $? set; grep -q ntp-servers "$D/k.conf"; ok $? "fremde Option bleibt"
printf 'address,hwaddr\n10.1.0.10,aa:bb:cc:dd:ee:ff,,7200,%s,7,0,0,pc1,0,\n' "$(($(date +%s)+500))" > "$D/l.csv"; has '"used":1'; has '"name":"pc1"'
$B delete-reservation 192.168.5.0/24 192.168.5.10; ok $? del-res; $B delete-scope 192.168.5.0/24; ok $? del; ! $B show | grep -q 192.168.5; ok $? weg
cp "$D/k.conf" "$D/k0"; echo '{ kaputt' > "$D/k.conf"; no $B delete-scope 10.1.0.0/16; [ "$(cat "$D/k.conf")" = '{ kaputt' ]; ok $? "kaputte Datei unberührt"
cp "$D/k0" "$D/k.conf"; grep -c restart "$D/log" >/dev/null; ok $? neustart
echo "$((n-bad)) von $n bestanden"; exit $bad
