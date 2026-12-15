#!/usr/bin/env python3
"""mkassets.py -- baut aus einem Startbildschirm der ntoskrnl.exe die
Dateien des Plymouth-Themes ice2k.

Aufruf:  mkassets.py BITMAP.png SCRIPT.in AUSGABEORDNER

Plymouth skaliert Bilder nur mit Interpolation (verwaschen). Deshalb legt
dieses Skript den Bildschirm in ganzzahligen Vergrößerungen 1x bis 4x
pixelgenau an. Das Theme füllt die Bildschirmhöhe (bzw. -breite): bei
ganzzahligem Faktor nimmt es das passende Bild unverändert, sonst das
nächstgrößere und verkleinert es -- das bleibt deutlich schärfer als
Vergrößern.

Die Lage von Farbband und Fortschrittsbalken liest das Skript aus dem
Bild selbst (sie unterscheiden sich zwischen den Ausgaben um einzelne
Pixel). Die Farbe des Balkens ist wie beim Kernel der zweite Eintrag der
Palette.

Erzeugt:
  bootscreen-N.png   Startbildschirm, N-fach
  band-N.png         Farbband (eine Umdrehung, 640 breit), N-fach
  dialog-N.png       Kennwortabfrage (Fenster im Windows-2000-Stil), N-fach
  fill.png           ein Pixel in Balkenfarbe
  bg-top.png, bg-bottom.png  ein Pixel in der Farbe über bzw. unter dem
                     Farbband (zum Verlängern bis an den Bildschirmrand)
  ice2k.script       SCRIPT.in mit eingesetzten Maßen
"""

import os
import sys

from PIL import Image, ImageDraw

SCALES = (1, 2, 3, 4)

# Kennwortabfrage, Maße bei 1x
DLG_W, DLG_H = 320, 100
DLG_TITLE_H = 18

# Windows-2000-Standardfarben
FACE = (212, 208, 200)
HILIGHT = (255, 255, 255)
LIGHT = (212, 208, 200)
SHADOW = (128, 128, 128)
DKSHADOW = (64, 64, 64)
CAPTION_L = (10, 36, 106)
CAPTION_R = (166, 202, 240)


def die(msg):
    sys.stderr.write('mkassets.py: %s\n' % msg)
    sys.exit(1)


def find_geometry(im):
    """Liefert (band_y, band_h, box_x, box_y, box_w, box_h, fill_rgb)."""
    w, h = im.size
    px = im.load()
    if (w, h) != (640, 480):
        die('kein Startbildschirm (640x480 erwartet, %dx%d)' % (w, h))

    # Unten liegt die graue Leiste: Spalte 0 hat dort durchgehend ihre Farbe.
    grey = px[0, h - 1]
    y = h - 1
    while y > 0 and px[0, y - 1] == grey:
        y -= 1
    grey_top = y

    # Darüber das Farbband: Zeilen, die nicht einfarbig sind.
    def uniform(row):
        c = px[0, row]
        return all(px[x, row] == c for x in range(w))
    y = grey_top - 1
    while y > 0 and not uniform(y - 1):
        y -= 1
    band_y, band_h = y, grey_top - y
    if not 2 <= band_h <= 40:
        die('Farbband nicht gefunden (Höhe %d)' % band_h)

    # Rahmen des Fortschrittsbalkens: in der grauen Leiste die Zeilen mit
    # einem langen Lauf in anderer Farbe (obere und untere Kante).
    edges = []
    for row in range(grey_top, h):
        best = (0, 0, 0)
        run_start = None
        for x in range(w + 1):
            other = x < w and px[x, row] != grey
            if other and run_start is None:
                run_start = x
            elif not other and run_start is not None:
                if x - run_start > best[0]:
                    best = (x - run_start, run_start, x - 1)
                run_start = None
        if best[0] >= 80:
            edges.append((row, best[1], best[2]))
    if len(edges) < 2:
        die('Fortschrittsbalken nicht gefunden')
    top, bottom = edges[0], edges[-1]
    x0, x1 = top[1], top[2]
    box = (x0 + 1, top[0] + 1, x1 - x0 - 1, bottom[0] - top[0] - 1)

    pal = im.getpalette()
    fill = tuple(pal[3:6])
    return (band_y, band_h) + box + (fill,)


