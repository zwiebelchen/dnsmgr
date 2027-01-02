// diskcore.cpp -- siehe diskcore.h
#include "diskcore.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <memory>
#include <functional>
#include <sstream>
#include <regex>

namespace disk {

// ---------------------------------------------------------------------
// Kleiner JSON-Leser -- lsblk und LVM liefern JSON; ein vollständiger
// Leser ist hier kürzer und sicherer als Suchen in Zeichenketten.
// ---------------------------------------------------------------------
struct Json {
	enum Kind { NUL, BOOL, NUM, STR, ARR, OBJ } kind = NUL;
	bool b = false;
	double n = 0;
	std::string s;
	std::vector<Json> arr;
	std::vector<std::pair<std::string, Json>> obj;

	const Json& operator[](const std::string& key) const {
		static Json none;
		for (auto& kv : obj) if (kv.first == key) return kv.second;
		return none;
	}
	std::string str() const {
		if (kind == STR) return s;
		if (kind == NUM) { char buf[32]; snprintf(buf, sizeof(buf), "%.0f", n); return buf; }
		if (kind == BOOL) return b ? "true" : "false";
		return "";
	}
	uint64_t u64() const {
		if (kind == NUM) return (uint64_t)n;
		if (kind == STR) return strtoull(s.c_str(), NULL, 10);   // "264241152B" -> Zahl
		return 0;
	}
	bool truthy() const {
		if (kind == BOOL) return b;
		if (kind == STR) return s == "1" || s == "true";
		if (kind == NUM) return n != 0;
		return false;
	}
};

class JsonParser {
	const std::string& t;
	size_t p = 0;
	void ws() { while (p < t.size() && (t[p] == ' ' || t[p] == '\n' || t[p] == '\r' || t[p] == '\t')) p++; }
	std::string parseString() {
		std::string out;
		p++;   // "
		while (p < t.size() && t[p] != '"') {
			if (t[p] == '\\' && p + 1 < t.size()) {
				char c = t[++p];
				if (c == 'n') out += '\n';
				else if (c == 't') out += '\t';
				else if (c == 'u' && p + 4 < t.size()) {
					unsigned cp = strtoul(t.substr(p + 1, 4).c_str(), NULL, 16);
					p += 4;
					// Als UTF-8 ausgeben (Basisebene genügt für Modellnamen).
					if (cp < 0x80) out += (char)cp;
					else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
					else { out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
				} else out += c;
				p++;
				continue;
			}
			out += t[p++];
		}
		p++;   // "
		return out;
	}
public:
	explicit JsonParser(const std::string& text) : t(text) {}
	Json parse() {
		Json j;
		ws();
		if (p >= t.size()) return j;
		char c = t[p];
		if (c == '{') {
			j.kind = Json::OBJ;
			p++;
			ws();
			if (p < t.size() && t[p] == '}') { p++; return j; }
			while (p < t.size()) {
				ws();
				if (t[p] != '"') break;
				std::string key = parseString();
				ws();
				if (p < t.size() && t[p] == ':') p++;
				j.obj.push_back({ key, parse() });
				ws();
				if (p < t.size() && t[p] == ',') { p++; continue; }
				if (p < t.size() && t[p] == '}') { p++; break; }
				break;
			}
		} else if (c == '[') {
			j.kind = Json::ARR;
			p++;
			ws();
			if (p < t.size() && t[p] == ']') { p++; return j; }
			while (p < t.size()) {
				j.arr.push_back(parse());
				ws();
				if (p < t.size() && t[p] == ',') { p++; continue; }
				if (p < t.size() && t[p] == ']') { p++; break; }
				break;
			}
		} else if (c == '"') {
			j.kind = Json::STR;
			j.s = parseString();
		} else if (t.compare(p, 4, "true") == 0) { j.kind = Json::BOOL; j.b = true; p += 4; }
		else if (t.compare(p, 5, "false") == 0) { j.kind = Json::BOOL; p += 5; }
		else if (t.compare(p, 4, "null") == 0) { p += 4; }
		else {
			j.kind = Json::NUM;
			size_t start = p;
			while (p < t.size() && (isdigit((unsigned char)t[p]) || t[p] == '-' || t[p] == '+' || t[p] == '.' || t[p] == 'e' || t[p] == 'E')) p++;
			j.n = strtod(t.substr(start, p - start).c_str(), NULL);
		}
		return j;
	}
};

static Json parseJson(const std::string& text) {
	// LVM schreibt manchmal Warnungen vor das JSON -- ab der ersten Klammer lesen.
	size_t brace = text.find('{');
	if (brace == std::string::npos) return Json();
	std::string body = text.substr(brace);
	return JsonParser(body).parse();
}

static std::vector<std::string> splitLines(const std::string& s) {
	std::vector<std::string> out;
	std::string cur;
	for (char c : s) {
		if (c == '\n') { out.push_back(cur); cur.clear(); }
		else if (c != '\r') cur += c;
	}
	if (!cur.empty()) out.push_back(cur);
	return out;
}

static std::vector<std::string> splitOn(const std::string& s, char sep) {
	std::vector<std::string> out;
	std::string cur;
	for (char c : s) { if (c == sep) { out.push_back(cur); cur.clear(); } else cur += c; }
	out.push_back(cur);
	return out;
}

// ---------------------------------------------------------------------
// Öffentliche Hilfen
// ---------------------------------------------------------------------
std::string formatSize(uint64_t bytes) {
	// Wie das Original: unter 1 GB ganze MB, darüber GB mit zwei Stellen.
	const double mb = bytes / (1024.0 * 1024.0);
	char buf[40];
	if (mb < 1) snprintf(buf, sizeof(buf), "%llu KB", (unsigned long long)(bytes / 1024));
	else if (mb < 1024) snprintf(buf, sizeof(buf), "%.0f MB", mb);
	else snprintf(buf, sizeof(buf), "%.2f GB", mb / 1024.0);
	std::string s = buf;
	for (auto& c : s) if (c == '.') c = ',';
	return s;
}

const char* kindName(SegmentKind k) {
	// Wortgleich aus dmdskres.dll (Legende, Texte 53381-53389).
	switch (k) {
		case SEG_UNALLOCATED: return "Nicht zugeordnet";
		case SEG_PRIMARY: return "Primäre Partition";
		case SEG_EXTENDED: return "Erweiterte Partition";
		case SEG_FREE: return "Freier Speicherplatz";
		case SEG_LOGICAL: return "Logisches Laufwerk";
		case SEG_SIMPLE: return "Einfacher Datenträger";
		case SEG_SPANNED: return "Übergreifender Datenträger";
		case SEG_STRIPED: return "Stripesetdatenträger";
		case SEG_MIRRORED: return "Gespiegelter Datenträger";
		case SEG_RAID5: return "RAID-5-Datenträger";
	}
	return "";
}

bool kindIsDynamic(SegmentKind k) { return k >= SEG_SIMPLE; }

std::vector<LvInfo> parseLvs(const std::string& json) {
	std::vector<LvInfo> out;
	Json root = parseJson(json);
	for (auto& rep : root["report"].arr)
		for (auto& lv : rep["lv"].arr) {
			LvInfo l;
			l.name = lv["lv_name"].str();
			l.vg = lv["vg_name"].str();
			l.segtype = lv["segtype"].str();
			l.path = lv["lv_path"].str();
			if (l.path.empty()) l.path = "/dev/" + l.vg + "/" + l.name;
			l.size = lv["lv_size"].u64();
			std::string stripes = lv["stripes"].str();
			if (!stripes.empty()) l.stripes = std::max(1, atoi(stripes.c_str()));
			l.health = lv["lv_health_status"].str();
			std::string sync = lv["sync_percent"].str();
			if (!sync.empty()) l.syncPercent = (int)strtod(sync.c_str(), NULL);
			// "devices": "/dev/sdb(0),/dev/sdc(0)"
			for (auto& d : splitOn(lv["devices"].str(), ',')) {
				std::string dev = d.substr(0, d.find('('));
				if (!dev.empty() && std::find(l.devices.begin(), l.devices.end(), dev) == l.devices.end())
					l.devices.push_back(dev);
			}
			// Hilfs-LVs von RAID/Spiegel ("[lv_rimage_0]") gehören nicht in die Liste.
			if (!l.name.empty() && l.name[0] == '[') continue;
			// Ein LV mit mehreren Segmenten steht mehrmals da -- zusammenfassen.
			auto it = std::find_if(out.begin(), out.end(), [&](const LvInfo& x) { return x.name == l.name && x.vg == l.vg; });
			if (it != out.end()) {
				for (auto& d : l.devices) if (std::find(it->devices.begin(), it->devices.end(), d) == it->devices.end()) it->devices.push_back(d);
				continue;
			}
			out.push_back(l);
		}
	return out;
}

std::vector<PvSegment> parsePvSegments(const std::string& json) {
	std::vector<PvSegment> out;
	Json root = parseJson(json);
	for (auto& rep : root["report"].arr)
		for (auto& seg : rep["pvseg"].arr) {
			PvSegment s;
			s.pv = seg["pv_name"].str();
			s.vg = seg["vg_name"].str();
			s.lv = seg["lv_name"].str();
			uint64_t extent = seg["vg_extent_size"].u64();
			if (extent == 0) extent = 4ull * 1024 * 1024;
			s.start = seg["pvseg_start"].u64() * extent;
			s.size = seg["pvseg_size"].u64() * extent;
			// RAID-Teile zeigen ihr Haupt-LV an ("[archiv_rimage_0]" -> "archiv").
			if (!s.lv.empty() && s.lv[0] == '[') {
				std::string inner = s.lv.substr(1, s.lv.find(']') - 1);
				size_t u = inner.rfind("_r");
				s.lv = u == std::string::npos ? inner : inner.substr(0, u);
			}
			// Verwaltungsdaten eines Spiegels (rmeta, 4 MB) liegen direkt vor den
			// Daten; beides zusammen ist ein Abschnitt.
			if (!out.empty() && !s.lv.empty()) {
				PvSegment& l = out.back();
				if (l.pv == s.pv && l.vg == s.vg && l.lv == s.lv && l.start + l.size == s.start) { l.size += s.size; continue; }
			}
			out.push_back(s);
		}
	return out;
}

std::vector<PvInfo> parsePvs(const std::string& json) {
	std::vector<PvInfo> out;
	Json root = parseJson(json);
	for (auto& rep : root["report"].arr)
		for (auto& pv : rep["pv"].arr) {
			PvInfo p;
			p.name = pv["pv_name"].str();
			p.vg = pv["vg_name"].str();
			p.size = pv["pv_size"].u64();
			p.free = pv["pv_free"].u64();
			out.push_back(p);
		}
	return out;
}

std::string lvStatus(const LvInfo& lv) {
	// Texte aus dmdskres.dll: 6503 "Fehlerfrei", 6505 "Fehlerhafte
	// Redundanz", 6504 "Fehlgeschlagen". Die Synchronisierung hat im
	// Original keinen eigenen Zustand in der Liste -- hier mit Prozent.
	if (lv.health == "partial") return "Fehlerhafte Redundanz";
	if (lv.health == "refresh needed" || lv.health == "mismatches exist") return "Fehlerhafte Redundanz";
	if (!lv.health.empty()) return "Fehlgeschlagen";
	if (lv.syncPercent < 100) return "Wird neu synchronisiert (" + std::to_string(lv.syncPercent) + " %)";
	return "Fehlerfrei";
}

SegmentKind lvKind(const LvInfo& lv) {
	if (lv.segtype == "raid1" || lv.segtype == "mirror") return SEG_MIRRORED;
	if (lv.segtype.rfind("raid5", 0) == 0) return SEG_RAID5;
	if (lv.segtype == "striped" && lv.stripes > 1) return SEG_STRIPED;
	if (lv.devices.size() > 1) return SEG_SPANNED;
	return SEG_SIMPLE;
}

// ---------------------------------------------------------------------
// Einsammeln
// ---------------------------------------------------------------------
struct FsInfo { std::string type, label; };

static FsInfo probe(Runner run, const std::string& dev) {
	FsInfo f;
	std::string out;
	if (run({ "blkid", "-p", "-o", "export", dev }, out) != 0) return f;
	for (auto& line : splitLines(out)) {
		if (line.rfind("TYPE=", 0) == 0) f.type = line.substr(5);
		else if (line.rfind("LABEL=", 0) == 0) f.label = line.substr(6);
	}
	return f;
}

// parted -m: "1:1048576B:101711871B:100663296B:ext4::;"
struct PartedPart { int number = 0; uint64_t start = 0, size = 0; std::string fs, flags; };

static std::vector<PartedPart> readPartitions(Runner run, const std::string& dev, std::string& table) {
	std::vector<PartedPart> out;
	std::string raw;
	if (run({ "parted", "-m", "-s", dev, "unit", "B", "print" }, raw) != 0) return out;
	int lineNo = 0;
	for (auto& line : splitLines(raw)) {
		lineNo++;
		if (line == "BYT;") continue;
		std::vector<std::string> f = splitOn(line, ':');
		if (f.size() >= 6 && f[0].rfind("/dev/", 0) == 0) { table = f[5]; continue; }
		if (f.size() < 5) continue;
		PartedPart p;
		p.number = atoi(f[0].c_str());
		if (p.number <= 0) continue;
		p.start = strtoull(f[1].c_str(), NULL, 10);
		p.size = strtoull(f[3].c_str(), NULL, 10);
		p.fs = f[4];
		if (f.size() > 6) { p.flags = f[6]; if (!p.flags.empty() && p.flags.back() == ';') p.flags.pop_back(); }
		out.push_back(p);
	}
	return out;
}

static std::string partitionPath(const std::string& disk, int number) {
	// /dev/sda -> /dev/sda1, /dev/nvme0n1 und /dev/loop0 -> ...p1
	char last = disk.empty() ? 'x' : disk.back();
	return disk + (isdigit((unsigned char)last) ? "p" : "") + std::to_string(number);
}

// Recognize SAN disks even if multipathd is stopped. A disk that contains
// an mpath child is an underlying path, never a separate capacity/device.
// NVMe "TRAN=nvme" alone does not distinguish PCIe and fabrics. Read
// actual kernel transport; unknown namespaces remain protected. For native
// multipath heads, every controller of the corresponding subsystem must
// be verified PCIe before the namespace is treated as a local disk.
static std::string nvmeTransport(const std::string& k,Runner run) {
    if(!run || !std::regex_match(k,std::regex("nvme[0-9]+(c[0-9]+)?n[0-9]+"))) return "";
    std::string raw;
    auto readTransport=[&](const std::string& file){
        std::string out;
        if(run({"cat",file},out)!=0)return std::string();
        auto l=splitLines(out);return l.size()==1?l[0]:std::string();
    };
    auto direct=readTransport("/sys/class/block/"+k+"/device/transport");
    if(!direct.empty())return direct;
    if(run({"readlink","-f","--","/sys/class/block/"+k},raw)!=0)return "";
    std::smatch m;
    if(!std::regex_search(raw,m,std::regex("/(nvme-subsys[0-9]+)/"))) {
        if(std::regex_search(raw,m,std::regex("/nvme/(nvme[0-9]+)/")))return readTransport("/sys/class/nvme/"+m[1].str()+"/transport");
        return "";
    }
    const auto sub=m[1].str();
    if(run({"ls","-1","--","/sys/class/nvme-subsystem/"+sub},raw)!=0)return "";
    std::set<std::string> types;
    for(const auto& l:splitLines(raw))if(std::regex_match(l,std::regex("nvme[0-9]+"))) {
        auto t=readTransport("/sys/class/nvme/"+l+"/transport");
        if(t.empty())return "";
        types.insert(t);
    }
    if(types.size()==1)return *types.begin();
    return types.empty()?"":"mixed";
}
static bool sanTree(const Json& n,Runner run) {
    const auto type=n["type"].str(), tran=n["tran"].str(), k=n["kname"].str();
    if(type=="mpath" || tran=="fc" || tran=="fcoe" || tran=="iscsi" || tran=="tcp" || tran=="rdma") return true;
    if(type=="disk" && (tran=="nvme" || k.rfind("nvme",0)==0) && nvmeTransport(k,run)!="pcie")return true;
    for(const auto& ch:n["children"].arr) if(sanTree(ch,run)) return true;
    return false;
}
static void addPathAliases(const Json& n, std::set<std::string>& paths) {
	for(const auto& p:{n["path"].str(),n["kname"].str().empty() ? "" : "/dev/"+n["kname"].str()})
		if(!p.empty()) paths.insert(p);
	if(n["kname"].str().rfind("dm-",0)==0 && !n["name"].str().empty()) paths.insert("/dev/mapper/"+n["name"].str());
}
std::vector<SanDevice> sanDevices(const std::string& raw,Runner run) {
	auto root=parseJson(raw);
	std::vector<SanDevice> result;
	std::set<std::string> seen;
	std::function<void(const Json&)> walk=[&](const Json& n){
		auto path=n["path"].str();
		auto type=n["type"].str();
		if(!path.empty() && (type=="disk" || type=="mpath" || type=="part") && seen.insert(path).second)
			{
                auto tran=n["tran"].str();
                if(type=="disk" && (tran=="nvme" || n["kname"].str().rfind("nvme",0)==0)) {
                    auto t=nvmeTransport(n["kname"].str(),run);tran=t.empty()?"nvme (unbekannt)":"nvme/"+t;
                }
                result.push_back({path,n["kname"].str(),n["name"].str(),type,tran,n["wwn"].str(),n["hctl"].str(),n["size"].u64()});
            }
		for(const auto& ch:n["children"].arr) walk(ch);
	};
	for(const auto& d:root["blockdevices"].arr) if(sanTree(d,run)) walk(d);
	return result;
}
static std::set<std::string> sanPaths(const Json& root,Runner run) {
	std::set<std::string> paths;
	std::function<void(const Json&)> walk=[&](const Json& n){
		addPathAliases(n,paths);
		for(const auto& ch:n["children"].arr) walk(ch);
	};
	for(const auto& d:root["blockdevices"].arr) if(sanTree(d,run)) walk(d);
	return paths;
}
static Json parseNvmeJson(const std::string& raw) {
    auto start=raw.find_first_of("{[");if(start==std::string::npos)return Json();
    auto body=raw.substr(start);return JsonParser(body).parse();
}
std::vector<NvmeTarget> parseNvmeDiscovery(const std::string& raw) {
    auto root=parseNvmeJson(raw);
    std::vector<NvmeTarget> out;
    auto record=[&](const Json& n){
        auto get=[&](const char* a,const char* b){auto v=n[a].str();return v.empty()?n[b].str():v;};
        NvmeTarget t{get("trtype","Transport"),get("traddr","Address"),get("trsvcid","Service"),get("subnqn","NQN"),get("subtype","Subtype"),get("treq","TREQ"),get("tcp_sectype","sectype")};
        if(!t.transport.empty()&&!t.address.empty()&&!t.nqn.empty())out.push_back(t);
    };
    for(const auto& n:root["records"].arr)record(n);
    for(const auto& n:root["Records"].arr)record(n);
    return out;
}
std::vector<NvmePath> parseNvmePaths(const std::string& raw) {
    auto root=parseNvmeJson(raw);
    std::vector<NvmePath> out;
    std::function<void(const Json&,std::string,std::string)> walk;
    walk=[&](const Json& n,std::string sub,std::string nqn){
        if(n["Name"].str().rfind("nvme-subsys",0)==0)sub=n["Name"].str();
        if(!n["NQN"].str().empty())nqn=n["NQN"].str();
        if(!n["Transport"].str().empty() && std::regex_match(n["Name"].str(),std::regex("nvme[0-9]+"))) {
            auto ana=n["ANAState"].str();if(ana.empty())ana=n["ANA State"].str();
            out.push_back({sub,nqn,n["Name"].str(),n["Transport"].str(),n["Address"].str(),n["State"].str(),ana});
        }
        // Older nvme-cli JSON puts Name/NQN and Paths in adjacent entries.
        for(const auto& v:n.arr){
            if(v["Name"].str().rfind("nvme-subsys",0)==0)sub=v["Name"].str();
            if(!v["NQN"].str().empty())nqn=v["NQN"].str();
            walk(v,sub,nqn);
        }
        for(const auto& v:n.obj)if(v.second.kind==Json::OBJ||v.second.kind==Json::ARR)walk(v.second,sub,nqn);
    };
    walk(root,"","");
    return out;
}
static std::string canonical(Runner run,const std::string& path) {
	std::string out;
	if(run({"readlink","-f","--",path},out)!=0) return path;
	auto lines=splitLines(out);
	return lines.empty()?path:lines[0];
}
static bool protectedPv(const std::set<std::string>& paths,const std::string& p,Runner run) {
	return paths.count(p) || paths.count(canonical(run,p));
}
static std::set<std::string> sanGroups(const std::set<std::string>& paths,const std::vector<PvInfo>& pvs,Runner run) {
	std::set<std::string> groups;
	if(!paths.empty()) for(const auto& pv:pvs)
		if(!pv.vg.empty() && protectedPv(paths,pv.name,run)) groups.insert(pv.vg);
	return groups;
}
static bool protectedTree(const Json& n,const std::set<std::string>& paths) {
	std::set<std::string> aliases;
	addPathAliases(n,aliases);
	for(const auto& a:aliases) if(paths.count(a)) return true;
	for(const auto& ch:n["children"].arr) if(protectedTree(ch,paths)) return true;
	return false;
}
// If a local disk participates in a VG spanning SAN storage, protect its
// entire block tree (including the parent of a protected partition).
static void expandProtected(const Json& root,std::set<std::string>& paths) {
	std::function<void(const Json&)> walk=[&](const Json& n){
		addPathAliases(n,paths);
		for(const auto& ch:n["children"].arr) walk(ch);
	};
	for(const auto& d:root["blockdevices"].arr) if(protectedTree(d,paths)) walk(d);
}
SanProtection sanProtection(Runner run) {
	SanProtection p;
	std::string raw;
	if(run({"lsblk","-J","-b","-o","NAME,KNAME,PATH,TYPE,TRAN"},raw)!=0) return p;
	auto root=parseJson(raw);
	if(root["blockdevices"].kind!=Json::ARR) return p;
	auto paths=sanPaths(root,run);
	std::set<std::string> groups;
	if(!paths.empty()) {
		std::string pvRaw;
		// If LVM cannot be queried, do not allow potentially shared writes.
		// Missing LVM tools also fail closed when SAN is present.
		if(run({"pvs","--reportformat","json","--units","b","-o","pv_name,vg_name,pv_size,pv_free"},pvRaw)!=0 ||
		    parseJson(pvRaw)["report"].kind!=Json::ARR) return p;
		auto pvs=parsePvs(pvRaw);
		groups=sanGroups(paths,pvs,run);
		for(const auto& pv:pvs) if(groups.count(pv.vg)) {
			paths.insert(pv.name); paths.insert(canonical(run,pv.name));
		}
	}
	expandProtected(root,paths);
	p.paths.assign(paths.begin(),paths.end());
	p.groups.assign(groups.begin(),groups.end());
	p.ok=true;return p;
}
bool sanProtected(const SanProtection& p,const std::string& value,Runner run) {
	if(!p.ok) return true;
	auto has=[&](const std::string& v) { return std::find(p.paths.begin(),p.paths.end(),v)!=p.paths.end(); };
	std::string v=value;
	// dd-style of=/dev/... options are also checked.
	auto eq=v.find('=');
	if(eq!=std::string::npos && v.substr(eq+1).rfind("/dev/",0)==0) v=v.substr(eq+1);
	if(v.rfind("/dev/",0)==0) {
		if(has(v) || (!p.paths.empty() && has(canonical(run,v)))) return true;
		for(const auto& g:p.groups) {
			std::string encoded;
			for(char c:g) { encoded+=c; if(c=='-') encoded+='-'; }
			if(v=="/dev/"+g || v.rfind("/dev/"+g+"/",0)==0 || v.rfind("/dev/mapper/"+encoded+"-",0)==0) return true;
		}
	}
	for(const auto& g:p.groups) if(v==g || v.rfind(g+"/",0)==0) return true;
	return false;
}

Snapshot collect(Runner run) {
	Snapshot snap;
	std::string raw;
	if (run({ "lsblk", "-J", "-b", "-o", "NAME,KNAME,PATH,TYPE,SIZE,RM,RO,MODEL,VENDOR,TRAN,SERIAL,MOUNTPOINT" }, raw) != 0) {
		snap.error = "lsblk ist fehlgeschlagen.";
		return snap;
	}
	Json root = parseJson(raw);

	// Mountpunkte aller Geräte (auch Partitionen) für später.
	std::map<std::string, std::string> mounts;
	std::function<void(const Json&)> walk = [&](const Json& n) {
		std::string mp = n["mountpoint"].str();
		if (!mp.empty()) mounts[n["path"].str()] = mp;
		for (auto& c : n["children"].arr) walk(c);
	};
	for (auto& d : root["blockdevices"].arr) walk(d);

	// Belegung eingehängter Dateisysteme.
	std::map<std::string, int64_t> avail;
	std::string dfOut;
	if (run({ "df", "-B1", "--output=target,avail" }, dfOut) == 0)
		for (auto& line : splitLines(dfOut)) {
			std::istringstream iss(line);
			std::string target, a;
			if (iss >> target >> a && target[0] == '/') avail[target] = strtoll(a.c_str(), NULL, 10);
		}

	// LVM
	std::string lvOut, segOut;
	run({ "lvs", "--reportformat", "json", "--units", "b", "-a",
	      "-o", "lv_name,vg_name,lv_size,segtype,stripes,devices,lv_path,lv_health_status,sync_percent" }, lvOut);
	run({ "pvs", "--segments", "--reportformat", "json", "--units", "b",
	      "-o", "pv_name,vg_name,lv_name,pvseg_start,pvseg_size,vg_extent_size" }, segOut);
	std::vector<LvInfo> lvs = parseLvs(lvOut);
	std::vector<PvSegment> pvsegs = parsePvSegments(segOut);
	std::string pvOut;
	const int pvRc=run({ "pvs", "--reportformat", "json", "--units", "b", "-o", "pv_name,vg_name,pv_size,pv_free" }, pvOut);
	snap.pvs = parsePvs(pvOut);
	auto protectedPaths=sanPaths(root,run);
	if(!protectedPaths.empty() && (pvRc!=0 || parseJson(pvOut)["report"].kind!=Json::ARR)) {
		snap.error="SAN erkannt: LVM nicht lesbar; Datenträgeränderungen gesperrt. SAN-Anzeige öffnen.";
		return snap;
	}
	const auto protectedGroups=sanGroups(protectedPaths,snap.pvs,run);
	for(const auto& pv:snap.pvs) if(protectedGroups.count(pv.vg)) {
		protectedPaths.insert(pv.name); protectedPaths.insert(canonical(run,pv.name));
	}
	expandProtected(root,protectedPaths);
	snap.pvs.erase(std::remove_if(snap.pvs.begin(),snap.pvs.end(),[&](const PvInfo& p){
		return protectedGroups.count(p.vg) || (!protectedPaths.empty() && protectedPv(protectedPaths,p.name,run));
	}),snap.pvs.end());
	pvsegs.erase(std::remove_if(pvsegs.begin(),pvsegs.end(),[&](const PvSegment& p){return protectedGroups.count(p.vg);}),pvsegs.end());
	lvs.erase(std::remove_if(lvs.begin(),lvs.end(),[&](const LvInfo& l){return protectedGroups.count(l.vg);}),lvs.end());
	snap.pvsegs = pvsegs;
	auto lvByName = [&](const std::string& vg, const std::string& lv) -> const LvInfo* {
		for (auto& l : lvs) if (l.vg == vg && l.name == lv) return &l;
		return nullptr;
	};

	int cdIndex = 0;
	for (auto& d : root["blockdevices"].arr) {
		if (protectedTree(d, protectedPaths)) continue; // SAN panel only
		std::string type = d["type"].str();
		std::string path = d["path"].str();
		uint64_t size = d["size"].u64();
		if (type == "rom") {
			Disk cd;
			cd.name = d["name"].str();
			cd.path = path;
			cd.cdrom = true;
			cd.size = size;
			cd.model = d["model"].str();
			snap.disks.push_back(cd);
			cdIndex++;
			continue;
		}
		// Platten; Loop-Geräte nur, wenn sie eine Partitionstabelle oder ein
		// LVM-PV tragen (Image-Dateien zum Testen), schreibgeschützte
		// Mini-Geräte (Container, Snap) nicht.
		if (type != "disk" && type != "loop") continue;
		if (size == 0) continue;
		if (d["ro"].truthy() && type != "disk") continue;
		if (d["name"].str().rfind("zram", 0) == 0) continue;

		Disk dk;
		dk.name = d["name"].str();
		dk.path = path;
		dk.model = d["model"].str();
		dk.vendor = d["vendor"].str();
		dk.transport = d["tran"].str();
		dk.serial = d["serial"].str();
		dk.size = size;
		dk.removable = d["rm"].truthy();

		std::vector<PartedPart> parts = readPartitions(run, path, dk.table);
		FsInfo whole = probe(run, path);
		// Weder parted noch blkid kommen an das Gerät -- im Original
		// "Nicht lesbar"; dann keine erfundenen Abschnitte zeigen.
		if (dk.table.empty() && parts.empty() && whole.type.empty() && type == "disk") {
			std::string test;
			if (run({ "blkid", "-p", path }, test) != 0 && test.find("ermission") == std::string::npos &&
			    run({ "dd", "if=" + path, "of=/dev/null", "bs=512", "count=1" }, test) != 0) {
				dk.unreadable = true;
				snap.disks.push_back(dk);
				continue;
			}
		}
		// Loop-Geräte: Snap-Pakete (squashfs) und schreibgeschützte weglassen,
		// beschreibbare Image-Dateien zeigen -- auch leere, damit sich eine
		// Signatur darauf schreiben lässt.
		if (type == "loop" && (whole.type == "squashfs" || d["ro"].truthy())) continue;

		// Ohne Partitionstabelle meldet parted die Kennung "loop" und eine
		// Pseudo-Partition über das ganze Gerät. Liegt ein Dateisystem direkt
		// auf der Platte, ist das ein einziger Abschnitt -- Windows kennt den
		// Fall nicht, er wird als primäre Partition über die ganze Platte
		// gezeigt.
		if (dk.table == "loop" || (parts.empty() && !whole.type.empty() && whole.type != "LVM2_member")) {
			dk.table.clear();
			if (whole.type != "LVM2_member") {
				Segment seg;
				seg.size = size;
				if (whole.type.empty()) { seg.kind = SEG_UNALLOCATED; }
				else {
					seg.kind = SEG_PRIMARY;
					seg.device = path;
					seg.fstype = whole.type;
					seg.label = whole.label;
					if (mounts.count(path)) seg.mountpoint = mounts[path];
				}
				dk.segments.push_back(seg);
				snap.disks.push_back(dk);
				continue;
			}
			parts.clear();
		}

		if (whole.type == "LVM2_member") {
			// Ganze Platte ist PV: die LVs darauf wie dynamische Datenträger.
			dk.dynamic = true;
			uint64_t pos = 0;
			for (auto& s : pvsegs) {
				if (s.pv != path) continue;
				Segment seg;
				seg.start = s.start;
				seg.size = s.size;
				if (s.lv.empty()) { seg.kind = SEG_UNALLOCATED; }
				else {
					const LvInfo* lv = lvByName(s.vg, s.lv);
					seg.kind = lv ? lvKind(*lv) : SEG_SIMPLE;
					seg.lvName = s.lv;
					seg.vgName = s.vg;
					seg.device = lv ? lv->path : "/dev/" + s.vg + "/" + s.lv;
					if (lv) seg.status = lvStatus(*lv);
					FsInfo fi = probe(run, seg.device);
					seg.fstype = fi.type;
					seg.label = fi.label;
					std::string mapper = "/dev/mapper/" + s.vg + "-" + s.lv;
					if (mounts.count(seg.device)) seg.mountpoint = mounts[seg.device];
					else if (mounts.count(mapper)) seg.mountpoint = mounts[mapper];
				}
				dk.segments.push_back(seg);
				pos = std::max(pos, s.start + s.size);
			}
			if (dk.segments.empty()) {
				Segment seg;
				seg.kind = SEG_UNALLOCATED;
				seg.size = size;
				dk.segments.push_back(seg);
			}
			snap.disks.push_back(dk);
			continue;
		}

		// Klassische Partitionstabelle. Bei "msdos" sind Nummern ab 5 logisch;
		// die primäre Partition, die sie umschließt, ist die erweiterte.
		const uint64_t minGap = 1024 * 1024;   // Ausrichtungsreste nicht zeigen
		std::vector<Segment> top, inner;
		uint64_t extStart = 0, extEnd = 0;
		for (auto& p : parts) {
			if (dk.table != "msdos" || p.number > 4) continue;
			for (auto& q : parts)
				if (q.number > 4 && q.start >= p.start && q.start < p.start + p.size) { extStart = p.start; extEnd = p.start + p.size; }
		}
		for (auto& p : parts) {
			Segment seg;
			seg.start = p.start;
			seg.size = p.size;
			seg.device = partitionPath(path, p.number);
			seg.number = p.number;
			seg.bootFlag = p.flags.find("boot") != std::string::npos;
			bool isExtended = dk.table == "msdos" && p.number <= 4 && p.start == extStart && extEnd > extStart;
			if (isExtended) { seg.kind = SEG_EXTENDED; top.push_back(seg); continue; }
			FsInfo fi = probe(run, seg.device);
			seg.fstype = fi.type;
			seg.label = fi.label;
			if (mounts.count(seg.device)) seg.mountpoint = mounts[seg.device];
			if (fi.type == "LVM2_member") { seg.isPv = true; dk.dynamic = true; }
			if (dk.table == "msdos" && p.number > 4) { seg.kind = SEG_LOGICAL; inner.push_back(seg); }
			else { seg.kind = SEG_PRIMARY; top.push_back(seg); }
		}
		// Lücken außen: nicht zugeordnet; innen: freier Speicherplatz.
		auto addGaps = [&](std::vector<Segment>& v, uint64_t from, uint64_t to, SegmentKind gapKind) {
			std::sort(v.begin(), v.end(), [](const Segment& a, const Segment& b) { return a.start < b.start; });
			std::vector<Segment> out;
			uint64_t pos = from;
			for (auto& s : v) {
				if (s.start > pos + minGap) { Segment g; g.kind = gapKind; g.start = pos; g.size = s.start - pos; out.push_back(g); }
				out.push_back(s);
				pos = std::max(pos, s.start + s.size);
			}
			if (to > pos + minGap) { Segment g; g.kind = gapKind; g.start = pos; g.size = to - pos; out.push_back(g); }
			v = out;
		};
		addGaps(top, 0, size, SEG_UNALLOCATED);
		if (extEnd > extStart) addGaps(inner, extStart, extEnd, SEG_FREE);
		// Die logischen Laufwerke folgen direkt auf die erweiterte Partition;
		// die Oberfläche zeichnet um sie den Rahmen.
		for (auto& s : top) {
			dk.segments.push_back(s);
			if (s.kind == SEG_EXTENDED) for (auto& i : inner) dk.segments.push_back(i);
		}
		snap.disks.push_back(dk);
	}

	// Freier Platz eingehängter Dateisysteme je Abschnitt.
	for (auto& dk : snap.disks)
		for (auto& s : dk.segments)
			if (!s.mountpoint.empty() && avail.count(s.mountpoint)) s.freeBytes = avail[s.mountpoint];

	// Volumeliste: Partitionen mit Inhalt und alle LVs.
	auto statusFor = [&](const std::string& mp) {
		// "Fehlerfrei (System)" wie im Original für die Systempartition.
		if (mp == "/") return std::string("Fehlerfrei (System)");
		if (mp == "/boot" || mp == "/boot/efi") return std::string("Fehlerfrei (Startpartition)");
		return std::string("Fehlerfrei");
	};
	auto displayName = [&](const std::string& label, const std::string& mp, const std::string& dev) {
		std::string where = mp.empty() ? dev.substr(dev.rfind('/') + 1) : mp;
		return label.empty() ? "(" + where + ")" : label + " (" + where + ")";
	};
	for (auto& dk : snap.disks)
		for (auto& s : dk.segments) {
			if (s.kind != SEG_PRIMARY && s.kind != SEG_LOGICAL) continue;
			if (s.isPv) continue;   // erscheint über seine LVs
			Volume v;
			v.device = s.device;
			v.name = displayName(s.label, s.mountpoint, s.device);
			v.layout = "Partition";
			v.type = "Basis";
			v.fstype = s.fstype;
			v.status = statusFor(s.mountpoint);
			v.capacity = s.size;
			if (!s.mountpoint.empty() && avail.count(s.mountpoint)) v.freeBytes = avail[s.mountpoint];
			snap.volumes.push_back(v);
		}
	for (auto& lv : lvs) {
		Volume v;
		v.device = lv.path;
		FsInfo fi = probe(run, lv.path);
		std::string mp = mounts.count(lv.path) ? mounts[lv.path] : "";
		if (mp.empty()) {
			std::string mapper = "/dev/mapper/" + lv.vg + "-" + lv.name;
			if (mounts.count(mapper)) mp = mounts[mapper];
		}
		v.name = displayName(fi.label, mp, lv.path);
		SegmentKind k = lvKind(lv);
		v.layout = k == SEG_MIRRORED ? "Gespiegelt" : k == SEG_RAID5 ? "RAID-5" : k == SEG_STRIPED ? "Stripeset"
		         : k == SEG_SPANNED ? "Übergreifend" : "Einfach";
		v.type = "Dynamisch";
		v.fstype = fi.type;
		v.status = statusFor(mp);
		if (lvStatus(lv) != "Fehlerfrei") v.status = lvStatus(lv);
		v.capacity = lv.size;
		if (!mp.empty() && avail.count(mp)) v.freeBytes = avail[mp];
		v.faultTolerant = (k == SEG_MIRRORED || k == SEG_RAID5);
		v.overheadPercent = k == SEG_MIRRORED ? 50 : k == SEG_RAID5 ? std::max(1, 100 / std::max(3, (int)lv.devices.size())) : 0;
		snap.volumes.push_back(v);
	}
	std::sort(snap.volumes.begin(), snap.volumes.end(), [](const Volume& a, const Volume& b) { return a.name < b.name; });
	return snap;
}

} // namespace disk
