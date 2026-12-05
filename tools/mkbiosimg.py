#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Assemble the legacy-BIOS disk image:
    LBA 0        stage 1 (MBR, 512 bytes, 0x55AA)
    LBA 1..16    stage 2 (padded to 16 sectors, kernel LBA/size patched in)
    LBA 17..     flat kernel image (objcopy -O binary of kernel.elf)
Image size is padded to a 1 MiB multiple (QEMU/real disks want whole sectors).
"""
import struct
import sys

SECTOR = 512
STAGE2_SECTORS = 16          # must match stage1.S `dap`
KERNEL_LBA = 1 + STAGE2_SECTORS


def main(s1, s2, kern, out):
    a = open(s1, "rb").read()
    b = bytearray(open(s2, "rb").read())
    k = open(kern, "rb").read()
    if len(a) != SECTOR or a[510:512] != b"\x55\xaa":
        sys.exit("mkbiosimg: stage 1 must be exactly 512 bytes ending in 0x55AA (got %d)" % len(a))
    if len(b) > STAGE2_SECTORS * SECTOR:
        sys.exit("mkbiosimg: stage 2 is %d bytes, limit is %d" % (len(b), STAGE2_SECTORS * SECTOR))
    if not k:
        sys.exit("mkbiosimg: kernel image is empty")
    b[4:12] = struct.pack("<II", KERNEL_LBA, len(k))
    b += b"\0" * (STAGE2_SECTORS * SECTOR - len(b))
    img = bytearray(a) + b + k
    img += b"\0" * (-len(img) % (1 << 20))
    open(out, "wb").write(img)
    print("mkbiosimg: %s: stage2 %d B, kernel %d B at LBA %d, image %d B" %
          (out, len(open(s2, 'rb').read()), len(k), KERNEL_LBA, len(img)))


if __name__ == "__main__":
    if len(sys.argv) != 5:
        sys.exit("usage: mkbiosimg.py stage1.bin stage2.bin kernel.bin out.img")
    main(*sys.argv[1:])
