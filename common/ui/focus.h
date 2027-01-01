// focus.h -- Tastaturfokus zwischen Fenstern dem Fenstermanager überlassen.
//
// FOX 1.6 ruft XSetInputFocus mit CurrentTime auf, sobald ein Element eines
// Fensters zum ersten Mal den Fokus bekommt, auch wenn das Fenster ihn schon
// hat. IceWM gibt ihn kurz danach einem neuen Dialog, aber mit dem etwas
// älteren Zeitpunkt des letzten Ereignisses. Der X-Server verwirft das. Der
// Dialog sah dann aktiv aus, nahm aber keine Tastatureingaben an.
//
// Die Funktion hier liegt im Programm und geht der aus libX11 vor. Läuft ein
// Fenstermanager, tut sie nichts: Er gibt neuen Fenstern den Fokus und nach
// dem Schließen dem Besitzer zurück. Ohne Fenstermanager bleibt alles beim Alten.
#ifndef ICE2K_UI_FOCUS_H
#define ICE2K_UI_FOCUS_H

#include <dlfcn.h>

extern "C" {
// asm-Name statt echtem Namen, damit sich das nicht mit Xlib.h beißt
int ice2k_XSetInputFocus(void* display, unsigned long window, int revert, unsigned long time) __asm__("XSetInputFocus");

__attribute__((weak, used, visibility("default")))
int ice2k_XSetInputFocus(void* display, unsigned long window, int revert, unsigned long time) {
	typedef int (*SetFocus)(void*, unsigned long, int, unsigned long);
	typedef unsigned long (*InternAtom)(void*, const char*, int);
	typedef unsigned long (*DefaultRoot)(void*);
	typedef int (*GetProperty)(void*, unsigned long, unsigned long, long, long, int, unsigned long, unsigned long*, int*, unsigned long*, unsigned long*, unsigned char**);
	typedef int (*Free)(void*);
	static const SetFocus setFocus = (SetFocus)dlsym(RTLD_NEXT, "XSetInputFocus");
	static const InternAtom internAtom = (InternAtom)dlsym(RTLD_NEXT, "XInternAtom");
	static const DefaultRoot defaultRoot = (DefaultRoot)dlsym(RTLD_NEXT, "XDefaultRootWindow");
	static const GetProperty getProperty = (GetProperty)dlsym(RTLD_NEXT, "XGetWindowProperty");
	static const Free xfree = (Free)dlsym(RTLD_NEXT, "XFree");
	if (internAtom && defaultRoot && getProperty && xfree) {
		unsigned long type = 0, n = 0, after = 0;
		int format = 0;
		unsigned char* data = 0;
		const unsigned long check = internAtom(display, "_NET_SUPPORTING_WM_CHECK", 0);
		if (getProperty(display, defaultRoot(display), check, 0, 1, 0, 0, &type, &format, &n, &after, &data) == 0) {
			if (data) xfree(data);
			if (type && n) return 1;
		}
	}
	return setFocus ? setFocus(display, window, revert, time) : 0;
}
}
#endif
