/* SPDX-License-Identifier: Apache-2.0 */
/*
 * opengl32.dll, the native implementation. Read glapi.h first: it says what this is, what the
 * calling convention is and why the parameters look the way they do.
 *
 * The shape of the file:
 *   - conversions: IEEE-754 single -> 16.16 fixed, and the colour scaling;
 *   - the state machine: matrices, the vertex collector, the primitive assembly that turns
 *     GL_QUADS, GL_QUAD_STRIP and GL_TRIANGLE_STRIP into the triangles the rasteriser takes;
 *   - the entry points themselves, each one a handful of lines over kernel/gpu/gl.c.
 *
 * Everything is integer arithmetic. No allocation happens per call: the depth buffer is the only
 * allocation and it is made when a drawable is bound, sized to that drawable.
 */
#include "glapi.h"
#include "gl_sin.h"

#ifdef HOST_TEST
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
static void *ga_alloc(size_t n) { return calloc(1, n); }
static void ga_free(void *p) { free(p); }
#else
#include "../mm/heap.h"
static void *ga_alloc(size_t n) { return kzalloc(n); }
static void ga_free(void *p) { kfree(p); }
#endif

/* ---- the GL constants this library answers for ---------------------------------------------- */
enum {
	GLQ_POINTS = 0x0000,
	GLQ_LINES = 0x0001,
	GLQ_TRIANGLES = 0x0004,
	GLQ_TRIANGLE_STRIP = 0x0005,
	GLQ_TRIANGLE_FAN = 0x0006,
	GLQ_QUADS = 0x0007,
	GLQ_QUAD_STRIP = 0x0008,
	GLQ_POLYGON = 0x0009,

	GLQ_DEPTH_BUFFER_BIT = 0x0100,
	GLQ_COLOR_BUFFER_BIT = 0x4000,

	GLQ_NEVER = 0x0200,
	GLQ_LESS = 0x0201,
	GLQ_EQUAL = 0x0202,
	GLQ_LEQUAL = 0x0203,
	GLQ_GREATER = 0x0204,
	GLQ_NOTEQUAL = 0x0205,
	GLQ_GEQUAL = 0x0206,
	GLQ_ALWAYS = 0x0207,

	GLQ_CULL_FACE = 0x0B44,
	GLQ_DEPTH_TEST = 0x0B71,
	GLQ_DITHER = 0x0BD0,
	GLQ_BLEND = 0x0BE2,
	GLQ_LINE_SMOOTH = 0x0B20,
	GLQ_POLYGON_SMOOTH = 0x0B41,
	GLQ_LIGHTING = 0x0B50,
	GLQ_NORMALIZE = 0x0BA1,
	GLQ_SCISSOR_TEST = 0x0C11,
	GLQ_AUTO_NORMAL = 0x0D80,
	GLQ_TEXTURE_2D = 0x0DE1,
	GLQ_TEXTURE_MAG_FILTER = 0x2800,
	GLQ_TEXTURE_MIN_FILTER = 0x2801,
	GLQ_NEAREST = 0x2600,
	GLQ_LINEAR_MIPMAP_NEAREST = 0x2701,
	GLQ_NEAREST_MIPMAP_LINEAR = 0x2702,
	GLQ_LINEAR_MIPMAP_LINEAR = 0x2703,
	GLQ_NEAREST_MIPMAP_NEAREST = 0x2700,
	GLQ_LINEAR = 0x2601,
	GLQ_RGBA = 0x1908,
	GLQ_UNSIGNED_BYTE = 0x1401,
	GLQ_POSITION = 0x1203,
	GLQ_DIFFUSE = 0x1201,
	GLQ_AMBIENT = 0x1202,
	GLQ_FRONT = 0x0404,
	GLQ_LIGHT0 = 0x4000,
	GLQ_SRC_ALPHA = 0x0302,
	GLQ_ONE_MINUS_SRC_ALPHA = 0x0303,
	GLQ_ONE = 1,
	GLQ_ZERO = 0,
	GLQ_TEXTURE_ENV = 0x2300,
	GLQ_TEXTURE_ENV_MODE = 0x2200,
	GLQ_MODULATE = 0x2100,

	GLQ_MODELVIEW = 0x1700,
	GLQ_PROJECTION = 0x1701,
	GLQ_TEXTURE = 0x1702,

	GLQ_FLAT = 0x1D00,
	GLQ_SMOOTH = 0x1D01,

	GLQ_VENDOR = 0x1F00,
	GLQ_RENDERER = 0x1F01,
	GLQ_VERSION = 0x1F02,
	GLQ_EXTENSIONS = 0x1F03,

	GLQ_NO_ERROR = 0,
	GLQ_INVALID_ENUM = 0x0500,
	GLQ_INVALID_VALUE = 0x0501,
	GLQ_INVALID_OPERATION = 0x0502
};

#define GLAPI_ZBUF_MAX_PIXELS (1024 * 768)

/* ---- conversions ---------------------------------------------------------------------------- */

/* The bits of an IEEE-754 single, as 16.16 fixed point. Infinity, NaN and the denormals come back
 * as 0: a program that hands one in has made a mistake the rasteriser cannot draw, and 0 keeps
 * the rest of the frame intact instead of poisoning it. */
static int32_t f2fix(uint64_t bits64)
{
	uint32_t bits = (uint32_t)bits64;
	int sign = (int)(bits >> 31);
	int exp = (int)((bits >> 23) & 0xFF);
	uint32_t man = bits & 0x7FFFFFu;
	if (exp == 0xFF || exp == 0)
		return 0;
	int64_t m = (int64_t)(man | 0x800000u);   /* value = m * 2^(exp - 127 - 23) */
	int shift = exp - 127 - 23 + 16;          /* -> value * 65536 */
	int64_t v;
	if (shift >= 0) {
		if (shift > 40)
			v = (int64_t)0x7FFFFFFF;
		else
			v = m << shift;
	} else {
		int s = -shift;
		v = s > 40 ? 0 : m >> s;
	}
	if (sign)
		v = -v;
	if (v > 0x7FFFFFFF)
		v = 0x7FFFFFFF;
	if (v < -0x7FFFFFFF)
		v = -0x7FFFFFFF;
	return (int32_t)v;
}

/* 16.16 -> 0..255, clamped, for a colour component given in 0..1. */
static uint32_t fix_to_byte(int32_t v)
{
	int64_t b = ((int64_t)v * 255 + 32768) >> 16;
	if (b < 0)
		b = 0;
	if (b > 255)
		b = 255;
	return (uint32_t)b;
}

static uint32_t rgb_of(int32_t r, int32_t gr, int32_t b)
{
	return (fix_to_byte(r) << 16) | (fix_to_byte(gr) << 8) | fix_to_byte(b);
}

/* ---- the state ------------------------------------------------------------------------------ */

static struct gl_ctx g;
static bool have_ctx;
static uint64_t cur_hwnd;
static int32_t *zbuf;
static int zw, zh;

static int32_t clear_colour = 0x00000000u;
static int32_t clear_depth = FX_ONE;

/* The viewport the program asked for, relative to the drawable; applied when the drawable is
 * known. Until the program calls glViewport the viewport is the whole drawable. */
static bool vp_set;
static int vp_x, vp_y, vp_w, vp_h;

static uint32_t error_state = GLQ_NO_ERROR;

