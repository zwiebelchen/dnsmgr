// admvalues.h
//
// Was eine Richtlinie aus einer ADM-Vorlage in die Registry.pol schreibt und
// wie sich ihr Zustand daraus zurücklesen lässt. Regeln nach "Administrative
// Template File Format" (Microsoft): Ohne VALUEON schreibt "Aktiviert"
// REG_DWORD 1, ohne VALUEOFF löscht "Deaktiviert" den Wert. Ein Wert ohne
// NUMERIC ist REG_SZ. Ein Kontrollkästchen schreibt 1 oder 0.
#ifndef ICE2K_ADMVALUES_H
#define ICE2K_ADMVALUES_H

#include "admparser.h"
#include "regpol.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <map>
#include <string>
#include <utility>
#include <vector>

enum PolicyState { POLSTATE_NOT_CONFIGURED, POLSTATE_ENABLED, POLSTATE_DISABLED };

struct RegLookup {
	// Schluessel und Wertname in Kleinbuchstaben: wie die echte
	// Registrierung ohne Unterscheidung von Gross- und Kleinschreibung.
	std::map<std::pair<std::string, std::string>, RegPolEntry> values;
};

namespace admvalues {

inline std::string low(std::string s) {
	for (char& c : s) c = (char)std::tolower((unsigned char)c);
	return s;
}
inline const RegPolEntry* find(const RegLookup& lk, const std::string& key, const std::string& name) {
	auto it = lk.values.find({ low(key), low(name) });
	return it == lk.values.end() ? nullptr : &it->second;
}
inline std::string text(const RegPolEntry& e) {
	if (e.type == REG_TYPE_DWORD && e.data.size() >= 4)
		return std::to_string((uint32_t)e.data[0] | (uint32_t)e.data[1] << 8 | (uint32_t)e.data[2] << 16 | (uint32_t)e.data[3] << 24);
	std::string o;
	if (e.type != REG_TYPE_SZ && e.type != REG_TYPE_EXPAND_SZ) return o;
	for (size_t i = 0; i + 1 < e.data.size(); i += 2) {
		uint32_t c = e.data[i] | (uint32_t)e.data[i + 1] << 8;
		if (c >= 0xD800 && c < 0xDC00 && i + 3 < e.data.size()) {
			c = 0x10000 + ((c - 0xD800) << 10) + ((e.data[i + 2] | (uint32_t)e.data[i + 3] << 8) - 0xDC00);
			i += 2;
		}
		if (!c) break;
		if (c < 0x80) o += (char)c;
		else if (c < 0x800) { o += (char)(0xC0 | c >> 6); o += (char)(0x80 | (c & 63)); }
		else if (c < 0x10000) { o += (char)(0xE0 | c >> 12); o += (char)(0x80 | (c >> 6 & 63)); o += (char)(0x80 | (c & 63)); }
		else { o += (char)(0xF0 | c >> 18); o += (char)(0x80 | (c >> 12 & 63)); o += (char)(0x80 | (c >> 6 & 63)); o += (char)(0x80 | (c & 63)); }
	}
	return o;
}
inline uint32_t number(const std::string& s) { return (uint32_t)strtoul(s.c_str(), nullptr, 10); }

inline bool matches(const RegLookup& lk, const std::string& key, const std::string& name, const AdmValue& v) {
	if (v.del) return find(lk, key, "**del." + name) != nullptr;
	const RegPolEntry* e = find(lk, key, name);
	return e && text(*e) == v.text;
}

inline std::string partKey(const AdmPart& p, const std::string& key) { return p.keyname.empty() ? key : p.keyname; }
inline std::string partName(const AdmPolicy& pol, const AdmPart& p) { return p.valuename.empty() ? pol.valuename : p.valuename; }
// Hat die Richtlinie neben ihren Feldern einen eigenen Wert?
inline bool hasOwnValue(const AdmPolicy& pol) {
	if (pol.valuename.empty()) return false;
	for (auto& p : pol.parts)
		if (p.type != ADMPART_TEXT && p.type != ADMPART_LISTBOX && p.valuename.empty()) return false;   // ein Feld benutzt ihn
	return true;
}
// Gehört dieser Eintrag zur Liste eines LISTBOX-Felds?
inline bool inList(const AdmPart& p, const std::string& key, const RegPolEntry& e) {
	if (low(e.key) != low(key)) return false;
	if (low(e.valuename) == "**delvals.") return true;
	if (e.valuename.compare(0, 2, "**") == 0) return false;
	if (p.hasPrefix && !p.valuePrefix.empty()) return low(e.valuename).compare(0, p.valuePrefix.size(), low(p.valuePrefix)) == 0;
	return p.hasPrefix || p.explicitValue || !p.keyname.empty() || e.valuename == text(e);
}

// Gespeicherter Inhalt eines Felds, "" wenn nichts gespeichert ist.
// Kontrollkästchen "1"/"0", Listen mit einem Eintrag je Zeile.
inline std::string partValue(const AdmPolicy& pol, const AdmPart& p, const std::string& key, const RegLookup& lk) {
	const std::string k = partKey(p, key), n = partName(pol, p);
	if (p.type == ADMPART_TEXT) return "";
	if (p.type == ADMPART_LISTBOX) {
		std::vector<const RegPolEntry*> rows;
		for (auto& v : lk.values) if (inList(p, k, v.second) && v.second.valuename.compare(0, 2, "**") != 0) rows.push_back(&v.second);
		if (p.hasPrefix) std::stable_sort(rows.begin(), rows.end(), [&](const RegPolEntry* a, const RegPolEntry* b) {
			return number(a->valuename.substr(p.valuePrefix.size())) < number(b->valuename.substr(p.valuePrefix.size())); });
		std::string o;
		for (auto* r : rows) o += (o.empty() ? "" : "\n") + (p.explicitValue ? r->valuename + "=" : "") + text(*r);
		return o;
	}
	if (p.type == ADMPART_CHECKBOX) {
		if (matches(lk, k, n, p.on)) return "1";
		return matches(lk, k, n, p.off) ? "0" : "";
	}
	const RegPolEntry* e = find(lk, k, n);
	return e ? text(*e) : "";
}

inline PolicyState state(const AdmPolicy& pol, const std::string& key, const RegLookup& lk) {
	if (hasOwnValue(pol)) {
		if (matches(lk, key, pol.valuename, pol.on)) return POLSTATE_ENABLED;
		if (matches(lk, key, pol.valuename, pol.off)) return POLSTATE_DISABLED;
		if (find(lk, key, pol.valuename)) return POLSTATE_ENABLED;   // Wert von anderswo: nicht verschweigen
	}
	bool deleted = false;
	for (auto& p : pol.parts) {
		if (p.type == ADMPART_TEXT) continue;
		const std::string k = partKey(p, key), n = partName(pol, p);
		if (p.type == ADMPART_LISTBOX) {
			if (!partValue(pol, p, key, lk).empty()) return POLSTATE_ENABLED;
			deleted |= find(lk, k, "**delvals.") != nullptr;
		} else {
			if (find(lk, k, n)) return POLSTATE_ENABLED;
			deleted |= find(lk, k, "**del." + n) != nullptr;
		}
	}
	if (!pol.parts.empty() || hasOwnValue(pol)) return deleted ? POLSTATE_DISABLED : POLSTATE_NOT_CONFIGURED;
	auto all = [&](const std::vector<AdmAction>& l) {
		for (auto& a : l) if (!matches(lk, a.keyname.empty() ? key : a.keyname, a.valuename, a.value)) return false;
		return !l.empty();
	};
	if (all(pol.actionsOn)) return POLSTATE_ENABLED;
	return all(pol.actionsOff) ? POLSTATE_DISABLED : POLSTATE_NOT_CONFIGURED;
}

// Alle Werte (Schlüssel, Name), die zur Richtlinie gehören, ohne Listeneinträge.
inline std::vector<std::pair<std::string, std::string>> names(const AdmPolicy& pol, const std::string& key) {
	std::vector<std::pair<std::string, std::string>> o;
	auto acts = [&](const std::vector<AdmAction>& l) { for (auto& a : l) o.push_back({ a.keyname.empty() ? key : a.keyname, a.valuename }); };
	if (!pol.valuename.empty()) o.push_back({ key, pol.valuename });
	acts(pol.actionsOn); acts(pol.actionsOff);
	for (auto& p : pol.parts) {
		if (p.type == ADMPART_TEXT) continue;
		if (p.type != ADMPART_LISTBOX) o.push_back({ partKey(p, key), partName(pol, p) });
		acts(p.actionsOn); acts(p.actionsOff);
		for (auto& i : p.items) acts(i.actions);
	}
	return o;
}
inline bool owns(const AdmPolicy& pol, const std::string& key, const RegPolEntry& e) {
	std::string n = low(e.valuename);
	if (n.compare(0, 6, "**del.") == 0) n = n.substr(6);
	for (auto& x : names(pol, key)) if (low(x.first) == low(e.key) && low(x.second) == n) return true;
	for (auto& p : pol.parts) if (p.type == ADMPART_LISTBOX && inList(p, partKey(p, key), e)) return true;
	return false;
}

inline void apply(std::vector<RegPolEntry>& out, const AdmPolicy& pol, const std::string& key, PolicyState st, const std::vector<std::string>& values) {
	out.erase(std::remove_if(out.begin(), out.end(), [&](const RegPolEntry& e) { return owns(pol, key, e); }), out.end());
	if (st == POLSTATE_NOT_CONFIGURED) return;
	auto write = [&](const std::string& k, const std::string& n, const AdmValue& v) {
		out.erase(std::remove_if(out.begin(), out.end(), [&](const RegPolEntry& e) {
			return low(e.key) == low(k) && (low(e.valuename) == low(n) || low(e.valuename) == "**del." + low(n)); }), out.end());
		out.push_back(v.del ? makeDeleteValueEntry(k, n) : v.numeric ? makeRegDwordEntry(k, n, number(v.text)) : makeRegSzEntry(k, n, v.text));
	};
	auto acts = [&](const std::vector<AdmAction>& l) { for (auto& a : l) write(a.keyname.empty() ? key : a.keyname, a.valuename, a.value); };
	auto delvals = [&](const std::string& k) { RegPolEntry e = makeDeleteValueEntry(k, ""); e.valuename = "**delvals."; out.push_back(e); };
	AdmValue gone; gone.del = true;

	if (st == POLSTATE_DISABLED) {
		for (auto& n : names(pol, key)) write(n.first, n.second, gone);
		for (auto& p : pol.parts) if (p.type == ADMPART_LISTBOX) delvals(partKey(p, key));
		if (hasOwnValue(pol)) write(key, pol.valuename, pol.off);
		acts(pol.actionsOff);
		return;
	}
	if (hasOwnValue(pol)) write(key, pol.valuename, pol.on);
	acts(pol.actionsOn);
	for (size_t i = 0; i < pol.parts.size(); i++) {
		const AdmPart& p = pol.parts[i];
		const std::string v = i < values.size() ? values[i] : "", k = partKey(p, key), n = partName(pol, p);
		AdmValue w;
		w.text = v;
		w.numeric = false;
		switch (p.type) {
			case ADMPART_CHECKBOX:
				write(k, n, v == "1" ? p.on : p.off);
				acts(v == "1" ? p.actionsOn : p.actionsOff);
				break;
			case ADMPART_NUMERIC: w.numeric = !p.txtConvert; write(k, n, w); break;
			case ADMPART_EDITTEXT:
			case ADMPART_COMBOBOX:
				write(k, n, w);
				if (p.expandable) out.back().type = REG_TYPE_EXPAND_SZ;
				break;
			case ADMPART_DROPDOWNLIST:
				for (auto& it : p.items) if (it.value == v) {
					w.numeric = it.isNumeric; w.del = it.isDelete;
					write(k, n, w);
					if (p.expandable && !it.isNumeric && !it.isDelete) out.back().type = REG_TYPE_EXPAND_SZ;
					acts(it.actions);
					break;
				}
				break;
			case ADMPART_LISTBOX: {
				if (!p.additive) delvals(k);
				int nr = 0;
				for (size_t a = 0; a <= v.size();) {
					size_t b = v.find('\n', a);
					if (b == std::string::npos) b = v.size();
					std::string line = v.substr(a, b - a);
					a = b + 1;
					while (!line.empty() && std::isspace((unsigned char)line.back())) line.pop_back();
					while (!line.empty() && std::isspace((unsigned char)line.front())) line.erase(0, 1);
					if (line.empty()) continue;
					std::string name = p.hasPrefix ? p.valuePrefix + std::to_string(++nr) : line;
					if (p.explicitValue) {
						const size_t eq = line.find('=');
						name = line.substr(0, eq);
						line = eq == std::string::npos ? "" : line.substr(eq + 1);
					}
					w.text = line;
					write(k, name, w);
					if (p.expandable) out.back().type = REG_TYPE_EXPAND_SZ;
				}
				break;
			}
			default: break;
		}
	}
}

} // namespace admvalues
#endif
