/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The software rasteriser behind kernel/gpu/gl.h. Read the header first: it says what this is
 * and what it deliberately is not.
 *
 * The whole file is integer arithmetic. A vertex goes through the model-view matrix, then the
 * projection matrix, then the perspective divide, then the viewport, and lands as a pixel
 * coordinate plus a depth in 0..65535. Triangles are filled with edge functions at half-pixel
 * centres, so there are no gaps between two triangles that share an edge, and the depth buffer
 * decides what is in front when one covers another.
 */
#include "gl.h"
#include "gl_sin.h"
#ifdef HOST_TEST
#include <stdio.h>
#endif

static void mat_identity(int32_t *m)
{
	for (int i = 0; i < 16; i++)
		m[i] = (i % 5 == 0) ? FX_ONE : 0;
}

/* out = a * b, both row-major 4x4 in 16.16. out may alias a or b: the result is built in a
 * temporary first. */
static void mat_mul(int32_t *out, const int32_t *a, const int32_t *b)
{
	int32_t r[16];
	for (int i = 0; i < 4; i++)
		for (int j = 0; j < 4; j++) {
			int64_t s = 0;
			for (int k = 0; k < 4; k++)
				s += (int64_t)a[i * 4 + k] * b[k * 4 + j];
			r[i * 4 + j] = (int32_t)(s >> 16);
		}
	for (int i = 0; i < 16; i++)
		out[i] = r[i];
}

/* out = m * v, v a column vector of four 16.16 values. */
static void mat_apply(const int32_t *m, const int32_t *v, int32_t *out)
{
	int32_t r[4];
	for (int i = 0; i < 4; i++) {
		int64_t s = 0;
		for (int k = 0; k < 4; k++)
			s += (int64_t)m[i * 4 + k] * v[k];
		r[i] = (int32_t)(s >> 16);
	}
	for (int i = 0; i < 4; i++)
		out[i] = r[i];
}

void gl_init(struct gl_ctx *g, struct surface *s, int32_t *zbuf)
{
	if (!g)
		return;
	g->s = s;
	g->vx = 0;
	g->vy = 0;
	g->vw = s ? s->w : 0;
	g->vh = s ? s->h : 0;
	mat_identity(g->proj);
	mat_identity(g->mv);
	g->mode = GL_MODELVIEW;
	g->colour = 0xFFFFFFFFu;
	g->prim = 0;
	g->nv = 0;
	g->zbuf = zbuf;
	g->depth_test = zbuf != NULL;
	g->depth_func = GL_LESS;
	g->depth_clear = 0x7FFFFFFF;
	g->smooth = false;
	g->depth_write = true;
	g->cull = GL_CULL_NONE;
	g->blend = GL_BLEND_OPAQUE;
	g->alpha = 255;
	g->tex = NULL;
	g->tex_alpha = false;
	g->sp = 0;
	g->triangles = 0;
}

void gl_viewport(struct gl_ctx *g, int x, int y, int w, int h)
{
	if (!g)
		return;
	g->vx = x;
	g->vy = y;
	g->vw = w > 0 ? w : 0;
	g->vh = h > 0 ? h : 0;
}

void gl_clear(struct gl_ctx *g, uint32_t c)
{
	if (!g || !g->s)
		return;
	gui_fill_rect(g->s, g->vx, g->vy, g->vw, g->vh, c);
	if (g->zbuf)
		for (int i = 0; i < g->vw * g->vh; i++)
			g->zbuf[i] = g->depth_clear;
}

void gl_matrix_mode(struct gl_ctx *g, int mode)
{
	if (g && (mode == GL_MODELVIEW || mode == GL_PROJECTION))
		g->mode = mode;
}

void gl_mult_matrix(struct gl_ctx *g, const int32_t m[16])
{
	if (!g || !m)
		return;
	int32_t *dst = g->mode == GL_PROJECTION ? g->proj : g->mv;
	mat_mul(dst, dst, m);
}