static int prim;                    /* the primitive being built, 0 outside glBegin/glEnd */
static int nv;
static int32_t vvx[4], vvy[4], vvz[4];
static uint32_t vvc[4];
static uint64_t vertex_calls, tri_calls;
static uint32_t cur_colour = 0xFFFFFFFFu;
static uint8_t cur_alpha = 255;    /* glColor4f's alpha, the source alpha a blend mixes with */
static uint8_t vva[4];             /* per vertex, beside vvx/vvy/vvz/vvc */

/* ---- lighting ------------------------------------------------------------------------------
 * One light, per vertex, diffuse and ambient only: no specular, no attenuation, no two-sided
 * lighting and no light model beyond the default. The maths is 16.16 throughout, the same as the
 * rasteriser, because this kernel has no floating point. */
static int32_t cur_n[3];           /* the normal glNormal3f set, 16.16, not yet normalised */
static int32_t vvn[4][3];          /* per vertex */
static bool light_on, light0_on;
static int32_t light_pos[4] = { 0, 0, FX_ONE, FX_ONE };  /* x, y, z, w: w = 0 is directional */
static uint8_t light_amb[3] = { 0, 0, 0 }, light_dif[3] = { 255, 255, 255 };
static uint8_t mat_amb[3] = { 51, 51, 51 }, mat_dif[3] = { 204, 204, 204 };

/* ---- textures ------------------------------------------------------------------------------
 * Names 1..GLAPI_TEX_MAX, each with its own pixel store. glGenTextures is not implemented: a
 * program binds a name it chooses, and glBindTexture accepts any name up to the maximum. The
 * pixels come from the program's own memory through glapi_user_read, which the window layer
 * answers, so a texture never points into memory the kernel cannot check. */
#define GLAPI_TEX_MAX 4
#define GLAPI_TEX_MAX_PIXELS (128 * 128)
static struct gl_texture texobj[GLAPI_TEX_MAX];
static uint32_t tex_px[GLAPI_TEX_MAX][GLAPI_TEX_MAX_PIXELS];
/* The mip chain: level 1 down to 1x1 is a third of level 0, plus a little slack. Built at upload
 * by halving, so a program that uploads only level 0 still gets a usable chain. */
#define GLAPI_MIP_MAX (GLAPI_TEX_MAX_PIXELS / 3 + 64)
static uint32_t tex_mip[GLAPI_TEX_MAX][GLAPI_MIP_MAX];
static int bound_tex;              /* 1..GLAPI_TEX_MAX, or 0 for none */
static bool tex_on;                /* GL_TEXTURE_2D enabled */
static int32_t cur_u, cur_v;       /* the texture coordinate of the vertices that follow */
static int32_t vvu[4], vvv[4];     /* per vertex, beside vvx/vvy/vvz/vvc */
static unsigned tex_draws;         /* triangles that took the textured path */

static char string_version[24] = "1.1 Emberix";
static char string_renderer[40] = "Emberix software rasteriser";
static char string_vendor[16] = "Emberix";
static char string_scratch[64];

/* The window layer's half of this file. Weak, so a test that links glapi.c alone still links. */
extern bool glapi_drawable(uint64_t hwnd, struct gl_drawable *out) __attribute__((weak));
extern void glapi_present(uint64_t hwnd) __attribute__((weak));
extern uint64_t glapi_scratch(size_t len) __attribute__((weak));
/* Copy `len` bytes out of the program's own memory at `va`. The window layer answers it: in a Cup
 * the check is cup_user_ok and the copy is the kernel reading the Cup's pages, and the host test
 * bed answers with a plain copy. A glTexImage2D whose pixels the layer refuses is not uploaded. */
extern bool glapi_user_read(uint64_t va, void *dst, size_t len) __attribute__((weak));

static void set_error(uint32_t e)
{
	if (error_state == GLQ_NO_ERROR)
		error_state = e;
}

void glapi_reset(void)
{
	if (zbuf) {
		ga_free(zbuf);
		zbuf = NULL;
	}
	zw = zh = 0;
	have_ctx = false;
	cur_hwnd = 0;
	prim = 0;
	nv = 0;
	vp_set = false;
	vp_x = vp_y = 0;
	vp_w = vp_h = 0;
	error_state = GLQ_NO_ERROR;
	vertex_calls = tri_calls = 0;
	clear_colour = 0;
	clear_depth = FX_ONE;
	cur_colour = 0xFFFFFFFFu;
	cur_alpha = 255;
	light_on = light0_on = false;
	cur_n[0] = cur_n[1] = 0;
	cur_n[2] = FX_ONE;
	for (unsigned i = 0; i < 4; i++) {
		vvn[i][0] = vvn[i][1] = 0;
		vvn[i][2] = FX_ONE;
	}
	bound_tex = 0;
	tex_on = false;
	cur_u = cur_v = 0;
	for (unsigned i = 0; i < GLAPI_TEX_MAX; i++) {
		texobj[i].px = NULL;
		texobj[i].w = texobj[i].h = 0;
		texobj[i].format = GL_TEX_RGBA8_ALPHA;
		texobj[i].mip = NULL;
		texobj[i].levels = 0;
		texobj[i].mip_filter = false;
	}
}

bool glapi_ready(void)
{
	return have_ctx;
}

unsigned glapi_tex_draws(void)
{
	return tex_draws;
}

#ifdef HOST_TEST
void glapi_texture_state(unsigned name, int *levels, int *mip_filter, int *filter, int *format)
{
	if (name == 0 || name > GLAPI_TEX_MAX)
		return;
	const struct gl_texture *t = &texobj[name - 1];
	if (levels)
		*levels = t->levels;
	if (mip_filter)
		*mip_filter = t->mip_filter ? 1 : 0;
	if (filter)
		*filter = t->filter;
	if (format)
		*format = t->format;
}
#endif

void glapi_counts(uint64_t *vertices, uint64_t *triangles)
{
	if (vertices)
		*vertices = vertex_calls;
	if (triangles)
		*triangles = tri_calls;
}

/* Make the rasteriser point at the current drawable, resizing the depth buffer when the drawable
 * changed size. False when there is no context or the window has gone. */
static bool sync_drawable(void)
{
	if (!have_ctx || !cur_hwnd)
		return false;
	if (!glapi_drawable)
		return false;
	struct gl_drawable d;
	if (!glapi_drawable(cur_hwnd, &d) || !d.s || d.w <= 0 || d.h <= 0)
		return false;
	if (d.w != zw || d.h != zh) {
		if ((int64_t)d.w * (int64_t)d.h > GLAPI_ZBUF_MAX_PIXELS) {
			if (zbuf) {
				ga_free(zbuf);
				zbuf = NULL;
			}
			zw = zh = 0;
		} else {
			if (zbuf)
				ga_free(zbuf);
			zbuf = ga_alloc((size_t)d.w * (size_t)d.h * sizeof(int32_t));
			zw = zbuf ? d.w : 0;
			zh = zbuf ? d.h : 0;
		}
	}
	if (!have_ctx)
		return false;
	g.s = d.s;
	bool had_depth = g.zbuf != NULL;
	g.zbuf = zbuf;
	if (!had_depth && zbuf)
		gl_set_depth_test(&g, true);   /* a window with a depth buffer starts with the test on */
	if (vp_set)
		gl_viewport(&g, d.x + vp_x, d.y + vp_y, vp_w, vp_h);
	else
		gl_viewport(&g, d.x, d.y, d.w, d.h);
	return true;
}

