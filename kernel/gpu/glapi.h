/* SPDX-License-Identifier: Apache-2.0 */
/*
 * opengl32.dll as a native library.
 *
 * This is the real Windows OpenGL 1.1 entry points, compiled into the system and registered in
 * the personality's binding table next to user32, gdi32 and kernel32. A PE program that imports
 * opengl32.dll!glVertex3f reaches this file directly: no Cinder machine, no Lua translator, no
 * interpreter between the program and the rasteriser in kernel/gpu/gl.c.
 *
 * The calling convention, stated once because everything here depends on it: a Windows OpenGL
 * function takes its float arguments in xmm0-xmm3 and any argument past the fourth in an 8-byte
 * stack slot. The kernel is built with -mgeneral-regs-only and has no floating point state, so
 * these functions cannot declare float parameters. Instead the two call paths put the raw bits
 * where an integer parameter can reach them:
 *
 *   - in a Cup (ring 3) the import stub spills xmm0-xmm3 onto the program's stack before the
 *     syscall, and the gate reads them back as four more arguments;
 *   - in the host test bed a generated trampoline does the same spill and calls the function.
 *
 * So a handler's signature reads (a0, a1, a2, a3, x0, x1, x2, x3, s0, s1, ...) where a* are the
 * integer argument registers, x* are the spilled xmm registers and s* are the caller's stack
 * arguments. Each handler below names only the ones it uses, in that order. `f2fix` turns the
 * bits of an IEEE-754 single into the 16.16 fixed point the rasteriser works in, in integers, so
 * nothing here needs an FPU.
 *
 * What this is not: no textures, no lighting maths, no blending, no display lists, no glGetFloatv
 * and no client arrays (glVertexPointer and friends). The AUDIT table in docs/AUDIT.md lists
 * every entry point as real, accepted-and-ignored, or missing.
 */
#ifndef GPU_GLAPI_H
#define GPU_GLAPI_H

#include <emberix/types.h>
#include "gl.h"

/* Where the current drawable is. The window layer answers this: the retained back buffer for a
 * ring-3 program, or the desktop surface a window is being painted into for a ring-0 one. */
struct gl_drawable {
	struct surface *s;
	int x, y, w, h;
};

/* Reset the whole GL state, drop the depth buffer and forget the window. Called when a run ends. */
void glapi_reset(void);
/* True once wglMakeCurrent has been called and the drawable is still there. */
bool glapi_ready(void);
/* Counters for the tests and the benchmark: every glVertex* call, and every triangle emitted. */
void glapi_counts(uint64_t *vertices, uint64_t *triangles);
#ifdef HOST_TEST
/* The host suite's view of one texture object: how many mip levels it has, whether the
 * minification filter asked for them, which filter it uses and which layout it is in. */
void glapi_texture_state(unsigned name, int *levels, int *mip_filter, int *filter, int *format);
#endif
/* How many triangles took the textured path (a diagnostic for the tests). */
unsigned glapi_tex_draws(void);

/* How many of the host test bed's OpenGL stubs exist: one per Win32 binding slot, because
 * win32.c hands glapi_host_thunk the binding's index. The table is 131 entries today, so this is
 * the page's capacity and not a guess; win32.c asserts its binding table fits inside it, which is
 * what turns "one more binding" from a silent NULL into a build error. */
#define GLAPI_THUNK_STRIDE 32
#define GLAPI_THUNK_SLOTS  2048

#ifdef HOST_TEST
/* A stub that spills xmm0-xmm3 for `handler` and jumps to the shared trampoline: the host test
 * bed's half of the calling convention above. `slot` picks one 32-byte place in a page of them,
 * and the stub for a slot is always the same, so a stub a program already holds stays valid. */
void *glapi_host_thunk(void *handler, int slot);
/* A run boundary. The page is deliberately kept: a program's import table still points into it. */
void glapi_host_thunk_reset(void);
#endif

/* ---- the entry points, in the order the binding table lists them ------------------------------
 * Every one of them is Microsoft-ABI: the binding table stores them as Windows functions, and a
 * program in a Cup calls them the way Windows would. */
uint64_t __attribute__((ms_abi)) api_gl_clear(uint64_t mask);
uint64_t __attribute__((ms_abi)) api_gl_clear_color(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t r, uint64_t g,
			uint64_t b, uint64_t alpha);
