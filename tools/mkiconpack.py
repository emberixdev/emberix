#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Pack the drawn icons into one shared icon file: icons.icx.

Windows keeps its standard icons inside one library instead of a symbol per picture; this is
the same idea at the scale of this system. The pack is a small directory followed by the PNG
blobs, so the kernel reads an entry by id and decodes only that one:

    0  'E' 'I' 'C' 'X'          magic
    4  u16 version              1
    6  u16 count                how many icons
    8  count * 12 bytes         id (u16), reserved (u16), offset (u32), length (u32)
    ... the PNG blobs, in the order the directory lists them

Usage: mkiconpack.py ICONDIR OUT.icx
"""
import os
import struct
import sys

# the order is the enum in kernel/gui/icons.h: the id is the enum value
ICONS = ["folder", "file", "picture", "program", "library", "warning", "mark16", "mark32",
         "volume", "network", "mine", "snake", "light"]
# The same drawings at 24 px, for the menu, where a 16 px bitmap scaled up looks blocky. They
# carry ids from 100 so one pack holds both sizes and the kernel picks the one it is drawing.
ICONS24 = ["folder24", "file24", "picture24", "program24", "library24", "warning24", "mark24",
           "mine24", "snake24", "light24"]
ICON24_ID_BASE = 100
MAGIC = b"EICX"
VERSION = 1


def main():
    if len(sys.argv) != 3:
        sys.exit("usage: mkiconpack.py ICONDIR OUT.icx")
    d, out = sys.argv[1], sys.argv[2]
    blobs = []
    ids = []
    for i, name in enumerate(ICONS):
        path = os.path.join(d, name + ".png")
        with open(path, "rb") as f:
            blobs.append(f.read())
        ids.append(i)
    for i, name in enumerate(ICONS24):
        path = os.path.join(d, name + ".png")
        with open(path, "rb") as f:
            blobs.append(f.read())
        ids.append(ICON24_ID_BASE + i)
    head = len(MAGIC) + 4 + 12 * len(blobs)
    off = head
    entries = []
    for i, b in enumerate(blobs):
        entries.append(struct.pack("<HHII", ids[i], 0, off, len(b)))
        off += len(b)
    with open(out, "wb") as f:
        f.write(MAGIC)
        f.write(struct.pack("<HH", VERSION, len(blobs)))
        for e in entries:
            f.write(e)
        for b in blobs:
            f.write(b)
    print("icons.icx: %d icons, %d bytes" % (len(blobs), off))


main()
