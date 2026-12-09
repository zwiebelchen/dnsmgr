#!/usr/bin/env python3
# avi2strip.py -- wandelt die Animation aus msgina.dll (Ressource "AVI",
# Microsoft-RLE8) in einen PNG-Filmstreifen: alle Bilder nebeneinander.
# Dazu eine kleine INI mit Bildgröße, Anzahl und Bildabstand, die
# ice2k-logon für "Hilfe bei der Anmeldung" liest.
#
# Aufruf: avi2strip.py EINGABE.avi AUSGABE.png AUSGABE.ini
#
# Nur Python-Standardbibliothek -- kein ffmpeg nötig.

import struct
import sys
import zlib


def chunks(data, pos, end):
    """Liefert (fourcc, listtyp oder None, start, länge) der RIFF-Blöcke."""
    while pos + 8 <= end:
        fourcc = data[pos:pos + 4]
        size, = struct.unpack_from('<I', data, pos + 4)
        body = pos + 8
        if fourcc in (b'RIFF', b'LIST'):
            yield fourcc, data[body:body + 4], body + 4, size - 4
        else:
            yield fourcc, None, body, size
        pos = body + size + (size & 1)


def walk(data, pos, end, out):
    for fourcc, ltype, start, size in chunks(data, pos, end):
        if ltype is not None:
            walk(data, start, start + size, out)
        else:
            out.append((fourcc, data[start:start + size]))


def rle8(src, frame, width, height):
    """Microsoft RLE8 auf das vorige Bild anwenden (Zeilen von unten)."""
    x, y = 0, height - 1
    i = 0
    n = len(src)
    while i + 1 < n:
        count, value = src[i], src[i + 1]
        i += 2
        if count > 0:
            for _ in range(count):
                if 0 <= y < height and x < width:
                    frame[y * width + x] = value
                x += 1
        elif value == 0:          # Zeilenende
            x, y = 0, y - 1
        elif value == 1:          # Bildende
            break
        elif value == 2:          # Versatz
            x += src[i]
            y -= src[i + 1]
            i += 2
        else:                     # absolute Folge von "value" Bytes
            for k in range(value):
                if 0 <= y < height and x < width:
                    frame[y * width + x] = src[i + k]
                x += 1
            i += value + (value & 1)


def write_png(path, width, height, rgb_rows):
    raw = b''.join(b'\x00' + row for row in rgb_rows)

    def chunk(tag, payload):
        c = tag + payload
        return struct.pack('>I', len(payload)) + c + struct.pack('>I', zlib.crc32(c) & 0xffffffff)

    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n')
        f.write(chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0)))
        f.write(chunk(b'IDAT', zlib.compress(raw, 9)))
        f.write(chunk(b'IEND', b''))


def main():
    src, png, ini = sys.argv[1:4]
    data = open(src, 'rb').read()
    items = []
    walk(data, 0, len(data), items)

    avih = next(b for f, b in items if f == b'avih')
    usec_per_frame, = struct.unpack_from('<I', avih, 0)
    strf = next(b for f, b in items if f == b'strf')
    hsize, width, height, planes, bits, comp = struct.unpack_from('<IiiHHI', strf, 0)
    used, = struct.unpack_from('<I', strf, 32)
    if bits != 8:
        sys.exit('avi2strip: nur 8-Bit-Paletten werden unterstützt')
    ncolors = used or 256
    pal = [strf[hsize + 4 * k:hsize + 4 * k + 3] for k in range(ncolors)]
    pal = [bytes((p[2], p[1], p[0])) for p in pal]   # BGR -> RGB
    height = abs(height)

    frame = bytearray(width * height)
    frames = []
    for fourcc, body in items:
        if fourcc[2:] in (b'dc', b'db'):
            if comp == 1:
                if body:
                    rle8(body, frame, width, height)
            else:                                     # unkomprimiert, von unten
                stride = (width + 3) & ~3
                for row in range(height):
                    line = body[(height - 1 - row) * stride:(height - 1 - row) * stride + width]
                    frame[row * width:row * width + len(line)] = line
            frames.append(bytes(frame))
    if not frames:
        sys.exit('avi2strip: keine Bilder gefunden')

    rows = []
    for y in range(height):
        rows.append(b''.join(b''.join(pal[f[y * width + x]] for x in range(width)) for f in frames))
    write_png(png, width * len(frames), height, rows)
    with open(ini, 'w') as f:
        f.write('[animation]\nwidth=%d\nheight=%d\nframes=%d\ninterval=%d\n'
                % (width, height, len(frames), max(1, usec_per_frame // 1000)))


if __name__ == '__main__':
    main()
