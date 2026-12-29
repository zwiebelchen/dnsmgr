// SAN inventory and narrowly scoped initiator operations (no FOX dependency).
#pragma once
#include "diskcore.h"
#include <arpa/inet.h>
#include <algorithm>
#include <sstream>
#include <set>

namespace san {
struct Map { std::string name, wwid, device, state, access, size, activePaths, product; };
struct Path { std::string wwid, device, hctl, dmState, checker, state, map; };
struct Target { std::string portal, tpg, name; };
struct Session { std::string transport, id; Target target; };

inline std::vector<std::string> fields(const std::string& line) {
	std::vector<std::string> v;
	std::istringstream s(line);
	for (std::string f; std::getline(s, f, '|');) v.push_back(f);
	return v;
}
inline std::vector<Map> parseMaps(const std::string& text) {
	std::vector<Map> out;
	std::istringstream in(text);
	for (std::string l; std::getline(in, l);) {
		auto f = fields(l);
		if (f.size() == 8 && !f[0].empty() && !f[1].empty())
			out.push_back({f[0],f[1],f[2],f[3],f[4],f[5],f[6],f[7]});
	}
	return out;
}
inline std::vector<Path> parsePaths(const std::string& text) {
	std::vector<Path> out;
	std::istringstream in(text);
	for (std::string l; std::getline(in, l);) {
		auto f = fields(l);
		if (f.size() == 7 && !f[1].empty()) out.push_back({f[0],f[1],f[2],f[3],f[4],f[5],f[6]});
	}
	return out;
}
inline bool digits(const std::string& s) {
	return !s.empty() && s.find_first_not_of("0123456789") == std::string::npos;
}
// Hosts are literal IPv4, bracketed IPv6, or DNS names. Require an explicit
// port for a stored node; discovery accepts a bare hostname with default port.
inline bool portal(const std::string& value, bool requirePort = true) {
	if (value.empty() || value.size() > 320 || value[0] == '-' || value.find('\0') != std::string::npos) return false;
	std::string host, port;
	if (value[0] == '[') {
		auto end = value.find(']');
		if (end == std::string::npos) return false;
		host = value.substr(1,end-1);
		in6_addr addr{};
		if (inet_pton(AF_INET6, host.c_str(), &addr) != 1) return false;
		if (end+1 < value.size()) {
			if (value[end+1] != ':') return false;
			port = value.substr(end+2);
			if (port.empty()) return false;
		}
	} else {
		size_t colon = value.find(':');
		host = value.substr(0,colon);
		if (colon != std::string::npos) {
			port = value.substr(colon+1);
			if (port.empty()) return false;
		}
		if (host.empty() || host.size() > 253 || host[0] == '.' || host[0] == '-' ||
		    host.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") != std::string::npos) return false;
	}
	if (port.empty()) return !requirePort;
	return digits(port) && port.size() <= 5 && std::stoi(port) > 0 && std::stoi(port) <= 65535;
}
inline bool targetName(const std::string& s) {
	return s.size() <= 223 && (s.rfind("iqn.",0)==0 || s.rfind("eui.",0)==0 || s.rfind("naa.",0)==0) &&
	       s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.:-_") == std::string::npos;
}
inline bool parseTarget(const std::string& p, const std::string& name, Target& target) {
	auto comma = p.rfind(',');
	if (comma == std::string::npos) return false;
	target = {p.substr(0,comma),p.substr(comma+1),name};
	return portal(target.portal) && digits(target.tpg) && target.tpg.size()<=5 && std::stoi(target.tpg)<=65535 && targetName(target.name);
}
inline std::vector<Target> parseTargets(const std::string& text) {
	std::vector<Target> out;
	std::istringstream in(text);
	for (std::string l; std::getline(in,l);) {
		std::istringstream row(l);
		std::string p,n;
		Target t;
		if (row >> p >> n && parseTarget(p,n,t)) out.push_back(t);
	}
	return out;
}
inline std::vector<Session> parseSessions(const std::string& text) {
	std::vector<Session> out;
	std::istringstream in(text);
	for (std::string l; std::getline(in,l);) {
		std::istringstream row(l);
		std::string transport,id,p,n;
		Target t;
		if (!(row >> transport >> id >> p >> n) || id.size()<3 || id.front()!='[' || id.back()!=']') continue;
		id=id.substr(1,id.size()-2);
		if (digits(id) && parseTarget(p,n,t)) out.push_back({transport,id,t});
	}
	return out;
}
inline bool same(const Target& a, const Target& b) {
	return a.portal == b.portal && a.name == b.name && a.tpg == b.tpg;
}
inline std::vector<std::string> discovery(const std::string& address) {
	if (!portal(address,false)) return {};
	return {"timeout","60","iscsiadm","-m","discoverydb","-t","sendtargets","-p",address,"--discover","-o","new"};
}
inline std::vector<std::string> login(const Target& t, const std::string& iface) {
	if (!portal(t.portal) || !targetName(t.name) || !digits(t.tpg) || t.tpg.size()>5 || std::stoi(t.tpg)>65535 ||
	    iface.empty() || iface[0]=='-' || iface.size()>64 ||
	    iface.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._:-") != std::string::npos) return {};
	return {"timeout","60","iscsiadm","-m","node","-T",t.name,"-p",t.portal+","+t.tpg,"-I",iface,"--login"};
}
inline std::vector<std::string> rescan(const Session& s) {
	if (!digits(s.id) || s.id.size()>10) return {};
	return {"timeout","60","iscsiadm","-m","session","-r",s.id,"--rescan"};
}
struct State {
	std::vector<Map> maps;
	std::vector<Path> paths;
	std::vector<Target> nodes;
	std::vector<Session> sessions;
	std::vector<disk::SanDevice> devices;
	bool mapsOk=false, pathsOk=false, nodesOk=false, sessionsOk=false, devicesOk=false;
};
inline State collect(disk::Runner run) {
	State s;
	std::string raw;
	s.mapsOk = run({"timeout","15","multipathd","show","maps","raw","format","%n|%w|%d|%t|%r|%S|%N|%s"},raw)==0;
	if(s.mapsOk) { s.maps=parseMaps(raw); if(s.maps.empty() && raw.find("fail")!=std::string::npos) s.mapsOk=false; }
	raw.clear();
	s.pathsOk = run({"timeout","15","multipathd","show","paths","raw","format","%w|%d|%i|%t|%T|%o|%m"},raw)==0;
	if(s.pathsOk) { s.paths=parsePaths(raw); if(s.paths.empty() && raw.find("fail")!=std::string::npos) s.pathsOk=false; }
	raw.clear();
	int rc=run({"timeout","15","iscsiadm","-m","node"},raw);
	s.nodesOk = rc==0 || rc==21;
	if(rc==0) s.nodes=parseTargets(raw);
	raw.clear();
	rc=run({"timeout","15","iscsiadm","-m","session"},raw);
	s.sessionsOk = rc==0 || rc==21;
	if(rc==0) s.sessions=parseSessions(raw);
	raw.clear();
	s.devicesOk=run({"timeout","15","lsblk","-J","-b","-o","NAME,KNAME,PATH,TYPE,SIZE,TRAN,WWN,HCTL"},raw)==0;
	if(s.devicesOk) s.devices=disk::sanDevices(raw);
	return s;
}
}
