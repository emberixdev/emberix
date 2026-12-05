/* SPDX-License-Identifier: Apache-2.0
 * opengl32.dll, driven the way a program in a Cup drives it: through the ring-3 gate, with the
 * float arguments where a Windows program leaves them (xmm0-xmm3, spilled below the return
 * address) and the integers where the ABI puts them. Every check here reads pixels the
 * rasteriser wrote, so a state machine that reports success but draws nothing fails.
 */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include "harness.h"
#include "../kernel/core/win32.h"
#include "../kernel/gui/wm.h"
#include "../kernel/gui/surface.h"
#include "../kernel/gpu/glapi.h"

static uint64_t ubuf[1024];           /* the program's data and stack */
static int exit_seen = -1;

static bool ok(uint64_t va, uint64_t len)
{
	uint64_t lo = (uint64_t)(uintptr_t)ubuf, hi = lo + sizeof(ubuf);
	return va >= lo && va + len <= hi && va + len >= va;
}
static void gate_exited(int code) { exit_seen = code; }

static unsigned idx(const char *dll, const char *name)
{
	for (unsigned i = 0; i < win32_binding_count(); i++)
		if (!strcmp(win32_binding_dll(i), dll) && !strcmp(win32_binding_name(i), name))
			return i + 1;
	return 0;
}

/* An integer-argument call, exactly as a stub makes it: four registers, then the program's stack. */
static uint64_t call(const char *dll, const char *name, uint64_t a0, uint64_t a1, uint64_t a2,
		     uint64_t a3, uint64_t sp)
{
	unsigned i = idx(dll, name);
	CHECK(i != 0);
	return w32_gate_call(i, a0, a1, a2, a3, sp);
}

/* A float-argument call: the four xmm values go where the stub spills them, below the return
 * address at sp. */
static uint64_t callf(const char *dll, const char *name, float x0, float x1, float x2, float x3,
		      uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t sp)
{
	uint64_t x[4];
	memcpy(&x[0], &x0, 4);
	memcpy(&x[1], &x1, 4);
	memcpy(&x[2], &x2, 4);
	memcpy(&x[3], &x3, 4);
	x[0] &= 0xFFFFFFFFull;
	x[1] &= 0xFFFFFFFFull;
	x[2] &= 0xFFFFFFFFull;
	x[3] &= 0xFFFFFFFFull;
	memcpy((uint8_t *)(uintptr_t)(sp - 32), x, sizeof(x));
	return call(dll, name, a0, a1, a2, a3, sp);
}

static uint32_t rgb(uint8_t r, uint8_t g, uint8_t b)
{
	return gui_rgb(r, g, b);
}

/* The window is at 40,40 and its client area is 360x320 under a title bar, so the counts are
 * taken inside it: the desktop's own greys would otherwise be counted as the program's pixels. */
#define WX 40
#define WY 40
#define WW 360
#define WH 320
static int count_colour(const uint32_t *px, uint32_t want)
{
	int c = 0;
	for (int y = WY + 40; y < WY + WH; y++)
		for (int x = WX + 20; x < WX + WW - 20; x++)
			if (px[(size_t)y * 800 + (size_t)x] == want)
				c++;
	return c;
}

/* Pixels whose red channel sits strictly between two texel colours: what a linear filter's mix
 * produces and a nearest filter never does. */
static int count_mid_red(const uint32_t *px, unsigned lo, unsigned hi)
{
	int c = 0;
	/* the middle band of the client area only: the quad covers it, and the window's own
	 * chrome along the bottom edge is not something this test is counting */
	for (int y = WY + 80; y < WY + 240; y++)
		for (int x = WX + 20; x < WX + WW - 20; x++) {
			unsigned r = (px[(size_t)y * 800 + (size_t)x] >> 16) & 0xFFu;
			if (r > lo && r < hi)
				c++;
		}
	return c;
}

/* Pixels that are a blend of the three corner colours: none of them is near a pure corner. */
static int count_mixed(const uint32_t *px)
{
	int c = 0;
	for (int y = WY + 40; y < WY + WH; y++)
		for (int x = WX + 20; x < WX + WW - 20; x++) {
			uint32_t v = px[(size_t)y * 800 + (size_t)x];
			uint8_t r = (uint8_t)(v >> 16), g = (uint8_t)(v >> 8), b = (uint8_t)v;
			if (r > 40 && g > 40 && b > 40 && r < 220 && g < 220 && b < 220)
				c++;
		}
	return c;
}

static uint64_t g_base, g_sp, g_hwnd;

static void wide(uint16_t *dst, const char *s)
{
	while ((*dst++ = (uint8_t)*s++))
		;
}

/* Draw one triangle with three colours, in object space, with the current state. */
static void triangle3(float x0, float y0, float z0, float x1, float y1, float z1, float x2,
		      float y2, float z2, float r0, float g0, float b0, float r1, float g1, float b1)
{
	call("opengl32.dll", "glBegin", 0x0004, 0, 0, 0, g_sp);
	callf("opengl32.dll", "glColor3f", r0, g0, b0, 0, 0, 0, 0, 0, g_sp);
	callf("opengl32.dll", "glVertex3f", x0, y0, z0, 0, 0, 0, 0, 0, g_sp);
	callf("opengl32.dll", "glColor3f", r1, g1, b1, 0, 0, 0, 0, 0, g_sp);
	callf("opengl32.dll", "glVertex3f", x1, y1, z1, 0, 0, 0, 0, 0, g_sp);
	callf("opengl32.dll", "glColor3f", r0, g0, b0, 0, 0, 0, 0, 0, g_sp);
	callf("opengl32.dll", "glVertex3f", x2, y2, z2, 0, 0, 0, 0, 0, g_sp);
	call("opengl32.dll", "glEnd", 0, 0, 0, 0, g_sp);
}

/* The host test bed's half of the texture upload hook: a program's pixels are plain memory here,
 * where a Cup's would be checked page by page and then copied. */
bool glapi_user_read(uint64_t va, void *dst, size_t len)
{
	if (!va || !dst || len == 0 || len > 128 * 128 * 4)
		return false;
	memcpy(dst, (const void *)(uintptr_t)va, len);
	return true;
}

