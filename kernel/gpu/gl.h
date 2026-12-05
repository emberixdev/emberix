/* SPDX-License-Identifier: Apache-2.0 */
/*
 * A software 3D rasteriser with an OpenGL-shaped front end.
 *
 * What this is: a small immediate-mode renderer that turns triangles into pixels on a
 * `struct surface`, with a model-view matrix, a projection matrix, a viewport, flat colour and
 * an optional depth buffer. It exists so an Emberix program can draw something with perspective
 * in it without a GPU driver, and so the drawing can be checked on the host, pixel by pixel.
 *
 * What this is not: OpenGL. There is no client state machine, no textures, no lighting, no
 * blending, no shaders, no glGet*, and no clipping - a triangle with a vertex behind the eye is
 * dropped whole rather than clipped against the near plane. Every coordinate and every matrix
 * element is 16.16 fixed point (FX_ONE is 1.0) because the kernel has no floating point.
 *
 * The command buffer at the bottom is the same rasteriser with the order Vulkan uses: record
 * draws first, then submit them. It is a shape, not the Vulkan API - no pipelines, descriptors,
 * queues or synchronisation.
 */
#ifndef GPU_GL_H
#define GPU_GL_H

#include <emberix/types.h>
#include "../gui/surface.h"

#define FX_ONE 65536

#define GL_TRIANGLES 1
#define GL_QUADS 2

#define GL_MODELVIEW 0
#define GL_PROJECTION 1

/* The depth functions this rasteriser implements; anything else is the caller's error. */
#define GL_LESS 0
#define GL_LEQUAL 1
#define GL_ALWAYS 2

#define GL_MATRIX_STACK 8

/* What a triangle is dropped by, if anything: the screen-space signed area of its vertices. The
 * screen's y grows downward, so a triangle wound one way has a positive area and the other a
 * negative one. NONE is the default. */
#define GL_CULL_NONE 0
#define GL_CULL_NEGATIVE 1
#define GL_CULL_POSITIVE 2

/* How a fragment meets the pixel already there: written over it, mixed with it by the source
 * alpha, or added to it channel by channel. OPAQUE is the default. */
#define GL_BLEND_OPAQUE 0
#define GL_BLEND_ALPHA 1
#define GL_BLEND_ADD 2

#define GPU_CMD_MAX 64

struct gl_ctx {
	struct surface *s;
	int vx, vy, vw, vh;          /* viewport, in pixels */
	int32_t proj[16], mv[16];    /* row-major, 16.16 */
	int mode;                    /* GL_MODELVIEW or GL_PROJECTION */
	uint32_t colour;
	int prim;                    /* 0, GL_TRIANGLES or GL_QUADS */
	int nv;
	int32_t px[4], py[4], pz[4]; /* object-space vertices, 16.16 */
	uint32_t pc[4];
	int32_t *zbuf;               /* vw*vh, 0 = nearest; NULL means no depth buffer */
	bool depth_test;             /* test and write depth when there is a buffer */
	int depth_func;              /* GL_LESS, GL_LEQUAL or GL_ALWAYS */
	int32_t depth_clear;         /* what gl_clear puts in the buffer: 0x7FFFFFFF is "empty" */
	bool smooth;                 /* interpolate the vertex colours instead of the first one */
	bool depth_write;            /* write depth on a pass, not only test it */
	int cull;                    /* GL_CULL_*: the winding to drop */
	int blend;                   /* GL_BLEND_*: how a fragment meets the pixel there */
	const struct gl_texture *tex; /* when set, a fragment's colour comes from this image */
	bool tex_alpha;              /* the sampled texel's own alpha is the fragment's */
	int32_t tu[3], tv[3];        /* the current triangle's texture coordinates, 16.16 */
	uint8_t alpha;               /* 0..255, the source alpha GL_BLEND_ALPHA mixes with */
	int32_t mv_stack[GL_MATRIX_STACK][16];
	int32_t proj_stack[GL_MATRIX_STACK][16];
	int sp;                      /* saved matrices on the stack, 0 when empty */
	unsigned triangles;
};

void gl_init(struct gl_ctx *g, struct surface *s, int32_t *zbuf);
/* The depth buffer is the viewport's: it holds vw*vh entries indexed from the viewport's own
 * corner. Set the viewport first, then call gl_clear, which fills the viewport and resets those
 * entries. Two viewports sharing one buffer therefore each clear their own before drawing - the
 * one bug this cost was three panels of one cube hiding each other's faces. */
void gl_viewport(struct gl_ctx *g, int x, int y, int w, int h);
/* Fill the viewport with `c` and reset the depth buffer, if there is one. */
void gl_clear(struct gl_ctx *g, uint32_t c);

void gl_matrix_mode(struct gl_ctx *g, int mode);
/* current = current * m, both row-major 16.16: the one operation glTranslate, glRotate and
 * glScale are built from, and what opengl32.dll uses for its own matrices. */