def bevel(d, x0, y0, x1, y1, outer, inner):
    """Zweifacher 3D-Rand: outer/inner = (oben-links, unten-rechts)."""
    for (tl, br), o in ((outer, 0), (inner, 1)):
        d.line([(x0 + o, y1 - o), (x0 + o, y0 + o), (x1 - o, y0 + o)], fill=tl)
        d.line([(x0 + o, y1 - o), (x1 - o, y1 - o), (x1 - o, y0 + o)], fill=br)


def make_dialog():
    im = Image.new('RGB', (DLG_W, DLG_H), FACE)
    d = ImageDraw.Draw(im)
    # Fensterrahmen
    bevel(d, 0, 0, DLG_W - 1, DLG_H - 1, (LIGHT, DKSHADOW), (HILIGHT, SHADOW))
    # Titelleiste mit Verlauf
    tx0, tx1 = 3, DLG_W - 4
    for x in range(tx0, tx1 + 1):
        t = (x - tx0) / float(tx1 - tx0)
        c = tuple(int(round(a + (b - a) * t)) for a, b in zip(CAPTION_L, CAPTION_R))
        d.line([(x, 3), (x, 3 + DLG_TITLE_H - 1)], fill=c)
    # Eingabefeld (vertieft), Lage muss zu ice2k.script.in passen
    ex0, ey0, ex1, ey1 = 12, 62, DLG_W - 13, 82
    d.rectangle([ex0, ey0, ex1, ey1], fill=HILIGHT)
    bevel(d, ex0, ey0, ex1, ey1, (SHADOW, HILIGHT), (DKSHADOW, LIGHT))
    return im


def scaled(im, s):
    return im if s == 1 else im.resize((im.size[0] * s, im.size[1] * s), Image.NEAREST)


def main():
    if len(sys.argv) != 4:
        die('Aufruf: mkassets.py BITMAP.png SCRIPT.in AUSGABEORDNER')
    src, script_in, out = sys.argv[1:]
    im = Image.open(src)
    if im.mode != 'P':
        die('%s hat keine Palette -- mit extract-ntoskrnl.sh neu auslesen' % src)
    band_y, band_h, bx, by, bw, bh, fill = find_geometry(im)
    os.makedirs(out, exist_ok=True)

    rgb = im.convert('RGB')
    band = rgb.crop((0, band_y, 640, band_y + band_h))
    dialog = make_dialog()
    for s in SCALES:
        scaled(rgb, s).save(os.path.join(out, 'bootscreen-%d.png' % s))
        scaled(band, s).save(os.path.join(out, 'band-%d.png' % s))
        scaled(dialog, s).save(os.path.join(out, 'dialog-%d.png' % s))
    Image.new('RGB', (1, 1), fill).save(os.path.join(out, 'fill.png'))
    Image.new('RGB', (1, 1), rgb.getpixel((0, 0))).save(os.path.join(out, 'bg-top.png'))
    Image.new('RGB', (1, 1), rgb.getpixel((0, 479))).save(os.path.join(out, 'bg-bottom.png'))

    values = {
        'BAND_Y': band_y, 'BAND_H': band_h,
        'BOX_X': bx, 'BOX_Y': by, 'BOX_W': bw, 'BOX_H': bh,
        'MAX_SCALE': max(SCALES),
        'DLG_W': DLG_W, 'DLG_H': DLG_H,
    }
    text = open(script_in, encoding='utf-8').read()
    for k, v in values.items():
        text = text.replace('@%s@' % k, str(v))
    if '@' in text.replace('@@', ''):
        left = [l for l in text.splitlines() if '@' in l]
        die('Platzhalter übrig: %s' % left[0])
    open(os.path.join(out, 'ice2k.script'), 'w', encoding='utf-8').write(text)
    print('%s: Farbband y=%d h=%d, Balken %d,%d %dx%d, Farbe #%02x%02x%02x'
          % (os.path.basename(src), band_y, band_h, bx, by, bw, bh, *fill))


if __name__ == '__main__':
    main()