void gl_load_identity(struct gl_ctx *g)
{
	if (!g)
		return;
	mat_identity(g->mode == GL_PROJECTION ? g->proj : g->mv);
}

void gl_shade_model(struct gl_ctx *g, bool smooth)
{
	if (g)
		g->smooth = smooth;
}

void gl_set_depth_test(struct gl_ctx *g, bool on)
{
	if (g)
		g->depth_test = on;
}

bool gl_set_depth_func(struct gl_ctx *g, int func)
{
	if (!g || (func != GL_LESS && func != GL_LEQUAL && func != GL_ALWAYS))
		return false;
	g->depth_func = func;
	return true;
}

void gl_set_depth_clear(struct gl_ctx *g, int32_t v)
{
	if (!g)
		return;
	if (v < 0)
		v = 0;
	if (v > 65535)
		v = 65535;
	g->depth_clear = v;
}

void gl_set_depth_write(struct gl_ctx *g, bool on)
{
	if (g)
		g->depth_write = on;
}

void gl_set_cull(struct gl_ctx *g, int mode)
{
	if (g && (mode == GL_CULL_NONE || mode == GL_CULL_NEGATIVE || mode == GL_CULL_POSITIVE))
		g->cull = mode;
}

void gl_set_blend(struct gl_ctx *g, int mode)
{
	if (g && (mode == GL_BLEND_OPAQUE || mode == GL_BLEND_ALPHA || mode == GL_BLEND_ADD))
		g->blend = mode;
}

void gl_set_alpha(struct gl_ctx *g, uint8_t a)
{
	if (g)
		g->alpha = a;
}

bool gl_push_matrix(struct gl_ctx *g)
{
	if (!g || g->sp >= GL_MATRIX_STACK)
		return false;
	int32_t *dst = g->mode == GL_PROJECTION ? g->proj_stack[g->sp] : g->mv_stack[g->sp];
	const int32_t *src = g->mode == GL_PROJECTION ? g->proj : g->mv;
	for (int i = 0; i < 16; i++)
		dst[i] = src[i];
	g->sp++;
	return true;
}

bool gl_pop_matrix(struct gl_ctx *g)
{
	if (!g || g->sp <= 0)
		return false;
	g->sp--;
	const int32_t *src = g->mode == GL_PROJECTION ? g->proj_stack[g->sp] : g->mv_stack[g->sp];
	int32_t *dst = g->mode == GL_PROJECTION ? g->proj : g->mv;
	for (int i = 0; i < 16; i++)
		dst[i] = src[i];
	return true;
}

void gl_translate(struct gl_ctx *g, int32_t x, int32_t y, int32_t z)
{
	if (!g)
		return;
	int32_t t[16];
	mat_identity(t);
	t[3] = x;
	t[7] = y;
	t[11] = z;
	int32_t *m = g->mode == GL_PROJECTION ? g->proj : g->mv;
	mat_mul(m, m, t);
}

void gl_rotate(struct gl_ctx *g, int axis, int degrees)
{
	if (!g)
		return;
	int32_t c = gl_cos_deg(degrees);
	int32_t s = gl_sin_deg(degrees);
	int32_t t[16];
	mat_identity(t);
	if (axis == 0) {
		t[5] = c;
		t[6] = -s;
		t[9] = s;
		t[10] = c;
	} else if (axis == 1) {
		t[0] = c;
		t[2] = s;
		t[8] = -s;
		t[10] = c;
	} else {
		t[0] = c;
		t[1] = -s;
		t[4] = s;
		t[5] = c;
	}
	int32_t *m = g->mode == GL_PROJECTION ? g->proj : g->mv;
	mat_mul(m, m, t);
}

