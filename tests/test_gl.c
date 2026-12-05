/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The software rasteriser, on the host: a triangle, a rotation that moves it, a cube drawn
 * through the depth buffer, a perspective projection that makes far things smaller, and the
 * recorded command buffer. Every check reads pixels back, so what is proved is what would be
 * on the screen, not what the renderer says it did.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "../kernel/gpu/gl.h"
#include "../kernel/gui/surface.h"
#include "../kernel/gpu/gl_sin.h"
#include "harness.h"

#define W 200
#define H 200

static uint32_t px[W * H];
static int32_t zb[W * H];
static struct surface s;
static struct gl_ctx g;

/* the surface's pixels carry no alpha: gui_rgb is 0x00RRGGBB */
static const uint32_t BLACK = 0x00000000u;
static const uint32_t RED = 0x00E02020u;
static const uint32_t GREEN = 0x0020C040u;
static const uint32_t BLUE = 0x002040E0u;

static unsigned count_colour(uint32_t c)
{
	unsigned n = 0;
	for (int i = 0; i < W * H; i++)
		if (px[i] == c)
			n++;
	return n;
}

static uint32_t at(int x, int y)
{
	return px[y * W + x];
}

/* An orthographic setup that maps -1..1 onto the whole surface. */
#define Z3 (-3 * FX_ONE)

static void setup_ortho(void)
{
	gl_init(&g, &s, zb);
	gl_viewport(&g, 0, 0, W, H);
	gl_matrix_mode(&g, GL_PROJECTION);
	gl_load_identity(&g);
	/* the eye looks down -z, so everything sits in front of it: near plane at z = -1,
	 * far at z = -6, and the scene at z = -3 */
	gl_ortho(&g, -FX_ONE, FX_ONE, -FX_ONE, FX_ONE, FX_ONE, 6 * FX_ONE);
	gl_matrix_mode(&g, GL_MODELVIEW);
	gl_load_identity(&g);
}

static void tri(int32_t ax, int32_t ay, int32_t bx, int32_t by, int32_t cx, int32_t cy, int32_t z,
		uint32_t colour)
{
	gl_color(&g, (uint8_t)(colour >> 16), (uint8_t)(colour >> 8), (uint8_t)colour);
	gl_begin(&g, GL_TRIANGLES);
	gl_vertex(&g, ax, ay, z);
	gl_vertex(&g, bx, by, z);
	gl_vertex(&g, cx, cy, z);
	gl_end(&g);
}

/* One axis-aligned square face of the cube, at depth z, in the given colour. */
static void quad(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t z, uint32_t colour)
{
	gl_color(&g, (uint8_t)(colour >> 16), (uint8_t)(colour >> 8), (uint8_t)colour);
	gl_begin(&g, GL_QUADS);
	gl_vertex(&g, x0, y0, z);
	gl_vertex(&g, x1, y0, z);
	gl_vertex(&g, x1, y1, z);
	gl_vertex(&g, x0, y1, z);
	gl_end(&g);
}

