/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The rasteriser in a window: a turning cube drawn by kernel/gpu/gl.c into the window's own
 * surface, depth tested, one frame per paint. Space pauses, the arrows turn it by hand.
 */
#ifndef GUI_GLAPP_H
#define GUI_GLAPP_H
#include "apps.h"
#include "../gpu/gl.h"

struct app *app_open_gl(void);
/* Projection, model-view and the six coloured faces, into a ready gl_ctx. */
void glapp_draw_cube(struct gl_ctx *g, unsigned angle);
void glapp_redraw(struct app *a);
bool glapp_key(struct app *a, char c);
bool glapp_special(struct app *a, enum gui_key k);
/* Triangles the last frame drew (12 faces' worth: a cube is 6 quads = 12 triangles). */
unsigned glapp_last_triangles(void);
#endif
