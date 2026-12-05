/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "glapp.h"
#include "wm.h"
#include "text.h"
#include "../gpu/gl.h"

#define GL_SIDE 320

/* one depth buffer, for the largest square viewport; each frame clears its own part */
static int32_t zbuf[GL_SIDE * GL_SIDE];
static unsigned last_tris;

static void quad3(struct gl_ctx *g, const int32_t v[12], uint32_t rgb)
{
	gl_color(g, (uint8_t)(rgb >> 16), (uint8_t)(rgb >> 8), (uint8_t)rgb);
	gl_begin(g, GL_QUADS);
	for (int i = 0; i < 4; i++)
		gl_vertex(g, v[i * 3], v[i * 3 + 1], v[i * 3 + 2]);
	gl_end(g);
}

/* Six faces of a cube of half-size q, each its own colour. */
static void cube(struct gl_ctx *g, int32_t q)
{
	static const uint32_t f[6] = { 0xE05555u, 0x55C070u, 0x4070E0u, 0xE0B040u, 0xA050D0u, 0x40C0C0u };
	const int32_t front[12] = { -q, -q, q, q, -q, q, q, q, q, -q, q, q };
	const int32_t back[12] = { -q, -q, -q, -q, q, -q, q, q, -q, q, -q, -q };
	const int32_t left[12] = { -q, -q, -q, -q, -q, q, -q, q, q, -q, q, -q };
	const int32_t right[12] = { q, -q, q, q, -q, -q, q, q, -q, q, q, q };
	const int32_t top[12] = { -q, q, q, q, q, q, q, q, -q, -q, q, -q };
	const int32_t bottom[12] = { -q, -q, -q, q, -q, -q, q, -q, q, -q, -q, q };
	quad3(g, front, f[0]);
	quad3(g, back, f[1]);
	quad3(g, left, f[2]);
	quad3(g, right, f[3]);
	quad3(g, top, f[4]);
	quad3(g, bottom, f[5]);
}

#define GL_BG 0x0E1016u

/* The model-view setup and the cube, shared by the window and the boot self-test. */
void glapp_draw_cube(struct gl_ctx *g, unsigned angle)
{
	gl_matrix_mode(g, GL_PROJECTION);
	gl_load_identity(g);
	gl_frustum(g, -FX_ONE / 2, FX_ONE / 2, -FX_ONE / 2, FX_ONE / 2, FX_ONE, 8 * FX_ONE);
	gl_matrix_mode(g, GL_MODELVIEW);
	gl_load_identity(g);
	gl_translate(g, 0, 0, -22 * FX_ONE / 10);
	gl_rotate(g, 1, (int)angle);
	gl_rotate(g, 0, 18 + (int)(angle / 4) % 40);
	cube(g, 58 * FX_ONE / 100);
}

static void glapp_paint(struct surface *s, void *ctx, int x, int y, int w, int h)
{
	struct app *a = ctx;
	if (!a || a->kind != APP_GL)
		return;
	gui_fill_rect(s, x, y, w, h, GL_BG);
	int side = w < h - 20 ? w : h - 20;
	if (side > GL_SIDE)
		side = GL_SIDE;
	if (side < 16)
		return;
	if (!a->gl_paused)
		a->gl_angle = (a->gl_angle + 3) % 360;
	struct gl_ctx g;
	gl_init(&g, s, zbuf);
	gl_viewport(&g, x + (w - side) / 2, y + 20 + (h - 20 - side) / 2, side, side);
	gl_clear(&g, GL_BG);
	glapp_draw_cube(&g, a->gl_angle);
	last_tris = gl_triangles(&g);
	char line[64];
	int n = ksnprintf(line, sizeof(line), "cube %u deg, %u triangles%s", a->gl_angle, last_tris,
			  a->gl_paused ? " (paused)" : "");
	font_text_draw(s, x + 6, y + 2, line, (size_t)n, 0xE1E4ECu);
}

unsigned glapp_last_triangles(void)
{
	return last_tris;
}

void glapp_redraw(struct app *a)
{
	struct wm_window *w = wm_find(a->win);
	if (!w)
		return;
	wm_clear(w);
	wm_set_paint(w, glapp_paint, a);
	wm_set_status("GL: software rasteriser, depth tested. Space pauses, left/right turn it.");
}

bool glapp_key(struct app *a, char c)
{
	if (c == ' ') {
		a->gl_paused = !a->gl_paused;
		glapp_redraw(a);
		return true;
	}
	return false;
}

bool glapp_special(struct app *a, enum gui_key k)
{
	if (k == GUI_KEY_LEFT || k == GUI_KEY_RIGHT) {
		a->gl_angle = (a->gl_angle + (k == GUI_KEY_RIGHT ? 15 : 345)) % 360;
		a->gl_paused = true;
		glapp_redraw(a);
		return true;
	}
	return false;
}

struct app *app_open_gl(void)
{
	struct app *a = apps_open(APP_GL);
	if (!a)
		return NULL;
	struct wm_window *w = wm_open("GL cube", 60, WM_TOP_BAR + 24, 360, 380, 0, false);
	if (!w) {
		apps_discard(a);
		return NULL;
	}
	a->win = w->id;
	a->gl_angle = 20;
	a->gl_paused = false;
	glapp_redraw(a);
	return a;
}
