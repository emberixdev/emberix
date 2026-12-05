# Emberix boot protocol (Milestone 1)

Both firmware paths end at the same kernel entry point, `_start` at physical `0x200000`
(`kernel/arch/x86_64/entry.S`), System V ABI, interrupts off, long mode, identity-mapped
low memory:

| register | UEFI path                       | BIOS path                          |
|----------|---------------------------------|------------------------------------|
| `%rdi`   | `struct eb_bootinfo *`          | `0x5000` (`struct eb_bios_handoff`)|
| `%rsi`   | `0x49464555` ("UEFI")           | `0x534F4942` ("BIOS")              |

`kernel/core/boot.c` is the only place that knows both formats. It produces one
`struct boot_state` (firmware kind, framebuffer, RSDP, raw memory regions) and the rest of
the kernel is firmware-agnostic. A wrong or missing magic, a version mismatch, an empty
memory map: each stops boot with a specific message (serial first, then screen).

## UEFI path (`boot/uefi`)

`BOOTX64.EFI` (PE32+, built from C by `tools/elf2efi.py`) reads
`\EFI\EMBERIX\KERNEL.ELF` from its own volume, validates every ELF header field with
overflow-safe arithmetic, places `PT_LOAD` segments at their physical addresses
(`AllocateAddress`, type `EfiLoaderCode` so the pages stay executable under EDK2's NX
policy), picks the framebuffer (firmware's current GOP mode, else any linear 32 bpp mode),
records ACPI/SMBIOS table pointers, snapshots the memory map, calls `ExitBootServices`
(retrying if the map key went stale) and jumps.

## BIOS path (`boot/bios`)

```
LBA 0        stage1  MBR: INT 13h extensions, loads stage 2
LBA 1..16    stage2  real mode -> A20 -> E820 -> VBE -> kernel load -> long mode
LBA 17..     flat kernel image (objcopy -O binary)
```

Stage 2 loads the kernel in 32 KiB chunks into a bounce buffer at `0x20000` and copies each
chunk above 1 MiB through a short protected-mode excursion (no unreal-mode tricks, which
BIOS segment reloads can silently undo). It then builds identity page tables for 4 GiB
(2 MiB pages) at `0x10000` and enters long mode. The hand-off block at `0x5000` carries the
raw E820 map, the VBE mode-info block, the boot drive and a TSC timestamp.

## Memory-map normalisation

UEFI descriptors and E820 entries are both converted into `struct mm_raw` and merged with
overlays (kernel image, framebuffer, first MiB) by `memmap_build()`: a boundary sweep where
the higher-priority type wins any overlap, usable ranges shrink inward to whole pages and
everything else grows outward. Unit-tested including a randomized invariant fuzz.

## Known gaps in Milestone 1

- The BIOS identity map marks all 4 GiB cacheable (framebuffer should be write-combining; Milestone 2 with PAT).
- Only the first 4 GiB is identity-mapped on BIOS; UEFI maps whatever the firmware mapped. Milestone 2 installs the kernel's own tables.
- Kernel is linked at a fixed physical address, not yet in the higher half.
- No Secure Boot signing; no `\EFI\EMBERIX` config file (the kernel path is fixed).
- BIOS boots from a raw disk image only (no partition table, no USB-stick/CD layouts yet).