/* The integer square root of a non-negative 32-bit value, by bit pairs: the kernel has no libm. */
static uint32_t isqrt32(uint32_t v)
{
	uint32_t r = 0, bit = 1u << 30;
	while (bit > v)
		bit >>= 2;
	while (bit) {
		if (v >= r + bit) {
			v -= r + bit;
			r = (r >> 1) + bit;
		} else {
			r >>= 1;
		}
		bit >>= 2;
	}
	return r;
}

/* A 16.16 vector scaled to unit length. A zero vector stays zero: there is no direction to give
 * it, and inventing one would light a face the program said nothing about. */
static void unit16(const int32_t in[3], int32_t out[3])
{
	int64_t x = in[0], y = in[1], z = in[2];
	int64_t sq = (x * x + y * y + z * z) >> 16;
	if (sq <= 0) {
		out[0] = out[1] = out[2] = 0;
		return;
	}
	uint32_t len = sq > 0xFFFFFFFFll ? 0xFFFFFFFFu : (uint32_t)sq;
	len = isqrt32(len);
	if (!len) {
		out[0] = out[1] = out[2] = 0;
		return;
	}
	for (int i = 0; i < 3; i++)
		out[i] = (int32_t)(((int64_t)in[i] * 65536) / (int64_t)len);
}

static uint8_t clamp_byte(int64_t v)
{
	if (v < 0)
		return 0;
	if (v > 255)
		return 255;
	return (uint8_t)v;
}

/* The colour of a vertex under the one light: material ambient times light ambient, plus material
 * diffuse times light diffuse times max(0, n . l). */
static uint32_t lit_colour(const int32_t n_in[3], int32_t vx, int32_t vy, int32_t vz)
{
	int32_t n[3], l[3];
	unit16(n_in, n);
	if (light_pos[3] == 0) {
		/* directional: the position is the direction the light comes from, so the vector from
		 * the vertex towards the light is the position itself */
		int32_t d[3] = { light_pos[0], light_pos[1], light_pos[2] };
		unit16(d, l);
	} else {
		int32_t d[3] = { light_pos[0] - vx, light_pos[1] - vy, light_pos[2] - vz };
		unit16(d, l);
	}
	/* a division, not a shift: the sum can be negative and a shift of one is not defined */
	int64_t dot = ((int64_t)n[0] * l[0] + (int64_t)n[1] * l[1] + (int64_t)n[2] * l[2]) / 65536;
	if (dot < 0)
		dot = 0;
	const unsigned ma[3] = { mat_amb[0], mat_amb[1], mat_amb[2] };
	const unsigned md[3] = { mat_dif[0], mat_dif[1], mat_dif[2] };
	const unsigned la[3] = { light_amb[0], light_amb[1], light_amb[2] };
	const unsigned ld[3] = { light_dif[0], light_dif[1], light_dif[2] };
	unsigned out[3];
	for (int i = 0; i < 3; i++) {
		int64_t amb = ((int64_t)ma[i] * la[i]) / 255;
		int64_t dif = ((int64_t)md[i] * ld[i]) / 255;
		out[i] = clamp_byte(amb + (dif * dot) / FX_ONE);
	}
	return (out[0] << 16) | (out[1] << 8) | out[2];
}

/* ---- primitives ----------------------------------------------------------------------------- */

static void put_vertex(int32_t x, int32_t y, int32_t z, uint32_t c);

/* One triangle straight into the rasteriser, with its three colours. */
static void tri_uv(int32_t ax, int32_t ay, int32_t az, uint32_t ac, int32_t bx, int32_t by,
		   int32_t bz, uint32_t bc, int32_t cx, int32_t cy, int32_t cz, uint32_t cc,
		   const int32_t uv[6], uint8_t alpha);

/*
 * The triangle itself. With GL_TEXTURE_2D on and an image bound, the texels come from the image
 * and are tinted by the triangle's first vertex colour: the rasteriser's textured path carries one
 * colour per triangle, so a textured draw is flat-tinted, not smoothly modulated per vertex.
 */
static void tri_uv(int32_t ax, int32_t ay, int32_t az, uint32_t ac, int32_t bx, int32_t by,
		   int32_t bz, uint32_t bc, int32_t cx, int32_t cy, int32_t cz, uint32_t cc,
		   const int32_t uv[6], uint8_t alpha)
{
	/* the source alpha the blend mixes with, from the triangle's first vertex */
	gl_set_alpha(&g, alpha);
	if (uv && tex_on && bound_tex > 0 && bound_tex <= GLAPI_TEX_MAX &&
	    texobj[bound_tex - 1].px) {
		int32_t v[9] = { ax, ay, az, bx, by, bz, cx, cy, cz };
		gl_textured_triangle(&g, &texobj[bound_tex - 1], v, uv, ac);
		tex_draws++;
		tri_calls++;
		return;
	}
	g.colour = ac;
	gl_begin(&g, GL_TRIANGLES);
	gl_vertex(&g, ax, ay, az);
	g.colour = bc;
	gl_vertex(&g, bx, by, bz);
	g.colour = cc;
	gl_vertex(&g, cx, cy, cz);
	gl_end(&g);
	tri_calls++;
}

static void flush_triangles(void)
{
	for (int i = 0; i + 2 < nv; i += 3) {
		int32_t uv[6] = { vvu[i], vvv[i], vvu[i + 1], vvv[i + 1], vvu[i + 2], vvv[i + 2] };
		tri_uv(vvx[i], vvy[i], vvz[i], vvc[i], vvx[i + 1], vvy[i + 1], vvz[i + 1],
		       vvc[i + 1], vvx[i + 2], vvy[i + 2], vvz[i + 2], vvc[i + 2], uv, vva[i]);
	}
	nv = 0;
}

static void flush_quads(void)
{
	if (nv == 4) {
		int32_t a[6] = { vvu[0], vvv[0], vvu[1], vvv[1], vvu[2], vvv[2] };
		int32_t b[6] = { vvu[0], vvv[0], vvu[2], vvv[2], vvu[3], vvv[3] };
		tri_uv(vvx[0], vvy[0], vvz[0], vvc[0], vvx[1], vvy[1], vvz[1], vvc[1], vvx[2],
		       vvy[2], vvz[2], vvc[2], a, vva[0]);
		tri_uv(vvx[0], vvy[0], vvz[0], vvc[0], vvx[2], vvy[2], vvz[2], vvc[2], vvx[3],
		       vvy[3], vvz[3], vvc[3], b, vva[0]);
	}
	nv = 0;
}

