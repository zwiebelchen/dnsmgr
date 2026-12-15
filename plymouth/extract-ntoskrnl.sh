#!/bin/sh
# extract-ntoskrnl.sh -- holt die Startbildschirme aus einer ntoskrnl.exe
# von Windows 2000 und legt sie als PNG ab.
#
# Aufruf:  extract-ntoskrnl.sh /pfad/zu/ntoskrnl.exe [ZIELORDNER]
#          (Vorgabe für ZIELORDNER: res/ntoskrnl neben diesem Skript)
#
# Die EXE selbst gehört nicht ins Repository; dieses Skript zieht nur die
# Bitmaps (Ressourcentyp 2) heraus. In der deutschen ntoskrnl.exe von
# Windows 2000 SP4 sind das:
#
#    1  Startbildschirm Professional (640x480)
#    2  "Ruhezustand..."
#    3  "Sie können den Computer jetzt ausschalten."
#    4  Startbildschirm Serverfamilie, Copyright 1985-1999
#    5, 6, 10   kleine Logos (Professional, Server, Windows Powered)
#    7, 8, 11   Banner (Professional, Server, Windows Powered)
#    9  Startbildschirm "Windows Powered"
#   12  Startbildschirm Serverfamilie, Copyright 1985-2000
#
# Abgelegt wird als PNG mit der Original-Palette (16 Farben, gleiche
# Reihenfolge): mkassets.py nimmt die Farbe des Fortschrittsbalkens wie
# der Kernel aus dem zweiten Paletteneintrag.
#
# Braucht: wrestool (Paket icoutils) und python3 mit PIL (python3-pil).

set -e

EXE="$1"
HERE=$(dirname -- "$(readlink -f -- "$0")")
DEST="${2:-$HERE/res/ntoskrnl}"

if [ -z "$EXE" ] || [ ! -r "$EXE" ]; then
	echo "Aufruf: $0 /pfad/zu/ntoskrnl.exe [ZIELORDNER]" >&2
	exit 1
fi
command -v wrestool >/dev/null || { echo "wrestool fehlt (apt install icoutils)" >&2; exit 1; }
python3 -c 'import PIL' 2>/dev/null || { echo "PIL fehlt (apt install python3-pil)" >&2; exit 1; }

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

# --raw liefert die DIB ohne Dateikopf
wrestool -x --raw -t 2 -o "$TMP" "$EXE"

mkdir -p "$DEST"
python3 - "$TMP" "$DEST" <<'PYEOF'
import io, os, re, struct, sys
from PIL import Image
src, dst = sys.argv[1], sys.argv[2]
for name in sorted(os.listdir(src)):
	path = os.path.join(src, name)
	if not os.path.isfile(path):
		continue
	data = open(path, 'rb').read()
	if data[:2] != b'BM':
		hsize, = struct.unpack_from('<I', data, 0)
		bits, = struct.unpack_from('<H', data, 14)
		used, = struct.unpack_from('<I', data, 32)
		colors = used if used else ((1 << bits) if bits <= 8 else 0)
		off = 14 + hsize + colors * 4
		data = b'BM' + struct.pack('<IHHI', 14 + len(data), 0, 0, off) + data
	im = Image.open(io.BytesIO(data))
	im.load()
	# wrestool benennt "<datei>_<typ>_<name>[_<sprache>].bmp"
	m = re.search(r'_2_(\d+)(?:_\d+)?\.[^.]*$', name)
	out = os.path.join(dst, 'ntoskrnl_%s.png' % (m.group(1) if m else os.path.splitext(name)[0]))
	im.save(out)   # Modus "P": Palette bleibt in Original-Reihenfolge
	print('  %-22s %dx%d' % (os.path.basename(out), im.size[0], im.size[1]))
PYEOF
