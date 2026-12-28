// hvparts.h -- Kleinteile, die alle Dialoge des Hyper-V-Managers benutzen
#pragma once

#include <FXPNGIcon.h>
#include <map>
#include "hvdialogs.h"
#include "../common/ui/dlg.h"

using namespace ice2kui;

inline FXIcon* icon(FXApp* a, const unsigned char* data) {
	static std::map<const unsigned char*, FXIcon*> all;
	FXIcon*& i = all[data];
	if (!i) { i = new FXPNGIcon(a, data, 0, IMAGE_NEAREST); i->create(); }
	return i;
}

inline void fail(FXWindow* w, const std::string& head, const std::string& why) { ice2kui::error(w, MBOX_OK, TITLE, "%s\n\n%s", head.c_str(), why.c_str()); }
inline FXLabel* wrapped(FXComposite* p, const FXString& t) { return new FXLabel(p, t, NULL, JUSTIFY_LEFT | LAYOUT_FILL_X, 0,0,0,0, 0,0,1,1); }
// "Zusammenfassung": Bezeichnung und Wert in zwei Spalten
inline mmc::List* summary(FXComposite* p) { return listBox(p, 0, { { "Eigenschaft", 150 }, { "Wert", 290 } }); }
inline std::string gb(double b) {
	char t[40];
	if (b >= 1099511627776.0) snprintf(t, sizeof t, "%.1f TB", b / 1099511627776.0); else if (b < 1073741824.0) snprintf(t, sizeof t, "%.0f MB", b / 1048576.0); else snprintf(t, sizeof t, b < 10737418240.0 ? "%.1f GB" : "%.0f GB", b / 1073741824.0);
	for (char* c = t; *c; c++) if (*c == '.') *c = ',';
	return t;
}

