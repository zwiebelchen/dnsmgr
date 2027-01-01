// Was ADM-Richtlinien schreiben und zurücklesen (admvalues.h).
#include "admvalues.h"
#include <cstdio>
static int bad = 0;
#define CHECK(x) do { if (!(x)) { printf("FEHLER Zeile %d: %s\n", __LINE__, #x); bad++; } } while (0)
using namespace admvalues;

static const char* ADM = R"(
CLASS USER
#if version <= 2
CATEGORY "Alt"
END CATEGORY
#endif
CATEGORY "C"
  KEYNAME "Software\Policies\C"
  POLICY "Nur Name"
    VALUENAME "A"
  END POLICY
  POLICY "Text"
    VALUENAME "B" VALUEON "1" VALUEOFF "0"
  END POLICY
  POLICY "Zahl als Text"
    PART "Sekunden" NUMERIC REQUIRED TXTCONVERT MIN 0 MAX 900 DEFAULT 600 VALUENAME "T" END PART
  END POLICY
  POLICY "Aktionen"
    ACTIONLISTON
      VALUENAME "X" VALUE NUMERIC 255
      KEYNAME "Software\Policies\D" VALUENAME "Y" VALUE DELETE
    END ACTIONLISTON
    ACTIONLISTOFF VALUENAME "X" VALUE NUMERIC 149 END ACTIONLISTOFF
  END POLICY
  POLICY "Liste"
    VALUENAME "RestrictRun"
    PART "Programme" LISTBOX KEYNAME "Software\Policies\C\RestrictRun" VALUEPREFIX "" END PART
  END POLICY
  POLICY "Auswahl"
    PART "P" DROPDOWNLIST KEYNAME "Software\Policies\E" VALUENAME "Z"
      ITEMLIST
        NAME "eins" VALUE NUMERIC 1 DEFAULT ACTIONLIST VALUENAME "Z2" VALUE "a" END ACTIONLIST
        NAME "zwei" VALUE "zwei"
      END ITEMLIST
    END PART
    PART "K" CHECKBOX DEFCHECKED VALUENAME "K" END PART
    PART "V" COMBOBOX VALUENAME "V" SUGGESTIONS "s1" "s2" END SUGGESTIONS END PART
  END POLICY
  POLICY !!Letzte
    VALUENAME "L"
    EXPLAIN !!E
  END POLICY
END CATEGORY
[strings]
Letzte="Letzte"
E="a; b"
)";

static RegLookup look(const std::vector<RegPolEntry>& v) {
	RegLookup l;
	for (auto& e : parseRegPolBytes(buildRegPolFile(v)).entries) l.values[{ low(e.key), low(e.valuename) }] = e;
	return l;
}

int main() {
	AdmFile f = parseAdmContent(ADM);
	CHECK(f.classes.size() == 1 && f.classes[0].topCategories.size() == 1);
	auto& p = f.classes[0].topCategories[0].policies;
	const std::string K = "Software\\Policies\\C";
	CHECK(p.size() == 7);
	if (p.size() != 7) return 1;
	CHECK(p[6].label == "Letzte" && p[6].explainText == "a; b");

	const std::vector<std::vector<std::string>> val = { {}, {}, { "600" }, {}, { "calc.exe\nnotepad.exe" }, { "1", "0", "frei" }, {} };
	for (size_t i = 0; i < p.size(); i++) {
		std::vector<RegPolEntry> v = { makeRegDwordEntry(K, "Fremd", 7) };
		CHECK(state(p[i], K, look(v)) == POLSTATE_NOT_CONFIGURED);
		apply(v, p[i], K, POLSTATE_ENABLED, val[i]);
		RegLookup l = look(v);
		CHECK(state(p[i], K, l) == POLSTATE_ENABLED);
		for (size_t j = 0; j < val[i].size(); j++) CHECK(partValue(p[i], p[i].parts[j], K, l) == val[i][j]);
		const size_t n = v.size();
		apply(v, p[i], K, POLSTATE_ENABLED, val[i]);
		CHECK(v.size() == n);
		apply(v, p[i], K, POLSTATE_DISABLED, {});
		CHECK(state(p[i], K, look(v)) == POLSTATE_DISABLED);
		apply(v, p[i], K, POLSTATE_NOT_CONFIGURED, {});
		CHECK(v.size() == 1 && v[0].valuename == "Fremd");
	}
	std::vector<RegPolEntry> v;
	for (size_t i = 0; i < p.size(); i++) apply(v, p[i], K, POLSTATE_ENABLED, val[i]);
	RegLookup l = look(v);
	auto type = [&](const char* k, const char* n) { auto* e = find(l, k, n); return e ? (int)e->type : -1; };
	CHECK(type("Software\\Policies\\C", "A") == REG_TYPE_DWORD && type("Software\\Policies\\C", "B") == REG_TYPE_SZ);
	CHECK(type("Software\\Policies\\C", "T") == REG_TYPE_SZ && text(*find(l, K, "T")) == "600");
	CHECK(text(*find(l, K, "X")) == "255" && find(l, "Software\\Policies\\D", "**del.Y"));
	CHECK(find(l, K + "\\RestrictRun", "**delvals.") && text(*find(l, K + "\\RestrictRun", "2")) == "notepad.exe" && text(*find(l, K, "RestrictRun")) == "1");
	CHECK(type("Software\\Policies\\E", "Z") == REG_TYPE_DWORD && text(*find(l, K, "Z2")) == "a");
	if (!bad) printf("admvalues: alles in Ordnung\n");
	return bad != 0;
}
