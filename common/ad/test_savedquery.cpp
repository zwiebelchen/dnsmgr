// g++ -std=c++17 -o test_savedquery test_savedquery.cpp && ./test_savedquery
#include "savedquery.h"
#include <iostream>
using namespace savedquery;
static int n = 0, bad = 0;
#define OK(x) do { n++; if (!(x)) { bad++; std::cout << "FEHLER Zeile " << __LINE__ << ": " #x "\n"; } } while (0)
int main() {
	Form f; f.nameOp = STARTS; f.name = "Be(r\\g"; f.descOp = ABSENT; f.disabled = true; f.days = 90;
	Query q; q.folder = "Alt/Tief\ter"; q.name = "Gesperrt"; q.description = "a\\b\nc"; q.base = "OU=X,DC=a"; q.recursive = false;
	q.filter = buildFilter(f); q.form = renderForm(f);
	OK(q.filter.find("(name=Be\\28r\\5cg*)(!(description=*))") != std::string::npos && validFilter(q.filter));
	Store s; s.queries.push_back(q); s.folders.push_back("Leer");
	Store t = parse(render(s));
	OK(t.queries.size() == 1 && t.hasFolder("Leer") && t.hasFolder("Alt") && t.hasFolder("Alt/Tief\ter"));
	Query* r = t.find("Alt/Tief\ter", "Gesperrt");
	OK(r && r->description == q.description && r->base == q.base && !r->recursive && r->filter == q.filter && r->form == q.form);
	Form g = parseForm(*r);
	OK(g.kind == USERS && g.nameOp == STARTS && g.name == f.name && g.descOp == ABSENT && g.disabled && !g.neverExpires && g.days == 90);
	r->filter = "(cn=x)"; OK(parseForm(*r).kind == CUSTOM && parseForm(*r).custom == "(cn=x)");
	OK(expand("(a<=%TAGE1%)(b<=%TAGE0%)", 86400) == "(a<=116444736000000000)(b<=116445600000000000)");
	renameFolder(t, "Alt", "Neu"); OK(t.hasFolder("Neu/Tief\ter") && t.find("Neu/Tief\ter", "Gesperrt") && !t.hasFolder("Alt"));
	OK(t.taken("Neu", "Tief\ter") && !t.taken("", "Tief"));
	removeFolder(t, "Neu"); OK(t.queries.empty() && t.folders.size() == 1);
	OK(!validFilter("(a=b)(c=d)") && !validFilter("a=b") && validFilter("(cn=\\29)"));
	OK(parse("Q\tx\nmüll\nF\t\n").queries.empty());
	std::cout << n - bad << " von " << n << " Prüfungen bestanden\n";
	return bad != 0;
}
