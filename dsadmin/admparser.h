// admparser.h
//
// Parser fuer klassische Gruppenrichtlinien-Vorlagen (.adm-Dateien),
// wie sie Windows 2000/XP/2003 verwenden (nicht das spaetere ADMX/ADML-
// Format). Reine Datenstrukturen + Parser, keine GUI-Abhaengigkeiten --
// der GUI-Editor in dsadmin baut den Richtlinienbaum aus dem Ergebnis.
//
// Abgedeckte Grammatik (Kernumfang, wie er in system.adm/inetres.adm/
// conf.adm/wuau.adm tatsaechlich vorkommt):
//   CLASS MACHINE|USER
//   CATEGORY !!ref ... END CATEGORY   (beliebig verschachtelt)
//   POLICY !!ref ... END POLICY
//     KEYNAME "..."
//     EXPLAIN !!ref | EXPLAIN "..."
//     VALUENAME "..." / VALUEON .. / VALUEOFF ..
//     PART !!ref TYP ... END PART
//       (TYP: CHECKBOX, EDITTEXT, NUMERIC, DROPDOWNLIST, COMBOBOX, TEXT, LISTBOX)
//       VALUENAME, DEFAULT, MIN, MAX, MAXLEN, REQUIRED, SPIN
//       ITEMLIST ... END ITEMLIST  (fuer DROPDOWNLIST/COMBOBOX)
//         NAME !!ref VALUE NUMERIC|"..." n
//   [strings] Abschnitt: key=Wert  (fuer !!ref-Aufloesung)
//
//       ACTIONLISTON/ACTIONLISTOFF/ACTIONLIST, TXTCONVERT, EXPANDABLETEXT,
//       SUGGESTIONS, ADDITIVE, EXPLICITVALUE, VALUEPREFIX
//   #if version OP n ... #else ... #endif  (ausgewertet wie Windows XP/2003)
//
// SUPPORTED wird überlesen.

#ifndef ADMPARSER_H
#define ADMPARSER_H

#include <string>
#include <vector>
#include <map>
#include <memory>

enum AdmPartType {
	ADMPART_CHECKBOX,
	ADMPART_EDITTEXT,
	ADMPART_NUMERIC,
	ADMPART_DROPDOWNLIST,
	ADMPART_COMBOBOX,
	ADMPART_TEXT,
	ADMPART_LISTBOX,
	ADMPART_UNKNOWN
};

// Ein Registrierungswert: REG_DWORD, REG_SZ oder "Wert löschen".
struct AdmValue {
	std::string text;
	bool numeric = false;
	bool del = false;
};
inline AdmValue admNumber(const char* n) { AdmValue v; v.text = n; v.numeric = true; return v; }
inline AdmValue admDelete() { AdmValue v; v.del = true; return v; }
struct AdmAction { std::string keyname, valuename; AdmValue value; };

struct AdmItem {
	std::string label;      // aufgeloester Anzeigename (aus !!ref oder woertlich)
	std::string value;      // Wert als String (auch fuer NUMERIC -- Anzeige/Registry als Text)
	bool isNumeric = false;
	bool isDelete = false;
	std::vector<AdmAction> actions;
};

struct AdmPart {
	std::string label;
	AdmPartType type = ADMPART_UNKNOWN;
	std::string valuename;      // Registry-Wertname (falls abweichend von der Policy-eigenen VALUENAME)
	std::string defaultValue;
	bool hasDefault = false;
	long minValue = 0, maxValue = 0;
	bool hasMinMax = false;
	int maxLen = 0;
	std::vector<AdmItem> items; // fuer DROPDOWNLIST/COMBOBOX
	std::string keyname;        // eigener Schluessel, sonst leer
	bool required = false, txtConvert = false, expandable = false;
	AdmValue on = admNumber("1"), off = admNumber("0"); // CHECKBOX
	std::vector<AdmAction> actionsOn, actionsOff;       // CHECKBOX
	bool additive = false, explicitValue = false, hasPrefix = false; // LISTBOX
	std::string valuePrefix;
};

struct AdmPolicy {
	std::string label;          // aufgeloester Anzeigename
	std::string explainText;    // aufgeloester Erklaerungstext
	std::string keyname;        // eigener Schluessel (falls von der Kategorie abweichend), sonst leer
	std::string valuename;      // fuer einfache An/Aus-Richtlinien ohne PART
	AdmValue on = admNumber("1"), off = admDelete();
	std::vector<AdmAction> actionsOn, actionsOff;
	std::vector<AdmPart> parts;
};

struct AdmCategory {
	std::string label;
	std::string keyname;
	std::vector<AdmCategory> subCategories;
	std::vector<AdmPolicy> policies;
};

struct AdmClass {
	std::string classType; // "MACHINE" oder "USER"
	std::vector<AdmCategory> topCategories;
};

struct AdmFile {
	std::vector<AdmClass> classes;
	std::string parseError; // leer, wenn erfolgreich geparst
};

// Parst eine .adm-Datei (bereits eingelesener Inhalt als String, damit
// der Aufrufer frei waehlen kann, ob root-Leserechte noetig sind).
AdmFile parseAdmContent(const std::string& content);

// Bequemlichkeitsfunktion: liest die Datei direkt (fuer unprivilegiert
// lesbare Pfade, z.B. unser eigenes ADM_DIR).
AdmFile parseAdmFile(const std::string& path);

// Wandelt den Rohinhalt einer ADM-Datei nach UTF-8 (erkennt UTF-16LE/BE
// mit und ohne Bytereihenfolge-Markierung). Oeffentlich fuer die Tests.
std::string admToUtf8(const std::string& raw);

#endif
