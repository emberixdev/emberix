/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The Vulkan-shaped layer, on the host: a device, pipeline state objects, descriptor sets,
 * command buffers, submission and a fence. Every state change is checked by reading pixels back,
 * so what is proved is that the pipeline really changed what a draw put on the screen, not that
 * a struct was copied.
 */
#include <stdio.h>
#include <string.h>
#include "../kernel/gpu/vk.h"
#include "../kernel/gpu/gl.h"
#include "../kernel/gui/surface.h"
#include "harness.h"

#define W 200
#define H 200

static uint32_t px[W * H];
static int32_t zb[W * H];
static struct surface s;
static struct vk_device dev;

#define BG 0x00101010u
#define RED 0x00E02020u
#define GREEN 0x0020C040u
#define BLUE 0x002040E0u
#define Z3 (-3 * FX_ONE)

static uint32_t at(int x, int y)
{
	return px[y * W + x];
}

static uint32_t at40(const uint32_t *px40, int x, int y)
{
	return px40[y * 40 + x];
}

static unsigned count(uint32_t c)
{
	unsigned n = 0;
	for (int i = 0; i < W * H; i++)
		if (px[i] == c)
			n++;
	return n;
}

/* An orthographic projection that maps -1..1 onto the whole surface, the same setup test_gl
 * uses, so a triangle covers a known number of pixels. */
static void setup(void)
{
	vk_device_init(&dev, &s, zb);
	vk_device_viewport(&dev, 0, 0, W, H);
	gl_matrix_mode(&dev.g, GL_PROJECTION);
	gl_load_identity(&dev.g);
	gl_ortho(&dev.g, -FX_ONE, FX_ONE, -FX_ONE, FX_ONE, FX_ONE, 6 * FX_ONE);
	gl_matrix_mode(&dev.g, GL_MODELVIEW);
	gl_load_identity(&dev.g);
}

static bool make_pipe(struct vk_pipeline *p, bool depth_test, bool depth_write, int func, int cull,
		      int blend)
{
	struct vk_pipe_info i;
	vk_pipe_info_defaults(&i);
	i.depth_test = depth_test;
	i.depth_write = depth_write;
	i.depth_func = func;
	i.cull = cull;
	i.blend = blend;
	return vk_pipeline_create(p, &i);
}

/* the two triangles every order test uses: a big far one and a small near one */
static const int32_t FAR_TRI[9] = { -FX_ONE, -FX_ONE, Z3, FX_ONE, -FX_ONE, Z3, 0, FX_ONE, Z3 };
static const int32_t NEAR_TRI[9] = { -FX_ONE / 4, -FX_ONE / 4, Z3 + FX_ONE / 2,
				     FX_ONE / 4, -FX_ONE / 4, Z3 + FX_ONE / 2,
				     0, FX_ONE / 4, Z3 + FX_ONE / 2 };

/* Record: clear, bind a pipeline and a descriptor set, draw the two triangles in the order given.
 * `near_first` picks the order, which is the whole point of the depth state. */
static unsigned two_tris(const struct vk_pipeline *p, const struct vk_desc *d, bool near_first,
			 uint32_t near_colour, uint32_t far_colour)
{
	struct vk_cmdbuf cb;
	struct vk_fence f;
	vk_cmd_begin(&cb);
	CHECK(vk_cmd_clear(&cb, BG));
	CHECK(vk_cmd_pipeline(&cb, p));
	CHECK(vk_cmd_desc(&cb, d));
	if (near_first) {
		CHECK(vk_cmd_draw(&cb, near_colour, NEAR_TRI));
		CHECK(vk_cmd_draw(&cb, far_colour, FAR_TRI));
	} else {
		CHECK(vk_cmd_draw(&cb, far_colour, FAR_TRI));
		CHECK(vk_cmd_draw(&cb, near_colour, NEAR_TRI));
	}
	CHECK(vk_cmd_end(&cb));
	vk_fence_reset(&f);
	unsigned n = vk_queue_submit(&dev, &cb, &f);
	CHECK(vk_fence_wait(&dev, &f));
	return n;
}

