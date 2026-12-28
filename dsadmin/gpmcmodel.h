// gpmcmodel.h -- WMI-Filter, Delegierung und Richtlinienmodellierung der
// Gruppenrichtlinienverwaltung. Wird innerhalb von namespace gpmc
// eingebunden (gpmc.h).

// ---------------------------------------------------------------------
// WMI-Filter
// ---------------------------------------------------------------------
struct WmiFilter { std::string dn, id, name, comment, author; std::vector<wmifilter::Query> queries; bool readable = true; };

static std::string somDn(const DomainInfo& d) { return "CN=SOM,CN=WMIPolicy,CN=System," + std::string(d.baseDN.text()); }
static std::vector<WmiFilter> listWmiFilters(const DomainInfo& d) {
	std::vector<WmiFilter> v;
	for (auto& r : ldapiSearch(somDn(d), "one", "(objectClass=msWMI-Som)", { "msWMI-ID", "msWMI-Name", "msWMI-Parm1", "msWMI-Parm2", "msWMI-Author" })) {
		WmiFilter f;
		f.dn = ldifFirst(r, "dn"); f.id = ldifFirst(r, "msWMI-ID"); f.name = ldifFirst(r, "msWMI-Name");
		f.comment = trimStr(ldifFirst(r, "msWMI-Parm1")); f.author = ldifFirst(r, "msWMI-Author");
		f.readable = wmifilter::decode(ldifFirst(r, "msWMI-Parm2"), f.queries);
		v.push_back(f);
	}
	std::sort(v.begin(), v.end(), [](const WmiFilter& a, const WmiFilter& b) { return germanLess(a.name, b.name); });
	return v;
}
static bool saveWmiFilter(FXWindow* w, const DomainInfo& d, WmiFilter f, FXString& e) {
	char now[40];
	const time_t t = time(NULL);
	strftime(now, sizeof(now), "%Y%m%d%H%M%S.000000-000", gmtime(&t));
	const std::string note = f.comment.empty() ? " " : f.comment;      // GPMC schreibt ebenfalls ein Leerzeichen
	if (!f.dn.empty()) {
		std::string l = adops::dnLine(f.dn) + "changetype: modify\n";
		for (auto& a : { std::make_pair("msWMI-Name", f.name), std::make_pair("msWMI-Parm1", note), std::make_pair("msWMI-Parm2", wmifilter::encode(f.queries)), std::make_pair("msWMI-ChangeDate", std::string(now)) })
			l += std::string("replace: ") + a.first + "\n" + ldifAttrLine(a.first, a.second) + "-\n";
		return adops::ldbChange(w, l + "\n", e);
	}
	const std::string id = generateNewGuidUpper(), user = getenv("SUDO_USER") ? getenv("SUDO_USER") : getenv("USER") ? getenv("USER") : "root";
	if (!validGuid(id)) { e = "Es konnte keine eindeutige ID erzeugt werden."; return false; }
	std::string l = adops::dnLine("CN=" + id + "," + somDn(d)) + "changetype: add\nobjectClass: msWMI-Som\n";
	for (auto& a : { std::make_pair("msWMI-ID", id), std::make_pair("msWMI-Name", f.name), std::make_pair("msWMI-Parm1", note), std::make_pair("msWMI-Parm2", wmifilter::encode(f.queries)),
	                 std::make_pair("msWMI-Author", user + "@" + lowerCopy(d.realm.text())), std::make_pair("msWMI-ChangeDate", std::string(now)), std::make_pair("msWMI-CreationDate", std::string(now)) })
		l += ldifAttrLine(a.first, a.second);
	l += "showInAdvancedViewOnly: TRUE\n";
	return adops::ldbChange(w, l + "\n", e);
}
// GUID des Filters je GPO (Schlüssel: GPO-GUID klein)
static std::map<std::string, std::string> wmiLinks(const DomainInfo& d) {
	std::map<std::string, std::string> m;
	for (auto& r : ldapiSearch("CN=Policies,CN=System," + std::string(d.baseDN.text()), "one", "(gPCWQLFilter=*)", { "cn", "gPCWQLFilter" })) {
		const std::string id = wmifilter::linkedId(ldifFirst(r, "gPCWQLFilter"));
		if (!id.empty()) m[lowerCopy(ldifFirst(r, "cn"))] = id;
	}
	return m;
}

// ---------------------------------------------------------------------
// Delegierung
// ---------------------------------------------------------------------
enum Level { LEVEL_READ, LEVEL_EDIT, LEVEL_FULL, LEVEL_FILTER, LEVEL_CUSTOM };
static const char* const LEVELS[] = { "Lesen", "Einstellungen bearbeiten", "Einstellungen bearbeiten, löschen, Sicherheit ändern", "Lesen (durch Sicherheitsfilterung)", "Benutzerdefiniert" };
static const uint32_t LEVEL_MASK[] = { 0x20094, 0x200B7, 0xF00FF };

struct Trustee { std::string sid; Level level; bool inherited; };
static bool has(const SddlAce& a, const char* f) { for (size_t i = 0; i + 1 < a.flags.size(); i += 2) if (!a.flags.compare(i, 2, f)) return true; return false; }