void gl_mult_matrix(struct gl_ctx *g, const int32_t m[16]);
void gl_load_identity(struct gl_ctx *g);
void gl_translate(struct gl_ctx *g, int32_t x, int32_t y, int32_t z);
/* `axis` is 0 for x, 1 for y, 2 for z; the angle is in whole degrees. */
void gl_rotate(struct gl_ctx *g, int axis, int degrees);
void gl_ortho(struct gl_ctx *g, int32_t l, int32_t r, int32_t b, int32_t t, int32_t n, int32_t f);
/* The projection matrix's arguments are 16.16; near and far must be positive. */
void gl_frustum(struct gl_ctx *g, int32_t l, int32_t r, int32_t b, int32_t t, int32_t n, int32_t f);

void gl_color(struct gl_ctx *g, uint8_t r, uint8_t green, uint8_t b);
void gl_begin(struct gl_ctx *g, int prim);
void gl_vertex(struct gl_ctx *g, int32_t x, int32_t y, int32_t z);
void gl_end(struct gl_ctx *g);

unsigned gl_triangles(const struct gl_ctx *g);

/* GL state that the rasteriser honours. A depth test needs a depth buffer; without one these are
 * recorded and have no effect, which is what glClear and the viewport already do. */
void gl_shade_model(struct gl_ctx *g, bool smooth);
void gl_set_depth_test(struct gl_ctx *g, bool on);
/* False when the function is not one this rasteriser implements: the state is left alone. */
bool gl_set_depth_func(struct gl_ctx *g, int func);
/* Write depth on a pass, not only test it. True by default; a pipeline that draws see-through
 * geometry turns it off so the surface behind keeps its depth. */
void gl_set_depth_write(struct gl_ctx *g, bool on);
/* The winding to drop, GL_CULL_*; anything else leaves the state alone. */
void gl_set_cull(struct gl_ctx *g, int mode);
/* The blend mode, GL_BLEND_*; anything else leaves the state alone. */
void gl_set_blend(struct gl_ctx *g, int mode);
void gl_set_alpha(struct gl_ctx *g, uint8_t a);
/* The value gl_clear leaves in the depth buffer, 0..65535 (65535 is the far plane). */
void gl_set_depth_clear(struct gl_ctx *g, int32_t v);
/* Push and pop the matrix named by the current mode. False when the stack is full or empty. */
bool gl_push_matrix(struct gl_ctx *g);
bool gl_pop_matrix(struct gl_ctx *g);

/* A texture: plain 32-bit pixels, sampled nearest-neighbour with the u,v of the triangle's three
 * vertices interpolated the same way the depth is. There is no filtering and no mip chain: one
 * texel per pixel, clamped at the edges. */
/* How the words of a texture are laid out. The surface's own layout is RGBA8, so a texture that
 * leaves `format` alone is read exactly as it always was. */
enum gl_tex_format {
	GL_TEX_RGBA8 = 0,       /* 0x00RRGGBB in the low 24 bits of each word; no alpha stored */
	GL_TEX_BGRA8 = 1,       /* the same, with red and blue swapped inside the word */
	GL_TEX_RGB565 = 2,      /* one 16-bit 5:6:5 word per pixel, in the low half of each word */
	GL_TEX_RGBA8_ALPHA = 3, /* 0xAARRGGBB: the top byte is the texel's own alpha */
	GL_TEX_FORMATS = 4
};

/* How a texel is picked when the sample lands between two of them. */
enum gl_tex_filter { GL_TEX_NEAREST = 0, GL_TEX_LINEAR = 1 };

struct gl_texture {
	const uint32_t *px;
	int w, h;
	int format; /* GL_TEX_*; a zero-filled field reads as GL_TEX_RGBA8 */
	int filter; /* GL_TEX_* filter; a zero-filled field reads as GL_TEX_NEAREST */
	/* The mip chain, level 1 first and each level's words following the last: `levels` is how
	 * many there are, and a texture with none samples level 0 at every distance. */
	const uint32_t *mip;
	int levels;
	bool mip_filter; /* the minification filter asked for the chain */
};

/* A stored word read out as 0x00RRGGBB, and a 0x00RRGGBB colour stored as one. */
uint32_t gl_texel_unpack(uint32_t word, int format);
uint32_t gl_texel_pack(uint32_t colour, int format);
/* The alpha a stored word carries: 255 for a format that stores none. */
uint32_t gl_texel_alpha(uint32_t word, int format);

/* One triangle with texture coordinates, u and v being 16.16 and 0..FX_ONE spanning the image.
 * The texel is multiplied by `colour`, which is what a draw's colour tints a texture with. */
void gl_textured_triangle(struct gl_ctx *g, const struct gl_texture *t, const int32_t v[9],
			  const int32_t uv[6], uint32_t colour);

/* One recorded draw: three vertices already in object space, and the colour. */
struct gpu_cmd {
	uint32_t colour;
	int32_t v[9];
};

struct gpu_cmdbuf {
	struct gpu_cmd cmds[GPU_CMD_MAX];
	unsigned n;
	bool overflowed;
};

void gpu_cmd_reset(struct gpu_cmdbuf *cb);
bool gpu_cmd_triangle(struct gpu_cmdbuf *cb, uint32_t colour, const int32_t v[9]);
/* Run every recorded draw through the rasteriser; returns the number of triangles drawn. */
unsigned gpu_cmd_submit(struct gl_ctx *g, const struct gpu_cmdbuf *cb);

#endif
