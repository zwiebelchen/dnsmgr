#!/bin/sh
# extract-msgina.sh -- holt die Banner aus einer msgina.dll von
# Windows 2000 und legt sie für ice2k-logon ab.
#
# Aufruf:  extract-msgina.sh /pfad/zu/msgina.dll [ZIELORDNER]
#          (Vorgabe für ZIELORDNER: /usr/share/ice2k-logon/msgina)
#
# Die DLL selbst gehört nicht ins Repository; dieses Skript zieht nur die
# Bitmaps heraus. Danach zeigt es alle Bitmaps mit ihrer Größe an und
# schlägt passende Zeilen für /etc/lightdm/ice2k-logon.conf vor.
#
# Braucht: wrestool (Paket icoutils), python3 und ImageMagick (convert,
# identify). Abgelegt wird als PNG: FOX 1.6 kann RLE-komprimierte BMPs
# nicht sicher lesen.

set -e

DLL="$1"
DEST="${2:-/usr/share/ice2k-logon/msgina}"

if [ -z "$DLL" ] || [ ! -r "$DLL" ]; then
	echo "Aufruf: $0 /pfad/zu/msgina.dll [ZIELORDNER]" >&2
	exit 1
fi
command -v wrestool >/dev/null || { echo "wrestool fehlt (apt install icoutils)" >&2; exit 1; }
command -v python3 >/dev/null || { echo "python3 fehlt" >&2; exit 1; }
command -v convert >/dev/null || { echo "convert fehlt (apt install imagemagick)" >&2; exit 1; }

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

# Ressourcentyp 2 = RT_BITMAP. --raw liefert die DIB ohne Dateikopf.
wrestool -x --raw -t 2 -o "$TMP" "$DLL"

mkdir -p "$DEST"

# Jeder DIB einen BMP-Dateikopf voranstellen (14 Byte: "BM", Größe,
# reserviert, Offset der Pixeldaten hinter Kopf und Farbtabelle) und als
# PNG ablegen.
python3 - "$TMP" "$TMP/bmp" <<'PYEOF'
import os, re, struct, sys
src, dst = sys.argv[1], sys.argv[2]
os.makedirs(dst, exist_ok=True)
for name in sorted(os.listdir(src)):
	path = os.path.join(src, name)
	if not os.path.isfile(path):
		continue
	data = open(path, 'rb').read()
	if data[:2] == b'BM':
		bmp = data
	else:
		hsize, = struct.unpack_from('<I', data, 0)
		if hsize == 12:            # BITMAPCOREHEADER
			bits, = struct.unpack_from('<H', data, 10)
			colors = (1 << bits) if bits <= 8 else 0
			entry = 3
		else:                      # BITMAPINFOHEADER und Nachfolger
			bits, = struct.unpack_from('<H', data, 14)
			comp, = struct.unpack_from('<I', data, 16)
			used, = struct.unpack_from('<I', data, 32)
			colors = used if used else ((1 << bits) if bits <= 8 else 0)
			entry = 4
			if comp == 3 and hsize == 40:   # BI_BITFIELDS: drei Masken
				hsize += 12
		off = 14 + hsize + colors * entry
		bmp = b'BM' + struct.pack('<IHHI', 14 + len(data), 0, 0, off) + data
	m = re.search(r'_(\d+)\.[^.]*$', name)
	out = 'msgina_%s.bmp' % (m.group(1) if m else os.path.splitext(name)[0])
	open(os.path.join(dst, out), 'wb').write(bmp)
PYEOF

for f in "$TMP"/bmp/*.bmp; do
	b=$(basename "$f" .bmp)
	convert "$f" "$DEST/$b.png"
done

echo "Bitmaps in $DEST:"
for f in "$DEST"/msgina_*.png; do
	printf '  %-40s %s\n' "$(basename "$f")" "$(identify -format '%wx%h' "$f" 2>/dev/null)"
done

# Vorschlag: Bitmaps mit mindestens 400 Pixel Breite sind Banner; die
# höheren sind die Anmeldebanner mit Unterzeile, niedrigere die kurzen
# für "Windows herunterfahren", ganz flache (unter 10 Pixel) das Farbband.
echo
echo "Vorschlag für /etc/lightdm/ice2k-logon.conf (Abschnitt [greeter]),"
echo "bei mehreren Ausgaben (Professional, Server, ...) die passende wählen:"
for f in "$DEST"/msgina_*.png; do
	wh=$(identify -format '%w %h' "$f" 2>/dev/null) || continue
	w=${wh% *}; h=${wh#* }
	if [ "$w" -ge 400 ] && [ "$h" -lt 10 ]; then echo "  band=$f"
	elif [ "$w" -ge 400 ] && [ "$h" -ge 80 ]; then echo "  banner=$f        (${w}x${h})"
	elif [ "$w" -ge 400 ]; then echo "  banner-short=$f  (${w}x${h})"
	fi
done