uint64_t __attribute__((ms_abi)) api_gl_clear_depth(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t d);
uint64_t __attribute__((ms_abi)) api_gl_viewport(uint64_t x, uint64_t y, uint64_t w, uint64_t h);
uint64_t __attribute__((ms_abi)) api_gl_matrix_mode(uint64_t mode);
uint64_t __attribute__((ms_abi)) api_gl_load_identity(void);
uint64_t __attribute__((ms_abi)) api_gl_push_matrix(void);
uint64_t __attribute__((ms_abi)) api_gl_pop_matrix(void);
uint64_t __attribute__((ms_abi)) api_gl_frustum(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t l, uint64_t r,
		    uint64_t b, uint64_t t, uint64_t n, uint64_t f);
uint64_t __attribute__((ms_abi)) api_gl_ortho(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t l, uint64_t r,
		  uint64_t b, uint64_t t, uint64_t n, uint64_t f);
uint64_t __attribute__((ms_abi)) api_gl_translatef(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t x, uint64_t y,
		       uint64_t z);
uint64_t __attribute__((ms_abi)) api_gl_rotatef(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t angle, uint64_t x,
		    uint64_t y, uint64_t z);
uint64_t __attribute__((ms_abi)) api_gl_scalef(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t x, uint64_t y,
		   uint64_t z);
uint64_t __attribute__((ms_abi)) api_gl_begin(uint64_t mode);
uint64_t __attribute__((ms_abi)) api_gl_end(void);
uint64_t __attribute__((ms_abi)) api_gl_vertex2f(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t x, uint64_t y);
uint64_t __attribute__((ms_abi)) api_gl_vertex3f(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t x, uint64_t y,
		     uint64_t z);
uint64_t __attribute__((ms_abi)) api_gl_color3f(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t r, uint64_t g,
		    uint64_t b);
uint64_t __attribute__((ms_abi)) api_gl_color4f(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t r, uint64_t g,
		    uint64_t b, uint64_t alpha);
uint64_t __attribute__((ms_abi)) api_gl_normal3f(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t x, uint64_t y,
		     uint64_t z);
uint64_t __attribute__((ms_abi)) api_gl_bind_texture(uint64_t target, uint64_t name);
uint64_t __attribute__((ms_abi)) api_gl_tex_image_2d(uint64_t target, uint64_t level, uint64_t ifmt,
						     uint64_t w, uint64_t x0, uint64_t x1,
						     uint64_t x2, uint64_t x3, uint64_t h,
						     uint64_t border, uint64_t format, uint64_t type,
						     uint64_t pixels);
uint64_t __attribute__((ms_abi)) api_gl_tex_coord_2f(uint64_t a0, uint64_t a1, uint64_t a2,
						     uint64_t a3, uint64_t u, uint64_t v);
uint64_t __attribute__((ms_abi)) api_gl_tex_parameter_i(uint64_t target, uint64_t name,
							uint64_t value);
uint64_t __attribute__((ms_abi)) api_gl_tex_env_i(uint64_t target, uint64_t name, uint64_t value);
uint64_t __attribute__((ms_abi)) api_gl_light_fv(uint64_t light, uint64_t pname, uint64_t params);
uint64_t __attribute__((ms_abi)) api_gl_material_fv(uint64_t face, uint64_t pname, uint64_t params);
uint64_t __attribute__((ms_abi)) api_gl_blend_func(uint64_t src, uint64_t dst);
uint64_t __attribute__((ms_abi)) api_gl_enable(uint64_t cap);
uint64_t __attribute__((ms_abi)) api_gl_disable(uint64_t cap);
uint64_t __attribute__((ms_abi)) api_gl_depth_func(uint64_t func);
uint64_t __attribute__((ms_abi)) api_gl_shade_model(uint64_t mode);
uint64_t __attribute__((ms_abi)) api_gl_flush(void);
uint64_t __attribute__((ms_abi)) api_gl_finish(void);
uint64_t __attribute__((ms_abi)) api_gl_get_error(void);
uint64_t __attribute__((ms_abi)) api_gl_get_string(uint64_t name);

uint64_t __attribute__((ms_abi)) api_wgl_create_context(uint64_t hdc);
uint64_t __attribute__((ms_abi)) api_wgl_make_current(uint64_t hwnd, uint64_t hglrc);
uint64_t __attribute__((ms_abi)) api_wgl_get_current_context(void);
uint64_t __attribute__((ms_abi)) api_wgl_delete_context(uint64_t hglrc);
uint64_t __attribute__((ms_abi)) api_wgl_swap_buffers(uint64_t hwnd);
uint64_t __attribute__((ms_abi)) api_wgl_get_proc_address(uint64_t name);

#endif
