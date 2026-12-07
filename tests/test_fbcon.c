/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The console's cell store across a mode change.
 *
 * The store must never be bigger than the grid it stores. An image that asks for 800x600 after
 * the firmware left the card at 1024x768 used to keep the larger capacity, and then a
 * save/restore round trip put back cells that are not on the screen any more: the screen came
 * back different, which is what the boot self-check caught at the user's resolution. This
 * switches 1024x768 -> 800x600 -> 1024x768 and round-trips the screen at each size.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <kernel.h>
#include "../kernel/mm/pmm.h"
#include "../kernel/mm/heap.h"
#include "../kernel/console/fbcon.h"
#include "harness.h"

#define ARENA (8 * MIB)
#define BIG_PX (1024 * 768)

static struct memmap mm;
static uint32_t screen[BIG_PX];
static uint32_t before[BIG_PX];

static void fb_at(unsigned w, unsigned h, struct eb_framebuffer *f)
{
	memset(f, 0, sizeof *f);
	f->width = w;
	f->height = h;
	f->pitch = w * 4;
	f->bpp = 32;
	f->base = (uint64_t)(uintptr_t)screen;
	f->size = (uint64_t)f->pitch * h;
	f->red_pos = 16;   f->red_size = 8;
	f->green_pos = 8;  f->green_size = 8;
	f->blue_pos = 0;   f->blue_size = 8;
}

/* one round trip: save, scribble over the screen, restore, and the screen is back exactly */
static bool round_trip(unsigned px)
{
	memcpy(before, screen, (size_t)px * 4);
	struct fbcon_saved saved;
	if (!fbcon_save(&saved))
		return false;
	fbcon_clear();
	fbcon_putc('X');
	fbcon_paint();
	if (!fbcon_restore(&saved))
		return false;
	return memcmp(screen, before, (size_t)px * 4) == 0;
}

int main(void)
{
	uint8_t *arena = aligned_alloc(4096, ARENA);
	struct mm_raw raw[] = { { 0x100000, ARENA - 0x100000, MEM_USABLE } };
	CHECK(memmap_build(&mm, raw, 1));
	CHECK(pmm_init(&mm, (uintptr_t)arena));
	heap_init();

	struct eb_framebuffer f;

	/* 1024x768: 128 by 48 cells, two bytes each */
	fb_at(1024, 768, &f);
	CHECK(fbcon_init(&f));
	CHECK(fbcon_store_bytes() == 128 * 48 * 2);
	fbcon_putc('A');
	fbcon_paint();
	CHECK(fbcon_store_bytes() == 128 * 48 * 2);   /* exactly the grid, not a rounded guess */
	CHECK(round_trip(BIG_PX));

	/* 800x600: the store shrinks with the grid instead of keeping the old capacity */
	fb_at(800, 600, &f);
	CHECK(fbcon_init(&f));
	CHECK(fbcon_store_bytes() == 100 * 37 * 2);
	fbcon_putc('B');
	fbcon_paint();
	CHECK(fbcon_store_bytes() == 100 * 37 * 2);
	CHECK(round_trip(800 * 600));

	/* and back up: it grows to the bigger grid, exactly */
	fb_at(1024, 768, &f);
	CHECK(fbcon_init(&f));
	CHECK(fbcon_store_bytes() == 128 * 48 * 2);
	CHECK(round_trip(BIG_PX));

	/* the free path: the store goes to nothing, and a paint takes it again at the grid */
	fbcon_store_release();
	CHECK(fbcon_store_bytes() == 0);
	fbcon_paint();
	CHECK(fbcon_store_bytes() == 128 * 48 * 2);

	/* a mode smaller than the store is taken at that size straight away: no stale capacity */
	fb_at(640, 480, &f);
	CHECK(fbcon_init(&f));
	CHECK(fbcon_store_bytes() == 80 * 30 * 2);
	CHECK(round_trip(640 * 480));

	free(arena);
	TEST_DONE();
}