/* A strip keeps the two vertices before the new one; the new one closes a triangle. */
static void strip_vertex(int32_t x, int32_t y, int32_t z, uint32_t c)
{
	if (nv < 2) {
		vvx[nv] = x;
		vvy[nv] = y;
		vvz[nv] = z;
		vvc[nv] = c;
		vvu[nv] = cur_u;
		vvv[nv] = cur_v;
		vva[nv] = cur_alpha;
		vvn[nv][0] = cur_n[0];
		vvn[nv][1] = cur_n[1];
		vvn[nv][2] = cur_n[2];
		nv++;
		return;
	}
	int i0 = 0, i1 = 1;
	if (prim == GLQ_TRIANGLE_STRIP) {
		/* every other triangle is wound the other way round, as GL specifies */
		if (((vertex_calls - 1) & 1) == 0) {
			i0 = 0;
			i1 = 1;
		} else {
			i0 = 1;
			i1 = 0;
		}
	}
	int32_t uv[6] = { vvu[i0], vvv[i0], vvu[i1], vvv[i1], cur_u, cur_v };
	tri_uv(vvx[i0], vvy[i0], vvz[i0], vvc[i0], vvx[i1], vvy[i1], vvz[i1], vvc[i1], x, y, z, c,
	       uv, vva[i0]);
	vvx[0] = vvx[1];
	vvy[0] = vvy[1];
	vvz[0] = vvz[1];
	vvc[0] = vvc[1];
	vvu[0] = vvu[1];
	vvv[0] = vvv[1];
	vva[0] = vva[1];
	vvx[1] = x;
	vvy[1] = y;
	vvz[1] = z;
	vvc[1] = c;
	vvu[1] = cur_u;
	vvv[1] = cur_v;
	vva[1] = cur_alpha;
}

/* GL_QUAD_STRIP: vertices arrive in pairs, and each pair closes a quad with the pair before it -
 * v0,v1,v2,v3 is the first quad (in the order v0,v1,v3,v2) and v2,v3,v4,v5 the second. */
static void quad_strip_vertex(int32_t x, int32_t y, int32_t z, uint32_t c)
{
	vvx[nv] = x;
	vvy[nv] = y;
	vvz[nv] = z;
	vvc[nv] = c;
	vvu[nv] = cur_u;
	vvv[nv] = cur_v;
	nv++;
	if (nv < 4)
		return;
	int32_t a[6] = { vvu[0], vvv[0], vvu[1], vvv[1], vvu[3], vvv[3] };
	int32_t b[6] = { vvu[0], vvv[0], vvu[3], vvv[3], vvu[2], vvv[2] };
	tri_uv(vvx[0], vvy[0], vvz[0], vvc[0], vvx[1], vvy[1], vvz[1], vvc[1], vvx[3], vvy[3],
	       vvz[3], vvc[3], a, vva[0]);
	tri_uv(vvx[0], vvy[0], vvz[0], vvc[0], vvx[3], vvy[3], vvz[3], vvc[3], vvx[2], vvy[2],
	       vvz[2], vvc[2], b, vva[0]);
	/* the last pair starts the next quad */
	vvx[0] = vvx[2];
	vvy[0] = vvy[2];
	vvz[0] = vvz[2];
	vvc[0] = vvc[2];
	vvu[0] = vvu[2];
	vvv[0] = vvv[2];
	vva[0] = vva[2];
	vvx[1] = vvx[3];
	vvy[1] = vvy[3];
	vvz[1] = vvz[3];
	vvc[1] = vvc[3];
	vvu[1] = vvu[3];
	vvv[1] = vvv[3];
	vva[1] = vva[3];
	nv = 2;
}

static void put_vertex(int32_t x, int32_t y, int32_t z, uint32_t c)
{
	vertex_calls++;
	if (light_on && light0_on)
		c = lit_colour(cur_n, x, y, z);
	switch (prim) {
	case GLQ_TRIANGLES:
		vvx[nv] = x;
		vvy[nv] = y;
		vvz[nv] = z;
		vvc[nv] = c;
		vvu[nv] = cur_u;
		vvv[nv] = cur_v;
		vva[nv] = cur_alpha;
		vvn[nv][0] = cur_n[0];
		vvn[nv][1] = cur_n[1];
		vvn[nv][2] = cur_n[2];
		nv++;
		if (nv == 3)
			flush_triangles();
		break;
	case GLQ_QUADS:
		vvx[nv] = x;
		vvy[nv] = y;
		vvz[nv] = z;
		vvc[nv] = c;
		vvu[nv] = cur_u;
		vvv[nv] = cur_v;
		vva[nv] = cur_alpha;
		vvn[nv][0] = cur_n[0];
		vvn[nv][1] = cur_n[1];
		vvn[nv][2] = cur_n[2];
		nv++;
		if (nv == 4)
			flush_quads();
		break;
	case GLQ_TRIANGLE_STRIP:
		strip_vertex(x, y, z, c);
		break;
	case GLQ_QUAD_STRIP:
		quad_strip_vertex(x, y, z, c);
		break;
	default:
		break;
	}
}

/* ---- the entry points ----------------------------------------------------------------------- */

uint64_t __attribute__((ms_abi)) api_gl_clear(uint64_t mask)
{
	if (!sync_drawable()) {
		set_error(GLQ_INVALID_OPERATION);
		return 0;
	}
	bool colour = (mask & GLQ_COLOR_BUFFER_BIT) != 0;
	bool depth = (mask & GLQ_DEPTH_BUFFER_BIT) != 0;
	if (depth) {
		/* glClearDepth is 0..1 with 1 at the far plane, and the buffer counts 0..65535 the
		 * same way round, so the far plane is 65535. */
		gl_set_depth_clear(&g, (int32_t)(((int64_t)clear_depth * 65535) >> 16));
	}
	if (colour && depth) {
		gl_clear(&g, (uint32_t)clear_colour);
	} else if (colour) {
		int32_t *z = g.zbuf;
		g.zbuf = NULL;                 /* colour only: leave the depth values alone */
		gl_clear(&g, (uint32_t)clear_colour);
		g.zbuf = z;
	} else if (depth && g.zbuf) {
		for (int i = 0; i < g.vw * g.vh; i++)
			g.zbuf[i] = g.depth_clear;
	}
	return 0;
}

uint64_t __attribute__((ms_abi)) api_gl_clear_color(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t r, uint64_t gr,
			uint64_t b, uint64_t alpha)
{
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	(void)alpha;
	/* stored as 0xAARRGGBB the way the rest of the personality stores colour */
	clear_colour = (int32_t)((fix_to_byte(f2fix(r)) << 16) | (fix_to_byte(f2fix(gr)) << 8) |
				 fix_to_byte(f2fix(b)));
	return 0;
}

uint64_t __attribute__((ms_abi)) api_gl_clear_depth(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t d)
{
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	int32_t v = f2fix(d);
	if (v < 0)
		v = 0;
	if (v > FX_ONE)
		v = FX_ONE;
	clear_depth = v;
	return 0;
}

uint64_t __attribute__((ms_abi)) api_gl_viewport(uint64_t x, uint64_t y, uint64_t w, uint64_t h)
{
	if ((int32_t)w < 0 || (int32_t)h < 0) {
		set_error(GLQ_INVALID_VALUE);
		return 0;
	}
	vp_set = true;
	vp_x = (int)(int32_t)x;
	vp_y = (int)(int32_t)y;
	vp_w = (int)(int32_t)w;
	vp_h = (int)(int32_t)h;
	sync_drawable();
	return 0;
}

uint64_t __attribute__((ms_abi)) api_gl_matrix_mode(uint64_t mode)
{
	if (mode == GLQ_MODELVIEW) {
		gl_matrix_mode(&g, GL_MODELVIEW);
		return 0;
	}
	if (mode == GLQ_PROJECTION) {
		gl_matrix_mode(&g, GL_PROJECTION);
		return 0;
	}
	set_error(GLQ_INVALID_ENUM);
	return 0;
}