int main(void)
{
	wm_init(800, 600);
	win32_gate_begin(ok, gate_exited);
	g_base = (uint64_t)(uintptr_t)ubuf;
	g_sp = g_base + 0x1000;
	uint8_t *u = (uint8_t *)ubuf;
	uint16_t *cls = (uint16_t *)(u + 0x400), *title = (uint16_t *)(u + 0x440);
	wide(cls, "GlWnd");
	wide(title, "OpenGL");

	/* every entry point the audit table calls real has to be in the table */
	static const char *names[] = {
		"glClear", "glClearColor", "glClearDepth", "glViewport", "glMatrixMode",
		"glLoadIdentity", "glPushMatrix", "glPopMatrix", "glFrustum", "glOrtho",
		"glTranslatef", "glRotatef", "glScalef", "glBegin", "glEnd", "glVertex2f",
		"glVertex3f", "glColor3f", "glColor4f", "glNormal3f", "glEnable", "glDisable",
		"glDepthFunc", "glShadeModel", "glFlush", "glFinish", "glGetError", "glGetString",
		"wglCreateContext", "wglMakeCurrent", "wglGetCurrentContext", "wglDeleteContext",
		"wglSwapBuffers", "wglGetProcAddress"
	};
	unsigned have = 0;
	for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++)
		if (idx("opengl32.dll", names[i]))
			have++;
	CHECK(have == sizeof(names) / sizeof(names[0]));

	/* a window and a context */
	uint64_t wc[10] = { 80, 0x1234abcd, 0, 0, 0, 0, 0, 0, g_base + 0x400, 0 };
	memcpy(u + 0x100, wc, sizeof(wc));
	CHECK(call("user32.dll", "RegisterClassExW", g_base + 0x100, 0, 0, 0, g_sp) != 0);
	uint64_t st[16] = { 0 };
	st[5] = 40;
	st[6] = 40;
	st[7] = 360;
	st[8] = 320;
	memcpy(u + 0x900, st, sizeof(st));
	g_hwnd = call("user32.dll", "CreateWindowExW", 0, g_base + 0x400, g_base + 0x440, 0x00CF0000,
		      g_base + 0x900);
	CHECK(g_hwnd != 0);
	uint64_t hgl = call("opengl32.dll", "wglCreateContext", 0, 0, 0, 0, g_sp);
	CHECK(hgl != 0);
	CHECK(call("opengl32.dll", "wglMakeCurrent", g_hwnd, hgl, 0, 0, g_sp) == 1);
	CHECK(call("opengl32.dll", "wglGetCurrentContext", 0, 0, 0, 0, g_sp) == hgl);
	CHECK(call("opengl32.dll", "glGetError", 0, 0, 0, 0, g_sp) == 0);

	/* the strings have to be readable where a program can reach them */
	uint64_t ver = call("opengl32.dll", "glGetString", 0x1F02, 0, 0, 0, g_sp);
	CHECK(ver != 0 && strcmp((const char *)(uintptr_t)ver, "1.1 Emberix") == 0);
	CHECK(strncmp((const char *)(uintptr_t)call("opengl32.dll", "glGetString", 0x1F01, 0, 0, 0, g_sp),
		      "Emberix", 7) == 0);
	CHECK(strncmp((const char *)(uintptr_t)call("opengl32.dll", "glGetString", 0x1F00, 0, 0, 0, g_sp),
		      "Emberix", 7) == 0);

	/* glClear fills the drawable with the colour glClearColor set */
	static uint32_t px[800 * 600];
	struct surface sc;
	surf_init(&sc, px, 800, 600, 800);
	callf("opengl32.dll", "glClearColor", 0.12f, 0.12f, 0.18f, 1.0f, 0, 0, 0, 0, g_sp);
	CHECK(call("opengl32.dll", "glClear", 0x4100, 0, 0, 0, g_sp) == 0);
	wm_render(&sc);
	int clear_px = count_colour(px, rgb(31, 31, 46));
	CHECK(clear_px > 50000);

	/* an orthographic unit projection: object -1..1 is the whole window */
	call("opengl32.dll", "glMatrixMode", 0x1701, 0, 0, 0, g_sp);
	call("opengl32.dll", "glLoadIdentity", 0, 0, 0, 0, g_sp);
	/* glOrtho(l,r,b,t,n,f): four floats in xmm, two in the caller's stack slots at sp+40 and
	 * sp+48 - the return address, then 32 bytes of shadow space, then the fifth argument */
	float near_f = -1.0f, far_f = 1.0f;
	memcpy((uint8_t *)(uintptr_t)(g_sp + 40), &near_f, 4);
	memcpy((uint8_t *)(uintptr_t)(g_sp + 48), &far_f, 4);
	CHECK(callf("opengl32.dll", "glOrtho", -1, 1, -1, 1, 0, 0, 0, 0, g_sp) == 0);
	call("opengl32.dll", "glMatrixMode", 0x1700, 0, 0, 0, g_sp);
	call("opengl32.dll", "glLoadIdentity", 0, 0, 0, 0, g_sp);
	CHECK(call("opengl32.dll", "glGetError", 0, 0, 0, 0, g_sp) == 0);

	/* one quad, one colour: two triangles, and the colour has to be on the screen */
	uint64_t v0 = 0, t0 = 0;
	glapi_counts(&v0, &t0);
	call("opengl32.dll", "glBegin", 0x0007, 0, 0, 0, g_sp);
	callf("opengl32.dll", "glColor3f", 0.25f, 0.75f, 0.5f, 0, 0, 0, 0, 0, g_sp);
	callf("opengl32.dll", "glVertex3f", -0.9f, -0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
	callf("opengl32.dll", "glVertex3f", 0.9f, -0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
	callf("opengl32.dll", "glVertex3f", 0.9f, 0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
	callf("opengl32.dll", "glVertex3f", -0.9f, 0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
	CHECK(call("opengl32.dll", "glEnd", 0, 0, 0, 0, g_sp) == 0);
	uint64_t v1 = 0, t1 = 0;
	glapi_counts(&v1, &t1);
	CHECK(v1 - v0 == 4);                       /* four glVertex3f calls */
	CHECK(t1 - t0 == 2);                       /* a quad is two triangles */
	wm_render(&sc);
	CHECK(count_colour(px, rgb(64, 191, 128)) > 20000);

	/* ---- textures: glTexImage2D uploads, glTexCoord2f samples, glEnable turns it on ---- */
	{
		/* a 2x2 image: red, green, blue, white */
		static uint32_t texel[4] = { 0xFFFF0000u, 0xFF00FF00u, 0xFF0000FFu, 0xFFFFFFFFu };
		CHECK(api_gl_bind_texture(0x0DE1, 1) == 0);
		/* glTexImage2D(target, level, ifmt, w, [xmm], h, border, format, type, pixels) */
		CHECK(api_gl_tex_image_2d(0x0DE1, 0, 0x1908, 2, 0, 0, 0, 0, 2, 0, 0x1908, 0x1401,
					  (uint64_t)(uintptr_t)texel) == 0);
		CHECK(call("opengl32.dll", "glGetError", 0, 0, 0, 0, g_sp) == 0);
		/* the filters: nearest and linear are the two the rasteriser has, and a mipmapped
		 * filter is refused rather than quietly treated as linear */
		CHECK(api_gl_tex_parameter_i(0x0DE1, 0x2800, 0x2600) == 0);
		CHECK(call("opengl32.dll", "glGetError", 0, 0, 0, 0, g_sp) == 0);
		CHECK(api_gl_tex_parameter_i(0x0DE1, 0x2800, 0x2601) == 0);
		CHECK(call("opengl32.dll", "glGetError", 0, 0, 0, 0, g_sp) == 0);
		CHECK(api_gl_tex_parameter_i(0x0DE1, 0x2800, 0x2703) == 0);   /* mipmapped: kept */
		CHECK(call("opengl32.dll", "glGetError", 0, 0, 0, 0, g_sp) == 0);
		CHECK(api_gl_tex_parameter_i(0x0DE1, 0x2800, 0x2704) == 0);   /* not a filter at all */
		CHECK(call("opengl32.dll", "glGetError", 0, 0, 0, 0, g_sp) == 0x0500);
		CHECK(api_gl_tex_parameter_i(0x0DE1, 0x2800, 0x2600) == 0);
		CHECK(api_gl_tex_env_i(0x2300, 0x2200, 0x2100) == 0);   /* GL_MODULATE */
		/* an upload with no texture bound is an operation error, not a silent success */
		CHECK(api_gl_bind_texture(0x0DE1, 0) == 0);
		CHECK(api_gl_tex_image_2d(0x0DE1, 0, 0x1908, 2, 0, 0, 0, 0, 2, 0, 0x1908, 0x1401,
					  (uint64_t)(uintptr_t)texel) == 0);
		CHECK(call("opengl32.dll", "glGetError", 0, 0, 0, 0, g_sp) == 0x0502);
		CHECK(api_gl_bind_texture(0x0DE1, 1) == 0);
		/* a name past the table is refused */
		CHECK(api_gl_bind_texture(0x0DE1, 99) == 0);
		CHECK(call("opengl32.dll", "glGetError", 0, 0, 0, 0, g_sp) == 0x0501);
		CHECK(api_gl_bind_texture(0x0DE1, 1) == 0);

		/* the same quad as before, now textured: white so the texels pass through. The depth
		 * buffer still holds the last quad at the same depth and GL_LESS would reject every
		 * fragment, so the frame starts with a colour and depth clear, as a real one does. */
		CHECK(call("opengl32.dll", "glClear", 0x4100, 0, 0, 0, g_sp) == 0);
		CHECK(call("opengl32.dll", "glEnable", 0x0DE1, 0, 0, 0, g_sp) == 0);
		glapi_counts(&v0, &t0);
		call("opengl32.dll", "glBegin", 0x0007, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glColor3f", 1.0f, 1.0f, 1.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glTexCoord2f", 0.0f, 0.0f, 0, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", -0.9f, -0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glTexCoord2f", 1.0f, 0.0f, 0, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", 0.9f, -0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glTexCoord2f", 1.0f, 1.0f, 0, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", 0.9f, 0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glTexCoord2f", 0.0f, 1.0f, 0, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", -0.9f, 0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		CHECK(call("opengl32.dll", "glEnd", 0, 0, 0, 0, g_sp) == 0);
		glapi_counts(&v1, &t1);
		CHECK(v1 - v0 == 4);
		CHECK(t1 - t0 == 2);
		wm_render(&sc);
		wm_render(&sc);
		/* all four texels reach the screen, which they cannot unless u,v were carried per
		 * vertex and sampled */
		CHECK(count_colour(px, 0x00FF0000u) > 3000);
		CHECK(count_colour(px, 0x0000FF00u) > 3000);
		CHECK(count_colour(px, 0x000000FFu) > 3000);
		CHECK(count_colour(px, 0x00FFFFFFu) > 3000);
		/* and with the texture off the same quad is the flat colour again */
		CHECK(call("opengl32.dll", "glClear", 0x4100, 0, 0, 0, g_sp) == 0);
		CHECK(call("opengl32.dll", "glDisable", 0x0DE1, 0, 0, 0, g_sp) == 0);
		call("opengl32.dll", "glBegin", 0x0007, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glColor3f", 0.25f, 0.75f, 0.5f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", -0.9f, -0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", 0.9f, -0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", 0.9f, 0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", -0.9f, 0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		CHECK(call("opengl32.dll", "glEnd", 0, 0, 0, 0, g_sp) == 0);
		wm_render(&sc);
		CHECK(count_colour(px, rgb(64, 191, 128)) > 20000);
	}

	/* ---- a texture's own alpha: a transparent texel leaves what is under it ---- */
	{
		/* left column opaque red, right column fully transparent green, stored the way a
		 * GL_RGBA upload stores them: 0xAARRGGBB */
		static uint32_t alpha_texel[4] = { 0xFFFF0000u, 0x0000FF00u, 0xFFFF0000u,
						   0x0000FF00u };
		CHECK(api_gl_bind_texture(0x0DE1, 2) == 0);
		CHECK(api_gl_tex_image_2d(0x0DE1, 0, 0x1908, 2, 0, 0, 0, 0, 2, 0, 0x1908, 0x1401,
					  (uint64_t)(uintptr_t)alpha_texel) == 0);
		CHECK(call("opengl32.dll", "glClear", 0x4100, 0, 0, 0, g_sp) == 0);
		CHECK(call("opengl32.dll", "glEnable", 0x0BE2, 0, 0, 0, g_sp) == 0);   /* GL_BLEND */
		CHECK(call("opengl32.dll", "glBlendFunc", 0x0302, 0x0303, 0, 0, g_sp) == 0);
		CHECK(call("opengl32.dll", "glEnable", 0x0DE1, 0, 0, 0, g_sp) == 0);
		call("opengl32.dll", "glBegin", 0x0007, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glColor3f", 1.0f, 1.0f, 1.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glTexCoord2f", 0.0f, 0.0f, 0, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", -0.9f, -0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glTexCoord2f", 1.0f, 0.0f, 0, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", 0.9f, -0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glTexCoord2f", 1.0f, 1.0f, 0, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", 0.9f, 0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glTexCoord2f", 0.0f, 1.0f, 0, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", -0.9f, 0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		CHECK(call("opengl32.dll", "glEnd", 0, 0, 0, 0, g_sp) == 0);
		wm_render(&sc);
		/* the opaque half drew, the transparent half left the clear colour showing: the
		 * alpha came from the texel, not from the tint, which was 255 everywhere */
		CHECK(count_colour(px, 0x00FF0000u) > 3000);
		CHECK(count_colour(px, 0x0000FF00u) == 0);
		CHECK(count_colour(px, rgb(31, 31, 46)) > 3000);
		/* with blending off the alpha is not consulted, so both halves draw */
		CHECK(call("opengl32.dll", "glDisable", 0x0BE2, 0, 0, 0, g_sp) == 0);
		CHECK(call("opengl32.dll", "glClear", 0x4100, 0, 0, 0, g_sp) == 0);
		call("opengl32.dll", "glBegin", 0x0007, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glColor3f", 1.0f, 1.0f, 1.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glTexCoord2f", 0.0f, 0.0f, 0, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", -0.9f, -0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glTexCoord2f", 1.0f, 0.0f, 0, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", 0.9f, -0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glTexCoord2f", 1.0f, 1.0f, 0, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", 0.9f, 0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glTexCoord2f", 0.0f, 1.0f, 0, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", -0.9f, 0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		CHECK(call("opengl32.dll", "glEnd", 0, 0, 0, 0, g_sp) == 0);
		wm_render(&sc);
		CHECK(count_colour(px, 0x00FF0000u) > 3000);
		CHECK(count_colour(px, 0x0000FF00u) > 3000);
		/* put the state back the way the next block expects it */
		CHECK(call("opengl32.dll", "glDisable", 0x0DE1, 0, 0, 0, g_sp) == 0);
	}

	/* ---- linear filtering: where two texels meet the edge is a mix, not a step ---- */
	{
		static uint32_t two[2] = { 0xFF000000u, 0xFFFFFFFFu };   /* black, white */
		CHECK(api_gl_bind_texture(0x0DE1, 3) == 0);
		CHECK(api_gl_tex_image_2d(0x0DE1, 0, 0x1908, 2, 0, 0, 0, 0, 1, 0, 0x1908, 0x1401,
					  (uint64_t)(uintptr_t)two) == 0);
		CHECK(call("opengl32.dll", "glEnable", 0x0DE1, 0, 0, 0, g_sp) == 0);
		/* nearest: two flat halves and nothing in between */
		CHECK(api_gl_tex_parameter_i(0x0DE1, 0x2800, 0x2600) == 0);
		CHECK(call("opengl32.dll", "glClear", 0x4100, 0, 0, 0, g_sp) == 0);
		call("opengl32.dll", "glBegin", 0x0007, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glColor3f", 1.0f, 1.0f, 1.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glTexCoord2f", 0.0f, 0.0f, 0, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", -0.9f, -0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glTexCoord2f", 1.0f, 0.0f, 0, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", 0.9f, -0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glTexCoord2f", 1.0f, 1.0f, 0, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", 0.9f, 0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glTexCoord2f", 0.0f, 1.0f, 0, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", -0.9f, 0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		CHECK(call("opengl32.dll", "glEnd", 0, 0, 0, 0, g_sp) == 0);
		wm_render(&sc);
		CHECK(count_colour(px, 0x00000000u) > 3000);
		CHECK(count_colour(px, 0x00FFFFFFu) > 3000);
		CHECK(count_mid_red(px, 40, 215) == 0);
		/* linear: the same draw, and now a column of mixed pixels where the texels meet */
		CHECK(api_gl_tex_parameter_i(0x0DE1, 0x2800, 0x2601) == 0);
		CHECK(call("opengl32.dll", "glClear", 0x4100, 0, 0, 0, g_sp) == 0);
		call("opengl32.dll", "glBegin", 0x0007, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glColor3f", 1.0f, 1.0f, 1.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glTexCoord2f", 0.0f, 0.0f, 0, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", -0.9f, -0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glTexCoord2f", 1.0f, 0.0f, 0, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", 0.9f, -0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glTexCoord2f", 1.0f, 1.0f, 0, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", 0.9f, 0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glTexCoord2f", 0.0f, 1.0f, 0, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", -0.9f, 0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		CHECK(call("opengl32.dll", "glEnd", 0, 0, 0, 0, g_sp) == 0);
		wm_render(&sc);
		CHECK(count_mid_red(px, 40, 215) > 100);
		/* back to nearest for the blocks that follow */
		CHECK(api_gl_tex_parameter_i(0x0DE1, 0x2800, 0x2600) == 0);
		CHECK(call("opengl32.dll", "glDisable", 0x0DE1, 0, 0, 0, g_sp) == 0);
	}

	/* ---- mipmaps: a small drawing of a big texture is an average, not a speckle ---- */
	{
		static uint32_t checker[64 * 64];
		for (int y = 0; y < 64; y++)
			for (int x = 0; x < 64; x++)
				checker[y * 64 + x] = ((x ^ y) & 1) ? 0xFFFFFFFFu : 0xFF000000u;
		CHECK(api_gl_bind_texture(0x0DE1, 4) == 0);
		CHECK(api_gl_tex_image_2d(0x0DE1, 0, 0x1908, 64, 0, 0, 0, 0, 64, 0, 0x1908, 0x1401,
					  (uint64_t)(uintptr_t)checker) == 0);
		CHECK(call("opengl32.dll", "glEnable", 0x0DE1, 0, 0, 0, g_sp) == 0);
		/* the same tiny quad twice: 64 texels across eight pixels, so level 0 aliases and
		 * the chain averages */
		int aliased = 0;
		for (int pass = 0; pass < 2; pass++) {
			CHECK(api_gl_tex_parameter_i(0x0DE1, 0x2801,
						     pass ? 0x2700 : 0x2600) == 0);
			CHECK(call("opengl32.dll", "glClear", 0x4100, 0, 0, 0, g_sp) == 0);
			call("opengl32.dll", "glBegin", 0x0007, 0, 0, 0, g_sp);
			callf("opengl32.dll", "glColor3f", 1.0f, 1.0f, 1.0f, 0, 0, 0, 0, 0, g_sp);
			callf("opengl32.dll", "glTexCoord2f", 0.0f, 0.0f, 0, 0, 0, 0, 0, 0, g_sp);
			callf("opengl32.dll", "glVertex3f", -0.02f, -0.02f, 0.0f, 0, 0, 0, 0, 0, g_sp);
			callf("opengl32.dll", "glTexCoord2f", 1.0f, 0.0f, 0, 0, 0, 0, 0, 0, g_sp);
			callf("opengl32.dll", "glVertex3f", 0.02f, -0.02f, 0.0f, 0, 0, 0, 0, 0, g_sp);
			callf("opengl32.dll", "glTexCoord2f", 1.0f, 1.0f, 0, 0, 0, 0, 0, 0, g_sp);
			callf("opengl32.dll", "glVertex3f", 0.02f, 0.02f, 0.0f, 0, 0, 0, 0, 0, g_sp);
			callf("opengl32.dll", "glTexCoord2f", 0.0f, 1.0f, 0, 0, 0, 0, 0, 0, g_sp);
			callf("opengl32.dll", "glVertex3f", -0.02f, 0.02f, 0.0f, 0, 0, 0, 0, 0, g_sp);
			CHECK(call("opengl32.dll", "glEnd", 0, 0, 0, 0, g_sp) == 0);
			/* the window's first render after a state change is the one that paints:
			 * the second is what a caller reads */
			wm_render(&sc);
			wm_render(&sc);
			int black = count_colour(px, 0x00000000u);
			int white = count_colour(px, 0x00FFFFFFu);
			int mid = count_mid_red(px, 90, 170);
			if (pass == 0) {
				/* level 0 only: the checker still reaches the screen as black and
				 * white pixels and nothing in between */
				CHECK(black + white > 30);
				CHECK(mid == 0);
				aliased = black + white;
			} else {
				/* the chain: those pixels are an average now. The window's own pointer
				 * is drawn over the client area too, so the count to compare is the
				 * difference from the level 0 pass, not zero. */
				CHECK(mid > 5);
				CHECK(black + white <= aliased - 15);
			}
		}
		CHECK(api_gl_tex_parameter_i(0x0DE1, 0x2801, 0x2600) == 0);
		CHECK(call("opengl32.dll", "glDisable", 0x0DE1, 0, 0, 0, g_sp) == 0);
	}

	/* ---- blending: a half-transparent quad over what is already there ---- */
	{
		CHECK(call("opengl32.dll", "glClear", 0x4100, 0, 0, 0, g_sp) == 0);
		/* the three combinations the rasteriser has, and a fourth that is refused */
		CHECK(call("opengl32.dll", "glBlendFunc", 0x0302, 0x0303, 0, 0, g_sp) == 0);
		CHECK(call("opengl32.dll", "glGetError", 0, 0, 0, 0, g_sp) == 0);
		CHECK(call("opengl32.dll", "glBlendFunc", 0x0001, 0x0001, 0, 0, g_sp) == 0);
		CHECK(call("opengl32.dll", "glGetError", 0, 0, 0, 0, g_sp) == 0);
		CHECK(call("opengl32.dll", "glBlendFunc", 0x0001, 0x0000, 0, 0, g_sp) == 0);
		CHECK(call("opengl32.dll", "glGetError", 0, 0, 0, 0, g_sp) == 0);
		CHECK(call("opengl32.dll", "glBlendFunc", 0x0302, 0x0001, 0, 0, g_sp) == 0);
		CHECK(call("opengl32.dll", "glGetError", 0, 0, 0, 0, g_sp) == 0x0500);
		/* GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, with half-alpha red over the clear colour */
		CHECK(call("opengl32.dll", "glBlendFunc", 0x0302, 0x0303, 0, 0, g_sp) == 0);
		CHECK(call("opengl32.dll", "glEnable", 0x0BE2, 0, 0, 0, g_sp) == 0);
		call("opengl32.dll", "glBegin", 0x0007, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glColor4f", 1.0f, 0.0f, 0.0f, 0.5f, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", -0.9f, -0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", 0.9f, -0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", 0.9f, 0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", -0.9f, 0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		CHECK(call("opengl32.dll", "glEnd", 0, 0, 0, 0, g_sp) == 0);
		wm_render(&sc);
		/* the centre is red mixed with the clear colour (31,31,46) at half alpha: about
		 * (143,15,22). Not the pure red, and not the clear colour. */
		int blended = 0, plain_red = 0;
		for (int i = 0; i < 800 * 600; i++) {
			unsigned r = (px[i] >> 16) & 0xFFu, g = (px[i] >> 8) & 0xFFu;
			unsigned b = px[i] & 0xFFu;
			if (r > 130 && r < 155 && g < 25 && b > 10 && b < 35)
				blended++;
			if (px[i] == 0x00FF0000u)
				plain_red++;
		}
		CHECK(blended > 20000);      /* half-alpha red over the clear colour */
		CHECK(plain_red == 0);       /* and not the opaque red it would be with no blend */
		/* with blending off the same draw is plain red again */
		CHECK(call("opengl32.dll", "glClear", 0x4100, 0, 0, 0, g_sp) == 0);
		CHECK(call("opengl32.dll", "glDisable", 0x0BE2, 0, 0, 0, g_sp) == 0);
		call("opengl32.dll", "glBegin", 0x0007, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glColor4f", 1.0f, 0.0f, 0.0f, 0.5f, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", -0.9f, -0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", 0.9f, -0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", 0.9f, 0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", -0.9f, 0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		CHECK(call("opengl32.dll", "glEnd", 0, 0, 0, 0, g_sp) == 0);
		wm_render(&sc);
		CHECK(count_colour(px, 0x00FF0000u) > 20000);
	}

	/* ---- lighting: one directional light, a face towards it and a face away ---- */
	{
		static float white[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
		static float black[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
		static float from_z[4] = { 0.0f, 0.0f, 1.0f, 0.0f };   /* directional, towards -z */
		CHECK(call("opengl32.dll", "glMaterialfv", 0x0404, 0x1202, (uint64_t)(uintptr_t)black,
			   0, g_sp) == 0);
		CHECK(call("opengl32.dll", "glMaterialfv", 0x0404, 0x1201, (uint64_t)(uintptr_t)white,
			   0, g_sp) == 0);
		CHECK(call("opengl32.dll", "glLightfv", 0x4000, 0x1202, (uint64_t)(uintptr_t)black, 0,
			   g_sp) == 0);
		CHECK(call("opengl32.dll", "glLightfv", 0x4000, 0x1201, (uint64_t)(uintptr_t)white, 0,
			   g_sp) == 0);
		CHECK(call("opengl32.dll", "glLightfv", 0x4000, 0x1203, (uint64_t)(uintptr_t)from_z, 0,
			   g_sp) == 0);
		CHECK(call("opengl32.dll", "glGetError", 0, 0, 0, 0, g_sp) == 0);
		CHECK(call("opengl32.dll", "glEnable", 0x0B50, 0, 0, 0, g_sp) == 0);   /* GL_LIGHTING */
		CHECK(call("opengl32.dll", "glEnable", 0x4000, 0, 0, 0, g_sp) == 0);   /* GL_LIGHT0 */
		CHECK(call("opengl32.dll", "glClear", 0x4100, 0, 0, 0, g_sp) == 0);
		/* the quad faces the light: full diffuse, white */
		call("opengl32.dll", "glBegin", 0x0007, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glNormal3f", 0.0f, 0.0f, 1.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glColor3f", 0.0f, 0.0f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", -0.9f, -0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", 0.9f, -0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", 0.9f, 0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", -0.9f, 0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		CHECK(call("opengl32.dll", "glEnd", 0, 0, 0, 0, g_sp) == 0);
		wm_render(&sc);
		/* the vertex colour was black and the light made it white: only lighting can do that */
		CHECK(count_colour(px, 0x00FFFFFFu) > 20000);
		/* the same quad turned away from the light: ambient is black, so the face is black */
		CHECK(call("opengl32.dll", "glClear", 0x4100, 0, 0, 0, g_sp) == 0);
		call("opengl32.dll", "glBegin", 0x0007, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glNormal3f", 0.0f, 0.0f, -1.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glColor3f", 0.0f, 0.0f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", -0.9f, -0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", 0.9f, -0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", 0.9f, 0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", -0.9f, 0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		CHECK(call("opengl32.dll", "glEnd", 0, 0, 0, 0, g_sp) == 0);
		wm_render(&sc);
		CHECK(count_colour(px, 0x00000000u) > 20000);
		/* a second light is not there, and says so */
		CHECK(call("opengl32.dll", "glLightfv", 0x4001, 0x1201, (uint64_t)(uintptr_t)white, 0,
			   g_sp) == 0);
		CHECK(call("opengl32.dll", "glGetError", 0, 0, 0, 0, g_sp) == 0x0500);
		/* with lighting off the vertex colour is what is drawn again */
		CHECK(call("opengl32.dll", "glDisable", 0x0B50, 0, 0, 0, g_sp) == 0);
		CHECK(call("opengl32.dll", "glClear", 0x4100, 0, 0, 0, g_sp) == 0);
		call("opengl32.dll", "glBegin", 0x0007, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glColor3f", 0.25f, 0.75f, 0.5f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", -0.9f, -0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", 0.9f, -0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", 0.9f, 0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", -0.9f, 0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		CHECK(call("opengl32.dll", "glEnd", 0, 0, 0, 0, g_sp) == 0);
		wm_render(&sc);
		CHECK(count_colour(px, rgb(64, 191, 128)) > 20000);
	}

	/* a triangle strip of four vertices is two triangles; a quad strip of six is two quads */
	glapi_counts(&v0, &t0);
	call("opengl32.dll", "glBegin", 0x0005, 0, 0, 0, g_sp);
	for (int i = 0; i < 4; i++)
		callf("opengl32.dll", "glVertex3f", -0.5f + 0.2f * (float)i, 0.0f, 0.0f, 0, 0, 0, 0, 0,
		      g_sp);
	call("opengl32.dll", "glEnd", 0, 0, 0, 0, g_sp);
	glapi_counts(&v1, &t1);
	CHECK(t1 - t0 == 2);
	glapi_counts(&v0, &t0);
	call("opengl32.dll", "glBegin", 0x0008, 0, 0, 0, g_sp);
	for (int i = 0; i < 6; i++)
		callf("opengl32.dll", "glVertex3f", -0.5f + 0.1f * (float)i, 0.0f, 0.0f, 0, 0, 0, 0, 0,
		      g_sp);
	call("opengl32.dll", "glEnd", 0, 0, 0, 0, g_sp);
	glapi_counts(&v1, &t1);
	CHECK(t1 - t0 == 4);                       /* six vertices: two quads, four triangles */

	/* the depth test: the nearer triangle wins whichever order they arrive in */
	call("opengl32.dll", "glClear", 0x4100, 0, 0, 0, g_sp);
	call("opengl32.dll", "glEnable", 0x0B71, 0, 0, 0, g_sp);
	call("opengl32.dll", "glShadeModel", 0x1D00, 0, 0, 0, g_sp);       /* flat, for exact colours */
	call("opengl32.dll", "glDepthFunc", 0x0201, 0, 0, 0, g_sp);        /* GL_LESS */
	/* this projection maps z = +1 to the near plane, so +0.5 is nearer than -0.5: draw the far one
	 * first and the near one last, then the other way round, and the depth buffer has to give the
	 * same answer both times */
	triangle3(-0.8f, -0.8f, -0.5f, 0.8f, -0.8f, -0.5f, 0.0f, 0.8f, -0.5f, 0, 0, 1, 0, 0, 1);
	triangle3(-0.8f, -0.8f, 0.5f, 0.8f, -0.8f, 0.5f, 0.0f, 0.8f, 0.5f, 1, 0, 0, 1, 0, 0);
	wm_render(&sc);
	CHECK(count_colour(px, rgb(0, 0, 255)) == 0);                       /* the far one is hidden */
	CHECK(count_colour(px, rgb(255, 0, 0)) > 20000);
	call("opengl32.dll", "glClear", 0x4100, 0, 0, 0, g_sp);
	triangle3(-0.8f, -0.8f, 0.5f, 0.8f, -0.8f, 0.5f, 0.0f, 0.8f, 0.5f, 1, 0, 0, 1, 0, 0);
	triangle3(-0.8f, -0.8f, -0.5f, 0.8f, -0.8f, -0.5f, 0.0f, 0.8f, -0.5f, 0, 0, 1, 0, 0, 1);
	wm_render(&sc);
	CHECK(count_colour(px, rgb(0, 0, 255)) == 0);                       /* still hidden, other way */
	CHECK(count_colour(px, rgb(255, 0, 0)) > 20000);

	/* with the test off, the last one drawn wins */
	call("opengl32.dll", "glClear", 0x4100, 0, 0, 0, g_sp);
	call("opengl32.dll", "glDisable", 0x0B71, 0, 0, 0, g_sp);
	triangle3(-0.8f, -0.8f, -0.5f, 0.8f, -0.8f, -0.5f, 0.0f, 0.8f, -0.5f, 0, 0, 1, 0, 0, 1);
	triangle3(-0.8f, -0.8f, 0.5f, 0.8f, -0.8f, 0.5f, 0.0f, 0.8f, 0.5f, 1, 0, 0, 1, 0, 0);
	wm_render(&sc);
	CHECK(count_colour(px, rgb(255, 0, 0)) > 20000);
	CHECK(count_colour(px, rgb(0, 0, 255)) == 0);
	call("opengl32.dll", "glEnable", 0x0B71, 0, 0, 0, g_sp);

	/* smooth shading interpolates between the vertex colours */
	call("opengl32.dll", "glClear", 0x4100, 0, 0, 0, g_sp);
	call("opengl32.dll", "glShadeModel", 0x1D01, 0, 0, 0, g_sp);
	call("opengl32.dll", "glBegin", 0x0004, 0, 0, 0, g_sp);
	callf("opengl32.dll", "glColor3f", 1.0f, 0.0f, 0.0f, 0, 0, 0, 0, 0, g_sp);
	callf("opengl32.dll", "glVertex3f", -0.9f, -0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
	callf("opengl32.dll", "glColor3f", 0.0f, 1.0f, 0.0f, 0, 0, 0, 0, 0, g_sp);
	callf("opengl32.dll", "glVertex3f", 0.9f, -0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
	callf("opengl32.dll", "glColor3f", 0.0f, 0.0f, 1.0f, 0, 0, 0, 0, 0, g_sp);
	callf("opengl32.dll", "glVertex3f", 0.0f, 0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
	call("opengl32.dll", "glEnd", 0, 0, 0, 0, g_sp);
	wm_render(&sc);
	int mixed_smooth = count_mixed(px);
	/* the same three corners flat: no blend anywhere, which is what makes the line above mean
	 * something */
	call("opengl32.dll", "glClear", 0x4100, 0, 0, 0, g_sp);
	call("opengl32.dll", "glShadeModel", 0x1D00, 0, 0, 0, g_sp);
	call("opengl32.dll", "glBegin", 0x0004, 0, 0, 0, g_sp);
	callf("opengl32.dll", "glColor3f", 1.0f, 0.0f, 0.0f, 0, 0, 0, 0, 0, g_sp);
	callf("opengl32.dll", "glVertex3f", -0.9f, -0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
	callf("opengl32.dll", "glColor3f", 0.0f, 1.0f, 0.0f, 0, 0, 0, 0, 0, g_sp);
	callf("opengl32.dll", "glVertex3f", 0.9f, -0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
	callf("opengl32.dll", "glColor3f", 0.0f, 0.0f, 1.0f, 0, 0, 0, 0, 0, g_sp);
	callf("opengl32.dll", "glVertex3f", 0.0f, 0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
	call("opengl32.dll", "glEnd", 0, 0, 0, 0, g_sp);
	wm_render(&sc);
	int mixed_flat = count_mixed(px);
	/* the desktop around the window contributes a constant, so the two are compared, not
	 * measured against a number picked by hand */
	CHECK(mixed_smooth > mixed_flat + 5000);
	CHECK(count_colour(px, rgb(255, 0, 0)) > 5000);   /* flat: the first vertex colour, all over */

	/* the matrix stack: eight deep, and a ninth push is an error that changes nothing */
	call("opengl32.dll", "glMatrixMode", 0x1700, 0, 0, 0, g_sp);
	call("opengl32.dll", "glLoadIdentity", 0, 0, 0, 0, g_sp);
	for (int i = 0; i < 8; i++)
		CHECK(call("opengl32.dll", "glPushMatrix", 0, 0, 0, 0, g_sp) == 0);
	CHECK(call("opengl32.dll", "glPushMatrix", 0, 0, 0, 0, g_sp) == 0);
	CHECK(call("opengl32.dll", "glGetError", 0, 0, 0, 0, g_sp) == 0x0502);
	CHECK(call("opengl32.dll", "glGetError", 0, 0, 0, 0, g_sp) == 0);   /* and it clears */
	for (int i = 0; i < 8; i++)
		CHECK(call("opengl32.dll", "glPopMatrix", 0, 0, 0, 0, g_sp) == 0);
	CHECK(call("opengl32.dll", "glPopMatrix", 0, 0, 0, 0, g_sp) == 0);
	CHECK(call("opengl32.dll", "glGetError", 0, 0, 0, 0, g_sp) == 0x0502);

	/* a push and a pop really restore the matrix: translate inside, draw nothing, pop, then a
	 * vertex lands where it would have without the translate */
	CHECK(call("opengl32.dll", "glLoadIdentity", 0, 0, 0, 0, g_sp) == 0);
	call("opengl32.dll", "glPushMatrix", 0, 0, 0, 0, g_sp);
	callf("opengl32.dll", "glTranslatef", 5.0f, 5.0f, 0.0f, 0, 0, 0, 0, 0, g_sp);
	call("opengl32.dll", "glPopMatrix", 0, 0, 0, 0, g_sp);
	call("opengl32.dll", "glClear", 0x4100, 0, 0, 0, g_sp);
	call("opengl32.dll", "glShadeModel", 0x1D00, 0, 0, 0, g_sp);
	triangle3(-0.9f, -0.9f, 0.0f, 0.9f, -0.9f, 0.0f, 0.0f, 0.9f, 0.0f, 0, 1, 0, 0, 1, 0);
	wm_render(&sc);
	CHECK(count_colour(px, rgb(0, 255, 0)) > 20000);        /* not pushed off screen */

	/* errors: bad state says so and corrupts nothing */
	CHECK(call("opengl32.dll", "glGetError", 0, 0, 0, 0, g_sp) == 0);
	CHECK(call("opengl32.dll", "glBegin", 0x0004, 0, 0, 0, g_sp) == 0);
	CHECK(call("opengl32.dll", "glBegin", 0x0004, 0, 0, 0, g_sp) == 0);
	CHECK(call("opengl32.dll", "glGetError", 0, 0, 0, 0, g_sp) == 0x0502);   /* glBegin in glBegin */
	CHECK(call("opengl32.dll", "glEnd", 0, 0, 0, 0, g_sp) == 0);
	CHECK(call("opengl32.dll", "glEnd", 0, 0, 0, 0, g_sp) == 0);
	CHECK(call("opengl32.dll", "glGetError", 0, 0, 0, 0, g_sp) == 0x0502);   /* glEnd alone */
	CHECK(call("opengl32.dll", "glEnable", 0x9999, 0, 0, 0, g_sp) == 0);
	CHECK(call("opengl32.dll", "glGetError", 0, 0, 0, 0, g_sp) == 0x0500);   /* an unknown cap */
	CHECK(call("opengl32.dll", "glEnable", 0x0B44, 0, 0, 0, g_sp) == 0);
	CHECK(call("opengl32.dll", "glGetError", 0, 0, 0, 0, g_sp) == 0);        /* GL_CULL_FACE: ignored */
	CHECK(call("opengl32.dll", "glGetString", 0x9999, 0, 0, 0, g_sp) == 0);
	CHECK(call("opengl32.dll", "glGetError", 0, 0, 0, 0, g_sp) == 0x0500);
	CHECK(call("opengl32.dll", "glMatrixMode", 0x1702, 0, 0, 0, g_sp) == 0);
	CHECK(call("opengl32.dll", "glGetError", 0, 0, 0, 0, g_sp) == 0x0500);   /* GL_TEXTURE */
	CHECK(call("opengl32.dll", "glDepthFunc", 0x0204, 0, 0, 0, g_sp) == 0);
	CHECK(call("opengl32.dll", "glGetError", 0, 0, 0, 0, g_sp) == 0x0500);   /* GL_GREATER */
	CHECK(call("opengl32.dll", "glBegin", 0x0000, 0, 0, 0, g_sp) == 0);
	CHECK(call("opengl32.dll", "glGetError", 0, 0, 0, 0, g_sp) == 0x0500);   /* GL_POINTS */
	CHECK(callf("opengl32.dll", "glVertex3f", 0, 0, 0, 0, 0, 0, 0, 0, g_sp) == 0);
	CHECK(call("opengl32.dll", "glGetError", 0, 0, 0, 0, g_sp) == 0x0502);   /* a vertex outside */
	CHECK(call("opengl32.dll", "glFrustum", 0, 0, 0, 0, g_sp) == 0);
	CHECK(call("opengl32.dll", "glGetError", 0, 0, 0, 0, g_sp) == 0x0501);   /* all zeros */
	/* after all that, drawing still works */
	call("opengl32.dll", "glClear", 0x4100, 0, 0, 0, g_sp);
	triangle3(-0.9f, -0.9f, 0.0f, 0.9f, -0.9f, 0.0f, 0.0f, 0.9f, 0.0f, 1, 1, 0, 1, 1, 0);
	wm_render(&sc);
	CHECK(count_colour(px, rgb(255, 255, 0)) > 20000);
	CHECK(call("opengl32.dll", "glGetError", 0, 0, 0, 0, g_sp) == 0);

	/* a call with no context draws nothing and says so */
	CHECK(call("opengl32.dll", "wglMakeCurrent", 0, 0, 0, 0, g_sp) == 1);
	CHECK(call("opengl32.dll", "glClear", 0x4100, 0, 0, 0, g_sp) == 0);
	CHECK(call("opengl32.dll", "glGetError", 0, 0, 0, 0, g_sp) == 0x0502);
	CHECK(call("opengl32.dll", "wglMakeCurrent", g_hwnd, hgl, 0, 0, g_sp) == 1);

	/* how fast the native path is: triangles through the entry points, vertices counted */
	struct timespec t_a, t_b;
	clock_gettime(CLOCK_MONOTONIC, &t_a);
	const int frames = 400;
	for (int f = 0; f < frames; f++) {
		call("opengl32.dll", "glBegin", 0x0004, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", -0.9f, -0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", 0.9f, -0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", 0.0f, 0.9f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		call("opengl32.dll", "glEnd", 0, 0, 0, 0, g_sp);
	}
	clock_gettime(CLOCK_MONOTONIC, &t_b);
	double secs = (double)(t_b.tv_sec - t_a.tv_sec) + (double)(t_b.tv_nsec - t_a.tv_nsec) / 1e9;
	double verts = (double)frames * 3.0;
	printf("  opengl32: %.3f s for %d triangles, %.0f vertices/s, %.0f triangles/s\n", secs,
	       frames, verts / secs, (double)frames / secs);
	fflush(stdout);

	/* the vertex path on its own: the same calls, triangles too small to be fill bound, so this
	 * number is what the gate, the float conversion and the transform cost per vertex */
	clock_gettime(CLOCK_MONOTONIC, &t_a);
	for (int f = 0; f < 4000; f++) {
		call("opengl32.dll", "glBegin", 0x0004, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", -0.95f, -0.95f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", -0.93f, -0.95f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		callf("opengl32.dll", "glVertex3f", -0.94f, -0.93f, 0.0f, 0, 0, 0, 0, 0, g_sp);
		call("opengl32.dll", "glEnd", 0, 0, 0, 0, g_sp);
	}
	clock_gettime(CLOCK_MONOTONIC, &t_b);
	double secs2 = (double)(t_b.tv_sec - t_a.tv_sec) + (double)(t_b.tv_nsec - t_a.tv_nsec) / 1e9;
	double verts2 = 4000.0 * 3.0;
	printf("  opengl32: small triangles, %.3f s for 4000, %.0f vertices/s, %.0f triangles/s\n",
	       secs2, verts2 / secs2, 4000.0 / secs2);
	fflush(stdout);

	/* the same through the message loop, from a real PE that imports opengl32.dll */
	extern const uint8_t builtin_testglcube[];
	extern const size_t builtin_testglcube_size;
	struct win32_result r;
	win32_gate_end();
	bool ran = win32_run(builtin_testglcube, builtin_testglcube_size, &r);
	printf("  GlCube: ran %d loaded %d imports %u denied %u windows %u paints %u exit %d failed %s\n",
	       (int)ran, (int)r.loaded, r.imports, r.denied, r.windows, r.paints, r.exit_code,
	       r.failed);
	fflush(stdout);
	CHECK(ran);
	CHECK(r.exit_code == 0);
	CHECK(r.windows >= 1);
	wm_render(&sc);
	int face_front = count_colour(px, rgb(255, 51, 51));
	int face_right = count_colour(px, rgb(255, 217, 51));
	int face_left = count_colour(px, rgb(51, 102, 255));
	printf("  GlCube: front %d px, right %d px, left %d px of the cube on screen\n", face_front,
	       face_right, face_left);
	fflush(stdout);
	CHECK(face_front + face_right + face_left > 2000);

	(void)exit_seen;
	win32_stop();
	TEST_DONE();
}