int main(void)
{
	surf_init(&s, px, W, H, W);

	/* ---------- a device, a clear, a draw: the smallest frame ---------- */
	setup();
	struct vk_desc ident;
	vk_desc_identity(&ident);
	CHECK(ident.valid);
	CHECK(ident.tint == 0xFFFFFFu);
	struct vk_pipeline opaque;
	CHECK(make_pipe(&opaque, true, true, VK_DEPTH_LESS, VK_CULL_NONE, VK_BLEND_OPAQUE));

	struct vk_cmdbuf cb;
	struct vk_fence fence;
	vk_cmd_begin(&cb);
	CHECK(vk_cmd_clear(&cb, BG));
	CHECK(vk_cmd_pipeline(&cb, &opaque));
	CHECK(vk_cmd_desc(&cb, &ident));
	CHECK(vk_cmd_draw(&cb, RED, FAR_TRI));
	CHECK(vk_cmd_end(&cb));
	vk_fence_reset(&fence);
	CHECK(!fence.signaled);
	unsigned tris = vk_queue_submit(&dev, &cb, &fence);
	CHECK(tris == 1);
	CHECK(dev.triangles == 1);
	CHECK(dev.draws == 1);
	CHECK(dev.submits == 1);
	CHECK(dev.dropped == 0);
	CHECK(dev.last_error[0] == '\0');
	CHECK(count(RED) > 1000);                 /* the triangle filled its half of the surface */
	CHECK(count(BG) > 1000);                  /* and the clear reached the rest */
	CHECK(vk_fence_wait(&dev, &fence));       /* the fence the submit signaled */
	CHECK(fence.signaled);

	/* a fence nobody submitted is not a wait that quietly succeeds */
	struct vk_fence lonely = { false, 0 };
	CHECK(!vk_fence_wait(&dev, &lonely));
	CHECK(strstr(vk_last_error(&dev), "never submitted") != NULL);

	/* ---------- the depth test decides what survives, whatever the order ---------- */
	/* depth test off: the far triangle drawn second covers the near one */
	struct vk_pipeline nodepth;
	CHECK(make_pipe(&nodepth, false, false, VK_DEPTH_LESS, VK_CULL_NONE, VK_BLEND_OPAQUE));
	two_tris(&nodepth, &ident, true, RED, GREEN);
	CHECK(count(RED) == 0);
	CHECK(count(GREEN) > 1000);

	/* depth test on, depth written: the near triangle keeps its pixels */
	two_tris(&opaque, &ident, true, RED, GREEN);
	CHECK(count(RED) > 100);
	/* ... and in the other order too */
	two_tris(&opaque, &ident, false, RED, GREEN);
	CHECK(count(RED) > 100);

	/* depth test on but writes off: the near triangle passes the test, writes its colour and no
	 * depth, so the far triangle still passes and paints over it. This is the difference a
	 * pipeline's depthWrite makes, and nothing but the pixels shows it. */
	struct vk_pipeline nowrite;
	CHECK(make_pipe(&nowrite, true, false, VK_DEPTH_LESS, VK_CULL_NONE, VK_BLEND_OPAQUE));
	two_tris(&nowrite, &ident, true, RED, GREEN);
	CHECK(count(RED) == 0);
	CHECK(count(GREEN) > 1000);

	/* the depth function is state too: ALWAYS draws over what is there */
	struct vk_pipeline always;
	CHECK(make_pipe(&always, true, true, VK_DEPTH_ALWAYS, VK_CULL_NONE, VK_BLEND_OPAQUE));
	two_tris(&always, &ident, true, RED, GREEN);
	CHECK(count(RED) == 0);

	/* ---------- culling: one winding is dropped, the other drawn ---------- */
	two_tris(&opaque, &ident, true, RED, GREEN);
	CHECK(count(RED) + count(GREEN) > 1000);       /* no culling: both triangles are on screen */
	struct vk_pipeline cull_neg, cull_pos;
	CHECK(make_pipe(&cull_neg, true, true, VK_DEPTH_LESS, VK_CULL_NEGATIVE, VK_BLEND_OPAQUE));
	CHECK(make_pipe(&cull_pos, true, true, VK_DEPTH_LESS, VK_CULL_POSITIVE, VK_BLEND_OPAQUE));
	two_tris(&cull_neg, &ident, false, RED, GREEN);
	unsigned neg_px = count(RED) + count(GREEN);
	two_tris(&cull_pos, &ident, false, RED, GREEN);
	unsigned pos_px = count(RED) + count(GREEN);
	/* these two triangles wind the same way, so exactly one of the two modes drops both of
	 * them, and the surface is left with the clear colour alone */
	CHECK((neg_px == 0) != (pos_px == 0));

	/* ---------- blending: alpha mixes, add saturates ---------- */
	struct vk_pipeline alpha_pipe, add_pipe;
	CHECK(make_pipe(&alpha_pipe, true, true, VK_DEPTH_LESS, VK_CULL_NONE, VK_BLEND_ALPHA));
	CHECK(make_pipe(&add_pipe, true, true, VK_DEPTH_LESS, VK_CULL_NONE, VK_BLEND_ADD));

	/* over a blue clear, half-alpha red lands between the two */
	struct vk_desc half;
	vk_desc_uniform(&half, NULL, 0xFFFFFFu, 128);
	vk_cmd_begin(&cb);
	CHECK(vk_cmd_clear(&cb, BLUE));
	CHECK(vk_cmd_pipeline(&cb, &alpha_pipe));
	CHECK(vk_cmd_desc(&cb, &half));
	CHECK(vk_cmd_draw(&cb, RED, FAR_TRI));
	CHECK(vk_cmd_end(&cb));
	vk_queue_submit(&dev, &cb, &fence);
	uint32_t mixed = at(W / 2, H - 20);       /* inside the triangle, away from its edges */
	unsigned mr = (mixed >> 16) & 0xFFu, mb = mixed & 0xFFu;
	CHECK(mr > 0x40u && mr < 0xE0u);          /* brighter than the blue, dimmer than the red */
	CHECK(mb > 0x40u && mb < 0xE0u);          /* and the blue underneath still shows */
	CHECK(mixed != RED && mixed != BLUE);

	/* additive over a bright pixel saturates at white */
	vk_cmd_begin(&cb);
	CHECK(vk_cmd_clear(&cb, 0x00F0F0F0u));
	CHECK(vk_cmd_pipeline(&cb, &add_pipe));
	CHECK(vk_cmd_desc(&cb, &ident));
	CHECK(vk_cmd_draw(&cb, RED, FAR_TRI));
	CHECK(vk_cmd_end(&cb));
	vk_queue_submit(&dev, &cb, &fence);
	CHECK(at(W / 2, H - 20) == 0x00FFFFFFu);

	/* ---------- the descriptor set is what moves the geometry ---------- */
	vk_cmd_begin(&cb);
	CHECK(vk_cmd_clear(&cb, BG));
	CHECK(vk_cmd_pipeline(&cb, &opaque));
	CHECK(vk_cmd_desc(&cb, &ident));
	CHECK(vk_cmd_draw(&cb, RED, FAR_TRI));
	CHECK(vk_cmd_end(&cb));
	vk_queue_submit(&dev, &cb, &fence);
	CHECK(at(W / 2, H - 20) == RED);

	/* the same draw with a uniform block that shifts it a quarter of the way right: the pixel
	 * that was red is now the clear colour, and one further right is red instead */
	int32_t shift[16];
	vk_mat_identity(shift);
	vk_mat_translate(shift, FX_ONE / 2, 0, 0);
	struct vk_desc moved;
	vk_desc_uniform(&moved, shift, 0xFFFFFFu, 255);
	vk_cmd_begin(&cb);
	CHECK(vk_cmd_clear(&cb, BG));
	CHECK(vk_cmd_pipeline(&cb, &opaque));
	CHECK(vk_cmd_desc(&cb, &moved));
	CHECK(vk_cmd_draw(&cb, RED, FAR_TRI));
	CHECK(vk_cmd_end(&cb));
	vk_queue_submit(&dev, &cb, &fence);
	CHECK(at(W / 4, H - 20) == BG);            /* the left quarter is gone */
	CHECK(at(3 * W / 4, H - 20) == RED);       /* the right quarter is where it moved to */

	/* the tint multiplies the draw's colour: half tint, half red, exactly */
	struct vk_desc dim;
	vk_desc_uniform(&dim, NULL, 0x808080u, 255);
	vk_cmd_begin(&cb);
	CHECK(vk_cmd_clear(&cb, BG));
	CHECK(vk_cmd_pipeline(&cb, &opaque));
	CHECK(vk_cmd_desc(&cb, &dim));
	CHECK(vk_cmd_draw(&cb, RED, FAR_TRI));
	CHECK(vk_cmd_end(&cb));
	vk_queue_submit(&dev, &cb, &fence);
	uint32_t half_red = at(W / 2, H - 20);
	CHECK(((half_red >> 16) & 0xFFu) == (0xE0u * 0x80u) / 255u);
	CHECK(((half_red >> 16) & 0xFFu) < 0xE0u);

	/* the matrix helpers are row-major and multiply the way the rasteriser's do */
	int32_t m1[16], m2[16], prod[16];
	vk_mat_identity(m1);
	vk_mat_translate(m1, FX_ONE, 0, 0);
	vk_mat_identity(m2);
	vk_mat_rotate(m2, 1, 90);
	vk_mat_mul(prod, m1, m2);
	CHECK(prod[3] == FX_ONE);                 /* the translation stays in the last column */
	CHECK(prod[0] == 0 && prod[2] == FX_ONE); /* and the rotation is the 90 degree one */

	/* ---------- validation: a draw with no state is refused and counted ---------- */
	vk_cmd_begin(&cb);
	CHECK(vk_cmd_draw(&cb, RED, FAR_TRI));
	CHECK(vk_cmd_end(&cb));
	unsigned before = dev.dropped;
	CHECK(vk_queue_submit(&dev, &cb, &fence) == 0);
	CHECK(dev.dropped == before + 1);
	CHECK(strstr(vk_last_error(&dev), "no pipeline bound") != NULL);

	/* a command buffer still recording cannot be submitted */
	vk_cmd_begin(&cb);
	CHECK(vk_queue_submit(&dev, &cb, &fence) == 0);
	CHECK(strstr(vk_last_error(&dev), "still recording") != NULL);

	/* an invalid pipeline cannot be bound, and a bad state is refused at creation */
	struct vk_pipeline bad;
	struct vk_pipe_info info;
	vk_pipe_info_defaults(&info);
	info.depth_func = 99;
	CHECK(!vk_pipeline_create(&bad, &info));
	CHECK(!bad.valid);
	vk_pipe_info_defaults(&info);
	info.blend = 42;
	CHECK(!vk_pipeline_create(&bad, &info));
	CHECK(!vk_cmd_pipeline(&cb, &bad));

	/* the buffer has a fixed size and says so instead of overrunning */
	vk_cmd_begin(&cb);
	for (int i = 0; i < VK_CMD_MAX; i++)
		CHECK(vk_cmd_draw(&cb, RED, FAR_TRI));
	CHECK(!cb.overflowed);
	CHECK(!vk_cmd_draw(&cb, RED, FAR_TRI));
	CHECK(cb.overflowed);
	CHECK(!vk_cmd_end(&cb));
	CHECK(cb.n == VK_CMD_MAX);

	/* ---------- a whole frame: a cube through two pipelines and one descriptor set ---------- */
	setup();
	vk_device_projection(&dev, -FX_ONE / 2, FX_ONE / 2, -FX_ONE / 2, FX_ONE / 2, FX_ONE,
			     8 * FX_ONE);
	struct vk_pipeline glow;
	CHECK(make_pipe(&glow, true, false, VK_DEPTH_LESS, VK_CULL_NONE, VK_BLEND_ADD));
	int32_t model[16];
	vk_mat_identity(model);
	vk_mat_translate(model, 0, 0, -22 * FX_ONE / 10);
	vk_mat_rotate(model, 1, 35);
	vk_mat_rotate(model, 0, 22);
	struct vk_desc set;
	vk_desc_uniform(&set, model, 0xFFFFFFu, 255);
	/* the glow sits in front of the cube, so it lands on the pixels the cube just drew */
	int32_t front[16];
	vk_mat_identity(front);
	vk_mat_translate(front, 0, 0, -FX_ONE);
	struct vk_desc glow_set;
	vk_desc_uniform(&glow_set, front, 0x80C0FFu, 96);
	static const int32_t glow_v[9] = { -FX_ONE / 5, -FX_ONE / 5, 0, FX_ONE / 5, -FX_ONE / 5, 0,
					   0, FX_ONE / 5, 0 };
	const int32_t q = 58 * FX_ONE / 100;
	static const int32_t cube_v[36] = {
		/* front, two triangles */
		-q, -q, q, q, -q, q, q, q, q, -q, -q, q, q, q, q, -q, q, q,
		/* back */
		-q, -q, -q, -q, q, -q, q, q, -q, -q, -q, -q, q, q, -q, q, -q, -q,
	};
	/* frame one: the cube alone */
	vk_cmd_begin(&cb);
	CHECK(vk_cmd_clear(&cb, BG));
	CHECK(vk_cmd_pipeline(&cb, &opaque));
	CHECK(vk_cmd_desc(&cb, &set));
	for (int i = 0; i < 4; i++)
		CHECK(vk_cmd_draw(&cb, i & 1 ? RED : GREEN, &cube_v[i * 9]));
	CHECK(vk_cmd_end(&cb));
	vk_fence_reset(&fence);
	unsigned plain_tris = vk_queue_submit(&dev, &cb, &fence);
	CHECK(plain_tris == 4);
	CHECK(vk_fence_wait(&dev, &fence));
	uint32_t plain = at(W / 2, H / 2);
	CHECK(plain != BG);                       /* the cube covers the middle of the screen */
	unsigned plain_bg = count(BG);

	/* frame two: the same cube, and the additive pipeline recorded over it */
	vk_cmd_begin(&cb);
	CHECK(vk_cmd_clear(&cb, BG));
	CHECK(vk_cmd_pipeline(&cb, &opaque));
	CHECK(vk_cmd_desc(&cb, &set));
	for (int i = 0; i < 4; i++)
		CHECK(vk_cmd_draw(&cb, i & 1 ? RED : GREEN, &cube_v[i * 9]));
	CHECK(vk_cmd_pipeline(&cb, &glow));
	CHECK(vk_cmd_desc(&cb, &glow_set));
	CHECK(vk_cmd_draw(&cb, BLUE, glow_v));
	CHECK(vk_cmd_end(&cb));
	vk_fence_reset(&fence);
	unsigned frame = vk_queue_submit(&dev, &cb, &fence);
	CHECK(frame == 5);
	CHECK(dev.draws == 5);
	CHECK(dev.dropped == 0);
	CHECK(vk_fence_wait(&dev, &fence));
	CHECK(count(BG) < W * H);                 /* something was drawn */
	CHECK(count(GREEN) + count(RED) > 0);

	/* the additive pipeline really ran on top of the first one: the middle of the screen is a
	 * cube face, and with the glow recorded over it that pixel is brighter and no longer the
	 * face colour */
	uint32_t lit = at(W / 2, H / 2);
	unsigned sum_plain = ((plain >> 16) & 0xFFu) + ((plain >> 8) & 0xFFu) + (plain & 0xFFu);
	unsigned sum_lit = ((lit >> 16) & 0xFFu) + ((lit >> 8) & 0xFFu) + (lit & 0xFFu);
	CHECK(lit != plain);
	CHECK(sum_lit > sum_plain);
	CHECK(count(BG) <= plain_bg);             /* the glow added light, it hid nothing */

	/* ---------- images and samplers ---------- */
	static uint32_t texel[4] = { RED, GREEN, BLUE, 0x00FFFFFFu };
	struct vk_image img;
	struct vk_sampler smp;
	CHECK(vk_image_create(&img, 2, 2, texel));
	CHECK(vk_sampler_create(&smp));
	CHECK(vk_sample(&img, &smp, 0, 0) == RED);
	CHECK(vk_sample(&img, &smp, FX_ONE / 2 + 1, 0) == GREEN);
	CHECK(vk_sample(&img, &smp, 0, FX_ONE / 2 + 1) == BLUE);
	CHECK(vk_sample(&img, &smp, FX_ONE / 2 + 1, FX_ONE / 2 + 1) == 0x00FFFFFFu);
	/* clamped at both edges, not wrapped and not black */
	CHECK(vk_sample(&img, &smp, -3 * FX_ONE, -3 * FX_ONE) == RED);
	CHECK(vk_sample(&img, &smp, 3 * FX_ONE, 3 * FX_ONE) == 0x00FFFFFFu);
	CHECK(!vk_image_create(&img, 0, 4, texel));            /* a zero width image is not one */
	struct vk_image tex_img;
	CHECK(vk_image_create(&tex_img, 2, 2, texel));

	/* ---------- a textured draw: the texels reach the screen through the pipeline ---------- */
	setup();      /* the ortho that maps -1..1 onto the whole surface */
	struct vk_desc tdesc;
	vk_desc_uniform(&tdesc, NULL, 0xFFFFFFu, 255);
	CHECK(vk_desc_texture(&tdesc, &tex_img, &smp));
	static const int32_t quad_a[9] = { -FX_ONE, -FX_ONE, Z3, FX_ONE, -FX_ONE, Z3, FX_ONE, FX_ONE, Z3 };
	static const int32_t quad_b[9] = { -FX_ONE, -FX_ONE, Z3, FX_ONE, FX_ONE, Z3, -FX_ONE, FX_ONE, Z3 };
	static const int32_t uv_a[6] = { 0, 0, FX_ONE, 0, FX_ONE, FX_ONE };
	static const int32_t uv_b[6] = { 0, 0, FX_ONE, FX_ONE, 0, FX_ONE };
	vk_cmd_begin(&cb);
	CHECK(vk_cmd_clear(&cb, BG));
	CHECK(vk_cmd_pipeline(&cb, &opaque));
	CHECK(vk_cmd_desc(&cb, &tdesc));
	CHECK(vk_cmd_draw_textured(&cb, 0xFFFFFFu, quad_a, uv_a));
	CHECK(vk_cmd_draw_textured(&cb, 0xFFFFFFu, quad_b, uv_b));
	CHECK(vk_cmd_end(&cb));
	vk_fence_reset(&fence);
	CHECK(vk_queue_submit(&dev, &cb, &fence) == 2);
	CHECK(count(RED) > 100);
	CHECK(count(GREEN) > 100);
	CHECK(count(BLUE) > 100);
	CHECK(count(0x00FFFFFFu) > 100);
	CHECK(count(BG) == 0);                     /* the quad covers the whole viewport */

	/* the draw's colour multiplies the texel: half tint, half every texel */
	struct vk_desc tdim;
	vk_desc_uniform(&tdim, NULL, 0x808080u, 255);
	CHECK(vk_desc_texture(&tdim, &tex_img, &smp));
	vk_cmd_begin(&cb);
	CHECK(vk_cmd_clear(&cb, BG));
	CHECK(vk_cmd_pipeline(&cb, &opaque));
	CHECK(vk_cmd_desc(&cb, &tdim));
	CHECK(vk_cmd_draw_textured(&cb, 0xFFFFFFu, quad_a, uv_a));
	CHECK(vk_cmd_draw_textured(&cb, 0xFFFFFFu, quad_b, uv_b));
	CHECK(vk_cmd_end(&cb));
	vk_queue_submit(&dev, &cb, &fence);
	CHECK(count(RED) == 0);
	/* the top left pixel is the blue texel (v grows upward in object space, so the image's
	 * second row lands at the top), halved channel by channel by the tint */
	uint32_t half_texel = at(2, 2);
	uint32_t half_blue = (((0x20u * 0x80u) / 255u) << 16) | (((0x40u * 0x80u) / 255u) << 8) |
			     ((0xE0u * 0x80u) / 255u);
	CHECK(half_texel == half_blue);

	/* a textured draw with no image in its set falls back to the flat colour, not to nothing */
	struct vk_desc plain_set;
	vk_desc_uniform(&plain_set, NULL, 0xFFFFFFu, 255);
	vk_cmd_begin(&cb);
	CHECK(vk_cmd_clear(&cb, BG));
	CHECK(vk_cmd_pipeline(&cb, &opaque));
	CHECK(vk_cmd_desc(&cb, &plain_set));
	CHECK(vk_cmd_draw_textured(&cb, RED, quad_a, uv_a));
	CHECK(vk_cmd_end(&cb));
	vk_queue_submit(&dev, &cb, &fence);
	CHECK(count(RED) > 1000);

	/* ---------- a swapchain rebuilt over new images, the way a window resize does ---------- */
	static uint32_t sc2_px[2][4 * 4];
	struct vk_image sc2_images[2];
	CHECK(vk_image_create(&sc2_images[0], 4, 4, sc2_px[0]));
	CHECK(vk_image_create(&sc2_images[1], 4, 4, sc2_px[1]));
	struct vk_swapchain sc2;
	CHECK(vk_swapchain_create(&sc2, sc2_images, 2));
	CHECK(vk_swapchain_acquire(&sc2) == &sc2.images[0]);
	CHECK(vk_swapchain_present(&sc2, &s, 0, 0));
	CHECK(sc2.presented == 1);
	/* a resize: two new images, a different size, the back image and the count start over */
	struct vk_image small[2] = { tex_img, tex_img };
	CHECK(vk_swapchain_recreate(&sc2, small, 2));
	CHECK(sc2.valid && sc2.count == 2 && sc2.presented == 0);
	CHECK(vk_swapchain_acquire(&sc2) == &sc2.images[0]);
	CHECK(sc2.images[0].w == 2 && sc2.images[1].w == 2);
	/* a recreate the device cannot serve leaves the swapchain as it was, still usable */
	struct vk_image badimg;
	badimg.valid = false;
	struct vk_image miximg[2] = { tex_img, badimg };
	CHECK(!vk_swapchain_recreate(&sc2, miximg, 2));
	CHECK(sc2.valid && sc2.count == 2 && sc2.images[0].w == 2);
	CHECK(vk_swapchain_acquire(&sc2) == &sc2.images[0]);
	CHECK(!vk_swapchain_recreate(&sc2, small, 0));
	CHECK(!vk_swapchain_recreate(&sc2, small, VK_SWAPCHAIN_IMAGES + 1));
	CHECK(sc2.count == 2);

	/* ---------- two descriptor sets: the transform stays bound while the image changes ------- */
	static uint32_t one_red = 0x00FF0000u;
	struct vk_image red_img;
	CHECK(vk_image_create(&red_img, 1, 1, &one_red));
	struct vk_desc u_set, t_set;
	vk_desc_uniform(&u_set, NULL, 0xFFFFFFu, 255);      /* set 0: the transform and the tint */
	vk_desc_uniform(&t_set, NULL, 0xFFFFFFu, 255);
	CHECK(vk_desc_texture(&t_set, &tex_img, &smp));     /* set 1: the image and the sampler */
	vk_cmd_begin(&cb);
	CHECK(vk_cmd_clear(&cb, BG));
	CHECK(vk_cmd_pipeline(&cb, &opaque));
	CHECK(vk_cmd_desc_set(&cb, 0, &u_set));
	CHECK(vk_cmd_desc_set(&cb, 1, &t_set));
	CHECK(vk_cmd_draw_textured(&cb, 0xFFFFFFu, quad_a, uv_a));
	CHECK(vk_cmd_draw_textured(&cb, 0xFFFFFFu, quad_b, uv_b));
	CHECK(vk_cmd_end(&cb));
	vk_queue_submit(&dev, &cb, &fence);
	CHECK(count(RED) > 100 && count(GREEN) > 100 && count(BLUE) > 100);
	CHECK(dev.dropped == 0);
	/* inside one command buffer, set 0 stays bound while set 1 changes: the same transform,
	 * a different image, both draws recorded before the same submit */
	vk_cmd_begin(&cb);
	CHECK(vk_cmd_clear(&cb, BG));
	CHECK(vk_cmd_pipeline(&cb, &opaque));
	CHECK(vk_cmd_desc_set(&cb, 0, &u_set));
	CHECK(vk_cmd_desc_set(&cb, 1, &t_set));
	CHECK(vk_cmd_draw_textured(&cb, 0xFFFFFFu, quad_a, uv_a));
	CHECK(vk_desc_texture(&t_set, &red_img, &smp));
	CHECK(vk_cmd_desc_set(&cb, 1, &t_set));
	CHECK(vk_cmd_draw_textured(&cb, 0xFFFFFFu, quad_b, uv_b));
	CHECK(vk_cmd_end(&cb));
	CHECK(vk_queue_submit(&dev, &cb, &fence) == 2);
	CHECK(dev.draws == 2);
	CHECK(dev.dropped == 0);
	/* the first draw kept the textured image, the second drew the red one: two set-1 images
	 * through one set-0 transform, both in the same submit */
	CHECK(count(RED) > 1000);
	CHECK(count(GREEN) > 100);
	/* a third set index is not a set this device has */
	CHECK(!vk_cmd_desc_set(&cb, 2, &t_set));
	/* and a draw with set 1 but no set 0 is refused, with the reason recorded */
	vk_cmd_begin(&cb);
	CHECK(vk_cmd_pipeline(&cb, &opaque));
	CHECK(vk_cmd_desc_set(&cb, 1, &t_set));
	CHECK(vk_cmd_draw_textured(&cb, 0xFFFFFFu, quad_a, uv_a));
	CHECK(vk_cmd_end(&cb));
	CHECK(vk_queue_submit(&dev, &cb, &fence) == 0);
	CHECK(dev.dropped == 1);
	CHECK(dev.last_error[0] != 0);

	/* ---------- the swapchain: acquire, draw into the image, present ---------- */
	static uint32_t sc_px[2][8 * 8];
	static uint32_t target_px[40 * 40];
	struct vk_image sc_images[2];
	CHECK(vk_image_create(&sc_images[0], 8, 8, sc_px[0]));
	CHECK(vk_image_create(&sc_images[1], 8, 8, sc_px[1]));
	vk_image_fill(&sc_images[0], RED);
	vk_image_fill(&sc_images[1], GREEN);
	struct vk_swapchain sc;
	CHECK(vk_swapchain_create(&sc, sc_images, 2));
	struct vk_image *back = vk_swapchain_acquire(&sc);
	CHECK(back == &sc.images[0]);
	/* draw one triangle into the image itself, through a device whose surface is that image */
	struct surface is;
	surf_init(&is, back->px, back->w, back->h, back->w);
	struct vk_device id;
	vk_device_init(&id, &is, NULL);
	vk_device_viewport(&id, 0, 0, 8, 8);
	gl_matrix_mode(&id.g, GL_PROJECTION);
	gl_load_identity(&id.g);
	gl_ortho(&id.g, -FX_ONE, FX_ONE, -FX_ONE, FX_ONE, FX_ONE, 6 * FX_ONE);
	gl_matrix_mode(&id.g, GL_MODELVIEW);
	gl_load_identity(&id.g);
	struct vk_desc idset;
	vk_desc_identity(&idset);
	vk_cmd_begin(&cb);
	CHECK(vk_cmd_clear(&cb, BLUE));
	CHECK(vk_cmd_pipeline(&cb, &opaque));
	CHECK(vk_cmd_desc(&cb, &idset));
	CHECK(vk_cmd_draw(&cb, RED, quad_a));
	CHECK(vk_cmd_end(&cb));
	CHECK(vk_queue_submit(&id, &cb, &fence) == 1);
	unsigned drawn_in_image = 0;
	for (int i = 0; i < 8 * 8; i++)
		if ((back->px[i] & 0xFFFFFFu) != BLUE)
			drawn_in_image++;
	CHECK(drawn_in_image > 0);                 /* the image itself changed */

	struct surface target;
	surf_init(&target, target_px, 40, 40, 40);
	gui_fill_rect(&target, 0, 0, 40, 40, BG);
	CHECK(vk_swapchain_present(&sc, &target, 10, 10));
	CHECK(sc.presented == 1);
	CHECK(at40(target_px, 10, 10) == back->px[0]);     /* pixel for pixel */
	CHECK(at40(target_px, 0, 0) == BG);                /* and only where it was asked */
	/* the next acquire is the other image, and presenting it puts its colour down */
	struct vk_image *next_img = vk_swapchain_acquire(&sc);
	CHECK(next_img == &sc.images[1]);
	CHECK(vk_swapchain_present(&sc, &target, 10, 10));
	CHECK(at40(target_px, 12, 12) == GREEN);

	/* ---------- image formats: three layouts, converted where they are read ---------- */
	/* a format the device does not have is refused, and refused where it is asked about */
	struct vk_format_props fp;
	CHECK(!vk_format_props_get(GL_TEX_FORMATS, &fp));
	CHECK(!fp.sampled && !fp.colour_attachment);
	CHECK(!vk_format_props_get(-1, &fp));
	CHECK(vk_format_props_get(VK_FORMAT_R8G8B8A8_UNORM, &fp));
	CHECK(fp.sampled && fp.colour_attachment);
	CHECK(vk_format_props_get(VK_FORMAT_B8G8R8A8_UNORM, &fp));
	CHECK(fp.sampled && fp.colour_attachment);
	CHECK(vk_format_props_get(VK_FORMAT_R5G6B5_UNORM_PACK16, &fp));
	CHECK(fp.sampled && fp.colour_attachment);

	/* the three conversions, by name and by value */
	CHECK(gl_texel_unpack(0x00123456u, GL_TEX_RGBA8) == 0x00123456u);
	CHECK(gl_texel_unpack(0x00123456u, GL_TEX_BGRA8) == 0x00563412u);
	CHECK(gl_texel_pack(0x00123456u, GL_TEX_BGRA8) == 0x00563412u);   /* swapping is its own
									     inverse */
	CHECK(gl_texel_pack(0x00FF0000u, GL_TEX_RGB565) == 0xF800u);      /* 31,0,0 */
	CHECK(gl_texel_pack(0x0000FF00u, GL_TEX_RGB565) == 0x07E0u);      /* 0,63,0 */
	CHECK(gl_texel_pack(0x000000FFu, GL_TEX_RGB565) == 0x001Fu);      /* 0,0,31 */
	CHECK(gl_texel_unpack(0xF800u, GL_TEX_RGB565) == 0x00FF0000u);
	CHECK(gl_texel_unpack(0x07E0u, GL_TEX_RGB565) == 0x0000FF00u);
	CHECK(gl_texel_unpack(0x001Fu, GL_TEX_RGB565) == 0x000000FFu);
	/* a value the format cannot hold exactly comes back within one step, never inverted */
	uint32_t grey = gl_texel_unpack(gl_texel_pack(0x00808080u, GL_TEX_RGB565), GL_TEX_RGB565);
	CHECK(((grey >> 16) & 0xFFu) >= 0x7Cu && ((grey >> 16) & 0xFFu) <= 0x84u);
	CHECK(((grey >> 8) & 0xFFu) >= 0x7Cu && ((grey >> 8) & 0xFFu) <= 0x84u);
	CHECK((grey & 0xFFu) >= 0x7Cu && (grey & 0xFFu) <= 0x84u);

	/* an image in a format the device does not know is not an image at all */
	static uint32_t fmt_px[4];
	struct vk_image fimg;
	CHECK(!vk_image_create_fmt(&fimg, 2, 2, GL_TEX_FORMATS, fmt_px));
	CHECK(!fimg.valid);
	CHECK(vk_image_create_fmt(&fimg, 2, 2, VK_FORMAT_R8G8B8A8_UNORM, fmt_px));
	CHECK(fimg.valid && fimg.format == VK_FORMAT_R8G8B8A8_UNORM);
	CHECK(vk_image_create(&fimg, 2, 2, fmt_px));
	CHECK(fimg.format == VK_FORMAT_R8G8B8A8_UNORM);   /* the old call is the old format */

	/* a 5:6:5 image stores one 16-bit word per pixel and reads back the colour it was filled
	 * with, which is what makes the format usable rather than merely accepted */
	static uint32_t px565[4];
	struct vk_image img565;
	CHECK(vk_image_create_fmt(&img565, 2, 2, VK_FORMAT_R5G6B5_UNORM_PACK16, px565));
	vk_image_fill(&img565, 0x00FF0000u);
	CHECK(px565[0] == 0xF800u && px565[3] == 0xF800u);
	CHECK(vk_sample(&img565, &smp, 0, 0) == 0x00FF0000u);
	vk_image_fill(&img565, 0x0000FF00u);
	CHECK(px565[1] == 0x07E0u);
	CHECK(vk_sample(&img565, &smp, FX_ONE / 2 + 1, FX_ONE / 2 + 1) == 0x0000FF00u);

	/* a B8G8R8A8 image stores red and blue the other way round, and samples back to the same
	 * colour the caller asked for */
	static uint32_t pxbgra[4];
	struct vk_image imgbgra;
	CHECK(vk_image_create_fmt(&imgbgra, 2, 2, VK_FORMAT_B8G8R8A8_UNORM, pxbgra));
	vk_image_fill(&imgbgra, 0x00FF0000u);
	CHECK(pxbgra[0] == 0x000000FFu);          /* red lives in the low byte in this layout */
	CHECK(vk_sample(&imgbgra, &smp, 0, 0) == 0x00FF0000u);

	/* the format travels through a textured draw: a 5:6:5 image fills the screen with the
	 * colour it was filled with, which only the conversion at the sample can produce */
	setup();
	struct vk_desc fdesc;
	vk_desc_uniform(&fdesc, NULL, 0xFFFFFFu, 255);
	CHECK(vk_desc_texture(&fdesc, &img565, &smp));
	vk_cmd_begin(&cb);
	CHECK(vk_cmd_clear(&cb, BG));
	CHECK(vk_cmd_pipeline(&cb, &opaque));
	CHECK(vk_cmd_desc(&cb, &fdesc));
	CHECK(vk_cmd_draw_textured(&cb, 0xFFFFFFu, quad_a, uv_a));
	CHECK(vk_cmd_draw_textured(&cb, 0xFFFFFFu, quad_b, uv_b));
	CHECK(vk_cmd_end(&cb));
	CHECK(vk_queue_submit(&dev, &cb, &fence) == 2);
	CHECK(count(0x0000FF00u) > 1000);          /* the green the image holds, not 0x07E0 */
	CHECK(count(BG) == 0);

	/* present converts too: the surface gets 0x00RRGGBB whatever the image was stored in */
	static uint32_t sc565_px[2][4 * 4];
	struct vk_image sc565_images[2];
	CHECK(vk_image_create_fmt(&sc565_images[0], 4, 4, VK_FORMAT_R5G6B5_UNORM_PACK16,
				  sc565_px[0]));
	CHECK(vk_image_create_fmt(&sc565_images[1], 4, 4, VK_FORMAT_B8G8R8A8_UNORM,
				  sc565_px[1]));
	vk_image_fill(&sc565_images[0], 0x00FF0000u);
	vk_image_fill(&sc565_images[1], 0x0000FF00u);
	struct vk_swapchain sc565;
	CHECK(vk_swapchain_create(&sc565, sc565_images, 2));
	gui_fill_rect(&target, 0, 0, 40, 40, BG);
	CHECK(vk_swapchain_present(&sc565, &target, 5, 5));
	CHECK(sc565_px[0][0] == 0xF800u);          /* stored as 5:6:5 ... */
	CHECK(at40(target_px, 5, 5) == 0x00FF0000u); /* ... and presented as a surface pixel */
	CHECK(vk_swapchain_present(&sc565, &target, 5, 5));
	CHECK(at40(target_px, 6, 6) == 0x0000FF00u);

	/* a pipeline names the colour format it draws into, and a format the device does not have
	 * is refused the same way a bad depth function is */
	struct vk_pipe_info finfo;
	vk_pipe_info_defaults(&finfo);
	CHECK(finfo.colour_format == VK_FORMAT_R8G8B8A8_UNORM);
	struct vk_pipeline fpipe;
	finfo.colour_format = GL_TEX_FORMATS;
	CHECK(!vk_pipeline_create(&fpipe, &finfo));
	CHECK(!fpipe.valid);
	finfo.colour_format = VK_FORMAT_R5G6B5_UNORM_PACK16;
	CHECK(vk_pipeline_create(&fpipe, &finfo));
	CHECK(fpipe.valid && fpipe.info.colour_format == VK_FORMAT_R5G6B5_UNORM_PACK16);

	printf("vk: frame %u triangles (%u plain), %u red px, %u green px, centre %06x -> %06x\n",
	       frame, plain_tris, count(RED), count(GREEN), plain, lit);
	TEST_DONE();
}
