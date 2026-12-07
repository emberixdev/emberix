#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Wrap a flat code blob into a real PE windowed executable, PE32+ or PE32.

There is no Windows toolchain here, so the image is written by hand: a DOS stub, PE32+ headers,
one .text section holding the blob at RVA 0x1000, and a .rdata with an import directory whose
IAT is at RVA 0x30A0 - the address the assembly calls through. The blob is assembled with the
host's assembler and objcopy (see the Makefile), so the program's code is real code the
assembler produced, not bytes typed into Python.

Usage: mkpexe2.py [--pe32] OUT.exe BLOB.bin [dll!Name ...]

--pe32 writes a 32-bit image: machine 0x14C, the PE32 optional-header layout, a four-byte image
base, and four-byte entries in the import tables. The blob itself must be 32-bit code.
"""
import struct
import sys

IMAGE_BASE = 0x140000000
IMAGE_BASE32 = 0x00400000
SECT_ALIGN = 0x1000
FILE_ALIGN = 0x200

TEXT_RVA, TEXT_RAW = 0x1000, 0x400
# .rdata starts well past the code in the address space: a blob that runs into it would be written
# over by the import descriptors, which is a silent corruption that looks like the program's own
# data being damaged. Two 4 KiB pages of .text, so a program has 8192 bytes of code.
DATA_RVA = 0x2000          # writable data, its own page and its own section
RDATA_RVA = 0x3000
IMAGE_SIZE = 0x4000
HEADERS_SIZE = 0x400
# One import address table per DLL, at a fixed address the program's code calls through, so a
# program can import from four libraries and still be written by hand. The tables are 0xC0 bytes
# each (MAX_PER_DLL + 1 slots), the name tables the same again, then the hint/name strings, and
# nothing may overlap: a program that calls through an IAT entry the loader wrote a name table
# over is a bug that looks like the program's own code being wrong.
IAT_RVA = [0x30A0, 0x3160, 0x3220, 0x32E0]
MAX_PER_DLL = 23           # slots per table, plus its null terminator, before the next block
DESC_RVA = RDATA_RVA
DLL_NAME_RVA = RDATA_RVA + 0x60
# Each INT block is spaced MAX_PER_DLL + 1 slots apart, or one table's terminator would land on
# the next table's first entry.
INT_RVA = [RDATA_RVA + 0x3A0, RDATA_RVA + 0x460, RDATA_RVA + 0x520, RDATA_RVA + 0x5E0]
HINT_RVA = RDATA_RVA + 0x6A0
# A base relocation directory with one block and no entries. The code is position independent
# (every reference is RIP-relative), so there is nothing to fix up; the block exists because an
# image with no directory at all cannot be moved, and a loader that wants it at another base has
# to put it at the base it was linked for. A program loaded at its own base inside a Cup shares
# that address with the kernel's own copy of the same image, and the thunk page gets mapped
# over. Declaring zero fixups is the honest way to say "this image can go anywhere".
RELOC_RVA = RDATA_RVA + 0x980
RDATA_SIZE = 0xA00        # the section the hint/name table lives in: it must be inside the
                          # section's declared size, or the loader cannot read a name at all


def build(blob, imports, pe32=False):
    by_dll = {}
    for spec in imports:
        dll, name = spec.split("!", 1)
        by_dll.setdefault(dll, []).append(name)
    dlls = list(by_dll.items())
    if len(dlls) > len(IAT_RVA):
        raise SystemExit("mkpexe2: at most %d DLLs in this image" % len(IAT_RVA))
    for dll, names in dlls:
        if len(names) > MAX_PER_DLL:
            raise SystemExit("mkpexe2: more than %d imports from %s" % (MAX_PER_DLL, dll))
    # A program's writable data gets its own section at its own page: a buffer the program writes
    # to cannot live in the execute+read page its code is in, and a page cannot be both.
    text_len = min(len(blob), DATA_RVA - TEXT_RVA)
    text_bytes = blob[:text_len]
    data_bytes = blob[text_len:]
    if DATA_RVA + len(data_bytes) > RDATA_RVA:
        raise SystemExit("mkpexe2: %d bytes of data do not fit between %#x and %#x"
                         % (len(data_bytes), DATA_RVA, RDATA_RVA))
    data_raw = (TEXT_RAW + text_len + FILE_ALIGN - 1) & ~(FILE_ALIGN - 1)
    # .rdata must not share a file offset with .data, even when the program has no data
    rdata_raw = (data_raw + max(len(data_bytes), FILE_ALIGN) + FILE_ALIGN - 1) & ~(FILE_ALIGN - 1)
    size = rdata_raw + RDATA_SIZE
    b = bytearray(size)

    def w(off, data):
        b[off:off + len(data)] = data

    def u16(off, v):
        w(off, struct.pack("<H", v))

    def u32(off, v):
        w(off, struct.pack("<I", v))

    def u64(off, v):
        w(off, struct.pack("<Q", v))

    # The width of an import-table entry, and of the image base field, is the image's.
    slot = u32 if pe32 else u64
    slot_size = 4 if pe32 else 8

    # ---- DOS header ----
    w(0, b"MZ")
    u16(2, 0x90)
    u16(4, 3)
    u16(8, 4)
    u16(0x18, 0x40)
    u32(0x3C, 0x40)
    w(0x40, b"PE\0\0")
    coff = 0x44
    u16(coff + 0, 0x014C if pe32 else 0x8664)
    u16(coff + 2, 3)                     # code, data, and the import directory
    u32(coff + 4, 0)
    u32(coff + 8, 0)
    u32(coff + 12, 0)
    u16(coff + 16, 0xE0 if pe32 else 0xF0)   # SizeOfOptionalHeader
    u16(coff + 18, 0x0102 if pe32 else 0x0002)  # executable, not a DLL
    opt = coff + 20
    u16(opt + 0, 0x10B if pe32 else 0x20B)
    u32(opt + 16, TEXT_RVA)              # AddressOfEntryPoint
    u32(opt + 20, TEXT_RVA)              # BaseOfCode
    if pe32:
        u32(opt + 24, RDATA_RVA)         # BaseOfData
        u32(opt + 28, IMAGE_BASE32)
    else:
        u32(opt + 24, RDATA_RVA)         # BaseOfData (0 for PE32+, but keep it sane)
        u64(opt + 24, IMAGE_BASE)
    u32(opt + 32, SECT_ALIGN)
    u32(opt + 36, FILE_ALIGN)
    u16(opt + 40, 6)                     # 6.0
    u16(opt + 42, 0)
    u32(opt + 56, IMAGE_SIZE)
    u32(opt + 60, HEADERS_SIZE)
    u16(opt + 68, 2)                     # subsystem: GUI
    if pe32:
        u32(opt + 72, 0x100000)          # stack reserve
        u32(opt + 76, 0x1000)
        u32(opt + 80, 0x100000)          # heap reserve
        u32(opt + 84, 0x1000)
        u32(opt + 92, 16)                # NumberOfRvaAndSizes
        dirs = opt + 96
    else:
        u32(opt + 108, 16)               # NumberOfRvaAndSizes
        dirs = opt + 112
    u32(dirs + 1 * 8, DESC_RVA)          # import table
    u32(dirs + 1 * 8 + 4, 20 * (len(dlls) + 1))
    u32(dirs + 5 * 8, RELOC_RVA)         # relocations: one block, no entries (see RELOC_RVA)
    u32(dirs + 5 * 8 + 4, 8)
    # ---- section headers ----
    sec = opt + (0xE0 if pe32 else 0xF0)
    for i, (name, rva, raw, rawsize, chars) in enumerate([
            (b".text", TEXT_RVA, TEXT_RAW, text_len, 0x60000020),
            (b".data", DATA_RVA, data_raw, max(len(data_bytes), 1), 0xC0000040),
            (b".rdata", RDATA_RVA, rdata_raw, RDATA_SIZE, 0x40000040)]):
        at = sec + i * 40
        w(at, name)
        u32(at + 8, max(rawsize, 1))
        u32(at + 12, rva)
        u32(at + 16, max(rawsize, 1))
        u32(at + 20, raw)
        u32(at + 36, chars)
    w(TEXT_RAW, text_bytes)
    if data_bytes:
        w(data_raw, data_bytes)

    def rva(rv):
        return rdata_raw + (rv - RDATA_RVA)

    # ---- import descriptors, one IAT per DLL, and the hint/name entries ----
    hint = HINT_RVA
    for i, (dll, names) in enumerate(dlls):
        int_entries, iat_entries = [], []
        for name in names:
            u16(rva(hint), 0)
            w(rva(hint) + 2, name.encode() + b"\0")
            int_entries.append(hint)
            iat_entries.append(hint)
            hint += 2 + len(name) + 1
            if hint % 2:
                hint += 1
        int_entries.append(0)               # the null terminator that ends the walk
        iat_entries.append(0)
        for k, v in enumerate(int_entries):
            slot(rva(INT_RVA[i]) + slot_size * k, v)
        for k, v in enumerate(iat_entries):
            slot(rva(IAT_RVA[i]) + slot_size * k, v)
        d = rva(DESC_RVA + 20 * i)
        u32(d + 0, INT_RVA[i])                # OriginalFirstThunk
        u32(d + 12, DLL_NAME_RVA + 0x10 * i)  # Name
        u32(d + 16, IAT_RVA[i])               # FirstThunk
        w(rva(DLL_NAME_RVA + 0x10 * i), dll.encode() + b"\0")
    if hint > RELOC_RVA:
        raise SystemExit("mkpexe2: the hint/name table runs into the relocation block")
    u32(rva(RELOC_RVA), TEXT_RVA)         # the block's page
    u32(rva(RELOC_RVA) + 4, 8)            # its size: the header alone, no 16-bit entries
    if hint > RDATA_RVA + RDATA_SIZE:
        raise SystemExit("mkpexe2: the hint/name table overflows .rdata")
    return bytes(b)


def main(argv):
    if len(argv) < 3:
        sys.stderr.write(__doc__)
        return 2
    args = argv[1:]
    pe32 = "--pe32" in args
    args = [a for a in args if a != "--pe32"]
    if len(args) < 2:
        sys.stderr.write(__doc__)
        return 2
    blob = open(args[1], "rb").read()
    data = build(blob, args[2:], pe32)
    with open(args[0], "wb") as f:
        f.write(data)
    sys.stderr.write("mkpexe2: %s, %s, %d bytes of code, %d imports\n"
                     % (args[0], "PE32" if pe32 else "PE32+", len(blob), len(args) - 2))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
