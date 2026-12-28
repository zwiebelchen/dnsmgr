// vpnclient.h -- Angaben, die VPN-Clients brauchen: öffentliche Adresse,
// Firmennetze, DNS-Server, DNS-Domäne. Ohne Oberfläche.
#pragma once
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <sstream>
#include <string>
#include <vector>

namespace vpnclient {

struct Net {
	std::string endpoint;                    // Name oder Adresse, unter der der Server von außen erreichbar ist
	std::vector<std::string> lans, dns;      // 192.168.1.0/24, 192.168.1.10
	std::string domain;
	bool empty() const { return endpoint.empty(); }
};

inline std::vector<std::string> words(const std::string& s) {
	std::vector<std::string> v;
	std::string c;
	for (char ch : s) if (strchr(" ,;\t\n", ch)) { if (!c.empty()) v.push_back(c); c.clear(); } else c += ch;
	if (!c.empty()) v.push_back(c);
	return v;
}
inline std::string joined(const std::vector<std::string>& v, const char* sep = ", ") { std::string o; for (auto& s : v) o += (o.empty() ? "" : sep) + s; return o; }

inline bool ipv4(const std::string& s, unsigned long* value = NULL) {
	unsigned a, b, c, d; char x;
	if (sscanf(s.c_str(), "%3u.%3u.%3u.%3u%c", &a, &b, &c, &d, &x) != 4 || a > 255 || b > 255 || c > 255 || d > 255) return false;
	for (char ch : s) if (!isdigit((unsigned char)ch) && ch != '.') return false;
	if (value) *value = ((unsigned long)a << 24) | (b << 16) | (c << 8) | d;
	return true;
}
inline std::string dotted(unsigned long v) { char b[32]; snprintf(b, sizeof(b), "%lu.%lu.%lu.%lu", (v >> 24) & 255, (v >> 16) & 255, (v >> 8) & 255, v & 255); return b; }
inline unsigned long maskOf(int bits) { return bits ? (0xFFFFFFFFul << (32 - bits)) & 0xFFFFFFFFul : 0; }
// "192.168.1.7/24" -> "192.168.1.0/24"; "" wenn ungültig
inline std::string network(const std::string& s) {
	const size_t p = s.find('/');
	unsigned long v;
	if (p == std::string::npos || !ipv4(s.substr(0, p), &v)) return "";
	const std::string b = s.substr(p + 1);
	if (b.empty() || b.size() > 2) return "";
	for (char c : b) if (!isdigit((unsigned char)c)) return "";
	const int bits = atoi(b.c_str());
	return bits > 32 ? "" : dotted(v & maskOf(bits)) + "/" + std::to_string(bits);
}
inline bool hostName(const std::string& s) {
	if (s.empty() || s.size() > 253 || s[0] == '-' || s[0] == '.') return false;
	for (char c : s) if (!isalnum((unsigned char)c) && c != '.' && c != '-') return false;
	return s.find("..") == std::string::npos;
}
// RFC 1918 und Verwandte: von außen nicht erreichbar
inline bool privateAddress(const std::string& s) {
	unsigned long v;
	if (!ipv4(s, &v)) return false;
	return (v >> 24) == 10 || (v >> 24) == 127 || (v >> 20) == 0xAC1 || (v >> 16) == 0xC0A8 || (v >> 22) == (0x64400000ul >> 22);
}
inline bool overlap(const std::string& a, const std::string& b) {
	unsigned long x, y;
	const std::string na = network(a), nb = network(b);
	if (na.empty() || nb.empty()) return false;
	ipv4(na.substr(0, na.find('/')), &x); ipv4(nb.substr(0, nb.find('/')), &y);
	const unsigned long m = maskOf(std::min(atoi(na.c_str() + na.find('/') + 1), atoi(nb.c_str() + nb.find('/') + 1)));
	return (x & m) == (y & m);
}

// "" = in Ordnung
inline std::string problem(const Net& n, const std::string& vpnSubnet) {
	if (!hostName(n.endpoint)) return "Geben Sie den Namen oder die Adresse ein, unter der der Server aus dem Internet erreichbar ist,\nzum Beispiel vpn.firma.example.";
	for (auto& l : n.lans) {
		if (network(l).empty()) return "Geben Sie Netze in der Form 192.168.1.0/24 an, mehrere mit Komma getrennt.";
		if (overlap(l, vpnSubnet)) return "Das Netz " + l + " überschneidet sich mit dem VPN-Netzwerk " + vpnSubnet + ".";
	}
	for (auto& d : n.dns) if (!ipv4(d)) return "Geben Sie DNS-Server als Adressen an, zum Beispiel 192.168.1.10.";
	if (!n.domain.empty() && !hostName(n.domain)) return "Der Name der DNS-Domäne ist ungültig.";
	return "";
}

// Netze dieses Servers aus "ip -4 -o addr show": alle außer Loopback und dem VPN
inline std::vector<std::string> localNets(const std::string& ipAddr, const std::string& vpnSubnet) {
	std::vector<std::string> v;
	std::istringstream in(ipAddr);
	for (std::string l; std::getline(in, l);) {
		std::istringstream w(l);
		std::string no, dev, inet, cidr;
		w >> no >> dev >> inet >> cidr;
		if (inet != "inet" || dev == "lo") continue;
		bool skip = false;
		for (const char* p : { "docker", "br-", "veth", "virbr", "wg", "tun", "vpn" }) skip |= !dev.compare(0, strlen(p), p);
		const std::string n = network(cidr);
		if (skip || n.empty() || n.substr(n.find('/')) == "/32" || overlap(n, vpnSubnet)) continue;
		bool have = false;
		for (auto& x : v) have |= x == n;
		if (!have) v.push_back(n);
	}
	return v;
}

inline std::string wireguard(const Net& n, const std::string& key, const std::string& address, const std::string& serverPub, const std::string& port, const std::string& subnet) {
	std::string dns = joined(n.dns);
	if (!dns.empty() && !n.domain.empty()) dns += ", " + n.domain;
	std::vector<std::string> nets = { subnet };
	for (auto& l : n.lans) nets.push_back(network(l));
	return "[Interface]\nPrivateKey = " + key + "\nAddress = " + address + "\n" + (dns.empty() ? "" : "DNS = " + dns + "\n") +
	       "\n[Peer]\nPublicKey = " + serverPub + "\nEndpoint = " + (n.empty() ? "<Serveradresse>" : n.endpoint) + ":" + port + "\nAllowedIPs = " + joined(nets) + "\nPersistentKeepalive = 25\n";
}
inline std::string openvpnHead(const Net& n, const std::string& port) {
	std::string o = "client\ndev tun\nproto udp\nremote " + (n.empty() ? std::string("<Serveradresse>") : n.endpoint) + " " + port + "\nresolv-retry infinite\nnobind\npersist-key\npersist-tun\nremote-cert-tls server\nverb 3\n";
	for (auto& l : n.lans) { const std::string x = network(l); o += "route " + x.substr(0, x.find('/')) + " " + dotted(maskOf(atoi(x.c_str() + x.find('/') + 1))) + "\n"; }
	for (auto& d : n.dns) o += "dhcp-option DNS " + d + "\n";
	if (!n.domain.empty()) o += "dhcp-option DOMAIN " + n.domain + "\n";
	return o + "\n";
}

} // namespace vpnclient
