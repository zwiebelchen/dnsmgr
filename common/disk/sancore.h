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
// NVMe-oF: explicit TCP/RDMA address, port and one discovered subsystem;
// no connect-all, no persistent discovery, no automatic disconnect.
inline bool nvmeIp(const std::string& s) {
    in_addr a{};in6_addr b{};
    if(inet_pton(AF_INET,s.c_str(),&a)==1)return a.s_addr!=0&&!IN_MULTICAST(ntohl(a.s_addr))&&a.s_addr!=INADDR_BROADCAST;
    return inet_pton(AF_INET6,s.c_str(),&b)==1&&!IN6_IS_ADDR_UNSPECIFIED(&b)&&!IN6_IS_ADDR_MULTICAST(&b);
}
inline bool nvmePort(const std::string& s) {
    return digits(s)&&s.size()<=5&&std::stoi(s)>0&&std::stoi(s)<=65535;
}
inline bool nvmeNqn(const std::string& n) {
    return n.rfind("nqn.",0)==0&&n.size()>4&&n.size()<=223&&
        n.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.:-_")==std::string::npos;
}
inline std::vector<std::string> nvmeEndpoint(const std::string& t,const std::string& address,const std::string& service,const std::string& source) {
    if((t!="tcp"&&t!="rdma")||!nvmeIp(address)||!nvmePort(service)||(!source.empty()&&!nvmeIp(source)))return {};
    std::vector<std::string> args={"-t",t,"-a",address,"-s",service,"--config=none"};
    if(!source.empty()){args.push_back("-w");args.push_back(source);}
    return args;
}
inline std::vector<std::string> nvmeDiscover(const std::string& t,const std::string& a,const std::string& port,const std::string& source) {
    auto e=nvmeEndpoint(t,a,port,source);if(e.empty())return {};
    std::vector<std::string> v={"timeout","45","nvme","discover","-o","json","--no-nbft"};
    v.insert(v.end(),e.begin(),e.end());return v;
}
inline bool nvmeAllowed(const disk::NvmeTarget& t) {
    if(nvmeEndpoint(t.transport,t.address,t.service,"").empty()||!nvmeNqn(t.nqn))return false;
    // Do not connect a discovery controller or a secure-channel-required
    // target using this non-authenticated bootstrap path. Unknown flags stop.
    if(!t.sectype.empty()&&t.sectype!="none"&&t.sectype!="0")return false;
    return (t.subtype=="nvme subsystem"||t.subtype=="NVMe subsystem") &&
        (t.security=="not specified"||t.security=="not required"||t.security=="not specified (0)"||t.security=="not required (2)"||t.security=="not specified, SQ flow control disable supported"||t.security=="not required, SQ flow control disable supported");
}
inline bool sameNvme(const disk::NvmeTarget& a,const disk::NvmeTarget& b) {
    return a.transport==b.transport&&a.address==b.address&&a.service==b.service&&a.nqn==b.nqn&&a.subtype==b.subtype&&a.security==b.security&&a.sectype==b.sectype;
}
inline std::vector<std::string> nvmeConnect(const disk::NvmeTarget& t,const std::string& source) {
    if(!nvmeAllowed(t))return {};
    auto e=nvmeEndpoint(t.transport,t.address,t.service,source);if(e.empty())return {};
    std::vector<std::string> v={"timeout","60","nvme","connect","-n",t.nqn};
    v.insert(v.end(),e.begin(),e.end());return v;
}
struct State {
	std::vector<Map> maps;
	std::vector<Path> paths;
	std::vector<Target> nodes;
	std::vector<Session> sessions;
	std::vector<disk::SanDevice> devices;
	std::vector<disk::NvmePath> nvmePaths;
	std::string nvmeHost, nvmeMultipath;
	bool nvmeOk=false;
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
	if(s.devicesOk) s.devices=disk::sanDevices(raw,run);
    raw.clear();
    s.nvmeOk=run({"timeout","15","nvme","list-subsys","-o","json"},raw)==0;
    if(s.nvmeOk)s.nvmePaths=disk::parseNvmePaths(raw);
    raw.clear();if(run({"cat","/etc/nvme/hostnqn"},raw)==0)s.nvmeHost=raw;
    raw.clear();if(run({"cat","/sys/module/nvme_core/parameters/multipath"},raw)==0)s.nvmeMultipath=raw;
	return s;
}
}
