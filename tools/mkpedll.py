#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Build the small native test DLL that the kernel's PE loader is checked against.

There is no Windows toolchain here, so this writes the image itself: a real x86-64 PE32+
DLL with three sections, an export directory of four functions, a base-relocation directory
with three DIR64 entries, and an import directory that imports one kernel32 function.

What each export proves when it is called:

    test_entry()        returns 4242: the code was mapped and is executable
    test_read()         returns 7:    a 64-bit absolute pointer inside the image was
                                      relocated, and the data it points at was mapped
    test_import()       returns the address in the import table, which must be the
                                      generated thunk for GetCurrentProcessId
    test_call_import()  calls that thunk through the IAT and returns what it answered

The image is built at its preferred base 0x180000000 and loaded at a different base, so the
relocations are not no-ops: an image loaded without them reads the wrong address.

Usage: mkpedll.py OUT.pe
"""
import struct
import sys

IMAGE_BASE = 0x180000000
SECT_ALIGN = 0x1000
FILE_ALIGN = 0x200

TEXT_RVA, TEXT_RAW = 0x1000, 0x400
RDATA_RVA, RDATA_RAW = 0x2000, 0x600
DATA_RVA, DATA_RAW = 0x3000, 0x800
FILE_SIZE = 0xA00
IMAGE_SIZE = 0x4000

EXPORT_RVA = RDATA_RVA + 0x000
EXPORT_NAME_RVA = RDATA_RVA + 0x028
EXPORT_FUNCS_RVA = RDATA_RVA + 0x040
EXPORT_NAMES_RVA = RDATA_RVA + 0x060
EXPORT_ORDS_RVA = RDATA_RVA + 0x080
EXPORT_STRS_RVA = RDATA_RVA + 0x090
FORWARD_RVA = RDATA_RVA + 0x110
RELOC_RVA = RDATA_RVA + 0x160
IMPORT_RVA = RDATA_RVA + 0x180
IMPORT_DLL_RVA = RDATA_RVA + 0x1B0
INT_RVA = RDATA_RVA + 0x1C0
IAT_RVA = RDATA_RVA + 0x1D0
HINT_NAME_RVA = RDATA_RVA + 0x1E0

DATA_PTR_RVA = DATA_RVA + 0x000
DATA_VAL_RVA = DATA_RVA + 0x008

EXPORTS = ["test_entry", "test_read", "test_import", "test_call_import",
           "test_forward", "test_forward_chain", "test_forward_missing", "test_forward_bad"]
ENTRY_RVAS = [TEXT_RVA + 0x00, TEXT_RVA + 0x10, TEXT_RVA + 0x30, TEXT_RVA + 0x40]

# Forwarded exports: a name whose function RVA points inside the export directory at a string
# naming another module's function, which is how kernel32 hands most of its work to ntdll on real
# Windows. One hops through a second forwarder, one names a module that is not loaded, and one is
# not of the form LIBRARY.Function at all, so the loader's three paths are all exercised.
FORWARDS = {
    "test_forward": "testdll.test_entry",
    "test_forward_chain": "testdll.test_forward",
    "test_forward_missing": "nosuchdll.test_entry",
    "test_forward_bad": "nodot",
}
FORWARD_STRS_LEN = sum(len(v) + 1 for v in FORWARDS.values())
# The directory's Size has to cover the forwarder strings, or a loader cannot tell a forwarder
# from an address in the image.
EXPORT_SIZE = FORWARD_RVA + FORWARD_STRS_LEN - EXPORT_RVA


def build():
    b = bytearray(FILE_SIZE)

    def w(off, data):
        b[off:off + len(data)] = data

    def u16(off, v):
        w(off, struct.pack("<H", v))

    def u32(off, v):
        w(off, struct.pack("<I", v))

    def u64(off, v):
        w(off, struct.pack("<Q", v))

    # ---- DOS header ----
    u16(0, 0x5A4D)
    u32(0x3C, 0x40)

    # ---- PE signature, COFF header ----
    u32(0x40, 0x00004550)
    coff = 0x44
    u16(coff + 0, 0x8664)     # Machine: AMD64
    u16(coff + 2, 3)          # NumberOfSections
    u32(coff + 4, 0x65000000)  # TimeDateStamp
    u16(coff + 16, 0xF0)      # SizeOfOptionalHeader
    u16(coff + 18, 0x2022)    # EXECUTABLE | LARGE_ADDRESS_AWARE | DLL

    # ---- PE32+ optional header ----
    opt = 0x58
    u16(opt + 0, 0x20B)
    u32(opt + 16, 0)                  # AddressOfEntryPoint: a DLL needs none
    u64(opt + 24, IMAGE_BASE)
    u32(opt + 32, SECT_ALIGN)
    u32(opt + 36, FILE_ALIGN)
    u16(opt + 40, 6)                  # MajorOperatingSystemVersion
    u16(opt + 48, 6)                  # MajorSubsystemVersion
    u32(opt + 56, IMAGE_SIZE)
    u32(opt + 60, 0x400)              # SizeOfHeaders
    u16(opt + 68, 3)                  # Subsystem: console
    u32(opt + 108, 16)                # NumberOfRvaAndSizes
    dirs = opt + 112
    u32(dirs + 0 * 8, EXPORT_RVA)
    u32(dirs + 0 * 8 + 4, EXPORT_SIZE)
    u32(dirs + 1 * 8, IMPORT_RVA)
    u32(dirs + 1 * 8 + 4, 0x28)
    u32(dirs + 5 * 8, RELOC_RVA)
    u32(dirs + 5 * 8 + 4, 0x18)

    # ---- section table ----
    sec = 0x148

    def section(i, name, vsize, rva, raw_size, raw_off, chars):
        off = sec + i * 40
        w(off, name.encode().ljust(8, b"\0"))
        u32(off + 8, vsize)
        u32(off + 12, rva)
        u32(off + 16, raw_size)
        u32(off + 20, raw_off)
        u32(off + 36, chars)

    section(0, ".text", 0x200, TEXT_RVA, 0x200, TEXT_RAW, 0x60000020)   # code, execute, read
    section(1, ".rdata", 0x200, RDATA_RVA, 0x200, RDATA_RAW, 0x40000040)  # data, read
    section(2, ".data", 0x200, DATA_RVA, 0x200, DATA_RAW, 0xC0000040)     # data, read, write

    # ---- .text: the four exported functions ----
    t = TEXT_RAW
    w(t + 0x00, b"\xB8" + struct.pack("<I", 4242) + b"\xC3")            # mov eax,4242; ret
    # mov rax,[DATA_PTR_RVA]; mov eax,[rax]; ret   -- the pointer needs a DIR64 fixup
    w(t + 0x10, b"\x48\xA1" + struct.pack("<Q", IMAGE_BASE + DATA_PTR_RVA) + b"\x8B\x00\xC3")
    # mov rax,[IAT]; ret
    w(t + 0x30, b"\x48\xA1" + struct.pack("<Q", IMAGE_BASE + IAT_RVA) + b"\xC3")
    # call qword ptr [rip+disp]; ret   -- no fixup: RIP-relative, but the IAT holds a thunk
    disp = IAT_RVA - (TEXT_RVA + 0x46)
    w(t + 0x40, b"\xFF\x15" + struct.pack("<i", disp) + b"\xC3")

    # ---- .rdata: export directory ----
    r = RDATA_RAW

    def rva(rv):
        return r + (rv - RDATA_RVA)

    # the forwarders' strings, laid out in export order after the export names
    fwd_rva = {}
    fo = FORWARD_RVA
    for n in EXPORTS:
        if n in FORWARDS:
            fwd_rva[n] = fo
            fo += len(FORWARDS[n]) + 1
    entry_rvas = list(ENTRY_RVAS) + [fwd_rva[n] for n in EXPORTS if n in FORWARDS]

    e = rva(EXPORT_RVA)
    u32(e + 12, EXPORT_NAME_RVA)
    u32(e + 16, 1)                       # OrdinalBase
    u32(e + 20, len(EXPORTS))            # NumberOfFunctions
    u32(e + 24, len(EXPORTS))            # NumberOfNames
    u32(e + 28, EXPORT_FUNCS_RVA)
    u32(e + 32, EXPORT_NAMES_RVA)
    u32(e + 36, EXPORT_ORDS_RVA)
    w(rva(EXPORT_NAME_RVA), b"emberix_test.dll\0")
    for i, rv in enumerate(entry_rvas):
        u32(rva(EXPORT_FUNCS_RVA) + 4 * i, rv)
    for n in EXPORTS:
        if n in FORWARDS:
            w(rva(fwd_rva[n]), FORWARDS[n].encode() + b"\0")
    off = EXPORT_STRS_RVA
    for i, n in enumerate(EXPORTS):
        u32(rva(EXPORT_NAMES_RVA) + 4 * i, off)
        u16(rva(EXPORT_ORDS_RVA) + 2 * i, i)
        w(rva(off), n.encode() + b"\0")
        off += len(n) + 1

    # ---- .rdata: base relocations, two blocks (one per page that needs a fixup) ----
    rel = rva(RELOC_RVA)
    u32(rel + 0, TEXT_RVA)
    u32(rel + 4, 8 + 2 * 2)
    u16(rel + 8, (10 << 12) | 0x012)     # DIR64 at TEXT_RVA+0x12 (test_read)
    u16(rel + 10, (10 << 12) | 0x032)    # DIR64 at TEXT_RVA+0x32 (test_import)
    u32(rel + 12, DATA_RVA)
    u32(rel + 16, 8 + 1 * 2 + 2)
    u16(rel + 20, (10 << 12) | 0x000)    # DIR64 at DATA_RVA+0x0
    u16(rel + 22, 0)                     # padding entry, type ABSOLUTE

    # ---- .rdata: imports ----
    imp = rva(IMPORT_RVA)
    u32(imp + 0, INT_RVA)                # OriginalFirstThunk
    u32(imp + 12, IMPORT_DLL_RVA)        # Name
    u32(imp + 16, IAT_RVA)               # FirstThunk
    w(rva(IMPORT_DLL_RVA), b"kernel32.dll\0")
    u64(rva(INT_RVA), HINT_NAME_RVA)
    u64(rva(IAT_RVA), HINT_NAME_RVA)
    w(rva(HINT_NAME_RVA), b"\0\0" + b"GetCurrentProcessId\0")

    # ---- nothing in .rdata may overlap anything else ----
    strings_len = sum(len(n) + 1 for n in EXPORTS)
    regions = sorted([
        ("export directory", EXPORT_RVA, 40),
        ("forwarders", FORWARD_RVA, FORWARD_STRS_LEN),
        ("dll name", EXPORT_NAME_RVA, len("emberix_test.dll") + 1),
        ("function rvas", EXPORT_FUNCS_RVA, 4 * len(EXPORTS)),
        ("name rvas", EXPORT_NAMES_RVA, 4 * len(EXPORTS)),
        ("ordinals", EXPORT_ORDS_RVA, 2 * len(EXPORTS)),
        ("export strings", EXPORT_STRS_RVA, strings_len),
        ("relocations", RELOC_RVA, 24),
        ("import descriptors", IMPORT_RVA, 40),
        ("import dll name", IMPORT_DLL_RVA, len("kernel32.dll") + 1),
        ("import name table", INT_RVA, 16),
        ("import address table", IAT_RVA, 16),
        ("import hint/name", HINT_NAME_RVA, 2 + len("GetCurrentProcessId") + 1),
    ], key=lambda r: r[1])
    for i in range(len(regions) - 1):
        end = regions[i][1] + regions[i][2]
        if end > regions[i + 1][1]:
            raise SystemExit("mkpedll: %s runs into %s" % (regions[i][0], regions[i + 1][0]))
    if regions[-1][1] + regions[-1][2] > RDATA_RVA + 0x200:
        raise SystemExit("mkpedll: .rdata overflows its section")

    # ---- .data: a pointer to a value, so a relocation has something to fix ----
    d = DATA_RAW
    u64(d + 0x00, IMAGE_BASE + DATA_VAL_RVA)
    u32(d + 0x08, 7)
    return bytes(b)


LAYOUT = [
    ("TESTDLL_TEXT_RVA", TEXT_RVA),
    ("TESTDLL_EXPORT_RVA", EXPORT_RVA),
    ("TESTDLL_EXPORT_SIZE", EXPORT_SIZE),
    ("TESTDLL_FORWARD_RVA", FORWARD_RVA),
    ("TESTDLL_RELOC_RVA", RELOC_RVA),
    ("TESTDLL_IMPORT_DESC_RVA", IMPORT_RVA),
    ("TESTDLL_DLLNAME_RVA", IMPORT_DLL_RVA),
    ("TESTDLL_INT_RVA", INT_RVA),
    ("TESTDLL_IAT_RVA", IAT_RVA),
    ("TESTDLL_HINTNAME_RVA", HINT_NAME_RVA),
    ("TESTDLL_DATA_PTR_RVA", DATA_PTR_RVA),
    ("TESTDLL_DATA_VAL_RVA", DATA_VAL_RVA),
    ("TESTDLL_EXPORT_COUNT", len(EXPORTS)),
]


def write_layout(path):
    """Where things sit in this image, so a test never has to mirror the numbers by hand."""
    with open(path, "w") as f:
        f.write("/* Generated by tools/mkpedll.py. Do not edit. */\n")
        f.write("#ifndef EMBERIX_TESTDLL_LAYOUT_H\n#define EMBERIX_TESTDLL_LAYOUT_H\n\n")
        for name, value in LAYOUT:
            f.write("#define %-26s 0x%X\n" % (name, value))
        f.write("\n#endif\n")


def main(argv):
    rest = []
    layout = None
    i = 1
    while i < len(argv):
        if argv[i] == "--layout" and i + 1 < len(argv):
            layout = argv[i + 1]
            i += 2
        else:
            rest.append(argv[i])
            i += 1
    if len(rest) != 1:
        sys.stderr.write(__doc__)
        return 2
    data = build()
    with open(rest[0], "wb") as f:
        f.write(data)
    if layout:
        write_layout(layout)
    sys.stderr.write("mkpedll: %s, %d bytes, %d exports, 3 relocations, 1 import\n" %
                     (rest[0], len(data), len(EXPORTS)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
