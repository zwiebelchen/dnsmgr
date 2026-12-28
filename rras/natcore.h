// natcore.h -- Netzwerkadressübersetzung (NAT) und Basisfirewall, ohne FOX
//
// Gespeichert in /etc/ice2k/rras-nat; daraus entsteht /etc/ice2k/rras-nat.nft
// mit einer eigenen nftables-Tabelle "inet ice2k_nat".
#pragma once

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

namespace nat {

enum Kind { PRIVATE, PUBLIC, FIREWALL };   // FIREWALL: nur Basisfirewall, ohne Übersetzung

struct Iface {
	std::string name;
	Kind kind = PUBLIC;
	bool firewall = false;                 // Basisfirewall auf einer öffentlichen Schnittstelle
	bool guarded() const { return kind == FIREWALL || (kind == PUBLIC && firewall); }
};
struct Port {
	std::string iface, proto = "tcp";      // tcp, udp
	std::string port;                      // 443 oder 5000-5010
	std::string target;                    // Adresse im privaten Netz; leer = dieser Server
	std::string targetPort;                // leer = wie port
	std::string text;
	bool on = true;
};
struct Config {
	std::vector<Iface> ifaces;
	std::vector<Port> ports;
	const Iface* find(const std::string& n) const { for (auto& i : ifaces) if (i.name == n) return &i; return NULL; }
	bool active() const { for (auto& i : ifaces) if (i.kind != PRIVATE) return true; return false; }
	void remove(const std::string& n) {
		for (size_t i = 0; i < ifaces.size(); ) if (ifaces[i].name == n) ifaces.erase(ifaces.begin() + i); else i++;
		for (size_t i = 0; i < ports.size(); ) if (ports[i].iface == n) ports.erase(ports.begin() + i); else i++;
	}
};

inline const char* kindText(Kind k) { return k == PRIVATE ? "Privat" : k == PUBLIC ? "Öffentlich (NAT)" : "Nur Basisfirewall"; }

inline Config parse(const std::string& text) {
	Config c;
	std::istringstream in(text);
	for (std::string l; std::getline(in, l); ) {
		if (l.empty() || l[0] == '#') continue;
		std::vector<std::string> f(1);
		for (char ch : l) if (ch == '|') f.emplace_back(); else f.back() += ch;
		if (f[0] == "iface" && f.size() >= 4) {
			Iface i;
			i.name = f[1];
			i.kind = f[2] == "private" ? PRIVATE : f[2] == "firewall" ? FIREWALL : PUBLIC;
			i.firewall = f[3] == "1";
			c.ifaces.push_back(i);
		} else if (f[0] == "port" && f.size() >= 8) {
			Port p;
			p.iface = f[1]; p.on = f[2] == "1"; p.proto = f[3]; p.port = f[4]; p.target = f[5]; p.targetPort = f[6]; p.text = f[7];
			c.ports.push_back(p);
		}
	}
	return c;
}
inline std::string save(const Config& c) {
	std::string s = "# Adressübersetzung, von ice2k \"Routing und RAS\" verwaltet.\n";
	for (auto& i : c.ifaces) s += "iface|" + i.name + "|" + (i.kind == PRIVATE ? "private" : i.kind == FIREWALL ? "firewall" : "public") + "|" + (i.firewall ? "1" : "0") + "\n";
	for (auto p : c.ports) {
		for (char& ch : p.text) if (ch == '|' || ch == '\n') ch = ' ';
		s += "port|" + p.iface + "|" + (p.on ? "1" : "0") + "|" + p.proto + "|" + p.port + "|" + p.target + "|" + p.targetPort + "|" + p.text + "\n";
	}
	return s;
}

inline bool range(const std::string& s, int& a, int& b) {
	char rest = 0;
	const int n = sscanf(s.c_str(), "%d-%d%c", &a, &b, &rest);
	if (n == 1 && s.find_first_not_of("0123456789") == std::string::npos) b = a;
	else if (n != 2 || s.find_first_not_of("0123456789-") != std::string::npos) return false;
	return a > 0 && b >= a && b < 65536;
}
inline bool ipv4(const std::string& s) {
	int a, b, c, d; char rest = 0;
	return sscanf(s.c_str(), "%d.%d.%d.%d%c", &a, &b, &c, &d, &rest) == 4 && s.find_first_not_of("0123456789.") == std::string::npos && a > 0 && a < 224 && b >= 0 && b < 256 && c >= 0 && c < 256 && d >= 0 && d < 256;
}
// Leer, wenn der Eintrag in Ordnung ist. self: Stelle des bearbeiteten Eintrags
inline std::string problem(const Config& c, const Port& p, int self = -1) {
	int a, b, x, y;
	if (!range(p.port, a, b)) return "Geben Sie einen Port oder Bereich zwischen 1 und 65535 ein, zum Beispiel 443 oder 5000-5010.";
	if (!p.target.empty() && !ipv4(p.target)) return "Geben Sie die private Adresse als IPv4-Adresse ein, zum Beispiel 192.168.1.20.";
	if (!p.targetPort.empty()) {
		if (p.target.empty()) return "Ein anderer Zielport ist nur bei einer Weiterleitung möglich.";
		if (!range(p.targetPort, x, y) || (a == b ? x != y : true)) return "Der Zielport muss ein einzelner Port sein. Bei einem Bereich lassen Sie ihn leer.";
	}
	for (size_t i = 0; i < c.ports.size(); i++) {
		const Port& q = c.ports[i];
		if ((int)i == self || q.iface != p.iface || q.proto != p.proto || !range(q.port, x, y) || x > b || y < a) continue;
		return "Port " + q.port + " ist schon vergeben" + (q.text.empty() ? "." : " (" + q.text + ").");
	}
	return "";
}

// vpnPorts: "udp 51820", "esp" ... -- der VPN-Dienst dieses Servers bleibt
// auch hinter der Basisfirewall erreichbar.
inline std::string nft(const Config& c, const std::vector<std::string>& vpnPorts) {
	const std::string T = "table inet ice2k_nat";
	std::string s = "# Von ice2k \"Routing und RAS\" erzeugt -- nicht von Hand ändern.\n" + T + "\ndelete " + T + "\n";
	if (!c.active()) return s;
	std::string pre, post, fwd, in;
	for (auto& i : c.ifaces) {
		if (i.kind == PRIVATE) continue;
		const std::string from = "\t\tiifname \"" + i.name + "\" ";
		if (i.kind == PUBLIC) post += "\t\toifname \"" + i.name + "\" meta nfproto ipv4 masquerade\n";
		for (auto& p : c.ports) {
			if (!p.on || p.iface != i.name) continue;
			if (p.target.empty()) { if (i.guarded()) in += from + p.proto + " dport " + p.port + " accept\n"; }
			else if (i.kind == PUBLIC) pre += from + p.proto + " dport " + p.port + " dnat ip to " + p.target + (p.targetPort.empty() ? "" : ":" + p.targetPort) + "\n";
		}
		// Unverlangtes aus dem Internet kommt nicht ins private Netz.
		// "ipsec": entschlüsselte Pakete eines VPN-Tunnels
		const std::string v4 = i.guarded() ? "" : "meta nfproto ipv4 ";
		fwd += from + "ct state established,related accept\n" + from + "ct status dnat accept\n" + from + "meta ipsec exists accept\n";
		if (i.guarded()) fwd += from + "meta l4proto ipv6-icmp accept\n";
		fwd += from + v4 + "drop\n";
		if (!i.guarded()) continue;
		in += from + "ct state established,related accept\n" + from + "meta ipsec exists accept\n";
		for (auto& p : vpnPorts) {
			const size_t sp = p.find(' ');
			if (p == "esp") in += from + "meta l4proto esp accept\n";
			else if (sp != std::string::npos) in += from + p.substr(0, sp) + " dport " + p.substr(sp + 1) + " accept\n";
		}
		// Ohne Nachbarerkennung kein IPv6, ohne DHCP-Antwort keine Adresse
		in += from + "icmpv6 type { nd-neighbor-solicit, nd-neighbor-advert, nd-router-advert, packet-too-big, destination-unreachable, time-exceeded, parameter-problem } accept\n"
		    + from + "icmp type { destination-unreachable, time-exceeded, parameter-problem } accept\n"
		    + from + "udp sport 67 udp dport 68 accept\n" + from + "udp dport 546 accept\n"
		    + from + "drop\n";
	}
	s += T + " {\n"
	     "\tchain prerouting {\n\t\ttype nat hook prerouting priority dstnat; policy accept;\n" + pre + "\t}\n"
	     "\tchain postrouting {\n\t\ttype nat hook postrouting priority srcnat; policy accept;\n" + post + "\t}\n"
	     "\tchain forward {\n\t\ttype filter hook forward priority 0; policy accept;\n" + fwd + "\t}\n";
	if (!in.empty()) s += "\tchain input {\n\t\ttype filter hook input priority 0; policy accept;\n" + in + "\t}\n";
	return s + "}\n";
}

// Blockiert ein anderes Regelwerk (Docker, ufw ...) die Weiterleitung?
// ruleset: Ausgabe von "nft list ruleset"
inline std::string blockedBy(const std::string& ruleset) {
	std::istringstream in(ruleset);
	std::string table;
	for (std::string l; std::getline(in, l); ) {
		if (l.compare(0, 6, "table ") == 0) table = l.substr(6, l.find(" {") - 6);
		else if (table.find("ice2k") == std::string::npos && l.find("hook forward") != std::string::npos && l.find("policy drop") != std::string::npos) return table;
	}
	return "";
}

// ---------------------------------------------------------------------
// "Zuordnungen anzeigen": Ausgabe von "conntrack -L"
// ---------------------------------------------------------------------
struct Mapping { std::string proto, direction, inside, insidePort, outside, outsidePort, remote, remotePort, state; };

inline std::vector<Mapping> mappings(const std::string& conntrack) {
	std::vector<Mapping> v;
	std::istringstream in(conntrack);
	for (std::string l; std::getline(in, l); ) {
		std::istringstream w(l);
		Mapping m;
		std::vector<std::string> src, dst, sport, dport;
		std::string t;
		if (!(w >> m.proto) || (m.proto != "tcp" && m.proto != "udp" && m.proto != "icmp")) continue;
		while (w >> t) {
			if (t.compare(0, 4, "src=") == 0) src.push_back(t.substr(4));
			else if (t.compare(0, 4, "dst=") == 0) dst.push_back(t.substr(4));
			else if (t.compare(0, 6, "sport=") == 0) sport.push_back(t.substr(6));
			else if (t.compare(0, 6, "dport=") == 0) dport.push_back(t.substr(6));
			else if (!t.empty() && isupper((unsigned char)t[0])) m.state = t;
		}
		if (src.size() < 2 || dst.size() < 2) continue;
		sport.resize(2); dport.resize(2);
		if (dst[1] != src[0]) {            // Quelle übersetzt: von innen nach außen
			m.direction = "Ausgehend";
			m.inside = src[0]; m.insidePort = sport[0];
			m.outside = dst[1]; m.outsidePort = dport[1];
			m.remote = dst[0]; m.remotePort = dport[0];
		} else if (src[1] != dst[0]) {     // Ziel übersetzt: Weiterleitung
			m.direction = "Eingehend";
			m.inside = src[1]; m.insidePort = sport[1];
			m.outside = dst[0]; m.outsidePort = dport[0];
			m.remote = src[0]; m.remotePort = sport[0];
		} else continue;
		v.push_back(m);
	}
	return v;
}

} // namespace nat
