/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The Vulkan-shaped layer behind kernel/gpu/vk.h: record, submit, wait, pixels.
 *
 * The whole file is integer arithmetic and state copying. Recording appends a few small structs
 * to a fixed array; submitting replays them, applying each pipeline to the rasteriser and each
 * descriptor set to the recorded vertices before they go in as a triangle. Nothing allocates and
 * nothing is asynchronous.
 */
#include "vk.h"
#include "gl_sin.h"
#ifdef HOST_TEST
#include <stdio.h>
#include <string.h>
#define vk_note snprintf
#else
#include <kernel.h>
#define vk_note ksnprintf
#endif

void vk_mat_identity(int32_t m[16])
{
	for (int i = 0; i < 16; i++)
		m[i] = 0;
	m[0] = FX_ONE;
	m[5] = FX_ONE;
	m[10] = FX_ONE;
	m[15] = FX_ONE;
}

/* out = a * b, both row-major 16.16. The product is held in 32.32 until the shift back, and a
 * temporary keeps out from aliasing a or b. */
void vk_mat_mul(int32_t out[16], const int32_t a[16], const int32_t b[16])
{
	int32_t r[16];
	for (int i = 0; i < 4; i++)
		for (int j = 0; j < 4; j++) {
			int64_t s = 0;
			for (int k = 0; k < 4; k++)
				s += (int64_t)a[i * 4 + k] * (int64_t)b[k * 4 + j];
			r[i * 4 + j] = (int32_t)(s / FX_ONE);
		}
	for (int i = 0; i < 16; i++)
		out[i] = r[i];
}

void vk_mat_translate(int32_t m[16], int32_t x, int32_t y, int32_t z)
{
	int32_t t[16];
	vk_mat_identity(t);
	t[3] = x;
	t[7] = y;
	t[11] = z;
	vk_mat_mul(m, m, t);
}

void vk_mat_rotate(int32_t m[16], int axis, int degrees)
{
	int32_t c = gl_cos_deg(degrees), s = gl_sin_deg(degrees);
	int32_t t[16];
	vk_mat_identity(t);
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
	vk_mat_mul(m, m, t);
}

void vk_device_init(struct vk_device *d, struct surface *s, int32_t *zbuf)
{
	if (!d)
		return;
	memset(d, 0, sizeof(*d));
	gl_init(&d->g, s, zbuf);
	d->ready = s != NULL && s->px != NULL;
	if (!d->ready)
		vk_note(d->last_error, sizeof(d->last_error), "the device has no surface");
}

void vk_device_viewport(struct vk_device *d, int x, int y, int w, int h)
{
	if (d)
		gl_viewport(&d->g, x, y, w, h);
}

void vk_device_projection(struct vk_device *d, int32_t l, int32_t r, int32_t b, int32_t t,
			  int32_t n, int32_t f)
{
	if (!d)
		return;
	gl_matrix_mode(&d->g, GL_PROJECTION);
	gl_load_identity(&d->g);
	gl_frustum(&d->g, l, r, b, t, n, f);
	gl_matrix_mode(&d->g, GL_MODELVIEW);
	gl_load_identity(&d->g);
}

void vk_pipe_info_defaults(struct vk_pipe_info *info)
{
	if (!info)
		return;
	info->depth_test = true;
	info->depth_write = true;
	info->smooth = false;
	info->depth_func = VK_DEPTH_LESS;
	info->cull = VK_CULL_NONE;
	info->blend = VK_BLEND_OPAQUE;
	info->colour_format = VK_FORMAT_R8G8B8A8_UNORM;
}

bool vk_pipeline_create(struct vk_pipeline *p, const struct vk_pipe_info *info)
{
	if (!p || !info)
		return false;
	p->valid = false;
	if (info->depth_func < VK_DEPTH_LESS || info->depth_func > VK_DEPTH_ALWAYS)
		return false;
	if (info->cull < VK_CULL_NONE || info->cull > VK_CULL_POSITIVE)
		return false;
	if (info->blend < VK_BLEND_OPAQUE || info->blend > VK_BLEND_ADD)
		return false;
	struct vk_format_props props;
	if (!vk_format_props_get(info->colour_format, &props))
		return false;   /* a pipeline cannot name a colour format the device does not have */
	p->info = *info;
	p->valid = true;
	return true;
}