void gl_ortho(struct gl_ctx *g, int32_t l, int32_t r, int32_t b, int32_t t, int32_t n, int32_t f)
{
	if (!g || r == l || t == b || f == n)
		return;
	int32_t m[16];
	mat_identity(m);
	m[0] = (int32_t)(((int64_t)2 * FX_ONE * FX_ONE) / (r - l));
	m[5] = (int32_t)(((int64_t)2 * FX_ONE * FX_ONE) / (t - b));
	m[10] = (int32_t)(((int64_t)-2 * FX_ONE * FX_ONE) / (f - n));
	m[3] = -((int32_t)(((int64_t)(r + l) * FX_ONE) / (r - l)));
	m[7] = -((int32_t)(((int64_t)(t + b) * FX_ONE) / (t - b)));
	m[11] = -((int32_t)(((int64_t)(f + n) * FX_ONE) / (f - n)));
	mat_mul(g->proj, g->proj, m);
}

void gl_frustum(struct gl_ctx *g, int32_t l, int32_t r, int32_t b, int32_t t, int32_t n, int32_t f)
{
	if (!g || n <= 0 || f <= n || r == l || t == b)
		return;
	int32_t m[16];
	for (int i = 0; i < 16; i++)
		m[i] = 0;
	/* 2n/(r-l), 2n/(t-b), (r+l)/(r-l), (t+b)/(t-b), -(f+n)/(f-n), -2fn/(f-n) */
	m[0] = (int32_t)(((int64_t)2 * n * FX_ONE) / (r - l));
	m[5] = (int32_t)(((int64_t)2 * n * FX_ONE) / (t - b));
	m[8] = (int32_t)(((int64_t)(r + l) * FX_ONE) / (r - l));
	m[9] = (int32_t)(((int64_t)(t + b) * FX_ONE) / (t - b));
	m[10] = (int32_t)(((int64_t)-(f + n) * FX_ONE) / (f - n));
	m[11] = (int32_t)(((int64_t)-2 * f * n) / (f - n));
	m[14] = -FX_ONE;
	mat_mul(g->proj, g->proj, m);
}

void gl_color(struct gl_ctx *g, uint8_t r, uint8_t green, uint8_t b)
{
	if (g)
		g->colour = gui_rgb(r, green, b);
}

void gl_begin(struct gl_ctx *g, int prim)
{
	if (!g || (prim != GL_TRIANGLES && prim != GL_QUADS))
		return;
	g->prim = prim;
	g->nv = 0;
}

void gl_vertex(struct gl_ctx *g, int32_t x, int32_t y, int32_t z)
{
	if (!g || !g->prim)
		return;
	int cap = g->prim == GL_QUADS ? 4 : 3;
	if (g->nv >= cap) {
		/* a primitive's worth of vertices is all an immediate-mode call may hold */
		return;
	}
	g->px[g->nv] = x;
	g->py[g->nv] = y;
	g->pz[g->nv] = z;
	g->pc[g->nv] = g->colour;
	g->nv++;
}

/* ---- the rasteriser ---- */

struct screen_vert {
	int x, y;          /* pixel, from the viewport */
	int32_t z;         /* 0 nearest, 65535 farthest */
	bool ok;
};

/* Model-view, projection, perspective divide, viewport. A vertex at or behind the eye (w <= 0)
 * is not usable: the triangle it belongs to is dropped, which is the whole of the clipping this
 * renderer does. */
static struct screen_vert project(const struct gl_ctx *g, int32_t x, int32_t y, int32_t z)
{
	struct screen_vert out = { 0, 0, 0, false };
	int32_t v[4] = { x, y, z, FX_ONE };
	int32_t mv[4], clip[4];
	mat_apply(g->mv, v, mv);
	mat_apply(g->proj, mv, clip);
	if (clip[3] <= 0)
		return out;
	int64_t nx = ((int64_t)clip[0] * 65536) / clip[3];   /* -FX_ONE..FX_ONE */
	int64_t ny = ((int64_t)clip[1] * 65536) / clip[3];
	int64_t nz = ((int64_t)clip[2] * 65536) / clip[3];
	out.x = g->vx + (int)(((nx + FX_ONE) * g->vw) / (2 * FX_ONE));
	out.y = g->vy + (int)(((FX_ONE - ny) * g->vh) / (2 * FX_ONE));
	int64_t d = ((nz + FX_ONE) * 32767) / FX_ONE;
	if (d < 0)
		d = 0;
	if (d > 65535)
		d = 65535;
	out.z = (int32_t)d;
	out.ok = true;
	return out;
}

