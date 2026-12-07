/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The desktop's icon set.
 *
 * The icons live in one shared icon file, /System/icons.icx: a directory of ids followed by
 * the PNGs that tools/mkicons.py drew, packed by tools/mkiconpack.py. The same bytes are
 * embedded in the kernel image as a fallback, so the desktop keeps its icons even when the
 * file is missing. icons_init() decodes them with the kernel's own PNG decoder into static
 * pixel pools. An icon that fails to decode stays empty and simply does not draw, so a broken
 * icon can never stop the boot.
 */
#ifndef GUI_ICONS_H
#define GUI_ICONS_H

#include "../image/image.h"

enum gui_icon {
	ICON_FOLDER = 0,
	ICON_FILE,
	ICON_PICTURE,
	ICON_PROGRAM,
	ICON_LIBRARY,
	ICON_WARNING,
	ICON_MARK,        /* 16x16: the start button, the title bars */
	ICON_MARK_LARGE,  /* 32x32: the desktop */
	ICON_VOLUME,      /* 16x16: the notification area's volume */
	ICON_NETWORK,     /* 16x16: the notification area's network */
	ICON_MINE,        /* 24x24: Minesweeper, only drawn at menu size */
	ICON_SNAKE,       /* 24x24: Snake */
	ICON_LIGHT,       /* 24x24: Lights Out */
	ICON_COUNT
};

/* The 24 px set: the same drawings, rendered at the size the menu uses them. */
#define ICON24_COUNT 10

/* How many blobs a pack carries: the enum's icons, then the 24 px set the menu draws with. */
#define ICON_PACK_ENTRIES (ICON_COUNT + ICON24_COUNT)

/* Decode every embedded icon, both sizes. Safe to call more than once; reports how many
 * decoded, which is ICON_PACK_ENTRIES when the whole pack is there. */
unsigned icons_init(void);
/* The decoded icon, or an empty image (px == NULL) when it is not there. */
const struct image *icon_image(enum gui_icon icon);
/* The icon drawn natively at `size` px: the menu's 24 px art where the set has it, and the
 * 16 px art otherwise. Never a scaled bitmap when a real one exists. */
const struct image *icon_image_at(enum gui_icon icon, int size);
/* Where the set came from: "file" (/System/icons.icx), "builtin" (the kernel's own copy) or
 * "none". And, in one short phrase, what happened, for the status line and the log. */
const char *icons_source(void);
const char *icons_note(void);

#endif
