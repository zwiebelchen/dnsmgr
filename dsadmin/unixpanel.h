// RFC 2307 values, in the existing user and group property editors.
// Included by dsadmin.cpp after LDAP and LDIF helpers.
#pragma once
#include "unixids.h"

class UnixPanel {
	struct Field {
		const char* attr;
		FXTextField* edit;
		std::string original;
		bool number, path;
	};
	std::vector<Field> fields;
	FXWindow* owner = nullptr;
	std::string base, dn;
	bool group = false;
	bool readable = false;
	using Record = std::multimap<std::string,std::string>;

	// An empty search result is meaningful only on a successful LDAP call.
	static bool search(const std::string& base, const char* scope, const std::string& filter,
	                   const std::vector<std::string>& attrs, std::vector<Record>& out) {
		std::vector<FXString> args = { "ldapsearch", "-x", "-LLL", "-o", "ldif-wrap=no",
			"-H", SAMBA_LDAPI_URL, "-b", base.c_str(), "-s", scope, filter.c_str() };
		for (auto& a : attrs) args.push_back(a.c_str());
		std::string raw;
		if (runAsRootCaptured(args, raw) != 0) return false;
		out.clear();
		std::string block;
		auto flush = [&]() {
			if (block.empty()) return;
			auto rec = parseLdifRecord(block);
			if (!ldifFirst(rec, "dn").empty()) out.push_back(rec);
			block.clear();
		};
		for (auto& l : splitLines(raw)) {
			if (l.empty()) flush();
			else if (l[0] != '#') block += l + "\n";
		}
		flush();
		return true;
	}

	bool failure(const char* msg) const {
		ice2kui::error(owner, MBOX_OK, "UNIX-Identitäten", "%s", msg);
		return false;
	}

	static std::string value(const Field& f) { return f.edit->getText().text(); }
public:
	void build(FXWindow* dialog, FXTabBook* tabs, const std::string& baseDn,
	           const std::string& objectDn, bool isGroup) {
		owner = dialog; base = baseDn; dn = objectDn; group = isGroup;
		new FXTabItem(tabs, "UNIX", NULL);
		auto* page = new FXVerticalFrame(tabs, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y,
		                                0,0,0,0, 12,12,12,12, 0,6);
		new FXLabel(page, "UNIX-Identität (RFC 2307)", NULL, JUSTIFY_LEFT);
		new FXLabel(page, group ? "GID für die zentrale UNIX-Gruppenzuordnung."
		                        : "UID, UNIX-GID und optionale Anmeldeeinstellungen.", NULL, JUSTIFY_LEFT);
		std::vector<std::string> attrs = group ? std::vector<std::string>{"gidNumber"}
			: std::vector<std::string>{"uidNumber","gidNumber","unixHomeDirectory","loginShell","gecos"};
		std::vector<Record> rows;
		readable = search(dn, "base", group ? "(objectClass=group)" : "(&(objectClass=user)(!(objectClass=computer)))",
		                  attrs, rows) && rows.size() == 1;
		Record rec = readable ? rows[0] : Record{};
		auto field = [&](const char* label, const char* attr, bool number, bool path) {
			auto* row = new FXHorizontalFrame(page, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
			new FXLabel(row, label, NULL, JUSTIFY_LEFT | LAYOUT_FIX_WIDTH, 0,0,145,0);
			auto* edit = new FXTextField(row, 20, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
			auto v = ldifFirst(rec, attr);
			edit->setText(v.c_str());
			if (!readable) edit->disable();
			fields.push_back({attr, edit, v, number, path});
		};
		if (!group) field("UID (uidNumber)", "uidNumber", true, false);
		field("GID (gidNumber)", "gidNumber", true, false);
		if (!group) {
			field("UNIX-Heimatordner", "unixHomeDirectory", false, true);
			field("Anmeldeshell", "loginShell", false, true);
			field("GECOS", "gecos", false, false);
		}
		new FXHorizontalSeparator(page, SEPARATOR_GROOVE | LAYOUT_FILL_X);
		new FXLabel(page, "Leere Felder entfernen Attribute. Nur geänderte Werte werden gespeichert.\n"
		                  "UID/GID müssen auf allen beteiligten Systemen übereinstimmen.\n"
		                  "Keine Änderung an Dateibesitz, Windows-Gruppen oder NSS/idmap.", NULL, JUSTIFY_LEFT);
		if (!readable) new FXLabel(page, "AD-Werte nicht lesbar – Eingaben gesperrt.", NULL, JUSTIFY_LEFT);
	}

	bool dirty() const {
		if (!readable) return false;
		for (auto& f : fields) if (value(f) != f.original) return true;
		return false;
	}

	bool validate() const {
		if (!dirty()) return true;
		// Re-read before writing. Never overwrite another administrator's change.
		std::vector<std::string> attrs;
		for (auto& f : fields) attrs.push_back(f.attr);
		std::vector<Record> rows;
		if (!search(dn, "base", "(objectClass=*)", attrs, rows) || rows.size() != 1)
			return failure("AD-Objekt konnte nicht erneut gelesen werden.");
		bool changeExistingId = false;
		for (auto& f : fields) {
			std::string v = value(f);
			if (v == f.original) continue;
			if (ldifFirst(rows[0], f.attr) != f.original)
				return failure("Ein UNIX-Attribut wurde zwischenzeitlich geändert. Eigenschaften neu öffnen.");
			if (f.number) {
				if (!unixids::id(v))
					return failure("UID/GID: Dezimalzahl 1 bis 2147483647, ohne führende Nullen; 65534 ist reserviert.");
				if (!f.original.empty()) changeExistingId = true;
				if (v.empty()) continue;
				const bool uid = std::string(f.attr) == "uidNumber";
				std::string filter = uid ? "(uidNumber=" + v + ")" : "(&(objectClass=group)(gidNumber=" + v + "))";
				std::vector<Record> matches;
				if (!search(base, "sub", filter, {"dn"}, matches))
					return failure("AD-Suche für die Eindeutigkeitsprüfung fehlgeschlagen.");
				if (uid || group) {
					for (auto& r : matches)
						if (lowerCopy(ldifFirst(r, "dn")) != lowerCopy(dn))
							return failure("Diese UID bzw. Gruppen-GID ist in der Domäne bereits vergeben.");
				} else if (matches.size() != 1) {
					return failure("Die UNIX-GID muss genau einer Gruppe dieser Domäne zugeordnet sein.");
				}
			} else if (!unixids::text(v, f.path)) {
				return failure("Heimatordner und Shell müssen absolute Pfade sein; Steuerzeichen sind nicht erlaubt.");
			}
		}
		if (changeExistingId && ice2kui::question(owner, MBOX_YES_NO, "UNIX-Identitäten",
			"Eine bestehende UID/GID wird geändert oder entfernt. Das kann Zugriffe auf Dateien ändern.\n"
			"Dateibesitz und GID-Verweise werden NICHT angepasst. Fortfahren?") != MBOX_CLICKED_YES) return false;
		return true;
	}

	std::string ldif() const {
		std::string result;
		if (!readable) return result;
		for (auto& f : fields) {
			auto v = value(f);
			if (v == f.original) continue;
			result += std::string("replace: ") + f.attr + "\n";
			if (!v.empty()) result += ldifAttrLine(f.attr, v);
			result += "-\n";
		}
		return result;
	}

	void saved() {
		if (!readable) return;
		for (auto& f : fields) {
			f.original = value(f);
			f.edit->setText(f.original.c_str());
		}
	}
};
