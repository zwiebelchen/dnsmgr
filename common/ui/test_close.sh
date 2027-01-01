#!/bin/bash
# test_close.sh PROGRAMM ... -- öffnet jedes Programm, schließt es wie ein
# Benutzer über das X und meldet Abstürze. Braucht eine X-Anzeige mit
# Fenstermanager und xdotool; ein Programm ist ein Pfad, auch mit Argumenten.
bad=0
for p in "$@"; do
	log=$(mktemp); ( cd "$(dirname "${p%% *}")" && exec ./$(basename "${p%% *}") $(echo "$p" | cut -s -d' ' -f2-) ) >"$log" 2>&1 & pid=$!
	sleep "${WARTEN:-6}"; shown=0
	# Hinweisfenster liegen über dem Hauptfenster: so lange das aktive schließen
	for i in $(seq 8); do
		kill -0 $pid 2>/dev/null || break
		w=$(xdotool getactivewindow 2>/dev/null) && [ "$(xdotool getwindowpid "$w" 2>/dev/null || echo $pid)" = $pid ] && { shown=1; python3 - "$w" <<'P'
import ctypes, sys
# WM_DELETE_WINDOW schicken, dasselbe wie ein Klick auf das X
x = ctypes.CDLL("libX11.so.6"); x.XOpenDisplay.restype = ctypes.c_void_p
x.XInternAtom.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int]; x.XInternAtom.restype = ctypes.c_ulong
class M(ctypes.Structure):
    _fields_ = [("type", ctypes.c_int), ("serial", ctypes.c_ulong), ("send", ctypes.c_int), ("d", ctypes.c_void_p), ("w", ctypes.c_ulong), ("t", ctypes.c_ulong), ("f", ctypes.c_int), ("l", ctypes.c_long * 5), ("pad", ctypes.c_long * 12)]
d = ctypes.c_void_p(x.XOpenDisplay(None)); m = M(); w = int(sys.argv[1])
m.type, m.w, m.t, m.f = 33, w, x.XInternAtom(d, b"WM_PROTOCOLS", 0), 32
m.l[0] = x.XInternAtom(d, b"WM_DELETE_WINDOW", 0)
x.XSendEvent.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_long, ctypes.c_void_p]
x.XSendEvent(d, w, 0, 0, ctypes.byref(m)); x.XSync(d, 0)
P
		}
		sleep 1
	done
	if kill -0 $pid 2>/dev/null; then kill $pid; wait $pid 2>/dev/null; echo "OFFEN   $p (ließ sich nicht schließen)"; bad=1
	else wait $pid; rc=$?
		if [ $rc -ge 128 ]; then echo "ABSTURZ $p (Signal $((rc - 128)))"; bad=1
		elif [ $shown = 0 ]; then echo "KEIN FENSTER $p (Code $rc): $(tail -n 1 "$log")"; bad=1
		else echo "ok      $p (Code $rc)"; fi
	fi
	rm -f "$log"
done
exit $bad