/* The pixel already in the framebuffer, or black outside the clip: the destination a blend
 * needs, read the same way gui_pixel writes. */
static uint32_t read_pixel(const struct gl_ctx *g, int x, int y)
{
	if (!g->s || !g->s->px)
		return 0;
	if (x < g->s->cx0 || x >= g->s->cx1 || y < g->s->cy0 || y >= g->s->cy1)
		return 0;
	return g->s->px[(size_t)y * (size_t)g->s->pitch + (size_t)x];
}

/* A fragment, blended into what is there when the state asks for it. Alpha mixes by the source
 * alpha; add saturates each channel, which is what a glow is made of. */
static void put_pixel(struct gl_ctx *g, int x, int y, uint32_t c)
{
	if (g->blend == GL_BLEND_OPAQUE) {
		/* a surface holds 0x00RRGGBB; the alpha a textured fragment carries is for the
		 * blend, not for the framebuffer */
		gui_pixel(g->s, x, y, c & 0x00FFFFFFu);
		return;
	}
	uint32_t d = read_pixel(g, x, y);
	/* a texture that stores alpha carries it per fragment, in the colour; every other draw's
	 * alpha is the one the state set for the whole triangle */
	unsigned a = g->tex_alpha ? ((c >> 24) & 0xFFu) : g->alpha;
	uint32_t out = 0;
	for (int sh = 16; sh >= 0; sh -= 8) {
		unsigned sc = (c >> sh) & 0xFFu, dc = (d >> sh) & 0xFFu, v;
		if (g->blend == GL_BLEND_ADD) {
			v = sc + dc;
			if (v > 255u)
				v = 255u;
		} else {
			v = (sc * a + dc * (255u - a) + 127u) / 255u;
		}
		out |= v << sh;
	}
	gui_pixel(g->s, x, y, out);
}

static void put_depth(struct gl_ctx *g, int x, int y, int32_t z, uint32_t c)
{
	int lx = x - g->vx, ly = y - g->vy;
	if (lx < 0 || ly < 0 || lx >= g->vw || ly >= g->vh)
		return;
	int32_t *slot = &g->zbuf[ly * g->vw + lx];
	bool pass;
	switch (g->depth_func) {
	case GL_LEQUAL: pass = z <= *slot; break;
	case GL_ALWAYS: pass = true; break;
	default:        pass = z < *slot; break;
	}
	if (!pass)
		return;
	if (g->depth_write)
		*slot = z;
	put_pixel(g, x, y, c);
}

static void shade(struct gl_ctx *g, int x, int y, int32_t z, uint32_t c)
{
	if (g->zbuf && g->depth_test) {
		put_depth(g, x, y, z, c);
		return;
	}
	put_pixel(g, x, y, c);
}

static int64_t edge(int ax, int ay, int bx, int by, int px, int py)
{
	return (int64_t)(bx - ax) * (py - ay) - (int64_t)(by - ay) * (px - ax);
}

/* One triangle, filled with edge functions. Coordinates are doubled so a pixel centre
 * (x + 0.5, y + 0.5) is an integer point (2x + 1, 2y + 1): no rounding, no gaps. */
/* Smooth shading: the three vertex colours, weighted by the same edge functions as the depth, so
 * a face with three different corner colours shows a gradient instead of one flat colour. */
