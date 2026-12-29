#!/bin/sh
# Isolated test of SNAT pool + address-bound DNAT + hairpin.
# Requires Linux user/network namespaces, iproute2, nftables, curl, Python3, g++.
# No production interfaces, current ruleset or host forwarding settings are modified.
set -eu
script=$(realpath "$0")
cd "$(dirname "$script")"
if [ "${1:-}" != --inside ]; then
    work=$(mktemp -d)
    trap 'rm -rf "$work"' EXIT
    g++ -std=c++17 test_nat.cpp -o "$work/test_nat"
    "$work/test_nat" --pool-nft > "$work/rules.nft"
    unshare -Urn "$script" --inside "$work/rules.nft"
    exit
fi
NFT=${NFT:-nft}
tmp=$(mktemp -d)
pids=""
cleanup() {
    for p in $pids; do kill "$p" 2>/dev/null || true; done
    rm -rf "$tmp"
}
trap cleanup EXIT
spawn_ns() {
    unshare -n sleep 600 &
    peer=$!
    pids="$pids $peer"
    i=0
    while [ "$(readlink /proc/"$peer"/ns/net)" = "$(readlink /proc/self/ns/net)" ]; do
        i=$((i + 1)); [ "$i" -lt 50 ] || exit 1
        sleep 0.1
    done
    nsenter -t "$peer" -n ip link set lo up
}
spawn_ns; target=$peer
spawn_ns; client=$peer
spawn_ns; outside=$peer

ip link set lo up
ip link add lan type bridge
ip addr add 10.0.1.1/24 dev lan
ip link set lan up
lan_peer() {
    ip link add "$1" type veth peer name eth"$1"
    ip link set "$1" master lan
    ip link set "$1" up
    ip link set eth"$1" netns "$2"
    nsenter -t "$2" -n ip addr add "$3"/24 dev eth"$1"
    nsenter -t "$2" -n ip link set eth"$1" up
    nsenter -t "$2" -n ip route add default via 10.0.1.1
}
lan_peer vtarget "$target" 10.0.1.2
lan_peer vclient "$client" 10.0.1.3
ip link add wan type veth peer name wanpeer
ip link set wan up
ip addr add 203.0.113.1/24 dev wan
for x in 10 11 12; do ip addr add 203.0.113."$x"/32 dev wan; done
ip link set wanpeer netns "$outside"
nsenter -t "$outside" -n ip addr add 203.0.113.2/24 dev wanpeer
nsenter -t "$outside" -n ip link set wanpeer up
nsenter -t "$outside" -n ip route add default via 203.0.113.1
sysctl -qw net.ipv4.ip_forward=1
"$NFT" -c -f "$2"
"$NFT" -f "$2"
cat > "$tmp/server.py" <<'PY'
from http.server import BaseHTTPRequestHandler, HTTPServer
class Handler(BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(200)
        self.end_headers()
        self.wfile.write(self.client_address[0].encode())
HTTPServer(("0.0.0.0", 8080), Handler).serve_forever()
PY
nsenter -t "$target" -n python3 "$tmp/server.py" > "$tmp/target.log" 2>&1 &
pids="$pids $!"
nsenter -t "$outside" -n python3 "$tmp/server.py" > "$tmp/outside.log" 2>&1 &
pids="$pids $!"
get() { nsenter -t "$1" -n curl --noproxy '*' -fsS --max-time 2 "http://$2"; }
i=0
while ! get "$client" 10.0.1.2:8080 >/dev/null 2>&1; do
    i=$((i + 1)); [ "$i" -lt 20 ] || exit 1
    sleep 0.1
done
# Direct LAN traffic is NOT masqueraded.
[ "$(get "$client" 10.0.1.2:8080)" = 10.0.1.3 ]
# Reflection on same LAN must SNAT to gateway (return path).
[ "$(get "$client" 203.0.113.10:80)" = 10.0.1.1 ]
# External source remains visible to the destination.
[ "$(get "$outside" 203.0.113.10:80)" = 203.0.113.2 ]
# Source translated into configured pool.
case "$(get "$client" 203.0.113.2:8080)" in 203.0.113.10|203.0.113.11|203.0.113.12) ;; *) exit 1;; esac
# Same port on another public IP must not be forwarded.
if get "$outside" 203.0.113.11:80 >/dev/null 2>&1; then exit 1; fi
if get "$client" 203.0.113.11:80 >/dev/null 2>&1; then exit 1; fi
echo "NAT network namespace test: OK (pool, external DNAT, hairpin, direct LAN, two negative cases)"
