// natcore.h -- Netzwerkadressübersetzung (NAT) und Basisfirewall, ohne FOX
//
// Gespeichert in /etc/ice2k/rras-nat; daraus entsteht /etc/ice2k/rras-nat.nft
// mit einer eigenen nftables-Tabelle "inet ice2k_nat".
#pragma once

#include <cctype>
#include <cstdint>
#include <arpa/inet.h>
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
	std::string poolFirst, poolLast;        // optionaler statischer IPv4-SNAT-Pool
	bool guarded() const { return kind == FIREWALL || (kind == PUBLIC && firewall); }
};
struct Port {
	std::string iface, proto = "tcp";      // tcp, udp
	std::string port;                      // 443 oder 5000-5010
	std::string target;                    // Adresse im privaten Netz; leer = dieser Server
	std::string targetPort;                // leer = wie port
	std::string text;
	bool on = true;
	std::string publicAddress;             // leer = bisherige Zuordnung nach Schnittstelle
	bool hairpin = false;                  // nur mit expliziter öffentlicher Adresse und DNAT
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
			if (f.size() >= 5) i.poolFirst = f[4];
			if (f.size() >= 6) i.poolLast = f[5];
			c.ifaces.push_back(i);
		} else if (f[0] == "port" && f.size() >= 8) {
			Port p;
			p.iface = f[1]; p.on = f[2] == "1"; p.proto = f[3]; p.port = f[4]; p.target = f[5]; p.targetPort = f[6]; p.text = f[7];
			if (f.size() >= 9) p.publicAddress = f[8];
			if (f.size() >= 10) p.hairpin = f[9] == "1";
			c.ports.push_back(p);
		}
	}
	return c;
}
inline std::string save(const Config& c) {
	std::string s = "# Adressübersetzung, von ice2k \"Routing und RAS\" verwaltet.\n";
	for (auto& i : c.ifaces) s += "iface|" + i.name + "|" + (i.kind == PRIVATE ? "private" : i.kind == FIREWALL ? "firewall" : "public") + "|" + (i.firewall ? "1" : "0") + "|" + i.poolFirst + "|" + i.poolLast + "\n";
	for (auto p : c.ports) {
		for (char& ch : p.text) if (ch == '|' || ch == '\n') ch = ' ';
		s += "port|" + p.iface + "|" + (p.on ? "1" : "0") + "|" + p.proto + "|" + p.port + "|" + p.target + "|" + p.targetPort + "|" + p.text + "|" + p.publicAddress + "|" + (p.hairpin ? "1" : "0") + "\n";
	}
	return s;
}

inline bool range(const std::string& s, int& a, int& b) {
	auto port = [](const std::string& p, int& out) {
		if (p.empty() || p.size() > 5 || p.find_first_not_of("0123456789") != std::string::npos ||
		    (p.size() > 1 && p[0] == '0')) return false;
		out = std::stoi(p);
		return out > 0 && out <= 65535;
	};
	const size_t dash = s.find('-');
	if (dash == std::string::npos) { if (!port(s, a)) return false; b = a; return true; }
	return port(s.substr(0, dash), a) && port(s.substr(dash + 1), b) && b >= a;
}
inline bool ipv4(const std::string& s, uint32_t* numeric = nullptr) {
	in_addr addr{};
	if (inet_pton(AF_INET, s.c_str(), &addr) != 1 || s.find('\0') != std::string::npos) return false;
	const uint32_t n = ntohl(addr.s_addr);
	if ((n >> 24) == 0 || (n >> 24) >= 224) return false;
	if (numeric) *numeric = n;
	return true;
}

inline bool usablePublic(const std::string& s, uint32_t* numeric = nullptr) {
	uint32_t n;
	if (!ipv4(s, &n) || (n >> 24) == 127 || (n >> 16) == 0xa9fe) return false;
	if (numeric) *numeric = n;
	return true;
}

inline bool privateIface(const Config& c) {
	for (auto& i : c.ifaces) if (i.kind == PRIVATE) return true;
	return false;
}

inline std::string poolProblem(const Iface& i) {
	if (i.poolFirst.empty() && i.poolLast.empty()) return "";
	if (i.kind != PUBLIC) return "Ein Adresspool gehört nur zu einer öffentlichen NAT-Schnittstelle.";
	uint32_t a, b;
	if (!usablePublic(i.poolFirst, &a) || (!i.poolLast.empty() && !usablePublic(i.poolLast, &b)))
		return "Geben Sie eine gültige IPv4-Startadresse und optional eine Endadresse ein.";
	if (!i.poolLast.empty() && (b < a || (a >> 24) != (b >> 24) || (a <= 0xa9feffffu && b >= 0xa9fe0000u)))
		return "Der Pool muss aufsteigend sein, im selben ersten IPv4-Oktett liegen und Link-Local-Adressen ausschließen.";
	return "";
}