void vk_desc_identity(struct vk_desc *d)
{
	if (!d)
		return;
	d->valid = true;
	vk_mat_identity(d->mvp);
	d->tint = 0xFFFFFFu;
	d->alpha = 255;
	d->tex = NULL;
	d->smp = NULL;
}

bool vk_desc_texture(struct vk_desc *d, const struct vk_image *img, const struct vk_sampler *smp)
{
	if (!d || !img || !img->valid || !smp || !smp->valid)
		return false;
	d->tex = img;
	d->smp = smp;
	return true;
}

bool vk_format_props_get(int format, struct vk_format_props *p)
{
	if (!p)
		return false;
	p->sampled = false;
	p->colour_attachment = false;
	if (format < 0 || format >= GL_TEX_FORMATS)
		return false;   /* VK_ERROR_FORMAT_NOT_SUPPORTED: the format is not one this device has */
	p->sampled = true;
	p->colour_attachment = true;
	return true;
}

bool vk_image_create_fmt(struct vk_image *img, int w, int h, int format, uint32_t *px)
{
	if (!img)
		return false;
	img->valid = false;
	img->format = GL_TEX_RGBA8;
	struct vk_format_props props;
	if (!vk_format_props_get(format, &props))
		return false;   /* a format this device does not know leaves the image invalid */
	if (w <= 0 || h <= 0 || !px || w > 4096 || h > 4096)
		return false;
	img->w = w;
	img->h = h;
	img->format = format;
	img->px = px;
	img->valid = true;
	return true;
}

bool vk_image_create(struct vk_image *img, int w, int h, uint32_t *px)
{
	return vk_image_create_fmt(img, w, h, VK_FORMAT_R8G8B8A8_UNORM, px);
}

void vk_image_fill(struct vk_image *img, uint32_t colour)
{
	if (!img || !img->valid)
		return;
	uint32_t word = gl_texel_pack(colour, img->format);
	for (int i = 0; i < img->w * img->h; i++)
		img->px[i] = word;
}

bool vk_sampler_create(struct vk_sampler *smp)
{
	if (!smp)
		return false;
	smp->valid = true;
	return true;
}

uint32_t vk_sample(const struct vk_image *img, const struct vk_sampler *smp, int32_t u, int32_t v)
{
	if (!img || !img->valid || !smp || !smp->valid)
		return 0;
	int tx = (int)(((int64_t)u * img->w) / FX_ONE);
	int ty = (int)(((int64_t)v * img->h) / FX_ONE);
	if (tx < 0)
		tx = 0;
	else if (tx >= img->w)
		tx = img->w - 1;
	if (ty < 0)
		ty = 0;
	else if (ty >= img->h)
		ty = img->h - 1;
	return gl_texel_unpack(img->px[(size_t)ty * (size_t)img->w + (size_t)tx], img->format);
}

bool vk_swapchain_create(struct vk_swapchain *sc, struct vk_image *images, unsigned count)
{
	if (!sc)
		return false;
	sc->valid = false;
	sc->count = 0;
	sc->current = 0;
	sc->presented = 0;
	if (!images || count == 0 || count > VK_SWAPCHAIN_IMAGES)
		return false;
	for (unsigned i = 0; i < count; i++) {
		if (!images[i].valid)
			return false;
		sc->images[i] = images[i];
	}
	sc->count = count;
	sc->valid = true;
	return true;
}