int main(void)
{
	surf_init(&s, px, W, H, W);
	surf_clip_reset(&s);
	memset(px, 0, sizeof(px));
	setup_ortho();

	/* ---------- a triangle lands where it is put ---------- */
	gl_clear(&g, BLACK);
	CHECK(count_colour(BLACK) == W * H);
	tri(-FX_ONE / 2, -FX_ONE / 2, FX_ONE / 2, -FX_ONE / 2, 0, FX_ONE / 2, Z3, RED);
	unsigned red = count_colour(RED);
	CHECK(red > 4000 && red < W * H);
	CHECK(at(W / 2, H / 2 + 30) == RED);        /* inside the triangle */
	CHECK(at(2, 2) == BLACK);                   /* and the corner is untouched */
	CHECK(at(W - 3, 2) == BLACK);
	CHECK(gl_triangles(&g) == 1);

	/* ---------- rotation really transforms the geometry ---------- */
	gl_clear(&g, BLACK);
	gl_rotate(&g, 2, 45);
	tri(-FX_ONE / 2, -FX_ONE / 2, FX_ONE / 2, -FX_ONE / 2, 0, FX_ONE / 2, Z3, RED);
	unsigned red45 = count_colour(RED);
	CHECK(red45 > 0 && red45 != red);           /* the same triangle, a different footprint */
	CHECK(gl_cos_deg(0) == FX_ONE);
	CHECK(gl_cos_deg(90) == 0);
	CHECK(gl_cos_deg(180) == -FX_ONE);
	CHECK(gl_sin_deg(90) == FX_ONE);
	CHECK(gl_sin_deg(270) == -FX_ONE);

	/* ---------- a cube: six faces, the near ones in front ---------- */
	gl_clear(&g, BLACK);
	gl_load_identity(&g);
	unsigned before_cube = gl_triangles(&g);
	int32_t q = FX_ONE / 2;
	/* a slightly turned cube at z = -3: translate first, then turn it about its own centre */
	gl_translate(&g, 0, 0, Z3);
	gl_rotate(&g, 1, 25);
	gl_rotate(&g, 0, 20);
	quad(-q, -q, q, q, q, RED);                 /* the face nearest the eye */
	quad(-q, -q, q, q, -q, BLUE);               /* the one behind it */
	unsigned cube_tris = gl_triangles(&g) - before_cube;
	CHECK(cube_tris == 4);                      /* two quads, two triangles each */
	unsigned near_red = count_colour(RED);
	CHECK(near_red > 2000);
	/* the near face covers the far one, so the far colour never shows through the middle */
	CHECK(at(W / 2, H / 2) == RED);

	/* ---------- the depth buffer decides, not the drawing order ---------- */
	gl_clear(&g, BLACK);
	gl_load_identity(&g);
	quad(-q, -q, q, q, Z3 + q, RED);            /* drawn first, and in front */
	quad(-q, -q, q, q, Z3 - q, BLUE);           /* drawn second, but behind */
	CHECK(at(W / 2, H / 2) == RED);
	CHECK(count_colour(BLUE) == 0);

	/* ---------- perspective: the same square, further away, covers fewer pixels ---------- */
	setup_ortho();
	gl_matrix_mode(&g, GL_PROJECTION);
	gl_load_identity(&g);
	gl_frustum(&g, -FX_ONE, FX_ONE, -FX_ONE, FX_ONE, FX_ONE, 8 * FX_ONE);
	gl_matrix_mode(&g, GL_MODELVIEW);
	gl_load_identity(&g);
	gl_clear(&g, BLACK);
	quad(-q, -q, q, q, -2 * FX_ONE, RED);
	unsigned near_px = count_colour(RED);
	gl_clear(&g, BLACK);
	quad(-q, -q, q, q, -4 * FX_ONE, RED);
	unsigned far_px = count_colour(RED);
	CHECK(near_px > 2000);
	CHECK(far_px > 100);
	CHECK(far_px < near_px / 2);                /* half the distance, a quarter the area */

	/* a vertex behind the eye drops its triangle rather than painting nonsense */
	gl_clear(&g, BLACK);
	tri(-FX_ONE, -FX_ONE, FX_ONE, -FX_ONE, 0, FX_ONE, FX_ONE, RED);   /* z behind the eye */
	CHECK(count_colour(RED) == 0);

	/* ---------- the recorded front end ---------- */
	setup_ortho();
	gl_clear(&g, BLACK);
	struct gpu_cmdbuf cb;
	gpu_cmd_reset(&cb);
	int32_t t1[9] = { -FX_ONE / 2, -FX_ONE / 2, Z3, FX_ONE / 2, -FX_ONE / 2, Z3, 0, FX_ONE / 2, Z3 };
	int32_t t2[9] = { -FX_ONE / 4, -FX_ONE / 4, Z3 + FX_ONE / 2, FX_ONE / 4, -FX_ONE / 4, Z3 + FX_ONE / 2, 0, FX_ONE / 4, Z3 + FX_ONE / 2 };
	CHECK(gpu_cmd_triangle(&cb, RED, t1));
	CHECK(gpu_cmd_triangle(&cb, GREEN, t2));
	CHECK(cb.n == 2);
	unsigned drawn = gpu_cmd_submit(&g, &cb);
	CHECK(drawn == 2);
	CHECK(count_colour(RED) > 0);
	CHECK(count_colour(GREEN) > 0);

	/* the buffer has a fixed size and says so instead of overrunning */
	gpu_cmd_reset(&cb);
	for (int i = 0; i < GPU_CMD_MAX; i++)
		CHECK(gpu_cmd_triangle(&cb, RED, t1));
	CHECK(!cb.overflowed);
	CHECK(!gpu_cmd_triangle(&cb, RED, t1));
	CHECK(cb.overflowed);
	CHECK(cb.n == GPU_CMD_MAX);

	printf("gl: %u triangles, near face %u px, far face %u px\n", cube_tris, near_px, far_px);
	TEST_DONE();
}
