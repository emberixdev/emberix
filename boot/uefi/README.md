# boot/uefi

C loader for UEFI x86-64. `efi.h` is a minimal, spec-ordered subset of UEFI (no gnu-efi dependency);
`main.c` is the loader; `uefi.ld` + `tools/elf2efi.py` turn the ELF into `BOOTX64.EFI`.
See `docs/BOOT.md`.