static uint32_t blend3(uint32_t ca, uint32_t cb, uint32_t cc, int64_t w0, int64_t w1, int64_t w2,
		       int64_t area)
{
	int r = (int)((w0 * (int64_t)((ca >> 16) & 0xFF) + w1 * (int64_t)((cb >> 16) & 0xFF) +
		       w2 * (int64_t)((cc >> 16) & 0xFF)) / area);
	int gr = (int)((w0 * (int64_t)((ca >> 8) & 0xFF) + w1 * (int64_t)((cb >> 8) & 0xFF) +
			w2 * (int64_t)((cc >> 8) & 0xFF)) / area);
	int b = (int)((w0 * (int64_t)(ca & 0xFF) + w1 * (int64_t)(cb & 0xFF) +
		       w2 * (int64_t)(cc & 0xFF)) / area);
	if (r < 0)
		r = 0;
	else if (r > 255)
		r = 255;
	if (gr < 0)
		gr = 0;
	else if (gr > 255)
		gr = 255;
	if (b < 0)
		b = 0;
	else if (b > 255)
		b = 255;
	return ((uint32_t)r << 16) | ((uint32_t)gr << 8) | (uint32_t)b;
}

/* One texel, nearest neighbour, clamped: the sampler the Vulkan-shaped layer exposes. */
uint32_t gl_texel_unpack(uint32_t word, int format)
{
	if (format == GL_TEX_BGRA8)
		return ((word & 0xFFu) << 16) | (word & 0xFF00u) | ((word >> 16) & 0xFFu);
	if (format == GL_TEX_RGB565) {
		unsigned r5 = (word >> 11) & 0x1Fu;
		unsigned g6 = (word >> 5) & 0x3Fu;
		unsigned b5 = word & 0x1Fu;
		unsigned r = (r5 * 255u + 15u) / 31u;
		unsigned g = (g6 * 255u + 31u) / 63u;
		unsigned b = (b5 * 255u + 15u) / 31u;
		return (r << 16) | (g << 8) | b;
	}
	return word & 0xFFFFFFu;
}

uint32_t gl_texel_pack(uint32_t colour, int format)
{
	unsigned r = (colour >> 16) & 0xFFu;
	unsigned g = (colour >> 8) & 0xFFu;
	unsigned b = colour & 0xFFu;
	if (format == GL_TEX_BGRA8)
		return (b << 16) | (g << 8) | r;
	if (format == GL_TEX_RGB565)
		return (((r * 31u + 127u) / 255u) << 11) | (((g * 63u + 127u) / 255u) << 5) |
		       ((b * 31u + 127u) / 255u);
	return colour & 0xFFFFFFu;
}

uint32_t gl_texel_alpha(uint32_t word, int format)
{
	if (format == GL_TEX_RGBA8_ALPHA)
		return (word >> 24) & 0xFFu;
	return 255;   /* the other formats store no alpha, so the fragment's is the tint's */
}

/* One texel read out of the image as 0xAARRGGBB, clamped to the edges: the one place a stored
 * word becomes a colour and an alpha, whatever layout the image is in. */
/* Where one level of the chain lives and how big it is. Level 0 is the image itself; level 1
 * starts the mip pool, and each following level's words come straight after the last. */
static const uint32_t *tex_level(const struct gl_texture *t, int lvl, int *lw, int *lh)
{
	int w = t->w, h = t->h;
	const uint32_t *base = t->px;
	if (lvl > 0) {
		base = t->mip;
		for (int i = 1; i < lvl; i++) {
			if (w > 1)
				w >>= 1;
			if (h > 1)
				h >>= 1;
			base += (size_t)w * (size_t)h;
		}
		if (w > 1)
			w >>= 1;
		if (h > 1)
			h >>= 1;
	}
	*lw = w;
	*lh = h;
	return base;
}

static uint32_t tex_texel(const struct gl_texture *t, int lvl, int tx, int ty)
{
	int w = t->w, h = t->h;
	const uint32_t *base = tex_level(t, lvl, &w, &h);
	if (tx < 0)
		tx = 0;
	else if (tx >= w)
		tx = w - 1;
	if (ty < 0)
		ty = 0;
	else if (ty >= h)
		ty = h - 1;
	uint32_t word = base[(size_t)ty * (size_t)w + (size_t)tx];
	return (gl_texel_alpha(word, t->format) << 24) | gl_texel_unpack(word, t->format);
}

