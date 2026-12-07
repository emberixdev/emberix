/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The desktop's icon set, read out of one shared icon file.
 *
 * The icons are not eight separate symbols any more: tools/mkicons.py draws them and
 * tools/mkiconpack.py packs them into a single resource, icons.icx, the way Windows keeps its
 * standard icons inside one library rather than one file per picture. The kernel reads the
 * pack's directory, finds each icon by its id and decodes only that blob with its own PNG
 * decoder.
 *
 * Two copies of the pack exist: /System/icons.icx on disk, and the same bytes embedded in the
 * kernel image as the fallback. icons_init() prefers the file, so the icon set is a system
 * file that can be replaced, and falls back to the embedded copy when the file is missing or
 * damaged. Either way a bad icon leaves an empty slot and never stops the boot.
 */
#include <kernel.h>
#include "icons.h"
#ifndef HOST_TEST
#include "../fs/vfs.h"
#endif

extern const uint8_t builtin_img_icons_icx[];
extern const size_t builtin_img_icons_icx_size;

#define ICON_PACK_MAX (48 * 1024)   /* the largest pack the file reader will take */
#define ICON_PACK_ENTRY 12          /* id, reserved, offset, length */
#define ICON_PACK_MAX_ICONS 32
#define ICON_SMALL_PX (16 * 16)
#define ICON_LARGE_PX (32 * 32)
#define ICON_MENU_PX (24 * 24)
/* The 24 px set rides in the same pack under ids from 100, in this order; the order matches
 * tools/mkiconpack.py's ICONS24 list. */
#define ICON24_ID_BASE 100u

static uint32_t pool_small[11][ICON_SMALL_PX];
static uint32_t pool_mark[ICON_SMALL_PX];
static uint32_t pool_mark_large[ICON_LARGE_PX];
static uint32_t pool_24[ICON24_COUNT][ICON_MENU_PX];
static struct image icons24[ICON24_COUNT];
static struct image icons[ICON_COUNT];
static const char *pack_from = "none";
static const char *pack_why = "not read yet";

struct icon_slot {
	uint32_t *pool;
	size_t pool_px;
};

static const struct icon_slot slots[ICON_COUNT] = {
	{ pool_small[0], ICON_SMALL_PX },  { pool_small[1], ICON_SMALL_PX },
	{ pool_small[2], ICON_SMALL_PX },  { pool_small[3], ICON_SMALL_PX },
	{ pool_small[4], ICON_SMALL_PX },  { pool_small[5], ICON_SMALL_PX },
	{ pool_mark, ICON_SMALL_PX },      { pool_mark_large, ICON_LARGE_PX },
	{ pool_small[6], ICON_SMALL_PX },  { pool_small[7], ICON_SMALL_PX },
	{ pool_small[8], ICON_SMALL_PX },  { pool_small[9], ICON_SMALL_PX },
	{ pool_small[10], ICON_SMALL_PX },
};

static uint16_t rd16(const uint8_t *p)
{
	return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t rd32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
	       ((uint32_t)p[3] << 24);
}

/* The pack is a header, a directory and blobs. Anything that does not add up is refused as a
 * whole: a half-trusted pack would hand out lengths past the end of the buffer. */
static bool pack_ok(const uint8_t *p, size_t n)
{
	if (!p || n < 8)
		return false;
	if (p[0] != 'E' || p[1] != 'I' || p[2] != 'C' || p[3] != 'X')
		return false;
	if (rd16(p + 4) != 1)
		return false;
	unsigned count = rd16(p + 6);
	if (count == 0 || count > ICON_PACK_MAX_ICONS)
		return false;
	if (n < 8 + (size_t)count * ICON_PACK_ENTRY)
		return false;
	for (unsigned i = 0; i < count; i++) {
		const uint8_t *e = p + 8 + (size_t)i * ICON_PACK_ENTRY;
		uint32_t off = rd32(e + 4), len = rd32(e + 8);
		if (len == 0 || off > n || len > n - off)
			return false;
	}
	return true;
}