// Leer, wenn der Eintrag in Ordnung ist. self: Stelle des bearbeiteten Eintrags
inline std::string problem(const Config& c, const Port& p, int self = -1) {
	int a, b, x, y;
	const Iface* iface = c.find(p.iface);
	if (!iface || iface->kind == PRIVATE) return "Wählen Sie eine öffentliche oder Firewall-Schnittstelle.";
	if (p.proto != "tcp" && p.proto != "udp") return "Nur TCP und UDP sind erlaubt.";
	if (!range(p.port, a, b)) return "Geben Sie einen Port oder Bereich zwischen 1 und 65535 ein, zum Beispiel 443 oder 5000-5010.";
	if (!p.target.empty() && !ipv4(p.target)) return "Geben Sie die private Adresse als IPv4-Adresse ein, zum Beispiel 192.168.1.20.";
	if (!p.publicAddress.empty() && !usablePublic(p.publicAddress)) return "Geben Sie eine gültige öffentliche IPv4-Zieladresse ein.";
	if (p.hairpin && (iface->kind != PUBLIC || p.target.empty() || p.publicAddress.empty() || !privateIface(c)))
		return "Hairpin benötigt eine öffentliche IPv4-Adresse, ein Weiterleitungsziel und mindestens eine private Schnittstelle.";
	if (!p.targetPort.empty()) {
		if (p.target.empty()) return "Ein anderer Zielport ist nur bei einer Weiterleitung möglich.";
		if (!range(p.targetPort, x, y) || (a == b ? x != y : true)) return "Der Zielport muss ein einzelner Port sein. Bei einem Bereich lassen Sie ihn leer.";
	}
	for (size_t i = 0; i < c.ports.size(); i++) {
		const Port& q = c.ports[i];
		if ((int)i == self || q.proto != p.proto || !range(q.port, x, y) || x > b || y < a) continue;
		// Different explicit destination addresses may use the same port.
		const bool sameAddress = p.publicAddress.empty() || q.publicAddress.empty() || p.publicAddress == q.publicAddress;
		if (q.iface == p.iface && sameAddress)
			return "Port " + q.port + " ist schon vergeben" + (q.text.empty() ? "." : " (" + q.text + ").");
		// Two hairpin rules for the same address/port cannot be disambiguated by WAN interface.
		if (p.hairpin && q.hairpin && p.publicAddress == q.publicAddress)
			return "Diese Hairpin-Zieladresse und dieser Port sind schon vergeben.";
	}
	return "";
}

inline std::string configProblem(const Config& c) {
	for (size_t k = 0; k < c.ifaces.size(); ++k) {
		const auto& i = c.ifaces[k];
		if (i.name.empty() || i.name.size() > 15 || i.name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.:@-") != std::string::npos)
			return "Ungültiger Schnittstellenname.";
		for (size_t j = 0; j < k; ++j) if (c.ifaces[j].name == i.name) return "Doppelte Schnittstelle.";
		if (auto issue = poolProblem(i); !issue.empty()) return issue;
	}
	for (size_t k = 0; k < c.ports.size(); ++k)
		if (auto issue = problem(c, c.ports[k], (int)k); !issue.empty()) return issue;
	return "";
}

// vpnPorts: "udp 51820", "esp" ... -- der VPN-Dienst dieses Servers bleibt
// auch hinter der Basisfirewall erreichbar.
inline std::string nft(const Config& c, const std::vector<std::string>& vpnPorts) {
	const std::string T = "table inet ice2k_nat";
	std::string s = "# Von ice2k \"Routing und RAS\" erzeugt -- nicht von Hand ändern.\n" + T + "\ndelete " + T + "\n";
	if (!c.active()) return s;
	std::string pre, post, fwd, in;
	std::string privateSet;
	for (auto& i : c.ifaces) if (i.kind == PRIVATE) {
		if (!privateSet.empty()) privateSet += ", ";
		privateSet += "\"" + i.name + "\"";
	}
	if (!privateSet.empty()) privateSet = "{ " + privateSet + " }";
	for (auto& i : c.ifaces) {
		if (i.kind == PRIVATE) continue;
		const std::string from = "\t\tiifname \"" + i.name + "\" ";
		if (i.kind == PUBLIC) {
			const std::string outside = "\t\toifname \"" + i.name + "\" meta nfproto ipv4 ";
			if (i.poolFirst.empty()) post += outside + "masquerade\n";
			else post += outside + "snat ip to " + i.poolFirst +
				(i.poolLast.empty() || i.poolLast == i.poolFirst ? "" : "-" + i.poolLast) + "\n";
		}
		for (auto& p : c.ports) {
			if (!p.on || p.iface != i.name) continue;
			const std::string address = p.publicAddress.empty() ? "" : "ip daddr " + p.publicAddress + " ";
			const std::string matcher = address + p.proto + " dport " + p.port;
			if (p.target.empty()) { if (i.guarded()) in += from + matcher + " accept\n"; }
			else if (i.kind == PUBLIC) {
				const std::string dnat = " dnat ip to " + p.target + (p.targetPort.empty() ? "" : ":" + p.targetPort) + "\n";
				pre += from + matcher + dnat;
				if (p.hairpin && !privateSet.empty() && !p.publicAddress.empty()) {
					const std::string local = "\t\tiifname " + privateSet + " ";
					pre += local + matcher + dnat;
					// Limit source translation to these explicitly reflected DNAT tuples.
					// Server sees the gateway address, so replies traverse conntrack even on the same LAN.
					post += local + "oifname " + privateSet + " ct status dnat ip daddr " + p.target +
						" meta l4proto " + p.proto + " ct original ip daddr " + p.publicAddress +
						" ct original proto-dst " + p.port + " masquerade\n";
				}
			}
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
		if (dst[1] != src[0] && src[1] != dst[0]) { // DNAT and SNAT, e.g. hairpin
			m.direction = "Hairpin / doppelt";
			m.inside = src[1]; m.insidePort = sport[1];
			m.outside = dst[0]; m.outsidePort = dport[0];
			m.remote = src[0]; m.remotePort = sport[0];
		} else if (dst[1] != src[0]) {     // Quelle übersetzt: von innen nach außen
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