bool vk_swapchain_recreate(struct vk_swapchain *sc, struct vk_image *images, unsigned count)
{
	if (!sc || !images || count == 0 || count > VK_SWAPCHAIN_IMAGES)
		return false;
	for (unsigned i = 0; i < count; i++)
		if (!images[i].valid)
			return false;          /* nothing is touched: the old swapchain still works */
	struct vk_swapchain next = *sc;
	next.count = count;
	next.current = 0;
	next.presented = 0;
	next.valid = true;
	for (unsigned i = 0; i < count; i++)
		next.images[i] = images[i];
	*sc = next;
	return true;
}

struct vk_image *vk_swapchain_acquire(struct vk_swapchain *sc)
{
	if (!sc || !sc->valid)
		return NULL;
	return &sc->images[sc->current % sc->count];
}

bool vk_swapchain_present(struct vk_swapchain *sc, struct surface *target, int x, int y)
{
	if (!sc || !sc->valid || !target || !target->px)
		return false;
	const struct vk_image *img = &sc->images[sc->current % sc->count];
	if (!img->valid || !img->px)
		return false;
	for (int row = 0; row < img->h; row++)
		for (int col = 0; col < img->w; col++) {
			int dx = x + col, dy = y + row;
			if (dx < target->cx0 || dx >= target->cx1 || dy < target->cy0 ||
			    dy >= target->cy1)
				continue;
			/* the surface holds 0x00RRGGBB words, so a present from any other format
			 * converts here rather than handing the window a wrong-coloured pixel */
			target->px[(size_t)dy * (size_t)target->pitch + (size_t)dx] =
				gl_texel_unpack(img->px[(size_t)row * (size_t)img->w + (size_t)col],
						img->format);
		}
	sc->presented++;
	sc->current = (sc->current + 1u) % sc->count;
	return true;
}

bool vk_desc_uniform(struct vk_desc *d, const int32_t mvp[16], uint32_t tint, uint8_t alpha)
{
	if (!d)
		return false;
	vk_desc_identity(d);
	if (mvp)
		for (int i = 0; i < 16; i++)
			d->mvp[i] = mvp[i];
	d->tint = tint & 0xFFFFFFu;
	d->alpha = alpha;
	return true;
}

/* ---- recording ---- */

void vk_cmd_begin(struct vk_cmdbuf *cb)
{
	if (!cb)
		return;
	cb->n = 0;
	cb->overflowed = false;
	cb->recording = true;
}

bool vk_cmd_end(struct vk_cmdbuf *cb)
{
	if (!cb)
		return false;
	cb->recording = false;
	return !cb->overflowed;
}

static struct vk_cmd *push(struct vk_cmdbuf *cb, int kind)
{
	if (!cb || !cb->recording)
		return NULL;
	if (cb->n >= VK_CMD_MAX) {
		cb->overflowed = true;
		return NULL;
	}
	struct vk_cmd *c = &cb->cmd[cb->n++];
	c->kind = kind;
	return c;
}

bool vk_cmd_clear(struct vk_cmdbuf *cb, uint32_t colour)
{
	struct vk_cmd *c = push(cb, VK_CMD_CLEAR);
	if (!c)
		return false;
	c->u.clear = colour;
	return true;
}

bool vk_cmd_pipeline(struct vk_cmdbuf *cb, const struct vk_pipeline *p)
{
	if (!p || !p->valid)
		return false;
	struct vk_cmd *c = push(cb, VK_CMD_PIPELINE);
	if (!c)
		return false;
	c->u.pipeline = *p;
	return true;
}

bool vk_cmd_desc(struct vk_cmdbuf *cb, const struct vk_desc *d)
{
	return vk_cmd_desc_set(cb, 0, d);
}

bool vk_cmd_desc_set(struct vk_cmdbuf *cb, unsigned set, const struct vk_desc *d)
{
	if (!d || !d->valid || set >= VK_DESC_SETS)
		return false;
	struct vk_cmd *c = push(cb, VK_CMD_DESC);
	if (!c)
		return false;
	c->u.desc.set = set;
	c->u.desc.desc = *d;
	return true;
}