uint64_t __attribute__((ms_abi)) api_gl_load_identity(void)
{
	gl_load_identity(&g);
	return 0;
}

uint64_t __attribute__((ms_abi)) api_gl_push_matrix(void)
{
	if (!gl_push_matrix(&g))
		set_error(GLQ_INVALID_OPERATION);        /* the stack is 8 deep, as the GL minimum is */
	return 0;
}

uint64_t __attribute__((ms_abi)) api_gl_pop_matrix(void)
{
	if (!gl_pop_matrix(&g))
		set_error(GLQ_INVALID_OPERATION);
	return 0;
}

uint64_t __attribute__((ms_abi)) api_gl_frustum(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t l, uint64_t r,
		    uint64_t b, uint64_t t, uint64_t n, uint64_t f)
{
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	int32_t fl = f2fix(l), fr = f2fix(r), fb = f2fix(b), ft = f2fix(t);
	int32_t fn = f2fix(n), ff = f2fix(f);
	if (fn <= 0 || ff <= fn || fr == fl || ft == fb) {
		set_error(GLQ_INVALID_VALUE);
		return 0;
	}
	gl_frustum(&g, fl, fr, fb, ft, fn, ff);
	return 0;
}

uint64_t __attribute__((ms_abi)) api_gl_ortho(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t l, uint64_t r,
		  uint64_t b, uint64_t t, uint64_t n, uint64_t f)
{
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	int32_t fl = f2fix(l), fr = f2fix(r), fb = f2fix(b), ft = f2fix(t);
	int32_t fn = f2fix(n), ff = f2fix(f);
	if (fr == fl || ft == fb || ff == fn) {
		set_error(GLQ_INVALID_VALUE);
		return 0;
	}
	gl_ortho(&g, fl, fr, fb, ft, fn, ff);
	return 0;
}

uint64_t __attribute__((ms_abi)) api_gl_translatef(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t x, uint64_t y,
		       uint64_t z)
{
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	gl_translate(&g, f2fix(x), f2fix(y), f2fix(z));
	return 0;
}

uint64_t __attribute__((ms_abi)) api_gl_scalef(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t x, uint64_t y,
		   uint64_t z)
{
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	int32_t sx = f2fix(x), sy = f2fix(y), sz = f2fix(z);
	int32_t t[16];
	for (int i = 0; i < 16; i++)
		t[i] = 0;
	t[0] = sx;
	t[5] = sy;
	t[10] = sz;
	t[15] = FX_ONE;
	gl_mult_matrix(&g, t);
	return 0;
}

uint64_t __attribute__((ms_abi)) api_gl_rotatef(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t angle, uint64_t x,
		    uint64_t y, uint64_t z)
{
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	int32_t fa = f2fix(angle);
	int32_t kx = f2fix(x), ky = f2fix(y), kz = f2fix(z);
	if (kx == 0 && ky == 0 && kz == 0) {
		set_error(GLQ_INVALID_VALUE);
		return 0;
	}
	int deg = (int)(fa >> 16);
	int32_t c = gl_cos_deg(deg);
	int32_t s = gl_sin_deg(deg);
	int32_t t1 = FX_ONE - c;             /* (1 - cos) */
	int32_t t[16];
	for (int i = 0; i < 16; i++)
		t[i] = 0;
	/* Rodrigues, all in 16.16: c*I + s*K + (1-c)*k*k^T */
	t[0] = c + (int32_t)(((int64_t)t1 * kx * kx) >> 32);
	t[5] = c + (int32_t)(((int64_t)t1 * ky * ky) >> 32);
	t[10] = c + (int32_t)(((int64_t)t1 * kz * kz) >> 32);
	t[1] = (int32_t)(((int64_t)t1 * kx * ky) >> 32) - (int32_t)(((int64_t)s * kz) >> 16);
	t[4] = (int32_t)(((int64_t)t1 * kx * ky) >> 32) + (int32_t)(((int64_t)s * kz) >> 16);
	t[2] = (int32_t)(((int64_t)t1 * kx * kz) >> 32) + (int32_t)(((int64_t)s * ky) >> 16);
	t[8] = (int32_t)(((int64_t)t1 * kx * kz) >> 32) - (int32_t)(((int64_t)s * ky) >> 16);
	t[6] = (int32_t)(((int64_t)t1 * ky * kz) >> 32) - (int32_t)(((int64_t)s * kx) >> 16);
	t[9] = (int32_t)(((int64_t)t1 * ky * kz) >> 32) + (int32_t)(((int64_t)s * kx) >> 16);
	t[15] = FX_ONE;
	gl_mult_matrix(&g, t);
	return 0;
}

uint64_t __attribute__((ms_abi)) api_gl_begin(uint64_t mode)
{
	if (prim) {
		set_error(GLQ_INVALID_OPERATION);       /* glBegin inside glBegin */
		return 0;
	}
	switch (mode) {
	case GLQ_TRIANGLES:
	case GLQ_QUADS:
	case GLQ_TRIANGLE_STRIP:
	case GLQ_QUAD_STRIP:
		prim = (int)mode;
		nv = 0;
		break;
	default:
		set_error(GLQ_INVALID_ENUM);            /* points, lines, fans and polygons */
		break;
	}
	return 0;
}

uint64_t __attribute__((ms_abi)) api_gl_end(void)
{
	if (!prim) {
		set_error(GLQ_INVALID_OPERATION);
		return 0;
	}
	if (!sync_drawable()) {
		prim = 0;
		nv = 0;
		set_error(GLQ_INVALID_OPERATION);
		return 0;
	}
	if (prim == GLQ_TRIANGLES)
		flush_triangles();
	else if (prim == GLQ_QUADS)
		flush_quads();
	prim = 0;
	nv = 0;
	return 0;
}

uint64_t __attribute__((ms_abi)) api_gl_vertex2f(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t x, uint64_t y)
{
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	if (!prim) {
		set_error(GLQ_INVALID_OPERATION);
		return 0;
	}
	put_vertex(f2fix(x), f2fix(y), 0, cur_colour);
	return 0;
}

uint64_t __attribute__((ms_abi)) api_gl_vertex3f(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t x, uint64_t y,
		     uint64_t z)
{
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	if (!prim) {
		set_error(GLQ_INVALID_OPERATION);
		return 0;
	}
	put_vertex(f2fix(x), f2fix(y), f2fix(z), cur_colour);
	return 0;
}

uint64_t __attribute__((ms_abi)) api_gl_color3f(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t r, uint64_t gr,
		    uint64_t b)
{
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	cur_colour = rgb_of(f2fix(r), f2fix(gr), f2fix(b));
	cur_alpha = 255;
	return 0;
}

uint64_t __attribute__((ms_abi)) api_gl_color4f(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t r, uint64_t gr,
		    uint64_t b, uint64_t alpha)
{
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	/* the source alpha a blend mixes with: kept per vertex, used by GL_BLEND_ALPHA */
	cur_alpha = (uint8_t)fix_to_byte(f2fix(alpha));
	cur_colour = rgb_of(f2fix(r), f2fix(gr), f2fix(b));
	return 0;
}

