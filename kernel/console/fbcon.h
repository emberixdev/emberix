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
/* Keep the top `px` pixels for a band the system draws; the grid starts below it. Returns the
 * rows left. 0 restores the whole screen. */
unsigned fbcon_set_top(unsigned px);
unsigned fbcon_rows(void);
unsigned fbcon_top(void);
#endif