bool vk_cmd_draw(struct vk_cmdbuf *cb, uint32_t colour, const int32_t v[9])
{
	if (!v)
		return false;
	struct vk_cmd *c = push(cb, VK_CMD_DRAW);
	if (!c)
		return false;
	c->u.draw.colour = colour & 0xFFFFFFu;
	c->u.draw.textured = false;
	for (int i = 0; i < 9; i++)
		c->u.draw.v[i] = v[i];
	return true;
}

bool vk_cmd_draw_textured(struct vk_cmdbuf *cb, uint32_t colour, const int32_t v[9],
			  const int32_t uv[6])
{
	if (!v || !uv)
		return false;
	struct vk_cmd *c = push(cb, VK_CMD_DRAW);
	if (!c)
		return false;
	c->u.draw.colour = colour & 0xFFFFFFu;
	c->u.draw.textured = true;
	for (int i = 0; i < 9; i++)
		c->u.draw.v[i] = v[i];
	for (int i = 0; i < 6; i++)
		c->u.draw.uv[i] = uv[i];
	return true;
}

/* ---- submission ---- */

static void apply_pipeline(struct vk_device *d, const struct vk_pipeline *p)
{
	struct gl_ctx *g = &d->g;
	gl_set_depth_test(g, p->info.depth_test);
	gl_set_depth_write(g, p->info.depth_write);
	gl_set_cull(g, p->info.cull);
	gl_set_blend(g, p->info.blend);
	gl_shade_model(g, p->info.smooth);
	switch (p->info.depth_func) {
	case VK_DEPTH_LEQUAL: (void)gl_set_depth_func(g, GL_LEQUAL); break;
	case VK_DEPTH_ALWAYS: (void)gl_set_depth_func(g, GL_ALWAYS); break;
	default: (void)gl_set_depth_func(g, GL_LESS); break;
	}
}

/* One recorded triangle: the uniform block's matrix moves its object-space vertices, the tint
 * multiplies its colour, and the alpha rides along for a pipeline that blends. */
static void draw_one(struct vk_device *d, const struct vk_desc *desc, const struct vk_cmd *c)
{
	const uint32_t colour = c->u.draw.colour;
	const int32_t *v = c->u.draw.v;
	const int32_t *m = desc->mvp;
	int32_t out[9];
	for (int i = 0; i < 3; i++) {
		int64_t x = v[i * 3], y = v[i * 3 + 1], z = v[i * 3 + 2];
		int64_t w = ((int64_t)m[12] * x + (int64_t)m[13] * y + (int64_t)m[14] * z +
			     (int64_t)m[15] * FX_ONE) >> 16;
		int64_t nx = ((int64_t)m[0] * x + (int64_t)m[1] * y + (int64_t)m[2] * z +
			      (int64_t)m[3] * FX_ONE) >> 16;
		int64_t ny = ((int64_t)m[4] * x + (int64_t)m[5] * y + (int64_t)m[6] * z +
			      (int64_t)m[7] * FX_ONE) >> 16;
		int64_t nz = ((int64_t)m[8] * x + (int64_t)m[9] * y + (int64_t)m[10] * z +
			      (int64_t)m[11] * FX_ONE) >> 16;
		if (w > 0 && w != FX_ONE) {
			nx = nx * FX_ONE / w;
			ny = ny * FX_ONE / w;
			nz = nz * FX_ONE / w;
		}
		out[i * 3] = (int32_t)nx;
		out[i * 3 + 1] = (int32_t)ny;
		out[i * 3 + 2] = (int32_t)nz;
	}
	unsigned r = (((colour >> 16) & 0xFFu) * ((desc->tint >> 16) & 0xFFu)) / 255u;
	unsigned gr = (((colour >> 8) & 0xFFu) * ((desc->tint >> 8) & 0xFFu)) / 255u;
	unsigned b = ((colour & 0xFFu) * (desc->tint & 0xFFu)) / 255u;
	uint32_t tinted = ((uint32_t)r << 16) | ((uint32_t)gr << 8) | b;
	gl_set_alpha(&d->g, desc->alpha);
	if (c->u.draw.textured && desc->tex && desc->tex->valid && desc->smp && desc->smp->valid) {
		/* the texel is multiplied by the draw's colour, the way a uniform multiply works */
		/* the Vulkan-shaped sampler has no filter state yet: nearest, as before */
		struct gl_texture t = { desc->tex->px, desc->tex->w, desc->tex->h,
					desc->tex->format, GL_TEX_NEAREST, NULL, 0, false };
		gl_textured_triangle(&d->g, &t, out, c->u.draw.uv, tinted);
		return;
	}
	gl_color(&d->g, (uint8_t)r, (uint8_t)gr, (uint8_t)b);
	gl_begin(&d->g, GL_TRIANGLES);
	for (int i = 0; i < 3; i++)
		gl_vertex(&d->g, out[i * 3], out[i * 3 + 1], out[i * 3 + 2]);
	gl_end(&d->g);
}

