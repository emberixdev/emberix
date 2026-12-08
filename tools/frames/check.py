#!/usr/bin/env python3
"""Frame checks: the rules a frame has to pass before it counts as evidence.

Three rules, and they exist because each of them was broken by a real mistake:

  1. A command the machine rejects fails the run. A step list that skips a failed step produces a
     frame that looks like a result - that is how an unquoted `type:echo hello world` looked like a
     space bug for two runs.
  2. A frame byte-identical to the frame before it fails the run. Nothing happened between them,
     whatever the picture seems to show. That would have caught the same space bug, the taskbar's
     thickness write-back, and a boot that was not at a prompt yet.
  3. Text the harness typed has to be found on the screen, matched against the tree's own 8x16 font,
     before anything is called evidence. A frame that merely changed is not a frame that says what
     it should.

Rule 3 is here because a colour count passes a dialog box and a region diff only proves that
something appeared. Matching the font proves the string.

What it needs: python3 and Pillow, the tree's kernel/console/font8x16.c for the glyphs, and a
frame saved as PNG (tools/frames/boot.py writes them). Run it as a library:

    from check import find_text
    pos = find_text("frame.png", "hearth> taskbar")
"""
import re
import sys
from pathlib import Path

FONT = Path(__file__).resolve().parents[2] / "kernel/console/font8x16.c"


def load_font(path=FONT):
    """The console's own glyphs, 8x16, bit 7 leftmost. Parsed from the generated C table."""
    glyphs = {}
    text = Path(path).read_text()
    for m in re.finditer(r"/\* 0x([0-9A-Fa-f]{2}) .*?\*/\s*\{([^}]*)\}", text):
        code = int(m.group(1), 16)
        rows = [int(v, 0) for v in m.group(2).replace("0x", "0x").split(",") if v.strip()]
        if len(rows) == 16:
            glyphs[chr(code)] = rows
    return glyphs


def _bits(image, box, text_colour, bg_colour):
    """One int per row: a set bit where the pixel is text rather than background."""
    px = image.load()
    x0, y0, x1, y1 = box
    rows = []
    for y in range(y0, y1):
        v = 0
        for x in range(x0, x1):
            p = px[x, y]
            dt = abs(p[0] - text_colour[0]) + abs(p[1] - text_colour[1]) + abs(p[2] - text_colour[2])
            db = abs(p[0] - bg_colour[0]) + abs(p[1] - bg_colour[1]) + abs(p[2] - bg_colour[2])
            v = (v << 1) | (1 if dt < db else 0)
        rows.append(v)
    return rows


def _pattern(text, glyphs):
    """The string as 16 row masks, 8 bits per character."""
    rows = [0] * 16
    for ch in text:
        g = glyphs.get(ch)
        if g is None:
            raise SystemExit(f"check.py: the font has no glyph for {ch!r}")
        for r in range(16):
            rows[r] = (rows[r] << 8) | g[r]
    return rows


def find_text(frame, text, box=None, tol=3, font=None, text_colour=(0, 0, 0),
              bg_colour=(236, 233, 216)):
    """Where `text` is drawn in the frame, or None. `box` limits the search (x0, y0, x1, y1)."""
    from PIL import Image
    glyphs = font or load_font()
    im = Image.open(frame).convert("RGB")
    W, H = im.size
    x0, y0, x1, y1 = box or (0, 0, W, H)
    pat = _pattern(text, glyphs)
    n = len(text) * 8
    mask = (1 << n) - 1
    bits = _bits(im, (x0, y0, x1, y1), text_colour, bg_colour)
    for j in range(len(bits) - 16 + 1):
        for i in range(0, (x1 - x0) - n + 1):
            bad = 0
            for r in range(16):
                window = (bits[j + r] >> ((x1 - x0) - i - n)) & mask
                bad += bin(window ^ pat[r]).count("1")
                if bad > tol:
                    break
            if bad <= tol:
                return (x0 + i, y0 + j)
    return None


if __name__ == "__main__":
    if len(sys.argv) < 3:
        raise SystemExit("usage: check.py FRAME.png TEXT [x0 y0 x1 y1]")
    box = tuple(int(v) for v in sys.argv[3:7]) if len(sys.argv) >= 7 else None
    pos = find_text(sys.argv[1], sys.argv[2], box=box)
    print(pos if pos else "NOT FOUND")
    sys.exit(0 if pos else 1)