uint64_t __attribute__((ms_abi)) api_gl_normal3f(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t x, uint64_t y,
		     uint64_t z)
{
	/* The normal the vertices after it carry, for the one light. Not normalised here: the
	 * lighting path normalises it once per vertex, so a program that sets the same normal for a
	 * whole face pays for it once per vertex and not once per call. */
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	cur_n[0] = f2fix(x);
	cur_n[1] = f2fix(y);
	cur_n[2] = f2fix(z);
	return 0;
}

/* Caps this rasteriser has no use for but a real program sets: accepted and ignored, which is
 * what a conforming implementation does with state it does not need. Anything else is an error. */
static bool cap_ignored(uint64_t cap)
{
	switch (cap) {
	case GLQ_CULL_FACE:
	case GLQ_DITHER:
	case GLQ_BLEND:
	case GLQ_LINE_SMOOTH:
	case GLQ_POLYGON_SMOOTH:
	case GLQ_LIGHTING:
	case GLQ_NORMALIZE:
	case GLQ_SCISSOR_TEST:
	case GLQ_AUTO_NORMAL:
	case GLQ_TEXTURE_2D:
		return true;
	default:
		return false;
	}
}

uint64_t __attribute__((ms_abi)) api_gl_enable(uint64_t cap)
{
	if (cap == GLQ_DEPTH_TEST) {
		gl_set_depth_test(&g, true);
		return 0;
	}
	if (cap == GLQ_TEXTURE_2D) {
		tex_on = true;
		return 0;
	}
	if (cap == GLQ_BLEND) {
		gl_set_blend(&g, GL_BLEND_ALPHA);
		return 0;
	}
	if (cap == GLQ_LIGHTING) {
		light_on = true;
		return 0;
	}
	if (cap == GLQ_LIGHT0) {
		light0_on = true;
		return 0;
	}
	if (!cap_ignored(cap))
		set_error(GLQ_INVALID_ENUM);
	return 0;
}

uint64_t __attribute__((ms_abi)) api_gl_disable(uint64_t cap)
{
	if (cap == GLQ_DEPTH_TEST) {
		gl_set_depth_test(&g, false);
		return 0;
	}
	if (cap == GLQ_TEXTURE_2D) {
		tex_on = false;
		return 0;
	}
	if (cap == GLQ_BLEND) {
		gl_set_blend(&g, GL_BLEND_OPAQUE);
		return 0;
	}
	if (cap == GLQ_LIGHTING) {
		light_on = false;
		return 0;
	}
	if (cap == GLQ_LIGHT0) {
		light0_on = false;
		return 0;
	}
	if (!cap_ignored(cap))
		set_error(GLQ_INVALID_ENUM);
	return 0;
}

uint64_t __attribute__((ms_abi)) api_gl_depth_func(uint64_t func)
{
	int f;
	switch (func) {
	case GLQ_LESS: f = GL_LESS; break;
	case GLQ_LEQUAL: f = GL_LEQUAL; break;
	case GLQ_ALWAYS: f = GL_ALWAYS; break;
	case GLQ_NEVER:
	case GLQ_EQUAL:
	case GLQ_GREATER:
	case GLQ_NOTEQUAL:
	case GLQ_GEQUAL:
		/* known names, not implemented: say so instead of silently drawing wrong */
		set_error(GLQ_INVALID_ENUM);
		return 0;
	default:
		set_error(GLQ_INVALID_ENUM);
		return 0;
	}
	gl_set_depth_func(&g, f);
	return 0;
}

uint64_t __attribute__((ms_abi)) api_gl_shade_model(uint64_t mode)
{
	if (mode == GLQ_SMOOTH) {
		gl_shade_model(&g, true);
		return 0;
	}
	if (mode == GLQ_FLAT) {
		gl_shade_model(&g, false);
		return 0;
	}
	set_error(GLQ_INVALID_ENUM);
	return 0;
}

uint64_t __attribute__((ms_abi)) api_gl_flush(void)
{
	/* There is no queue to flush: every triangle is already on the drawable. */
	return 0;
}

uint64_t __attribute__((ms_abi)) api_gl_finish(void)
{
	return 0;
}

uint64_t __attribute__((ms_abi)) api_gl_get_error(void)
{
	uint32_t e = error_state;
	error_state = GLQ_NO_ERROR;
	return e;
}

/* The string has to be readable by the program, which in ring 3 means it has to live in the
 * program's own memory. The window layer hands out a page of it; in ring 0 and on the host the
 * kernel's own buffer is readable, so it is used directly. */
static uint64_t string_out(const char *s)
{
	size_t n = 0;
	while (s[n])
		n++;
	n++;
	uint64_t va = 0;
	if (glapi_scratch)
		va = glapi_scratch(n);
	char *dst = va ? (char *)(uintptr_t)va : string_scratch;
	for (size_t i = 0; i < n; i++)
		dst[i] = s[i];
	return va ? va : (uint64_t)(uintptr_t)string_scratch;
}

uint64_t __attribute__((ms_abi)) api_gl_get_string(uint64_t name)
{
	switch (name) {
	case GLQ_VENDOR: return string_out(string_vendor);
	case GLQ_RENDERER: return string_out(string_renderer);
	case GLQ_VERSION: return string_out(string_version);
	case GLQ_EXTENSIONS: return string_out("");
	default:
		set_error(GLQ_INVALID_ENUM);
		return 0;
	}
}

/* ---- wgl: the window-system half ------------------------------------------------------------ */

#define WGL_HANDLE 0x0000000C0DE0001ull

uint64_t __attribute__((ms_abi)) api_wgl_create_context(uint64_t hdc)
{
	(void)hdc;                         /* a device context is a window here */
	if (have_ctx)
		return 0;
	have_ctx = true;
	gl_init(&g, NULL, NULL);
	g.depth_test = false;
	return WGL_HANDLE;
}

uint64_t __attribute__((ms_abi)) api_wgl_make_current(uint64_t hwnd, uint64_t hglrc)
{
	if (hglrc != WGL_HANDLE) {
		if (hglrc == 0) {
			cur_hwnd = 0;
			return 1;
		}
		set_error(GLQ_INVALID_OPERATION);
		return 0;
	}
	if (!have_ctx) {
		set_error(GLQ_INVALID_OPERATION);
		return 0;
	}
	cur_hwnd = hwnd;
	vp_set = false;                    /* a fresh binding draws over the whole drawable */
	sync_drawable();
	return 1;
}

uint64_t __attribute__((ms_abi)) api_wgl_get_current_context(void)
{
	return have_ctx && cur_hwnd ? WGL_HANDLE : 0;
}

uint64_t __attribute__((ms_abi)) api_wgl_delete_context(uint64_t hglrc)
{
	if (hglrc != WGL_HANDLE)
		return 0;
	glapi_reset();
	return 1;
}

uint64_t __attribute__((ms_abi)) api_wgl_swap_buffers(uint64_t hwnd)
{
	if (!have_ctx)
		return 0;
	if (glapi_present)
		glapi_present(hwnd ? hwnd : cur_hwnd);
	return 1;
}

uint64_t __attribute__((ms_abi)) api_wgl_get_proc_address(uint64_t name)
{
	/* Nothing beyond the 1.1 core is exported, and there is no extension to look up. */
	(void)name;
	return 0;
}

