#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Write the images the image library is tested against, and the ones the desktop shows.

Every picture uses the same colour formula, which the C test recomputes:

    r = x*255/(w-1)   g = y*255/(h-1)   b = (x+y)*255/(w+h-2)   a = (x*7+y*3) % 256

so a decoder is checked pixel by pixel against arithmetic rather than against another
decoder's output. The PNG writer applies a different row filter to each row (0,1,2,3,4 in
turn), so all five filters are exercised by a real image.

Usage: mkimages.py OUTDIR
"""
import os
import struct
import sys
import zlib


def pixel(x, y, w, h, alpha=True):
    r = x * 255 // (w - 1) if w > 1 else 0
    g = y * 255 // (h - 1) if h > 1 else 0
    b = (x + y) * 255 // (w + h - 2) if (w + h) > 2 else 0
    a = (x * 7 + y * 3) % 256 if alpha else 255
    return r, g, b, a


def write_bmp(path, w, h, bpp=24, top_down=False, palette=None):
    if bpp == 24:
        rows = []
        for y in range(h):
            row = bytearray()
            for x in range(w):
                r, g, b, _ = pixel(x, y, w, h)
                row += bytes((b, g, r))
            while len(row) % 4:
                row.append(0)
            rows.append(bytes(row))
        pal = b""
        clr_used = 0
    elif bpp == 8:
        pal = b"".join(bytes((i, i // 2, 255 - i, 0)) for i in range(256))
        clr_used = 256
        rows = []
        for y in range(h):
            row = bytearray()
            for x in range(w):
                row.append((x * 16 + y * 3) % 256)
            while len(row) % 4:
                row.append(0)
            rows.append(bytes(row))
    else:
        raise SystemExit("unsupported bpp")

    if not top_down:
        rows = rows[::-1]
    pixels = b"".join(rows)
    info = struct.pack("<IiiHHIIiiII", 40, w, -h if top_down else h, 1, bpp, 0,
                       len(pixels), 2835, 2835, clr_used, 0)
    off = 14 + len(info) + len(pal)
    header = b"BM" + struct.pack("<IHHI", off + len(pixels), 0, 0, off)
    with open(path, "wb") as f:
        f.write(header + info + pal + pixels)


def paeth(a, b, c):
    p = a + b - c
    pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    return b if pb <= pc else c


def write_png(path, w, h, color_type, bit_depth=8):
    channels = {0: 1, 2: 3, 6: 4}[color_type]
    raw = bytearray()
    prev = bytearray(w * channels)
    for y in range(h):
        cur = bytearray()
        for x in range(w):
            r, g, b, a = pixel(x, y, w, h, alpha=(color_type == 6))
            if color_type == 0:
                cur.append(r)
            elif color_type == 2:
                cur += bytes((r, g, b))
            else:
                cur += bytes((r, g, b, a))
        ftype = y % 5
        out = bytearray()
        for i in range(len(cur)):
            a = cur[i - channels] if i >= channels else 0
            b = prev[i]
            c = prev[i - channels] if i >= channels else 0
            if ftype == 0:
                out.append(cur[i])
            elif ftype == 1:
                out.append((cur[i] - a) & 0xFF)
            elif ftype == 2:
                out.append((cur[i] - b) & 0xFF)
            elif ftype == 3:
                out.append((cur[i] - ((a + b) >> 1)) & 0xFF)
            else:
                out.append((cur[i] - paeth(a, b, c)) & 0xFF)
        raw.append(ftype)
        raw += out
        prev = cur

    def chunk(kind, body):
        return (struct.pack(">I", len(body)) + kind + body +
                struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF))

    ihdr = struct.pack(">IIBBBBB", w, h, bit_depth, color_type, 0, 0, 0)
    data = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(data)


def write_png_wall(path, w, h):
    """The desktop wallpaper: a warm ember glow rising from the bottom of a dark room.

    This one is not a decoder test picture (test_image.py's files are); it is drawn to look
    like something, and it is decoded by the same PNG decoder at boot.
    """
    raw = bytearray()
    for y in range(h):
        raw.append(0)                                   # filter 0 for every row
        t = y / (h - 1) if h > 1 else 0.0
        for x in range(w):
            r = 10 + 150 * t ** 2.4
            g = 14 + 62 * t ** 2.8
            b = 22 + 26 * t
            dx = (x - w * 0.5) / (w * 0.75)
            dy = (y - h * 1.02) / (h * 0.75)
            d = (dx * dx + dy * dy) ** 0.5
            if d < 1.0:
                k = (1.0 - d) ** 2
                r += 95 * k
                g += 45 * k
                b += 8 * k
            raw += bytes((min(255, int(r)), min(255, int(g)), min(255, int(b))))

    def chunk(kind, body):
        return (struct.pack(">I", len(body)) + kind + body +
                struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF))

    ihdr = struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)
    data = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) +
            chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b""))
    with open(path, "wb") as f:
        f.write(data)


def main(argv):
    if len(argv) != 2:
        sys.stderr.write(__doc__)
        return 2
    out = argv[1]
    os.makedirs(out, exist_ok=True)
    write_bmp(os.path.join(out, "logo.bmp"), 64, 48, 24)
    write_bmp(os.path.join(out, "icon.bmp"), 16, 16, 8)
    write_bmp(os.path.join(out, "top.bmp"), 24, 8, 24, top_down=True)
    write_png(os.path.join(out, "ember.png"), 64, 48, 6)
    write_png(os.path.join(out, "rgb.png"), 24, 24, 2)
    write_png(os.path.join(out, "gray.png"), 32, 32, 0)
    write_png_wall(os.path.join(out, "wall.png"), 160, 120)
    sys.stderr.write("mkimages: logo.bmp icon.bmp top.bmp ember.png rgb.png gray.png wall.png in %s\n" % out)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
