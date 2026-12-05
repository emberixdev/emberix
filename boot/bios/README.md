# boot/bios

Legacy BIOS path: `stage1.S` (512-byte MBR) and `stage2.S` (real mode to long mode).
Assembled with `as --32`; far jumps and the 64-bit tail are emitted as raw bytes so the result
does not depend on assembler mode support. See `docs/BOOT.md`.
