/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Fixed physical layout shared by the boot paths and the kernel.
 * Pure macros: this header is also included from assembly.
 */
#ifndef EMBERIX_LAYOUT_H
#define EMBERIX_LAYOUT_H

/* Kernel image is linked and loaded here (identity mapped until Milestone 2). */
#define KERNEL_PHYS_BASE   0x200000

#define BOOT_STACK_SIZE    0x10000   /* 64 KiB, lives in .bss */
#define IST_STACK_SIZE     0x4000    /* 16 KiB per IST entry */

/* Boot magics passed in %rsi to the kernel entry point. */
#define EMBERIX_BOOT_MAGIC_UEFI 0x49464555ULL  /* "UEFI" little-endian */
#define EMBERIX_BOOT_MAGIC_BIOS 0x534F4942ULL  /* "BIOS" little-endian */

/* Legacy BIOS hand-off block (written by boot/bios/stage2.S). */
#define BIOS_HANDOFF_ADDR  0x5000
#define BIOS_HANDOFF_MAGIC 0x58424D45u  /* "EMBX" little-endian */

/* Segment selectors (laid out so SYSCALL/SYSRET works in Milestone 4). */
#define SEL_KERNEL_CS   0x08
#define SEL_KERNEL_DS   0x10
#define SEL_USER_CS32   0x18
#define SEL_USER_DS     0x20
#define SEL_USER_CS64   0x28
#define SEL_TSS         0x30

/* The same two selectors with RPL 3, which is what an iretq frame and SYSRET use.
 *
 * 0.4.2-m4 panicked with #GP(0x28) on the iretq that enters ring 3, because the frame carried
 * the plain index 0x28 (RPL 0). The CPU requires the new CS's RPL to equal the new CPL, so a
 * frame that returns to DPL 3 with RPL 0 is refused even though the descriptor itself is
 * DPL 3. SS has the same rule. SYSRET sets both to RPL 3 by construction (STAR + 8 and + 16,
 * then OR 3), so the two paths agree only with these. */
#define SEL_USER_DS3    0x23
#define SEL_USER_CS64_3 0x2B
#define SEL_USER_CS32_3 0x1B

#endif