/* The texel under u,v, filtered the way the texture asks for: nearest takes the texel the
 * coordinate lands in, linear mixes the four around it. The edges clamp rather than wrap, and a
 * coordinate past the last texel centre stops mixing instead of pulling in the far side of the
 * image. The weights are 16.16 and the sum is 64-bit integer arithmetic. */
static uint32_t tex_filtered(const struct gl_texture *t, int lvl, int32_t u, int32_t v)
{
	int lw = t->w, lh = t->h;
	(void)tex_level(t, lvl, &lw, &lh);
	int64_t fu = (int64_t)u * lw;
	int64_t fv = (int64_t)v * lh;
	int tx = (int)(fu / FX_ONE);
	int ty = (int)(fv / FX_ONE);
	if (t->filter != GL_TEX_LINEAR)
		return tex_texel(t, lvl, tx, ty);
	int32_t wu = (int32_t)(fu - (int64_t)tx * FX_ONE);
	int32_t wv = (int32_t)(fv - (int64_t)ty * FX_ONE);
	if (tx < 0 || tx >= lw - 1) {
		tx = tx < 0 ? 0 : lw - 1;
		wu = 0;
	}
	if (ty < 0 || ty >= lh - 1) {
		ty = ty < 0 ? 0 : lh - 1;
		wv = 0;
	}
	uint32_t c00 = tex_texel(t, lvl, tx, ty), c10 = tex_texel(t, lvl, tx + 1, ty);
	uint32_t c01 = tex_texel(t, lvl, tx, ty + 1), c11 = tex_texel(t, lvl, tx + 1, ty + 1);
	int64_t w00 = (int64_t)(FX_ONE - wu) * (int64_t)(FX_ONE - wv);
	int64_t w10 = (int64_t)wu * (int64_t)(FX_ONE - wv);
	int64_t w01 = (int64_t)(FX_ONE - wu) * (int64_t)wv;
	int64_t w11 = (int64_t)wu * (int64_t)wv;
	uint32_t out = 0;
	for (int sh = 24; sh >= 0; sh -= 8) {
		int64_t sum = (int64_t)((c00 >> sh) & 0xFFu) * w00 +
			      (int64_t)((c10 >> sh) & 0xFFu) * w10 +
			      (int64_t)((c01 >> sh) & 0xFFu) * w01 +
			      (int64_t)((c11 >> sh) & 0xFFu) * w11;
		/* the four weights add up to FX_ONE squared, so this is their weighted average */
		out |= (uint32_t)(sum >> 32) << sh;
	}
	return out;
}

static uint32_t tex_sample(const struct gl_texture *t, int lvl, int32_t u, int32_t v,
			   uint32_t tint)
{
	uint32_t c = tex_filtered(t, lvl, u, v);
	unsigned r = (((c >> 16) & 0xFFu) * ((tint >> 16) & 0xFFu)) / 255u;
	unsigned gr = (((c >> 8) & 0xFFu) * ((tint >> 8) & 0xFFu)) / 255u;
	unsigned b = ((c & 0xFFu) * (tint & 0xFFu)) / 255u;
	/* the fragment's alpha is the tint's, times the texel's own when the format stores one: a
	 * format that stores none contributes 255, so a plain RGB texture is as opaque as the tint
	 * says. Without this a textured draw with blending on is fully transparent, because the
	 * texel's alpha byte reads 0 in an RGB word and the blend keeps the pixel underneath. */
	unsigned a = (((tint >> 24) & 0xFFu) * ((c >> 24) & 0xFFu)) / 255u;
	return (a << 24) | ((uint32_t)r << 16) | ((uint32_t)gr << 8) | b;
}

/* The level a triangle samples from. A software rasteriser has no per-pixel derivatives, so the
 * choice is made once for the whole triangle from the two areas it spans: the texels its uv
 * covers and the pixels its screen triangle covers. Each level halves both texture dimensions, so
 * the level is how many times the texel area divides by four. */