static std::vector<Trustee> trustees(const SddlDescriptor& sd) {
	std::vector<Trustee> v;
	for (auto& a : sd.aces) {
		if (a.sid == "S-1-3-0") continue;       // ERSTELLER-BESITZER: nur Vorlage für Kinder
		bool seen = false;
		for (auto& t : v) seen |= t.sid == a.sid;
		if (seen) continue;
		uint32_t mask = 0;
		bool deny = false, apply = false, inherited = true;
		for (auto& b : sd.aces) if (b.sid == a.sid) {
			inherited &= has(b, "ID");
			if (b.type == "D" || b.type == "OD") deny = true;
			else if (b.type == "A" && !has(b, "IO")) mask |= b.mask;
			else if (b.type == "OA" && lowerCopy(b.objGuid) == APPLY_GUID) apply = true;
		}
		auto all = [&](uint32_t m) { return (mask & m) == m; };
		// 8 ("SW") lässt Windows in "Vollzugriff" manchmal weg
		v.push_back({ a.sid, deny ? LEVEL_CUSTOM : all(0xF00B7) ? LEVEL_FULL : all(LEVEL_MASK[1]) ? LEVEL_EDIT : all(LEVEL_MASK[0]) ? (apply ? LEVEL_FILTER : LEVEL_READ) : LEVEL_CUSTOM, inherited });
	}
	return v;
}
// Eigene Einträge stehen vor geerbten
static void insertAce(SddlDescriptor& sd, const SddlAce& a) {
	auto it = std::find_if(sd.aces.begin(), sd.aces.end(), [](const SddlAce& x) { return has(x, "ID"); });
	sd.aces.insert(it, a);
}
static void dropTrustee(SddlDescriptor& sd, const std::string& sid, bool applyToo) {
	auto& v = sd.aces;
	v.erase(std::remove_if(v.begin(), v.end(), [&](const SddlAce& a) { return a.sid == sid && !has(a, "ID") && (applyToo || !(a.type == "OA" && lowerCopy(a.objGuid) == APPLY_GUID)); }), v.end());
}
static void setLevel(SddlDescriptor& sd, const std::string& sid, Level level) {
	dropTrustee(sd, sid, false);
	SddlAce a;
	a.type = "A"; a.flags = "CI"; a.mask = LEVEL_MASK[level]; a.sid = sid;
	insertAce(sd, a);
}

// Recht, an einem Container Verknüpfungen zu ändern: gPLink und gPOptions schreiben
static const char* const LINK_GUIDS[] = { "f30e3bbe-9ff0-11d1-b603-0000f80367c1", "f30e3bbf-9ff0-11d1-b603-0000f80367c1" };
struct Linker { std::string sid; bool removable; };
static std::vector<Linker> linkers(const SddlDescriptor& sd) {
	std::vector<Linker> v;
	for (auto& a : sd.aces) {
		if (has(a, "IO") || a.sid == "S-1-3-0") continue;
		const bool own = a.type == "OA" && lowerCopy(a.objGuid) == LINK_GUIDS[0] && (a.mask & 0x20), any = a.type == "A" && (a.mask & 0x20);
		if (!own && !any) continue;
		const bool removable = own && !has(a, "ID");
		bool seen = false;
		for (auto& l : v) if (l.sid == a.sid) { seen = true; l.removable = l.removable && removable; }
		if (!seen) v.push_back({ a.sid, removable });
	}
	return v;
}

// ---------------------------------------------------------------------
// Modellierung: Welche Richtlinien gelten für einen Benutzer an einem Computer?
// ---------------------------------------------------------------------
struct Subject { std::string dn, name; std::vector<std::string> sids; };
static Subject readSubject(const std::string& dn, const std::string& name) {
	Subject s;
	s.dn = dn; s.name = name;
	std::string out;
	runAsRootCaptured({ FXString("sh"), FXString("-c"), FXString("exec ldbsearch -H \"$1\" -b \"$2\" -s base objectSid tokenGroups 2>/dev/null"), FXString("sh"), FXString(adops::SAM), FXString(dn.c_str()) }, out);
	for (auto& l : splitLines(out)) for (const char* k : { "objectSid: ", "tokenGroups: " }) if (!l.compare(0, strlen(k), k)) s.sids.push_back(trimStr(l.substr(strlen(k))));
	if (s.sids.empty()) return s;
	for (auto w : { "S-1-1-0", "S-1-5-11" }) s.sids.push_back(w);      // Jeder, Authentifizierte Benutzer
	return s;
}
// Einträge der Reihe nach, wie Windows sie prüft: Was zuerst zutrifft, gilt
static bool granted(const SddlDescriptor& sd, const std::vector<std::string>& sids, uint32_t mask, const char* guid) {
	uint32_t open = mask;
	for (auto& a : sd.aces) {
		if (has(a, "IO") || std::find(sids.begin(), sids.end(), a.sid) == sids.end()) continue;
		const bool object = a.type == "OA" || a.type == "OD";
		if (object && !a.objGuid.empty() && (!guid || lowerCopy(a.objGuid) != guid)) continue;
		if (a.type == "D" || a.type == "OD") { if (a.mask & open) return false; }
		else if (a.type == "A" || a.type == "OA") { open &= ~a.mask; if (!open) return true; }
	}
	return !open;
}

struct Outcome { std::string part, guid, place, reason; bool applied = false; };
struct Won { Setting s; std::string guid; };
struct Model { Subject user, computer; std::string site; int loopback = 0; std::vector<Outcome> gpos; std::vector<Won> settings; };

static int loopbackMode(const DomainInfo& d, const std::string& guid) {
	PolHive h;
	const std::string pol = findEntryCaseInsensitive(gpoBranchDir(d, guid, true), "Registry.pol");
	if (pol.empty()) return 0;
	h.file = readRegPolAsRoot(pol);
	h.lookup = buildRegLookup(h.file);
	const std::string key = "Software\\Policies\\Microsoft\\Windows\\System", name = "UserPolicyMode";
	return h.lookup.values.count({ lowerCopy(key), lowerCopy(name) }) ? atoi(readStoredPartValue(h, key, name).c_str()) : 0;
}
// Software und Skripts ergänzen sich, alles andere überschreibt sich
static bool cumulative(const Setting& s) { return s.section == "Softwareinstallation" || s.section == "Skripts"; }
