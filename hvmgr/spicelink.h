// spicelink.h -- Bild, Ton und Eingaben über SPICE
//
// Eigener Baustein, damit GLib nicht mit FOX in Berührung kommt: Die
// Ereignisse holt pump() ab, das FOX regelmäßig aufruft. Den Ton spielt
// spice-client-glib selbst ab (GStreamer bzw. PulseAudio/PipeWire).
#pragma once

#include <cstdint>
#include <functional>
#include <string>

class SpiceLink {
public:
	struct Impl;
	// connect liefert für jeden Kanal eine neue Verbindung zum Anschluss (oder -1)
	SpiceLink(std::function<int()> connect, const std::string& password);
	~SpiceLink();
	void pump();                                      // Ereignisse verarbeiten
	bool ended() const;                               // Verbindung verloren
	std::string error() const;
	bool sound() const;                               // Tonkanal vorhanden

	// Bild: Größe, danach geänderte Bereiche in das Ziel (Rot im untersten Byte)
	std::function<uint32_t*(int w, int h)> resize;
	std::function<void()> changed;

	void pointer(int x, int y, int buttons);          // 1 links, 2 Mitte, 4 rechts
	void wheel(int x, int y, bool up);
	void key(unsigned scancode, bool press);          // PC-Tastennummer, erweitert: 0x100|n
private:
	Impl* d;
};
