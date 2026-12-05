#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Build the tiny windowed PE32+ executable the Win32 personality is checked against.

There is no Windows toolchain here, so this writes the image itself: a real AMD64 PE32+
executable (subsystem 2, GUI), one code section, an import directory that names

    user32.dll!MessageBoxW        show a message box with a caption and a line of text
    user32.dll!CreateWindowExW    open a window with a title
    kernel32.dll!ExitProcess      leave with a code

and the entry point that calls them, in order, with the text it carries in its own .rdata:

    MessageBoxW(NULL, L"Hello from a real PE .exe", L"test.exe", MB_OK)
    CreateWindowExW(0, L"EmberixTestWindow", L"Emberix Test", WS_OVERLAPPEDWINDOW, 40, 40,
                    420, 220, NULL, NULL, NULL, NULL)
    ExitProcess(0)

The code is position independent: every string is reached with a RIP-relative lea and every
import through the IAT, so the loader may map it wherever it likes without relocating it.
The image base is still declared, because a PE has one.

Usage: mkpeexe.py OUT.exe
"""
import struct
import sys

IMAGE_BASE = 0x140000000
SECT_ALIGN = 0x1000
FILE_ALIGN = 0x200

TEXT_RVA, TEXT_RAW = 0x1000, 0x400
RDATA_RVA, RDATA_RAW = 0x2000, 0x600
FILE_SIZE = 0x800
IMAGE_SIZE = 0x3000
HEADERS_SIZE = 0x400

# .rdata layout: imports, their names, the strings, and one relocation block that only says
# "this image has no absolute addresses to fix".
IMPORT_RVA = RDATA_RVA + 0x000        # 3 descriptors (2 + the null one) = 60 bytes
DLL1_NAME_RVA = RDATA_RVA + 0x040     # "user32.dll"
DLL2_NAME_RVA = RDATA_RVA + 0x050     # "kernel32.dll"
INT1_RVA = RDATA_RVA + 0x060          # MessageBoxW, CreateWindowExW, null
IAT1_RVA = RDATA_RVA + 0x080
INT2_RVA = RDATA_RVA + 0x0A0          # ExitProcess, null
IAT2_RVA = RDATA_RVA + 0x0B0
HN_MSGBOX_RVA = RDATA_RVA + 0x0C0
HN_CREATE_RVA = RDATA_RVA + 0x0D0
HN_EXIT_RVA = RDATA_RVA + 0x0F0
W_TEXT_RVA = RDATA_RVA + 0x110
W_CAPTION_RVA = RDATA_RVA + 0x150
W_CLASS_RVA = RDATA_RVA + 0x170
W_TITLE_RVA = RDATA_RVA + 0x1A0
RELOC_RVA = RDATA_RVA + 0x1E0

TEXT = "Hello from a real PE .exe"
CAPTION = "test.exe"
CLASS = "EmberixTestWindow"
TITLE = "Emberix Test"


def wstr(s):
    return s.encode("utf-16-le") + b"\0\0"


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
    u16(coff + 0, 0x8664)      # Machine: AMD64
    u16(coff + 2, 2)           # NumberOfSections
    u32(coff + 4, 0x65000000)  # TimeDateStamp
    u16(coff + 16, 0xF0)       # SizeOfOptionalHeader
    u16(coff + 18, 0x0022)     # EXECUTABLE_IMAGE | LARGE_ADDRESS_AWARE (no DLL flag)

    # ---- PE32+ optional header ----
    opt = 0x58
    u16(opt + 0, 0x20B)
    u32(opt + 16, TEXT_RVA)            # AddressOfEntryPoint
    u64(opt + 24, IMAGE_BASE)
    u32(opt + 32, SECT_ALIGN)
    u32(opt + 36, FILE_ALIGN)
    u16(opt + 40, 6)                   # MajorOperatingSystemVersion
    u16(opt + 48, 6)                   # MajorSubsystemVersion
    u32(opt + 56, IMAGE_SIZE)
    u32(opt + 60, HEADERS_SIZE)
    u16(opt + 68, 2)                   # Subsystem: WINDOWS_GUI
    u32(opt + 108, 16)                 # NumberOfRvaAndSizes
    dirs = opt + 112
    u32(dirs + 1 * 8, IMPORT_RVA)
    u32(dirs + 1 * 8 + 4, 60)
    u32(dirs + 5 * 8, RELOC_RVA)
    u32(dirs + 5 * 8 + 4, 12)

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

    section(0, ".text", 0x200, TEXT_RVA, 0x200, TEXT_RAW, 0x60000020)    # code, execute, read
    section(1, ".rdata", 0x200, RDATA_RVA, 0x200, RDATA_RAW, 0x40000040)  # data, read

    # ---- .text: the program ----
    code = bytearray()
    fixups = []          # (offset in code, rva the instruction must reach)

    def emit(data):
        code.extend(data)

    def lea(reg_op, target_rva):
        """lea reg, [rip + disp32]"""
        fixups.append((len(code), target_rva, 7))
        emit(reg_op + b"\0\0\0\0")

    def call_iat(slot_rva):
        fixups.append((len(code), slot_rva, 6))
        emit(b"\xFF\x15\0\0\0\0")          # call qword ptr [rip+disp32]

    emit(b"\x48\x83\xEC\x68")               # sub rsp, 0x68   (shadow + 8 stack args)
    emit(b"\x31\xC9")                       # xor ecx, ecx    hwnd = NULL
    lea(b"\x48\x8D\x15", W_TEXT_RVA)        # lea rdx, [rip+text]
    lea(b"\x4C\x8D\x05", W_CAPTION_RVA)     # lea r8,  [rip+caption]
    emit(b"\x45\x31\xC9")                   # xor r9d, r9d    MB_OK
    call_iat(IAT1_RVA)                      # MessageBoxW(...)
    emit(b"\x31\xC9")                       # xor ecx, ecx    exStyle = 0
    lea(b"\x48\x8D\x15", W_CLASS_RVA)       # lea rdx, [rip+class]
    lea(b"\x4C\x8D\x05", W_TITLE_RVA)       # lea r8,  [rip+title]
    emit(b"\x41\xB9\x00\x00\xCF\x00")       # mov r9d, WS_OVERLAPPEDWINDOW
    emit(b"\xC7\x44\x24\x20" + struct.pack("<i", 40))    # [rsp+0x20] = x
    emit(b"\xC7\x44\x24\x28" + struct.pack("<i", 40))    # [rsp+0x28] = y
    emit(b"\xC7\x44\x24\x30" + struct.pack("<i", 420))   # [rsp+0x30] = w
    emit(b"\xC7\x44\x24\x38" + struct.pack("<i", 220))   # [rsp+0x38] = h
    emit(b"\x31\xC0")                                    # xor eax, eax
    for off in (0x40, 0x48, 0x50, 0x58):                 # parent, menu, instance, param
        emit(b"\x48\x89\x44\x24" + bytes([off]))
    call_iat(IAT1_RVA + 8)                  # CreateWindowExW(...)
    emit(b"\x31\xC9")                       # xor ecx, ecx    exit code 0
    call_iat(IAT2_RVA)                      # ExitProcess(0)
    emit(b"\x48\x83\xC4\x68")               # add rsp, 0x68
    emit(b"\xC3")                           # ret

    for at, target, length in fixups:
        end = TEXT_RVA + at + length        # the disp32 ends the instruction
        disp = target - end
        code[at + length - 4:at + length] = struct.pack("<i", disp)
    if len(code) > 0x200:
        raise SystemExit("mkpeexe: the code outgrew its section (%d bytes)" % len(code))
    w(TEXT_RAW, bytes(code))

    # ---- .rdata: import descriptors ----
    r = RDATA_RAW

    def rva(rv):
        return r + (rv - RDATA_RVA)

    imp = rva(IMPORT_RVA)
    u32(imp + 0, INT1_RVA)
    u32(imp + 12, DLL1_NAME_RVA)
    u32(imp + 16, IAT1_RVA)
    u32(imp + 20, INT2_RVA)
    u32(imp + 32, DLL2_NAME_RVA)
    u32(imp + 36, IAT2_RVA)
    # the third descriptor stays all zero: the end of the list

    w(rva(DLL1_NAME_RVA), b"user32.dll\0")
    w(rva(DLL2_NAME_RVA), b"kernel32.dll\0")

    u64(rva(INT1_RVA) + 0, HN_MSGBOX_RVA)
    u64(rva(INT1_RVA) + 8, HN_CREATE_RVA)
    u64(rva(INT1_RVA) + 16, 0)
    u64(rva(IAT1_RVA) + 0, HN_MSGBOX_RVA)
    u64(rva(IAT1_RVA) + 8, HN_CREATE_RVA)
    u64(rva(IAT1_RVA) + 16, 0)
    u64(rva(INT2_RVA) + 0, HN_EXIT_RVA)
    u64(rva(INT2_RVA) + 8, 0)
    u64(rva(IAT2_RVA) + 0, HN_EXIT_RVA)
    u64(rva(IAT2_RVA) + 8, 0)

    w(rva(HN_MSGBOX_RVA), b"\0\0MessageBoxW\0")
    w(rva(HN_CREATE_RVA), b"\0\0CreateWindowExW\0")
    w(rva(HN_EXIT_RVA), b"\0\0ExitProcess\0")

    # ---- .rdata: the strings the program carries ----
    w(rva(W_TEXT_RVA), wstr(TEXT))
    w(rva(W_CAPTION_RVA), wstr(CAPTION))
    w(rva(W_CLASS_RVA), wstr(CLASS))
    w(rva(W_TITLE_RVA), wstr(TITLE))

    # ---- .rdata: one relocation block with no fixups in it ----
    rel = rva(RELOC_RVA)
    u32(rel + 0, TEXT_RVA)
    u32(rel + 4, 12)
    u16(rel + 8, 0)                          # IMAGE_REL_BASED_ABSOLUTE, padding
    u16(rel + 10, 0)

    # ---- nothing may overlap ----
    regions = sorted([
        ("import descriptors", IMPORT_RVA, 60),
        ("user32 name", DLL1_NAME_RVA, len("user32.dll") + 1),
        ("kernel32 name", DLL2_NAME_RVA, len("kernel32.dll") + 1),
        ("user32 INT", INT1_RVA, 24),
        ("user32 IAT", IAT1_RVA, 24),
        ("kernel32 INT", INT2_RVA, 16),
        ("kernel32 IAT", IAT2_RVA, 16),
        ("MessageBoxW", HN_MSGBOX_RVA, 2 + len("MessageBoxW") + 1),
        ("CreateWindowExW", HN_CREATE_RVA, 2 + len("CreateWindowExW") + 1),
        ("ExitProcess", HN_EXIT_RVA, 2 + len("ExitProcess") + 1),
        ("text", W_TEXT_RVA, len(wstr(TEXT))),
        ("caption", W_CAPTION_RVA, len(wstr(CAPTION))),
        ("class", W_CLASS_RVA, len(wstr(CLASS))),
        ("title", W_TITLE_RVA, len(wstr(TITLE))),
        ("relocations", RELOC_RVA, 12),
    ], key=lambda x: x[1])
    for i in range(len(regions) - 1):
        end = regions[i][1] + regions[i][2]
        if end > regions[i + 1][1]:
            raise SystemExit("mkpeexe: %s runs into %s" % (regions[i][0], regions[i + 1][0]))
    if regions[-1][1] + regions[-1][2] > RDATA_RVA + 0x200:
        raise SystemExit("mkpeexe: .rdata overflows its section")
    return bytes(b)


def main(argv):
    if len(argv) != 2:
        sys.stderr.write(__doc__)
        return 2
    data = build()
    with open(argv[1], "wb") as f:
        f.write(data)
    sys.stderr.write("mkpeexe: %s, %d bytes, 1 section of code, 3 imports, subsystem 2 (GUI)\n" %
                     (argv[1], len(data)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
