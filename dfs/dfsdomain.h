// dfsdomain.h -- domänenbasierte Stämme und Replikation: Zustand und Aufrufe
//
// Die Arbeit macht der Dienstteil ice2k-dfs.py auf dem jeweiligen Server; er
// steckt über agent.h (Makefile) im Programm. Eine Replikationsgruppe betrifft
// mehrere Server: Das Programm verbindet sich dafür nacheinander über SSH mit
// jedem Mitglied (onHost).
#pragma once

#include <map>
#include <sstream>
#include <string>
#include <vector>
#include "agent.h"
#include "../common/remote/connect.h"

namespace dfsd {

typedef std::vector<std::string> Args;

inline std::vector<std::string> fields(const std::string& s, char sep = '\t') {
	std::vector<std::string> v;
	std::string cur;
	for (char c : s + sep) if (c == sep) { v.push_back(cur); cur.clear(); } else cur += c;
	return v;
}

struct Target { std::string unc; bool online = true; };      // "server\\freigabe"
struct Link { std::string path, comment; std::vector<Target> targets; };
struct Namespace { std::string name, comment; std::vector<std::string> servers; std::vector<Link> links; };

struct Member { std::string host, device, addr, path, ssh, connection; int percent = -1; long missing = 0; };
struct Group {
	std::string name, id, filters = "*.bak/*.tmp/~*", rate = "0", state, error;
	std::vector<Member> members;
	long long bytes = 0, needBytes = 0;
	long needItems = 0, conflicts = 0;
	std::string text() const {
		std::string o = "G\t" + name + "\t" + id + "\t" + filters + "\t" + rate + "\n";
		for (auto& m : members) o += "M\t" + name + "\t" + m.host + "\t" + m.device + "\t" + m.addr + "\t" + m.path + "\t" + m.ssh + "\n";
		return o;
	}
	std::string status() const {
		if (!error.empty()) return "Fehler: " + error;
		if (state == "stopped" || state.empty()) return "Dienst beendet";
		if (state == "error") return "Fehler";
		if (state.find("scan") != std::string::npos) return "Ordner wird gelesen";
		if (state.find("sync") != std::string::npos || needItems) return "Wird abgeglichen";
		return "Aktuell";
	}
};

struct State {
	std::string realm, host, noDomain;                    // noDomain: Grund, warum es hier keine Domänenstämme gibt
	std::vector<std::string> controllers;
	std::vector<Namespace> spaces;
	std::vector<Group> groups;
};

inline State parse(const std::string& out) {
	State s;
	std::istringstream in(out);
	for (std::string l; std::getline(in, l); ) {
		std::vector<std::string> f = fields(l);
		const std::string k = f[0];
		f.resize(8);
		auto group = [&]() -> Group* { for (auto& g : s.groups) if (g.name == f[1]) return &g; return NULL; };
		if (k == "W") s.host = f[1];
		else if (k == "D") { s.realm = f[1]; s.host = f[2]; }
		else if (k == "X") s.noDomain = f[1];
		else if (k == "C") s.controllers.push_back(f[1]);
		else if (k == "N") { Namespace n; n.name = f[1]; n.comment = f[2]; s.spaces.push_back(n); }
		else if (k == "NT" && !s.spaces.empty()) s.spaces.back().servers.push_back(f[1]);
		else if (k == "K" && !s.spaces.empty()) { Link x; x.path = f[1]; x.comment = f[2]; s.spaces.back().links.push_back(x); }
		else if (k == "KT" && !s.spaces.empty() && !s.spaces.back().links.empty()) { Target t; t.unc = f[1].substr(f[1].find_first_not_of('\\') == std::string::npos ? 0 : f[1].find_first_not_of('\\')); t.online = f[2] == "1"; s.spaces.back().links.back().targets.push_back(t); }
		else if (k == "G") { Group g; g.name = f[1]; g.id = f[2]; g.filters = f[3]; g.rate = f[4]; s.groups.push_back(g); }
		else if (k == "M") { if (Group* g = group()) { Member m; m.host = f[2]; m.device = f[3]; m.addr = f[4]; m.path = f[5]; m.ssh = f[6]; g->members.push_back(m); } }
		else if (k == "S") { if (Group* g = group()) { g->state = f[2]; g->bytes = atoll(f[3].c_str()); g->needBytes = atoll(f[4].c_str()); g->needItems = atol(f[5].c_str()); g->conflicts = atol(f[6].c_str()); g->error = f[7]; } }
		else if (k == "P") { if (Group* g = group()) for (auto& m : g->members) if (m.host == f[2]) { m.connection = f[3]; m.percent = atoi(f[4].c_str()); m.missing = atol(f[5].c_str()); } }
	}
	return s;
}

inline bool agent(const Args& args, const std::string& input, std::string& out, std::string& error) {
	// Ausdrücklich das Python der Distribution: nur dort gibt es die Samba-Module
	Args a = { "i2ksudo", "/usr/bin/python3", "-c", AGENT };
	a.insert(a.end(), args.begin(), args.end());
	std::string err;
	out.clear();
	const int rc = remote::run(a, out, &err, false, &input);
	while (!err.empty() && (err.back() == '\n' || err.back() == ' ')) err.pop_back();
	if (err.size() > 1500) err = "..." + err.substr(err.size() - 1500);
	if (rc != 0) error = err.empty() ? "Der Vorgang wurde mit dem Code " + std::to_string(rc) + " beendet." : err;
	return rc == 0;
}

// f auf einem anderen Server ausführen; ssh leer: auf dem verwalteten. Die
// Verbindung bleibt für weitere Aufrufe bestehen.
inline bool onHost(FXWindow* owner, const std::string& ssh, std::function<bool()> f) {
	if (ssh.empty()) return f();
	static std::map<std::string, remote::State> pool;
	const remote::State keep = remote::state();
	auto it = pool.find(ssh);
	if (it != pool.end()) remote::state() = it->second;
	else {
		remote::state() = remote::State();
		if (!remote::connectTo(owner, owner->getApp(), ssh)) { remote::state() = keep; return false; }
		pool[ssh] = remote::state();
	}
	const bool ok = f();
	remote::state() = keep;
	return ok;
}

} // namespace dfsd