static int tex_level_for(const struct gl_texture *t, int64_t area2, const int32_t *tu,
			 const int32_t *tv)
{
	if (!t || !t->mip_filter || !t->mip || t->levels <= 0 || area2 == 0)
		return 0;
	int64_t px_area = area2 < 0 ? -area2 : area2;   /* the winding decides the sign */
	px_area /= 4;                                   /* the area is in doubled coordinates */
	if (px_area <= 0)
		return 0;
	int64_t e1u = (int64_t)tu[2] - tu[0], e1v = (int64_t)tv[2] - tv[0];
	int64_t e2u = (int64_t)tu[4] - tu[0], e2v = (int64_t)tv[4] - tv[0];
	int64_t uva = e1u * e2v - e1v * e2u;
	if (uva < 0)
		uva = -uva;
	int64_t tex_area = uva * t->w * t->h / ((int64_t)FX_ONE * FX_ONE);
	int lvl = 0;
	while (tex_area >= px_area * 4 && lvl < t->levels) {
		tex_area /= 4;
		lvl++;
	}
	return lvl;
}

static void raster_tri(struct gl_ctx *g, const struct screen_vert *a, const struct screen_vert *b,
		       const struct screen_vert *c, uint32_t colour, uint32_t cb, uint32_t cc)
{
	if (!a->ok || !b->ok || !c->ok)
		return;
	/* work in doubled coordinates throughout: the pixel centres are then whole numbers */
	int ax = 2 * a->x, ay = 2 * a->y;
	int bx = 2 * b->x, by = 2 * b->y;
	int cx = 2 * c->x, cy = 2 * c->y;
	int64_t area = edge(ax, ay, bx, by, cx, cy);
	if (area == 0)
		return;
	if (g->cull == GL_CULL_NEGATIVE && area < 0)
		return;
	if (g->cull == GL_CULL_POSITIVE && area > 0)
		return;
	int minx = a->x < b->x ? (a->x < c->x ? a->x : c->x) : (b->x < c->x ? b->x : c->x);
	int maxx = a->x > b->x ? (a->x > c->x ? a->x : c->x) : (b->x > c->x ? b->x : c->x);
	int miny = a->y < b->y ? (a->y < c->y ? a->y : c->y) : (b->y < c->y ? b->y : c->y);
	int maxy = a->y > b->y ? (a->y > c->y ? a->y : c->y) : (b->y > c->y ? b->y : c->y);
	if (minx < g->s->cx0)
		minx = g->s->cx0;
	if (miny < g->s->cy0)
		miny = g->s->cy0;
	if (maxx > g->s->cx1 - 1)
		maxx = g->s->cx1 - 1;
	if (maxy > g->s->cy1 - 1)
		maxy = g->s->cy1 - 1;
	if (minx > maxx || miny > maxy)
		return;
	for (int y = miny; y <= maxy; y++)
		for (int x = minx; x <= maxx; x++) {
			int px = 2 * x + 1, py = 2 * y + 1;
			int64_t w0 = edge(bx, by, cx, cy, px, py);
			int64_t w1 = edge(cx, cy, ax, ay, px, py);
			int64_t w2 = edge(ax, ay, bx, by, px, py);
			if (area > 0) {
				if (w0 < 0 || w1 < 0 || w2 < 0)
					continue;
			} else {
				if (w0 > 0 || w1 > 0 || w2 > 0)
					continue;
			}
			int64_t z = (w0 * a->z + w1 * b->z + w2 * c->z) / area;
			if (z < 0)
				z = 0;
			if (z > 65535)
				z = 65535;
			uint32_t col = g->smooth ? blend3(colour, cb, cc, w0, w1, w2, area) : colour;
			if (g->tex && g->tex->px && g->tex->w > 0 && g->tex->h > 0) {
				int64_t su = (w0 * g->tu[0] + w1 * g->tu[1] + w2 * g->tu[2]) / area;
				int64_t sv = (w0 * g->tv[0] + w1 * g->tv[1] + w2 * g->tv[2]) / area;
				int lvl = tex_level_for(g->tex, area, g->tu, g->tv);
				/* the tint's alpha is the one the state set for this triangle, the
				 * same alpha a flat draw blends with: a colour word carries no alpha
				 * of its own */
				col = tex_sample(g->tex, lvl, (int32_t)su, (int32_t)sv,
						 (colour & 0x00FFFFFFu) | ((uint32_t)g->alpha << 24));
			}
			shade(g, x, y, (int32_t)z, col);
		}
}

