// overlay.h -- Symbol mit rotem Kreuz unten rechts, wie das Original
// abgeschaltete Objekte kennzeichnet (Konten, DHCP-Bereiche).
#pragma once

#include <fx.h>
#include <FXPNGIcon.h>
#include <map>

namespace mmc {

inline FXIcon* disabledIcon(FXApp* app, const unsigned char* png) {
	static std::map<const unsigned char*, FXIcon*> cache;
	auto it = cache.find(png);
	if (it != cache.end()) return it->second;
	FXIcon* ic = new FXPNGIcon(app, png, 0, IMAGE_KEEP | IMAGE_NEAREST);
	const FXint w = ic->getWidth(), h = ic->getHeight();
	auto dot = [&](FXint x, FXint y, FXColor c) { if (x >= 0 && y >= 0 && x < w && y < h) ic->setPixel(x, y, c); };
	for (FXint y = 0; y < 9; y++) for (FXint x = 0; x < 9; x++) {
		const FXint dx = x - 4, dy = y - 4;
		if (dx * dx + dy * dy <= 18) dot(w - 9 + x, h - 9 + y, FXRGB(208, 0, 0));
	}
	for (FXint i = -2; i <= 2; i++) {
		dot(w - 5 + i, h - 5 + i, FXRGB(255, 255, 255));
		dot(w - 5 + i, h - 5 - i, FXRGB(255, 255, 255));
	}
	ic->create();
	cache[png] = ic;
	return ic;
}

} // namespace mmc