/* The blob for one id, or false when the pack does not carry it. */
static bool pack_find(const uint8_t *p, size_t n, unsigned id, const uint8_t **out, size_t *len)
{
	(void)n;   /* pack_ok() has already checked every entry against the buffer */
	unsigned count = rd16(p + 6);
	for (unsigned i = 0; i < count; i++) {
		const uint8_t *e = p + 8 + (size_t)i * ICON_PACK_ENTRY;
		if (rd16(e) != id)
			continue;
		*out = p + rd32(e + 4);
		*len = rd32(e + 8);
		return true;
	}
	return false;
}

/* Pick the pack: the file on disk first, then the copy inside the kernel image. */
static const uint8_t *pack_pick(size_t *len)
{
#ifdef HOST_TEST
	pack_from = "builtin";
	pack_why = "host test: no filesystem";
	if (pack_ok(builtin_img_icons_icx, builtin_img_icons_icx_size)) {
		*len = builtin_img_icons_icx_size;
		return builtin_img_icons_icx;
	}
	pack_why = "the embedded pack is malformed";
	return NULL;
#else
	static uint8_t filebuf[ICON_PACK_MAX];
	int node = vfs_find("/System/icons.icx");
	if (node >= 0) {
		size_t sz = vfs_size(node);
		if (sz == 0 || sz > sizeof(filebuf)) {
			pack_why = "/System/icons.icx is the wrong size";
		} else if (vfs_read(node, 0, filebuf, sz) != sz) {
			pack_why = "/System/icons.icx did not read back";
		} else if (!pack_ok(filebuf, sz)) {
			pack_why = "/System/icons.icx is not an icon pack";
		} else {
			pack_from = "file";
			pack_why = "/System/icons.icx";
			*len = sz;
			return filebuf;
		}
	} else {
		pack_why = "there is no /System/icons.icx";
	}
	if (pack_ok(builtin_img_icons_icx, builtin_img_icons_icx_size)) {
		pack_from = "builtin";
		*len = builtin_img_icons_icx_size;
		return builtin_img_icons_icx;
	}
	pack_why = "the embedded pack is malformed";
	return NULL;
#endif
}

unsigned icons_init(void)
{
	size_t pack_len = 0;
	const uint8_t *pack = pack_pick(&pack_len);
	for (unsigned i = 0; i < ICON_COUNT; i++)
		memset(&icons[i], 0, sizeof(icons[i]));
	for (unsigned i = 0; i < ICON24_COUNT; i++)
		memset(&icons24[i], 0, sizeof(icons24[i]));
	if (!pack)
		return 0;
	unsigned ok = 0;
	for (unsigned i = 0; i < ICON_COUNT; i++) {
		const uint8_t *blob = NULL;
		size_t len = 0;
		if (!pack_find(pack, pack_len, i, &blob, &len))
			continue;
		if (img_decode(blob, len, &icons[i], slots[i].pool, slots[i].pool_px) == IMG_OK)
			ok++;
	}
	for (unsigned i = 0; i < ICON24_COUNT; i++) {
		const uint8_t *blob = NULL;
		size_t len = 0;
		if (!pack_find(pack, pack_len, ICON24_ID_BASE + i, &blob, &len))
			continue;
		if (img_decode(blob, len, &icons24[i], pool_24[i], ICON_MENU_PX) == IMG_OK)
			ok++;
	}
	return ok;
}

const struct image *icon_image(enum gui_icon icon)
{
	static struct image empty;
	if ((unsigned)icon >= (unsigned)ICON_COUNT)
		return &empty;
	return &icons[icon];
}

/* The icons the pack carries at 24 px, in the pack's order. */
static const enum gui_icon icons24_map[ICON24_COUNT] = {
	ICON_FOLDER, ICON_FILE, ICON_PICTURE, ICON_PROGRAM, ICON_LIBRARY, ICON_WARNING, ICON_MARK,
	ICON_MINE, ICON_SNAKE, ICON_LIGHT,
};

const struct image *icon_image_at(enum gui_icon icon, int size)
{
	if (size >= 20 && size <= 32) {
		for (unsigned i = 0; i < ICON24_COUNT; i++)
			if (icons24_map[i] == icon && icons24[i].px)
				return &icons24[i];
	}
	return icon_image(icon);
}

const char *icons_source(void)
{
	return pack_from;
}

const char *icons_note(void)
{
	return pack_why;
}
