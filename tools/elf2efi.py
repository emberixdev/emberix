#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Convert a position-independent x86-64 ELF (linked with boot/uefi/uefi.ld) to a
PE32+ UEFI application. Deterministic: no timestamps, no host paths.

Each PT_LOAD becomes one PE section (flags from p_flags). R_X86_64_RELATIVE
relocations are applied to the stored image (addend written in place) and
emitted as IMAGE_REL_BASED_DIR64 entries in .reloc. Any other dynamic
relocation type is a build error rather than a silent runtime crash.
"""
import struct
import sys

PAGE = 0x1000
SECT_ALIGN = 0x1000
FILE_ALIGN = 0x1000
R_X86_64_RELATIVE = 8


def die(msg):
    sys.exit("elf2efi: " + msg)


def align(v, a):
    return (v + a - 1) & ~(a - 1)


def main(src, dst):
    d = open(src, "rb").read()
    if d[:4] != b"\x7fELF" or d[4] != 2 or d[5] != 1:
        die("not a little-endian ELF64")
    (e_type, e_machine, _v, e_entry, e_phoff, e_shoff, _fl, _eh, e_phentsize,
     e_phnum, e_shentsize, e_shnum, e_shstrndx) = struct.unpack_from("<HHIQQQIHHHHHH", d, 16)
    if e_machine != 62:
        die("not an x86-64 ELF")

    loads = []
    for i in range(e_phnum):
        p_type, p_flags, p_off, p_va, _pa, p_fsz, p_msz, _al = struct.unpack_from(
            "<IIQQQQQQ", d, e_phoff + i * e_phentsize)
        if p_type == 1:
            loads.append((p_flags, p_off, p_va, p_fsz, p_msz))
    if not loads:
        die("no PT_LOAD segments")

    size_of_image = 0
    for fl, off, va, fsz, msz in loads:
        if va % SECT_ALIGN:
            die("segment at %#x is not %#x-aligned; check uefi.ld" % (va, SECT_ALIGN))
        if va < 0x1000:
            die("segment at %#x overlaps the PE headers" % va)
        size_of_image = max(size_of_image, align(va + msz, SECT_ALIGN))

    image = bytearray(size_of_image)
    for fl, off, va, fsz, msz in loads:
        image[va:va + fsz] = d[off:off + fsz]

    # Relocations from .rela.dyn (located through section headers).
    relocs = []
    shstr_off = struct.unpack_from("<Q", d, e_shoff + e_shstrndx * e_shentsize + 24)[0]
    for i in range(e_shnum):
        sh = struct.unpack_from("<IIQQQQIIQQ", d, e_shoff + i * e_shentsize)
        name_off, sh_type, _f, _addr, sh_off, sh_size = sh[0], sh[1], sh[2], sh[3], sh[4], sh[5]
        name = d[shstr_off + name_off:d.index(b"\0", shstr_off + name_off)].decode()
        if sh_type == 4 and name == ".rela.dyn":
            for j in range(0, sh_size, 24):
                r_off, r_info, r_add = struct.unpack_from("<QQq", d, sh_off + j)
                if (r_info & 0xFFFFFFFF) != R_X86_64_RELATIVE:
                    die("unsupported relocation type %d at %#x" % (r_info & 0xFFFFFFFF, r_off))
                if r_off + 8 > size_of_image:
                    die("relocation outside image")
                struct.pack_into("<Q", image, r_off, r_add & 0xFFFFFFFFFFFFFFFF)
                relocs.append(r_off)
    relocs.sort()

    # Build .reloc: one block per 4 KiB page.
    reloc = bytearray()
    i = 0
    while i < len(relocs):
        page = relocs[i] & ~0xFFF
        ents = []
        while i < len(relocs) and (relocs[i] & ~0xFFF) == page:
            ents.append((10 << 12) | (relocs[i] & 0xFFF))
            i += 1
        if len(ents) % 2:
            ents.append(0)           # pad block to 4 bytes
        reloc += struct.pack("<II", page, 8 + 2 * len(ents))
        reloc += struct.pack("<%dH" % len(ents), *ents)
    if not reloc:
        reloc = struct.pack("<II", 0, 8)

    sections = []   # (name, rva, vsize, data, characteristics)
    names = {5: ".text", 4: ".rodata", 6: ".data", 7: ".text", 1: ".text", 2: ".data", 3: ".data"}
    used = {}
    for fl, off, va, fsz, msz in loads:
        ch = 0x40000000                                     # readable
        if fl & 1:
            ch |= 0x20000020                                # code | execute
        else:
            ch |= 0x00000040                                # initialized data
        if fl & 2:
            ch |= 0x80000000                                # writable
        base = names.get(fl & 7, ".seg")
        n = used.get(base, 0)
        used[base] = n + 1
        nm = base if n == 0 else base + str(n)
        sections.append((nm, va, msz, bytes(image[va:va + align(max(fsz, 1), FILE_ALIGN)]), ch))

    reloc_rva = size_of_image
    sections.append((".reloc", reloc_rva, len(reloc), bytes(reloc), 0x42000040))
    size_of_image = align(reloc_rva + len(reloc), SECT_ALIGN)

    nsec = len(sections)
    headers_size = align(0x40 + 4 + 20 + 240 + 40 * nsec, FILE_ALIGN)

    # Entry point: ELF e_entry is an RVA-equivalent because we link at base 0.
    text = [s for s in sections if s[4] & 0x20000000]
    if not text or not (text[0][1] <= e_entry < text[0][1] + text[0][2]):
        die("entry point %#x is not inside the code section" % e_entry)

    code_size = sum(align(len(s[3]), FILE_ALIGN) for s in sections if s[4] & 0x20)
    init_size = sum(align(len(s[3]), FILE_ALIGN) for s in sections if not s[4] & 0x20)

    out = bytearray()
    out += b"MZ" + b"\0" * 58 + struct.pack("<I", 0x40)
    out += b"PE\0\0"
    out += struct.pack("<HHIIIHH", 0x8664, nsec, 0, 0, 0, 240, 0x0022)
    out += struct.pack("<HBBIIIII", 0x20B, 0, 0, code_size, init_size, 0, e_entry, text[0][1])
    out += struct.pack("<Q", 0)                                   # ImageBase
    out += struct.pack("<II", SECT_ALIGN, FILE_ALIGN)
    out += struct.pack("<HHHHHH", 0, 0, 0, 0, 0, 0)               # os / image / subsystem versions
    out += struct.pack("<III", 0, size_of_image, headers_size)    # Win32Version, SizeOfImage, SizeOfHeaders
    out += struct.pack("<IHH", 0, 10, 0x0100)                     # CheckSum, Subsystem=EFI app, NX_COMPAT
    out += struct.pack("<QQQQ", 0x100000, 0x1000, 0x100000, 0x1000)
    out += struct.pack("<II", 0, 16)
    for idx in range(16):
        if idx == 5:
            out += struct.pack("<II", reloc_rva, len(reloc))
        else:
            out += struct.pack("<II", 0, 0)
    ptr = headers_size
    for nm, rva, vsize, data, ch in sections:
        raw = align(len(data), FILE_ALIGN)
        out += struct.pack("<8sIIIIIIHHI", nm.encode(), vsize, rva, raw, ptr, 0, 0, 0, 0, ch)
        ptr += raw
    out += b"\0" * (headers_size - len(out))
    for nm, rva, vsize, data, ch in sections:
        out += data + b"\0" * (align(len(data), FILE_ALIGN) - len(data))
    open(dst, "wb").write(out)
    print("elf2efi: %s: %d sections, %d relocations, %d bytes" % (dst, nsec, len(relocs), len(out)))


if __name__ == "__main__":
    if len(sys.argv) != 3:
        die("usage: elf2efi.py in.elf out.efi")
    main(sys.argv[1], sys.argv[2])