static void emit_triangle(struct gl_ctx *g, int i0, int i1, int i2)
{
	struct screen_vert a = project(g, g->px[i0], g->py[i0], g->pz[i0]);
	struct screen_vert b = project(g, g->px[i1], g->py[i1], g->pz[i1]);
	struct screen_vert c = project(g, g->px[i2], g->py[i2], g->pz[i2]);
	if (!a.ok || !b.ok || !c.ok)
		return;
	raster_tri(g, &a, &b, &c, g->pc[i0], g->pc[i1], g->pc[i2]);
	g->triangles++;
}

void gl_textured_triangle(struct gl_ctx *g, const struct gl_texture *t, const int32_t v[9],
			  const int32_t uv[6], uint32_t colour)
{
	if (!g || !t || !v || !uv)
		return;
	const struct gl_texture *prev = g->tex;
	bool prev_alpha = g->tex_alpha;
	g->tex = t;
	g->tex_alpha = (t->format == GL_TEX_RGBA8_ALPHA);
	for (int i = 0; i < 3; i++) {
		g->px[i] = v[i * 3];
		g->py[i] = v[i * 3 + 1];
		g->pz[i] = v[i * 3 + 2];
		g->pc[i] = colour;
		g->tu[i] = uv[i * 2];
		g->tv[i] = uv[i * 2 + 1];
	}
	emit_triangle(g, 0, 1, 2);
	g->tex = prev;
	g->tex_alpha = prev_alpha;
}

void gl_end(struct gl_ctx *g)
{
	if (!g || !g->prim)
		return;
	if (g->prim == GL_TRIANGLES) {
		for (int i = 0; i + 2 < g->nv; i += 3)
			emit_triangle(g, i, i + 1, i + 2);
	} else if (g->prim == GL_QUADS) {
		if (g->nv == 4) {
			emit_triangle(g, 0, 1, 2);
			emit_triangle(g, 0, 2, 3);
		}
	}
	g->prim = 0;
	g->nv = 0;
}

unsigned gl_triangles(const struct gl_ctx *g)
{
	return g ? g->triangles : 0;
}

/* ---- the recorded front end ---- */

void gpu_cmd_reset(struct gpu_cmdbuf *cb)
{
	if (!cb)
		return;
	cb->n = 0;
	cb->overflowed = false;
}

bool gpu_cmd_triangle(struct gpu_cmdbuf *cb, uint32_t colour, const int32_t v[9])
{
	if (!cb || !v)
		return false;
	if (cb->n >= GPU_CMD_MAX) {
		cb->overflowed = true;
		return false;
	}
	cb->cmds[cb->n].colour = colour;
	for (int i = 0; i < 9; i++)
		cb->cmds[cb->n].v[i] = v[i];
	cb->n++;
	return true;
}

unsigned gpu_cmd_submit(struct gl_ctx *g, const struct gpu_cmdbuf *cb)
{
	if (!g || !cb)
		return 0;
	unsigned before = g->triangles;
	for (unsigned i = 0; i < cb->n; i++) {
		const struct gpu_cmd *c = &cb->cmds[i];
		g->colour = c->colour;
		gl_begin(g, GL_TRIANGLES);
		gl_vertex(g, c->v[0], c->v[1], c->v[2]);
		gl_vertex(g, c->v[3], c->v[4], c->v[5]);
		gl_vertex(g, c->v[6], c->v[7], c->v[8]);
		gl_end(g);
	}
	return g->triangles - before;
}
