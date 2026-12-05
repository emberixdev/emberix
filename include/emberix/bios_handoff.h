/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Boot protocol, legacy BIOS flavour.
 *
 * boot/bios/stage2.S fills this block at physical 0x5000 using raw offsets,
 * so the offsets below are part of the ABI and are checked with static
 * asserts. Entry: %rdi = BIOS_HANDOFF_ADDR, %rsi = EMBERIX_BOOT_MAGIC_BIOS.
 */
#ifndef EMBERIX_BIOS_HANDOFF_H
#define EMBERIX_BIOS_HANDOFF_H

#include <emberix/types.h>

#define BIOS_MAX_E820 128

struct eb_e820_entry {
	uint64_t base;
	uint64_t length;
	uint32_t type;      /* 1 usable, 2 reserved, 3 ACPI reclaim, 4 ACPI NVS, 5 bad */
	uint32_t ext_attr;  /* ACPI 3.0 extended attributes; bit 0 clear = ignore entry */
} __packed;

/* VBE 2.0 ModeInfoBlock: only the fields the kernel reads. */
struct eb_vbe_mode_info {
	uint16_t attributes;        /* 0x00 */
	uint8_t  win_a, win_b;      /* 0x02 */
	uint16_t granularity;       /* 0x04 */
	uint16_t win_size;          /* 0x06 */
	uint16_t seg_a, seg_b;      /* 0x08 */
	uint32_t win_func;          /* 0x0C */
	uint16_t pitch;             /* 0x10 */
	uint16_t width;             /* 0x12 */
	uint16_t height;            /* 0x14 */
	uint8_t  char_w, char_h;    /* 0x16 */
	uint8_t  planes;            /* 0x18 */
	uint8_t  bpp;               /* 0x19 */
	uint8_t  banks;             /* 0x1A */
	uint8_t  memory_model;      /* 0x1B */
	uint8_t  bank_size;         /* 0x1C */
	uint8_t  image_pages;       /* 0x1D */
	uint8_t  reserved0;         /* 0x1E */
	uint8_t  red_size, red_pos;     /* 0x1F */
	uint8_t  green_size, green_pos; /* 0x21 */
	uint8_t  blue_size, blue_pos;   /* 0x23 */
	uint8_t  rsvd_size, rsvd_pos;   /* 0x25 */
	uint8_t  direct_color_info;     /* 0x27 */
	uint32_t phys_base;         /* 0x28 */
	uint8_t  rest[256 - 0x2C];
} __packed;

struct eb_bios_handoff {
	uint32_t magic;             /* 0x00 BIOS_HANDOFF_MAGIC */
	uint32_t e820_count;        /* 0x04 */
	uint32_t boot_drive;        /* 0x08 BIOS drive number (DL) */
	uint32_t vbe_ok;            /* 0x0C 1 if a linear 32bpp mode was set */
	uint64_t kernel_phys;       /* 0x10 */
	uint64_t kernel_bytes;      /* 0x18 */
	uint32_t vbe_mode;          /* 0x20 */
	uint32_t pad0;              /* 0x24 */
	uint64_t tsc_stage2;        /* 0x28 RDTSC at start of stage 2 */
	uint8_t  pad1[0x40 - 0x30];
	struct eb_vbe_mode_info vbe;                      /* 0x40 */
	uint8_t  pad2[0x200 - 0x140];
	struct eb_e820_entry e820[BIOS_MAX_E820];         /* 0x200 */
} __packed;

_Static_assert(__builtin_offsetof(struct eb_bios_handoff, kernel_phys) == 0x10, "abi");
_Static_assert(__builtin_offsetof(struct eb_bios_handoff, vbe_mode) == 0x20, "abi");
_Static_assert(__builtin_offsetof(struct eb_bios_handoff, tsc_stage2) == 0x28, "abi");
_Static_assert(__builtin_offsetof(struct eb_bios_handoff, vbe) == 0x40, "abi");
_Static_assert(__builtin_offsetof(struct eb_bios_handoff, e820) == 0x200, "abi");
_Static_assert(__builtin_offsetof(struct eb_vbe_mode_info, pitch) == 0x10, "abi");
_Static_assert(__builtin_offsetof(struct eb_vbe_mode_info, bpp) == 0x19, "abi");
_Static_assert(__builtin_offsetof(struct eb_vbe_mode_info, red_size) == 0x1F, "abi");
_Static_assert(__builtin_offsetof(struct eb_vbe_mode_info, phys_base) == 0x28, "abi");
_Static_assert(sizeof(struct eb_vbe_mode_info) == 256, "abi");

#endif
