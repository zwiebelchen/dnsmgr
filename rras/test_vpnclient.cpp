// g++ -std=c++17 -o /tmp/t test_vpnclient.cpp && /tmp/t
#include "vpnclient.h"
#include <cassert>
#include <cstdio>
using namespace vpnclient;
int main() {
	assert(network("192.168.1.7/24") == "192.168.1.0/24" && network("10.0.0.1/33").empty() && network("1.2.3/8").empty() && network("0.0.0.0/0") == "0.0.0.0/0");
	assert(overlap("10.8.0.0/16", "10.8.0.0/24") && !overlap("10.9.0.0/24", "10.8.0.0/24"));
	assert(privateAddress("192.168.1.1") && privateAddress("172.20.1.1") && privateAddress("100.64.1.1") && !privateAddress("172.32.1.1") && !privateAddress("vpn.x.de"));
	Net n; n.endpoint = "vpn.firma.example"; n.lans = { "192.168.1.5/24" }; n.dns = { "192.168.1.10" }; n.domain = "firma.example";
	assert(problem(n, "10.8.0.0/24").empty() && !problem(n, "192.168.0.0/16").empty());
	Net b = n; b.endpoint = "vpn:51820"; assert(!problem(b, "10.8.0.0/24").empty()); b = n; b.dns = { "dc1" }; assert(!problem(b, "10.8.0.0/24").empty());
	const std::string w = wireguard(n, "K", "10.8.0.2/32", "P", "51820", "10.8.0.0/24");
	assert(w == "[Interface]\nPrivateKey = K\nAddress = 10.8.0.2/32\nDNS = 192.168.1.10, firma.example\n\n[Peer]\nPublicKey = P\nEndpoint = vpn.firma.example:51820\nAllowedIPs = 10.8.0.0/24, 192.168.1.0/24\nPersistentKeepalive = 25\n");
	const std::string o = openvpnHead(n, "1194");
	assert(o.find("remote vpn.firma.example 1194\n") != std::string::npos && o.find("route 192.168.1.0 255.255.255.0\n") != std::string::npos && o.find("dhcp-option DOMAIN firma.example\n") != std::string::npos);
	auto l = localNets("1: lo    inet 127.0.0.1/8 scope host lo\n2: eth0    inet 192.168.1.10/24 brd x\n3: vpn0    inet 10.8.0.1/24\n4: docker0    inet 172.17.0.1/16\n", "10.8.0.0/24");
	assert(l.size() == 1 && l[0] == "192.168.1.0/24");
	puts("vpnclient: ok");
}
