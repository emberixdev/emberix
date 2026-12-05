/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "vkapp.h"
#include "wm.h"
#include "text.h"
#include "../gpu/vk.h"

#define VK_SIDE 320
#define VK_BG 0x0E1016u

/* one depth buffer, for the largest square viewport; each frame clears its own part */
static int32_t zbuf[VK_SIDE * VK_SIDE];
static struct vk_pipeline pipe_opaque, pipe_glow;
static struct vk_cmdbuf cb;
static struct vk_fence fence;
static struct vk_device dev;      /* the device is a kilobyte of matrices: never on the stack */

/* The swapchain: two images the frame is drawn into and presented from, and the small checker
 * image a textured quad samples. All caller-owned, as the layer expects. */
static uint32_t sc_px[VK_SWAPCHAIN_IMAGES][VK_SIDE * VK_SIDE];
static struct vk_image sc_images[VK_SWAPCHAIN_IMAGES];
static struct vk_swapchain swap;
static uint32_t check_px[8 * 8];
static struct vk_image check_img;
static struct vk_sampler sampler;
static bool frames_ready;
static unsigned last_tris;
static bool last_fence;

/* The two pipelines the frame uses: one opaque and depth writing, one that draws a glow with
 * depth writes off and additive blending. They are created once and never change, which is the
 * point of a pipeline object. */
/* The swapchain, the sampler and the checker image, once. */
static void frames_init(void)
{
	for (unsigned i = 0; i < VK_SWAPCHAIN_IMAGES; i++)
		(void)vk_image_create(&sc_images[i], VK_SIDE, VK_SIDE, sc_px[i]);
	(void)vk_swapchain_create(&swap, sc_images, VK_SWAPCHAIN_IMAGES);
	for (int y = 0; y < 8; y++)
		for (int x = 0; x < 8; x++)
			check_px[y * 8 + x] = ((x + y) & 1) ? 0xE0E0E0u : 0x3060C0u;
	(void)vk_image_create(&check_img, 8, 8, check_px);
	(void)vk_sampler_create(&sampler);
	frames_ready = true;
}

static void pipes(void)
{
	struct vk_pipe_info info;
	vk_pipe_info_defaults(&info);
	(void)vk_pipeline_create(&pipe_opaque, &info);
	info.depth_write = false;      /* the glow must not hide what is behind it */
	info.blend = VK_BLEND_ADD;     /* additive, so it brightens the cube under it */
	(void)vk_pipeline_create(&pipe_glow, &info);
}

static void tri(struct vk_cmdbuf *c, uint32_t colour, const int32_t a[3], const int32_t b[3],
		const int32_t d[3])
{
	int32_t v[9] = { a[0], a[1], a[2], b[0], b[1], b[2], d[0], d[1], d[2] };
	(void)vk_cmd_draw(c, colour, v);
}

/* Six faces of a cube of half-size q, each its own colour, two triangles a face. */
static void cube(struct vk_cmdbuf *c, int32_t q)
{
	static const uint32_t f[6] = { 0xE05555u, 0x55C070u, 0x4070E0u, 0xE0B040u, 0xA050D0u, 0x40C0C0u };
	const int32_t front[12] = { -q, -q, q, q, -q, q, q, q, q, -q, q, q };
	const int32_t back[12] = { -q, -q, -q, -q, q, -q, q, q, -q, q, -q, -q };
	const int32_t left[12] = { -q, -q, -q, -q, -q, q, -q, q, q, -q, q, -q };
	const int32_t right[12] = { q, -q, q, q, -q, -q, q, q, -q, q, q, q };
	const int32_t top[12] = { -q, q, q, q, q, q, q, q, -q, -q, q, -q };
	const int32_t bottom[12] = { -q, -q, -q, q, -q, -q, q, -q, q, -q, -q, q };
	const int32_t *faces[6] = { front, back, left, right, top, bottom };
	for (int i = 0; i < 6; i++) {
		const int32_t *v = faces[i];
		tri(c, f[i], &v[0], &v[3], &v[6]);
		tri(c, f[i], &v[0], &v[6], &v[9]);
	}
}

