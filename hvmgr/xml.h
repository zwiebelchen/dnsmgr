// xml.h -- kleiner XML-Baum zum Lesen, Ändern und Zurückschreiben
//
// Unbekannte Elemente bleiben erhalten: Wer einen virtuellen Computer mit
// virt-manager eingerichtet hat, verliert beim Ändern hier nichts.
#pragma once

#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace xml {

struct Node {
	std::string name;                 // leer: Text
	std::string text;
	std::vector<std::pair<std::string, std::string> > attrs;
	std::vector<Node> kids;

	std::string attr(const std::string& k) const { for (auto& a : attrs) if (a.first == k) return a.second; return ""; }
	void set(const std::string& k, const std::string& v) { for (auto& a : attrs) if (a.first == k) { a.second = v; return; } attrs.emplace_back(k, v); }
	void unset(const std::string& k) { for (size_t i = 0; i < attrs.size(); i++) if (attrs[i].first == k) { attrs.erase(attrs.begin() + i); return; } }
	const Node* find(const std::string& n) const { for (auto& c : kids) if (c.name == n) return &c; return NULL; }
	Node* find(const std::string& n) { for (auto& c : kids) if (c.name == n) return &c; return NULL; }
	Node& get(const std::string& n) { if (Node* c = find(n)) return *c; return add(n); }       // legt an, was fehlt
	Node& add(const std::string& n) { Node c; c.name = n; kids.push_back(c); return kids.back(); }
	void drop(const std::string& n) { for (size_t i = kids.size(); i-- > 0; ) if (kids[i].name == n) kids.erase(kids.begin() + i); }
	std::string value() const { std::string s; for (auto& c : kids) if (c.name.empty()) s += c.text; return s; }
	std::string value(const std::string& n) const { const Node* c = find(n); return c ? c->value() : ""; }
	std::string attr(const std::string& n, const std::string& k) const { const Node* c = find(n); return c ? c->attr(k) : ""; }
	Node& setText(const std::string& t) { kids.clear(); if (!t.empty()) { Node c; c.text = t; kids.push_back(c); } return *this; }
};

inline std::string escape(const std::string& s) {
	std::string o;
	for (char c : s) switch (c) {
	case '&': o += "&amp;"; break;
	case '<': o += "&lt;"; break;
	case '>': o += "&gt;"; break;
	case '\'': o += "&apos;"; break;
	case '"': o += "&quot;"; break;
	default: if ((unsigned char)c >= 32 || c == '\n' || c == '\t') o += c;
	}
	return o;
}

inline std::string unescape(const std::string& s) {
	std::string o;
	for (size_t i = 0; i < s.size(); i++) {
		const size_t e = s[i] == '&' ? s.find(';', i) : std::string::npos;
		if (e == std::string::npos) { o += s[i]; continue; }
		const std::string n = s.substr(i + 1, e - i - 1);
		if (n == "amp") o += '&'; else if (n == "lt") o += '<'; else if (n == "gt") o += '>'; else if (n == "quot") o += '"'; else if (n == "apos") o += '\'';
		else if (n.size() > 1 && n[0] == '#') {
			const unsigned long u = n[1] == 'x' ? strtoul(n.c_str() + 2, NULL, 16) : strtoul(n.c_str() + 1, NULL, 10);
			if (u < 0x80) o += (char)u;
			else if (u < 0x800) { o += (char)(0xC0 | u >> 6); o += (char)(0x80 | (u & 63)); }
			else if (u < 0x10000) { o += (char)(0xE0 | u >> 12); o += (char)(0x80 | (u >> 6 & 63)); o += (char)(0x80 | (u & 63)); }
			else { o += (char)(0xF0 | u >> 18); o += (char)(0x80 | (u >> 12 & 63)); o += (char)(0x80 | (u >> 6 & 63)); o += (char)(0x80 | (u & 63)); }
		} else { o += s[i]; continue; }
		i = e;
	}
	return o;
}

class Parser {
	const std::string& s;
	size_t p = 0;
	int depth = 0;
	static bool space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
	void blanks() { while (p < s.size() && space(s[p])) p++; }
	bool skip(const char* open, const char* close) {
		if (s.compare(p, std::string(open).size(), open) != 0) return false;
		const size_t e = s.find(close, p);
		p = e == std::string::npos ? s.size() : e + std::string(close).size();
		return true;
	}
	std::string word() { const size_t b = p; while (p < s.size() && !space(s[p]) && s[p] != '=' && s[p] != '>' && s[p] != '/') p++; return s.substr(b, p - b); }
	bool element(Node& n) {
		if (p >= s.size() || s[p] != '<' || ++depth > 100) return false;
		p++;
		n.name = word();
		if (n.name.empty()) return false;
		for (;;) {
			blanks();
			if (p >= s.size()) return false;
			if (s[p] == '>') { p++; break; }
			if (s[p] == '/') { if (s.compare(p, 2, "/>") != 0) return false; p += 2; depth--; return true; }
			const std::string k = word();
			blanks();
			if (k.empty() || p >= s.size() || s[p] != '=') return false;
			p++;
			blanks();
			if (p >= s.size() || (s[p] != '"' && s[p] != '\'')) return false;
			const size_t e = s.find(s[p], p + 1);
			if (e == std::string::npos) return false;
			n.attrs.emplace_back(k, unescape(s.substr(p + 1, e - p - 1)));
			p = e + 1;
		}
		for (;;) {
			const size_t b = p;
			p = s.find('<', p);
			if (p == std::string::npos) return false;
			const std::string t = s.substr(b, p - b);
			if (t.find_first_not_of(" \t\r\n") != std::string::npos) { Node c; c.text = unescape(t); n.kids.push_back(c); }
			if (skip("<!--", "-->")) continue;
			if (s.compare(p, 2, "</") == 0) {
				p += 2;
				const std::string e = word();
				blanks();
				if (e != n.name || p >= s.size() || s[p] != '>') return false;
				p++;
				depth--;
				return true;
			}
			Node c;
			if (!element(c)) return false;
			n.kids.push_back(c);
		}
	}
public:
	explicit Parser(const std::string& text) : s(text) {}
	// Liest das nächste Element; davor stehende Kommentare und <?...?> zählen nicht
	bool next(Node& n) {
		n = Node();
		for (;;) {
			p = s.find('<', p);
			if (p == std::string::npos) return false;
			if (skip("<!--", "-->") || skip("<?", "?>") || skip("<!", ">")) continue;
			depth = 0;
			return element(n);
		}
	}
};

inline bool parse(const std::string& text, Node& n) { return Parser(text).next(n); }

inline std::string dump(const Node& n, int level = 0) {
	const std::string in(level * 2, ' ');
	std::string o = in + "<" + n.name;
	for (auto& a : n.attrs) o += " " + a.first + "='" + escape(a.second) + "'";
	if (n.kids.empty()) return o + "/>\n";
	o += ">";
	bool block = true;
	for (auto& c : n.kids) if (c.name.empty()) block = false;
	if (block) o += "\n";
	for (auto& c : n.kids) if (c.name.empty()) o += escape(c.text); else { const std::string d = dump(c, block ? level + 1 : 0); o += block ? d : d.substr(0, d.size() - 1); }
	return o + (block ? in : "") + "</" + n.name + ">\n";
}

} // namespace xml
