/* SPDX-License-Identifier: Apache-2.0 */
#ifndef FBCON_H
#define FBCON_H
#include <emberix/bootinfo.h>

extern const uint8_t font8x16[95][16];

bool fbcon_init(const struct eb_framebuffer *fb);
bool fbcon_active(void);
/* The framebuffer the desktop draws into, or NULL when there is none. pitch is in bytes. */
uint32_t *fbcon_framebuffer(int *w, int *h, int *pitch);
void fbcon_putc(char c);
void fbcon_set_color(uint32_t fg_rgb, uint32_t bg_rgb);
void fbcon_clear(void);
/* Repaint the whole console area from the console's own cell store. */
void fbcon_paint(void);
/* The one owner of the cell store: allocated by the first write or paint that needs it, and
 * this is the only thing that gives it back. */
void fbcon_store_release(void);
size_t fbcon_store_bytes(void);
/* Everything the console owns, for a check that has to borrow it: save before, restore after, and
 * the screen is exactly as it was. */
struct fbcon_saved {
	uint16_t *cells;
	size_t bytes;
	uint32_t cx, cy, top, rows;
};
bool fbcon_save(struct fbcon_saved *s);
bool fbcon_restore(struct fbcon_saved *s);
/* Restore hands the grid back but keeps the snapshot, so a caller can compare what it took with
 * what is there now. The caller that saved is the one that frees. */
void fbcon_saved_free(struct fbcon_saved *s);
const uint16_t *fbcon_store_cells(void);
/* Keep the top `px` pixels for a band the system draws; the grid starts below it. Returns the
 * rows left. 0 restores the whole screen. */
unsigned fbcon_set_top(unsigned px);
unsigned fbcon_rows(void);
/* The grid's width and height in cells, for anything that has to map a pixel to a cell. */
unsigned fbcon_cols(void);
void fbcon_cell_put(unsigned col, unsigned row, char ch, uint32_t fg_rgb, uint32_t bg_rgb);
unsigned fbcon_top(void);
#endif