unsigned vkapp_frame(struct vk_device *d, struct vk_cmdbuf *c, struct vk_fence *f, unsigned angle,
		     bool *fence_ok)
{
	if (!pipe_opaque.valid)
		pipes();
	if (!frames_ready)
		frames_init();      /* the texture and the swapchain exist before the first recording */
	int32_t m[16];
	vk_mat_identity(m);
	vk_mat_translate(m, 0, 0, -22 * FX_ONE / 10);
	vk_mat_rotate(m, 1, (int)angle);
	vk_mat_rotate(m, 0, 18 + (int)(angle / 4) % 40);
	struct vk_desc model, glow;
	vk_desc_uniform(&model, m, 0xFFFFFFu, 255);
	vk_desc_uniform(&glow, m, 0x80C0FFu, 96);
	static const int32_t corner_a[3] = { -70 * FX_ONE / 100, 70 * FX_ONE / 100, 0 };
	static const int32_t corner_b[3] = { 70 * FX_ONE / 100, 70 * FX_ONE / 100, 0 };
	static const int32_t corner_c[3] = { 0, -45 * FX_ONE / 100, 0 };

	vk_cmd_begin(c);
	vk_cmd_clear(c, VK_BG);
	vk_cmd_pipeline(c, &pipe_opaque);
	vk_cmd_desc(c, &model);
	cube(c, 58 * FX_ONE / 100);
	vk_cmd_pipeline(c, &pipe_glow);
	vk_cmd_desc(c, &glow);
	tri(c, 0x3070FFu, corner_a, corner_b, corner_c);
	/* a textured quad in front of the cube: an image through a sampler and a descriptor set */
	if (frames_ready) {
		/* the quad sits in front of the cube in its own place in view space, so the image is
		 * always on screen whatever the cube's angle is */
		static const int32_t quad_v[9] = { -15 * FX_ONE / 100, -15 * FX_ONE / 100, 0,
						   15 * FX_ONE / 100, -15 * FX_ONE / 100, 0,
						   15 * FX_ONE / 100, 15 * FX_ONE / 100, 0 };
		static const int32_t quad_v2[9] = { -15 * FX_ONE / 100, -15 * FX_ONE / 100, 0,
						    15 * FX_ONE / 100, 15 * FX_ONE / 100, 0,
						    -15 * FX_ONE / 100, 15 * FX_ONE / 100, 0 };
		static const int32_t quad_uv[6] = { 0, 0, FX_ONE, 0, FX_ONE, FX_ONE };
		static const int32_t quad_uv2[6] = { 0, 0, FX_ONE, FX_ONE, 0, FX_ONE };
		int32_t quad_m[16];
		vk_mat_identity(quad_m);
		vk_mat_translate(quad_m, -25 * FX_ONE / 100, -25 * FX_ONE / 100, -12 * FX_ONE / 10);
		struct vk_desc quad_set, tex_set;
		vk_desc_uniform(&quad_set, quad_m, 0xFFFFFFu, 255);
		vk_desc_uniform(&tex_set, NULL, 0xFFFFFFu, 255);
		if (vk_desc_texture(&tex_set, &check_img, &sampler)) {
			(void)vk_cmd_pipeline(c, &pipe_opaque);
			(void)vk_cmd_desc_set(c, 0, &quad_set);   /* the transform */
			(void)vk_cmd_desc_set(c, 1, &tex_set);    /* the image and the sampler */
			(void)vk_cmd_draw_textured(c, 0xFFFFFFu, quad_v, quad_uv);
			(void)vk_cmd_draw_textured(c, 0xFFFFFFu, quad_v2, quad_uv2);
		}
	}
	(void)vk_cmd_end(c);          /* the recording closes before anything is submitted */
	vk_fence_reset(f);
	unsigned tris = vk_queue_submit(d, c, f);
	bool ok = vk_fence_wait(d, f);
	if (fence_ok)
		*fence_ok = ok;
	return tris;
}

static void vkapp_paint(struct surface *s, void *ctx, int x, int y, int w, int h)
{
	struct app *a = ctx;
	if (!a || a->kind != APP_VK)
		return;
	gui_fill_rect(s, x, y, w, h, VK_BG);
	int side = w < h - 20 ? w : h - 20;
	if (side > VK_SIDE)
		side = VK_SIDE;
	if (side < 16)
		return;
	if (!a->vk_paused)
		a->vk_angle = (a->vk_angle + 3) % 360;
	if (!frames_ready)
		frames_init();
	/* the frame is drawn into a swapchain image and presented from there: the window never sees
	 * the rasteriser write straight into it */
	struct vk_image *back = vk_swapchain_acquire(&swap);
	if (!back) {
		font_text_draw(s, x + 6, y + 2, "vk: no swapchain image", 23, 0xE1E4ECu);
		return;
	}
	struct surface img;
	surf_init(&img, back->px, back->w, back->h, back->w);
	vk_device_init(&dev, &img, zbuf);
	vk_device_viewport(&dev, 0, 0, back->w, back->h);
	vk_device_projection(&dev, -FX_ONE / 2, FX_ONE / 2, -FX_ONE / 2, FX_ONE / 2, FX_ONE,
			     8 * FX_ONE);
	last_tris = vkapp_frame(&dev, &cb, &fence, a->vk_angle, &last_fence);
	(void)vk_swapchain_present(&swap, s, x + (w - side) / 2, y + 20 + (h - 20 - side) / 2);
	char line[96];
	int n = ksnprintf(line, sizeof(line), "vk %u deg: %u tris, %u draws, %u presents, fence %s",
			  a->vk_angle, last_tris, dev.draws, swap.presented,
			  last_fence ? "ok" : "not signaled");
	font_text_draw(s, x + 6, y + 2, line, (size_t)n, 0xE1E4ECu);
}

unsigned vkapp_last_triangles(void)
{
	return last_tris;
}

bool vkapp_last_fence(void)
{
	return last_fence;
}

void vkapp_redraw(struct app *a)
{
	struct wm_window *w = wm_find(a->win);
	if (!w)
		return;
	wm_clear(w);
	wm_set_paint(w, vkapp_paint, a);
	wm_set_status("Vulkan shape: pipelines, a descriptor set, one command buffer a frame, a fence.");
}

bool vkapp_key(struct app *a, char c)
{
	if (c == ' ') {
		a->vk_paused = !a->vk_paused;
		vkapp_redraw(a);
		return true;
	}
	return false;
}

bool vkapp_special(struct app *a, enum gui_key k)
{
	if (k == GUI_KEY_LEFT || k == GUI_KEY_RIGHT) {
		a->vk_angle = (a->vk_angle + (k == GUI_KEY_RIGHT ? 15 : 345)) % 360;
		a->vk_paused = true;
		vkapp_redraw(a);
		return true;
	}
	return false;
}

struct app *app_open_vk(void)
{
	struct app *a = apps_open(APP_VK);
	if (!a)
		return NULL;
	struct wm_window *w = wm_open("Vulkan cube", 80, WM_TOP_BAR + 24, 360, 380, 0, false);
	if (!w) {
		apps_discard(a);
		return NULL;
	}
	a->win = w->id;
	a->vk_angle = 20;
	a->vk_paused = false;
	vkapp_redraw(a);
	return a;
}
