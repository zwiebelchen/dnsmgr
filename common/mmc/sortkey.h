// sortkey.h -- Vergleich zweier Listenspalten, wie man ihn erwartet:
// Zahlen nach Wert (9 vor 10), IP-Adressen Teil für Teil, Datumsangaben
// (TT.MM.JJJJ) nach Jahr/Monat/Tag, Text ohne Groß-/Kleinschreibung und mit
// Umlauten neben ihrem Grundbuchstaben (DIN 5007-1).
#pragma once

#include <string>

namespace mmc {

inline bool isDigit(char c) { return c >= '0' && c <= '9'; }

// "31.12.2026" (auch gefolgt von einer Uhrzeit) -> "2026.12.31..."; alles
// andere unverändert.
inline std::string dateKey(const std::string& s) {
	if (s.size() < 10 || s[2] != '.' || s[5] != '.' || (s.size() > 10 && s[10] != ' ' && s[10] != ',')) return s;
	for (int i : { 0, 1, 3, 4, 6, 7, 8, 9 }) if (!isDigit(s[i])) return s;
	return s.substr(6, 4) + "." + s.substr(3, 2) + "." + s.substr(0, 2) + s.substr(10);
}

inline std::string foldKey(const std::string& s) {
	std::string out;
	for (size_t i = 0; i < s.size(); i++) {
		unsigned char c = (unsigned char)s[i];
		if (c == 0xC3 && i + 1 < s.size()) {
			unsigned char d = (unsigned char)s[++i];
			switch (d) {
			case 0x84: case 0xA4: out += 'a'; break;
			case 0x96: case 0xB6: out += 'o'; break;
			case 0x9C: case 0xBC: out += 'u'; break;
			case 0x9F: out += "ss"; break;
			default: out += (char)c; out += (char)d;
			}
		} else out += (c >= 'A' && c <= 'Z') ? (char)(c + 32) : (char)c;
	}
	return out;
}

// <0, 0, >0. Leere Felder stehen vorn, wie in der Listenansicht von Windows.
inline int compareText(const std::string& left, const std::string& right) {
	const std::string a = foldKey(dateKey(left)), b = foldKey(dateKey(right));
	size_t i = 0, j = 0;
	while (i < a.size() && j < b.size()) {
		if (isDigit(a[i]) && isDigit(b[j])) {
			while (i < a.size() && a[i] == '0') i++;
			while (j < b.size() && b[j] == '0') j++;
			size_t si = i, sj = j;
			while (i < a.size() && isDigit(a[i])) i++;
			while (j < b.size() && isDigit(b[j])) j++;
			if (i - si != j - sj) return i - si < j - sj ? -1 : 1;
			int c = a.compare(si, i - si, b, sj, j - sj);
			if (c) return c;
		} else {
			unsigned char x = (unsigned char)a[i++], y = (unsigned char)b[j++];
			if (x != y) return x < y ? -1 : 1;
		}
	}
	if (i < a.size()) return 1;
	if (j < b.size()) return -1;
	return 0;
}

} // namespace mmc