/* ---- the host test bed's half of the calling convention ------------------------------------- */
#ifdef HOST_TEST
/* A generated stub is:  movabs $handler,%r11 ; jmp gl_tramp_common
 * and gl_tramp_common spills xmm0-xmm3 and the caller's stack arguments into the slots an
 * integer-only function reads. This is the host's version of what the ring-3 import stub does. */
__asm__(".text\n.globl gl_tramp_common\ngl_tramp_common:\n"
	"sub $0x88,%rsp\n"
	"movq %xmm0,0x20(%rsp)\n"
	"movq %xmm1,0x28(%rsp)\n"
	"movq %xmm2,0x30(%rsp)\n"
	"movq %xmm3,0x38(%rsp)\n"
	"movq 0xB0(%rsp),%rax\nmovq %rax,0x40(%rsp)\n"
	"movq 0xB8(%rsp),%rax\nmovq %rax,0x48(%rsp)\n"
	"movq 0xC0(%rsp),%rax\nmovq %rax,0x50(%rsp)\n"
	"movq 0xC8(%rsp),%rax\nmovq %rax,0x58(%rsp)\n"
	"movq 0xD0(%rsp),%rax\nmovq %rax,0x60(%rsp)\n"
	"movq 0xD8(%rsp),%rax\nmovq %rax,0x68(%rsp)\n"
	"movq 0xE0(%rsp),%rax\nmovq %rax,0x70(%rsp)\n"
	"movq 0xE8(%rsp),%rax\nmovq %rax,0x78(%rsp)\n"
	"call *%r11\n"
	"add $0x88,%rsp\n"
	"ret\n");

extern char gl_tramp_common[];

static uint8_t *thunk_page;

void glapi_host_thunk_reset(void)
{
	/* One stub per binding slot, at a fixed offset in a page that lives as long as the process.
	 * A run boundary must not unmap the page: every PE that already loaded keeps the stub
	 * addresses it was given in its import table, and unmapping would send its next call into
	 * freed memory. The stubs are also never rewritten, so a stale address stays correct. */
}