unsigned vk_queue_submit(struct vk_device *d, const struct vk_cmdbuf *cb, struct vk_fence *fence)
{
	if (!d || !cb)
		return 0;
	d->last_error[0] = '\0';
	if (!d->ready) {
		vk_note(d->last_error, sizeof(d->last_error), "the device has no surface");
		return 0;
	}
	if (cb->recording) {
		vk_note(d->last_error, sizeof(d->last_error),
			"the command buffer is still recording");
		return 0;
	}
	struct vk_pipeline pipe;
	pipe.valid = false;
	struct vk_desc sets[VK_DESC_SETS];
	for (unsigned k = 0; k < VK_DESC_SETS; k++) {
		vk_desc_identity(&sets[k]);
		sets[k].valid = false;
	}
	unsigned before = gl_triangles(&d->g);
	d->dropped = 0;
	d->draws = 0;
	for (unsigned i = 0; i < cb->n; i++) {
		const struct vk_cmd *c = &cb->cmd[i];
		switch (c->kind) {
		case VK_CMD_CLEAR:
			gl_clear(&d->g, c->u.clear);
			break;
		case VK_CMD_PIPELINE:
			pipe = c->u.pipeline;
			apply_pipeline(d, &pipe);
			break;
		case VK_CMD_DESC:
			if (c->u.desc.set < VK_DESC_SETS)
				sets[c->u.desc.set] = c->u.desc.desc;
			break;
		case VK_CMD_DRAW:
			if (!pipe.valid) {
				d->dropped++;
				vk_note(d->last_error, sizeof(d->last_error),
					"draw %u ran with no pipeline bound", i);
				break;
			}
			if (!sets[0].valid) {
				d->dropped++;
				vk_note(d->last_error, sizeof(d->last_error),
					"draw %u ran with no descriptor set 0 bound", i);
				break;
			}
			/* set 1, when a program bound one, is where the image and sampler come from */
			struct vk_desc merged = sets[0];
			if (sets[1].valid && sets[1].tex) {
				merged.tex = sets[1].tex;
				merged.smp = sets[1].smp;
			}
			draw_one(d, &merged, c);
			d->draws++;
			break;
		default:
			d->dropped++;
			vk_note(d->last_error, sizeof(d->last_error), "command %u has no kind", i);
			break;
		}
	}
	d->triangles = gl_triangles(&d->g) - before;
	d->submits++;
	if (fence)
		fence->signaled = true;
	return d->triangles;
}

bool vk_fence_wait(struct vk_device *d, struct vk_fence *fence)
{
	if (!d || !fence)
		return false;
	fence->waits++;
	if (fence->signaled)
		return true;
	vk_note(d->last_error, sizeof(d->last_error), "the fence was never submitted");
	return false;
}

void vk_fence_reset(struct vk_fence *fence)
{
	if (fence)
		fence->signaled = false;
}

const char *vk_last_error(const struct vk_device *d)
{
	return d ? d->last_error : "no device";
}
