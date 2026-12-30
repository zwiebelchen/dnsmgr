// RFC 2307 values, in the existing user and group property editors.
// Included by dsadmin.cpp after LDAP and LDIF helpers.
#pragma once
#include "unixids.h"
#include <functional>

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
		ice2kui::error(owner, MBOX_OK, "UNIX-Attribute", "%s", msg);
		return false;
	}

	// Gruppen mit GID zum Auswählen, wie das Listenfeld im Original
	FXListBox* groups = nullptr;
	std::vector<std::string> gids;
	struct Picker : public FXObject {
		std::function<void()> f;
		long handle(FXObject* s, FXSelector sel, void* p) override { if (FXSELTYPE(sel) != SEL_COMMAND) return FXObject::handle(s, sel, p); f(); return 1; }
	} picker;
	void groupChoice(FXComposite* page) {
		std::vector<Record> rows;
		if (!search(base, "sub", "(&(objectClass=group)(gidNumber=*))", { "cn", "gidNumber" }, rows) || rows.empty()) return;
		std::sort(rows.begin(), rows.end(), [](const Record& a, const Record& b) { return germanLess(ldifFirst(a, "cn").c_str(), ldifFirst(b, "cn").c_str()); });
		auto* row = new FXHorizontalFrame(page, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
		new FXLabel(row, "", NULL, LAYOUT_FIX_WIDTH, 0,0,145,0);
		groups = new FXListBox(row, &picker, 0, FRAME_SUNKEN | FRAME_THICK | LISTBOX_NORMAL | LAYOUT_FILL_X);
		groups->appendItem("<Gruppe auswählen>");
		gids = { "" };
		FXTextField* gid = fields.back().edit;
		for (auto& r : rows) {
			groups->appendItem((ldifFirst(r, "cn") + " (" + ldifFirst(r, "gidNumber") + ")").c_str());
			gids.push_back(ldifFirst(r, "gidNumber"));
			if (gids.back() == gid->getText().text()) groups->setCurrentItem(groups->getNumItems() - 1);
		}
		groups->setNumVisible(std::min(groups->getNumItems(), 12));
		if (!readable) groups->disable();
		picker.f = [this, gid] { const int i = groups->getCurrentItem(); if (i > 0) gid->setText(gids[i].c_str()); };
	}

	static std::string value(const Field& f) { return f.edit->getText().text(); }
public:
	void build(FXWindow* dialog, FXTabBook* tabs, const std::string& baseDn,
	           const std::string& objectDn, bool isGroup) {
		owner = dialog; base = baseDn; dn = objectDn; group = isGroup;
		new FXTabItem(tabs, "UNIX-Attribute", NULL);
		auto* page = new FXVerticalFrame(tabs, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y,
		                                0,0,0,0, 12,12,12,12, 0,6);
		new FXLabel(page, group ? "Damit UNIX-Rechner diese Gruppe verwenden können, braucht sie eine\nGruppenkennung (GID)."
		                        : "Damit sich dieser Benutzer an UNIX-Rechnern anmelden kann, braucht er eine\nBenutzerkennung (UID) und eine primäre UNIX-Gruppe.", NULL, JUSTIFY_LEFT);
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
		if (!group) field("&UID:", "uidNumber", true, false);
		if (!group) {
			field("Anmelde&shell:", "loginShell", false, true);
			field("&Basisverzeichnis:", "unixHomeDirectory", false, true);
		}
		field(group ? "&GID (Gruppenkennung):" : "&Primäre Gruppe (GID):", "gidNumber", true, false);
		if (!group) {
			groupChoice(page);
			field("GE&COS:", "gecos", false, false);
		}
		new FXHorizontalSeparator(page, SEPARATOR_GROOVE | LAYOUT_FILL_X);
		new FXLabel(page, "Ein leeres Feld entfernt den Wert. Der Besitz vorhandener Dateien ändert sich nicht.", NULL, JUSTIFY_LEFT);
		if (!readable) new FXLabel(page, "Die Werte ließen sich nicht lesen und sind deshalb gesperrt.", NULL, JUSTIFY_LEFT);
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
		if (changeExistingId && ice2kui::question(owner, MBOX_YES_NO, "UNIX-Attribute",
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