void *glapi_host_thunk(void *handler, int slot)
{
	/* The page holds GLAPI_THUNK_SLOTS stubs of GLAPI_THUNK_STRIDE bytes each. The limit used to
	 * be a literal 127, which was the old binding table's last index and not its capacity: the
	 * console's five bindings pushed five opengl32 entries off the end, their stubs came back
	 * NULL, and a PE load reported it as a missing import rather than as a full table. */
	if (slot < 0 || slot >= GLAPI_THUNK_SLOTS) {
		/* No message here: this file has no stdio in the test bed. The caller names the import
		 * it could not bind, and says the stub page was the reason (win32_run does). */
		return NULL;
	}
	if (!thunk_page) {
		thunk_page = mmap(NULL, (size_t)GLAPI_THUNK_SLOTS * GLAPI_THUNK_STRIDE,
				  PROT_READ | PROT_WRITE | PROT_EXEC,
				  MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		if (thunk_page == MAP_FAILED) {
			thunk_page = NULL;
			return NULL;
		}
	}
	/* 32 bytes a slot, and both addresses absolute: the page and the kernel's text can be
	 * further apart than a 32-bit jump reaches, which a relative jump here got wrong. */
	uint8_t *p = thunk_page + (size_t)GLAPI_THUNK_STRIDE * slot;
	uint64_t h = (uint64_t)(uintptr_t)handler;
	uint64_t t = (uint64_t)(uintptr_t)gl_tramp_common;
	p[0] = 0x49;                       /* movabs $handler,%r11 */
	p[1] = 0xBB;
	for (int i = 0; i < 8; i++)
		p[2 + i] = (uint8_t)(h >> (8 * i));
	p[10] = 0x48;                      /* movabs $gl_tramp_common,%rax */
	p[11] = 0xB8;
	for (int i = 0; i < 8; i++)
		p[12 + i] = (uint8_t)(t >> (8 * i));
	p[20] = 0xFF;                      /* jmp *%rax */
	p[21] = 0xE0;
	return p;
}
#endif

/* ---- the texture entry points ---------------------------------------------------------------- */

uint64_t __attribute__((ms_abi)) api_gl_bind_texture(uint64_t target, uint64_t name)
{
	if (target != GLQ_TEXTURE_2D) {
		set_error(GLQ_INVALID_ENUM);
		return 0;
	}
	if (name > GLAPI_TEX_MAX) {
		set_error(GLQ_INVALID_VALUE);
		return 0;
	}
	bound_tex = (int)name;
	return 0;
}

uint64_t __attribute__((ms_abi)) api_gl_tex_coord_2f(uint64_t a0, uint64_t a1, uint64_t a2,
						     uint64_t a3, uint64_t u, uint64_t v)
{
	(void)a0;
	(void)a1;
	(void)a2;
	(void)a3;
	cur_u = f2fix(u);
	cur_v = f2fix(v);
	return 0;
}

/* Build the chain for one texture by halving: every level's texel is the average of the four it
 * stands for, which is what a box filter is. The alpha is averaged the same way, so a mipmapped
 * sprite keeps its shape as it shrinks. */
static void build_mips(unsigned idx, int w, int h)
{
	uint32_t *pool = tex_mip[idx];
	const uint32_t *src = tex_px[idx];
	int sw = w, sh = h, lvl = 0;
	while ((sw > 1 || sh > 1) && lvl < 8) {
		int dw = sw > 1 ? sw / 2 : 1;
		int dh = sh > 1 ? sh / 2 : 1;
		uint32_t *dst = pool;
		for (int y = 0; y < dh; y++)
			for (int x = 0; x < dw; x++) {
				unsigned a = 0, r = 0, gr = 0, b = 0, n = 0;
				for (int dy = 0; dy < 2; dy++)
					for (int dx = 0; dx < 2; dx++) {
						int sx = 2 * x + dx, sy = 2 * y + dy;
						if (sx >= sw || sy >= sh)
							continue;
						uint32_t word = src[(size_t)sy * (size_t)sw + (size_t)sx];
						a += (word >> 24) & 0xFFu;
						r += (word >> 16) & 0xFFu;
						gr += (word >> 8) & 0xFFu;
						b += word & 0xFFu;
						n++;
					}
				dst[(size_t)y * (size_t)dw + (size_t)x] =
					((a / n) << 24) | ((r / n) << 16) | ((gr / n) << 8) | (b / n);
			}
		pool += (size_t)dw * (size_t)dh;
		src = dst;
		sw = dw;
		sh = dh;
		lvl++;
	}
	texobj[idx].mip = tex_mip[idx];
	texobj[idx].levels = lvl;
}

/* glTexImage2D(target, level, internalformat, width, height, border, format, type, pixels): the
 * last five arrive on the stack, which is why they come after the four spilled xmm slots. */
uint64_t __attribute__((ms_abi)) api_gl_tex_image_2d(uint64_t target, uint64_t level,
						     uint64_t ifmt, uint64_t w, uint64_t x0,
						     uint64_t x1, uint64_t x2, uint64_t x3,
						     uint64_t h, uint64_t border, uint64_t format,
						     uint64_t type, uint64_t pixels)
{
	(void)x0;
	(void)x1;
	(void)x2;
	(void)x3;
	if (target != GLQ_TEXTURE_2D || level != 0) {
		set_error(GLQ_INVALID_ENUM);
		return 0;
	}
	if (format != GLQ_RGBA || type != GLQ_UNSIGNED_BYTE || ifmt != GLQ_RGBA || border != 0) {
		/* the one format the rasteriser stores: say so instead of drawing something else */
		set_error(GLQ_INVALID_ENUM);
		return 0;
	}
	if (bound_tex == 0) {
		set_error(GLQ_INVALID_OPERATION);
		return 0;
	}
	if (w == 0 || h == 0 || w > 128 || h > 128 || (uint64_t)w * h > GLAPI_TEX_MAX_PIXELS) {
		set_error(GLQ_INVALID_VALUE);
		return 0;
	}
	if (!pixels || !glapi_user_read) {
		/* nothing to read from, or no layer to read it with: no upload, and the program can
		 * see that through glGetError */
		set_error(GLQ_INVALID_VALUE);
		return 0;
	}
	unsigned idx = (unsigned)(bound_tex - 1);
	if (!glapi_user_read(pixels, tex_px[idx], (size_t)w * (size_t)h * 4)) {
		set_error(GLQ_INVALID_VALUE);
		return 0;
	}
	texobj[idx].px = tex_px[idx];
	texobj[idx].w = (int)w;
	texobj[idx].h = (int)h;
	/* the program uploaded GL_RGBA bytes, so the fourth byte of every texel is its alpha and
	 * a textured draw blends by it; the stored words are 0xAARRGGBB */
	texobj[idx].format = GL_TEX_RGBA8_ALPHA;
	build_mips(idx, (int)w, (int)h);
	return 0;
}

/* glTexParameteri: nearest sampling and clamped edges are all there is, so the two filters are
 * accepted when they ask for nearest and refused when they ask for anything else. */
uint64_t __attribute__((ms_abi)) api_gl_tex_parameter_i(uint64_t target, uint64_t name,
							uint64_t value)
{
	if (target != GLQ_TEXTURE_2D) {
		set_error(GLQ_INVALID_ENUM);
		return 0;
	}
	if (name == GLQ_TEXTURE_MAG_FILTER || name == GLQ_TEXTURE_MIN_FILTER) {
		/* the rasteriser has one filter, not two: it has no derivatives to tell
		 * magnification from minification, so whichever of the two a program sets is the
		 * filter a sample uses. Nearest and linear are the two it has. */
		unsigned idx = bound_tex ? (unsigned)(bound_tex - 1) : 0;
		if (value == GLQ_NEAREST || value == GLQ_NEAREST_MIPMAP_NEAREST) {
			texobj[idx].filter = GL_TEX_NEAREST;
			texobj[idx].mip_filter = (value == GLQ_NEAREST_MIPMAP_NEAREST);
		} else if (value == GLQ_LINEAR || value == GLQ_LINEAR_MIPMAP_NEAREST ||
			   value == GLQ_NEAREST_MIPMAP_LINEAR || value == GLQ_LINEAR_MIPMAP_LINEAR) {
			texobj[idx].filter = GL_TEX_LINEAR;
			texobj[idx].mip_filter = (value != GLQ_LINEAR);
		} else {
			set_error(GLQ_INVALID_ENUM);
		}
		return 0;
	}
	set_error(GLQ_INVALID_ENUM);
	return 0;
}

/* glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE) is the only mode there is: the
 * texel is multiplied by the draw's colour. */
uint64_t __attribute__((ms_abi)) api_gl_tex_env_i(uint64_t target, uint64_t name, uint64_t value)
{
	if (target != GLQ_TEXTURE_ENV || name != GLQ_TEXTURE_ENV_MODE || value != GLQ_MODULATE) {
		set_error(GLQ_INVALID_ENUM);
		return 0;
	}
	return 0;
}

/* glBlendFunc: the three combinations this rasteriser has, and nothing else. Asking for a fourth
 * is an error the program can see rather than a blend it did not ask for. */
uint64_t __attribute__((ms_abi)) api_gl_blend_func(uint64_t src, uint64_t dst)
{
	if (src == GLQ_SRC_ALPHA && dst == GLQ_ONE_MINUS_SRC_ALPHA) {
		gl_set_blend(&g, GL_BLEND_ALPHA);
		return 0;
	}
	if (src == GLQ_ONE && dst == GLQ_ONE) {
		gl_set_blend(&g, GL_BLEND_ADD);
		return 0;
	}
	if (src == GLQ_ONE && dst == GLQ_ZERO) {
		gl_set_blend(&g, GL_BLEND_OPAQUE);
		return 0;
	}
	set_error(GLQ_INVALID_ENUM);
	return 0;
}

/* ---- the lighting entry points ---------------------------------------------------------------- */

/* Read `count` floats from the program's own memory into 16.16. */
static bool read_floats(uint64_t va, int32_t *out, unsigned count)
{
	if (!va || !glapi_user_read || count == 0 || count > 4)
		return false;
	uint32_t bits[4];
	if (!glapi_user_read(va, bits, count * sizeof(uint32_t)))
		return false;
	for (unsigned i = 0; i < count; i++)
		out[i] = f2fix(bits[i]);
	return true;
}

static void bytes_from_fix(const int32_t *fix, uint8_t *out, unsigned count)
{
	for (unsigned i = 0; i < count; i++)
		out[i] = clamp_byte((int64_t)fix[i] * 255 / FX_ONE);
}

/* glLightfv(light, pname, params): GL_POSITION, GL_AMBIENT and GL_DIFFUSE on GL_LIGHT0. */
uint64_t __attribute__((ms_abi)) api_gl_light_fv(uint64_t light, uint64_t pname, uint64_t params)
{
	if (light != GLQ_LIGHT0) {
		set_error(GLQ_INVALID_ENUM);      /* one light: a second one is not there */
		return 0;
	}
	int32_t v[4] = { 0, 0, 0, 0 };
	if (pname == GLQ_POSITION) {
		if (!read_floats(params, v, 4)) {
			set_error(GLQ_INVALID_VALUE);
			return 0;
		}
		for (int i = 0; i < 4; i++)
			light_pos[i] = v[i];
		return 0;
	}
	if (pname == GLQ_AMBIENT || pname == GLQ_DIFFUSE) {
		if (!read_floats(params, v, 4)) {
			set_error(GLQ_INVALID_VALUE);
			return 0;
		}
		bytes_from_fix(v, pname == GLQ_AMBIENT ? light_amb : light_dif, 3);
		return 0;
	}
	set_error(GLQ_INVALID_ENUM);
	return 0;
}

/* glMaterialfv(GL_FRONT, pname, params): GL_AMBIENT and GL_DIFFUSE. */
uint64_t __attribute__((ms_abi)) api_gl_material_fv(uint64_t face, uint64_t pname, uint64_t params)
{
	if (face != GLQ_FRONT) {
		set_error(GLQ_INVALID_ENUM);
		return 0;
	}
	if (pname != GLQ_AMBIENT && pname != GLQ_DIFFUSE) {
		set_error(GLQ_INVALID_ENUM);
		return 0;
	}
	int32_t v[4] = { 0, 0, 0, 0 };
	if (!read_floats(params, v, 4)) {
		set_error(GLQ_INVALID_VALUE);
		return 0;
	}
	bytes_from_fix(v, pname == GLQ_AMBIENT ? mat_amb : mat_dif, 3);
	return 0;
}
