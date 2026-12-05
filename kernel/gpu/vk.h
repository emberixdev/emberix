/* SPDX-License-Identifier: Apache-2.0 */
/*
 * A Vulkan-shaped layer over the software rasteriser.
 *
 * What this is: the shape of the Vulkan draw path - a device with a queue, immutable pipeline
 * state objects, descriptor sets holding one uniform block, command buffers that record binds
 * and draws, submission, and a fence to wait on - over the same rasteriser gl.c draws with. A
 * program records one command buffer a frame, submits it, waits on the fence, and gets pixels.
 *
 * What this is not: Vulkan. There are no instances, layers, shaders, descriptor pools, memory
 * types, semaphores or multiple queues. An image and a swapchain are caller-owned pixels in one of
 * three formats (vk_format), and a sampler carries no state beyond being valid: nearest neighbour,
 * clamped at the edges. Submission is synchronous because a software device has nothing to run
 * asynchronously: the fence is signaled when submit returns, and waiting on it is the formality
 * the API still asks for.
 * A descriptor set is one uniform block - a 16.16 model matrix, a colour tint, an alpha - and
 * the pipeline is the rasteriser state a draw runs under: depth test, depth write, depth
 * function, cull winding, blend mode and flat or smooth shading.
 */
#ifndef GPU_VK_H
#define GPU_VK_H

#include <emberix/types.h>
#include "gl.h"

#define VK_CMD_MAX 64
/* Two descriptor sets, the way a program separates its uniforms from its texture: set 0 is the
 * uniform block a draw always needs, set 1 is the image and sampler it may sample. */
#define VK_DESC_SETS 2

enum vk_depth_func { VK_DEPTH_LESS = 0, VK_DEPTH_LEQUAL = 1, VK_DEPTH_ALWAYS = 2 };
/* Which winding a pipeline drops: NEGATIVE drops a triangle whose screen-space signed area is
 * negative, POSITIVE the other way. The rasteriser's screen y grows downward. */
enum vk_cull_mode { VK_CULL_NONE = 0, VK_CULL_NEGATIVE = 1, VK_CULL_POSITIVE = 2 };
enum vk_blend_mode { VK_BLEND_OPAQUE = 0, VK_BLEND_ALPHA = 1, VK_BLEND_ADD = 2 };

struct vk_pipe_info {
	bool depth_test;
	bool depth_write;
	bool smooth;
	int depth_func;   /* VK_DEPTH_* */
	int cull;         /* VK_CULL_* */
	int blend;        /* VK_BLEND_* */
	int colour_format; /* VK_FORMAT_* of the image the pipeline draws into */
};

struct vk_pipeline {
	bool valid;
	struct vk_pipe_info info;
};

/* The pixel formats an image can be stored in, named the way Vulkan names them. They are the
 * rasteriser's own texture formats, so an image a draw samples and a texture a draw binds are read
 * the same way, and present converts out of any of them into the surface's layout. */
enum vk_format {
	VK_FORMAT_R8G8B8A8_UNORM = GL_TEX_RGBA8,
	VK_FORMAT_B8G8R8A8_UNORM = GL_TEX_BGRA8,
	VK_FORMAT_R5G6B5_UNORM_PACK16 = GL_TEX_RGB565
};

/* What a format may be used for. This device has one use for an image - sampled by a draw, or
 * presented as the colour a swapchain hands over - so every format it knows answers true to both;
 * a format it does not know answers false to both and is refused where it is named. */
struct vk_format_props {
	bool sampled;
	bool colour_attachment;
};
bool vk_format_props_get(int format, struct vk_format_props *p);

/* An image: caller-owned pixels, no allocator, in one of the formats above. What a swapchain is
 * made of and what a sampler reads. */
struct vk_image {
	bool valid;
	int w, h;
	int format;  /* VK_FORMAT_*; zero-filled, or made by vk_image_create, is R8G8B8A8 */
	uint32_t *px;
};

/* A sampler: nearest neighbour with clamping at the edges, which is all the rasteriser has. The
 * struct exists so the draw path names it, and so a filter or a wrap mode can be added without
 * changing the call sites. */
struct vk_sampler {
	bool valid;
};

#define VK_SWAPCHAIN_IMAGES 2

struct vk_swapchain {
	bool valid;
	struct vk_image images[VK_SWAPCHAIN_IMAGES];
	unsigned count;
	unsigned current;      /* the image acquire hands out, and present copies */
	unsigned presented;
};

/* The descriptor set: the uniform block a draw reads. */
struct vk_desc {
	bool valid;
	int32_t mvp[16];   /* 16.16, row-major, applied to the recorded object-space vertices */
	uint32_t tint;     /* multiplied into each draw's colour; 0xFFFFFF changes nothing */
	uint8_t alpha;     /* 0..255, what VK_BLEND_ALPHA mixes the fragment with */
	/* the texture this set binds, and the sampler that reads it: a draw with texture coordinates
	 * and a set carrying an image samples it instead of filling with a flat colour */
	const struct vk_image *tex;
	const struct vk_sampler *smp;
};

struct vk_fence {
	bool signaled;
	unsigned waits;
};

struct vk_device {
	struct gl_ctx g;
	bool ready;
	unsigned submits;     /* command buffers submitted */
	unsigned draws;       /* draws that ran */
	unsigned triangles;   /* triangles the last submit drew */
	unsigned dropped;     /* draws refused for missing state */
	char last_error[64];
};

enum vk_cmd_kind { VK_CMD_CLEAR = 1, VK_CMD_PIPELINE = 2, VK_CMD_DESC = 3, VK_CMD_DRAW = 4 };

struct vk_cmd {
	int kind;
	union {
		struct vk_pipeline pipeline;
		struct {
			unsigned set;
			struct vk_desc desc;
		} desc;
		uint32_t clear;
		struct {
			uint32_t colour;
			int32_t v[9];
			int32_t uv[6];    /* u,v per vertex, 16.16; only read when textured */
			bool textured;
		} draw;
	} u;
};

struct vk_cmdbuf {
	struct vk_cmd cmd[VK_CMD_MAX];
	unsigned n;
	bool recording;
	bool overflowed;
};

void vk_device_init(struct vk_device *d, struct surface *s, int32_t *zbuf);
void vk_device_viewport(struct vk_device *d, int x, int y, int w, int h);
/* The projection the device's draws use; the model matrix travels in the descriptor set. */
void vk_device_projection(struct vk_device *d, int32_t l, int32_t r, int32_t b, int32_t t,
			  int32_t n, int32_t f);

/* Defaults for a plain opaque, depth-tested, flat pipeline. */
void vk_pipe_info_defaults(struct vk_pipe_info *info);
/* False, leaving the pipeline invalid, when the info names state the rasteriser does not have. */
bool vk_pipeline_create(struct vk_pipeline *p, const struct vk_pipe_info *info);
void vk_desc_identity(struct vk_desc *d);
/* The uniform block: `mvp` NULL is the identity, tint 0xFFFFFF changes no colour. */
bool vk_desc_uniform(struct vk_desc *d, const int32_t mvp[16], uint32_t tint, uint8_t alpha);
/* Bind an image and a sampler to the set, so a textured draw can sample it. */
bool vk_desc_texture(struct vk_desc *d, const struct vk_image *img, const struct vk_sampler *smp);

bool vk_image_create(struct vk_image *img, int w, int h, uint32_t *px);
/* The same, in a named format. False for a format the device does not know, and the image is left
 * invalid: a format is part of what an image is, not something it is converted into later. */
bool vk_image_create_fmt(struct vk_image *img, int w, int h, int format, uint32_t *px);
void vk_image_fill(struct vk_image *img, uint32_t colour);
bool vk_sampler_create(struct vk_sampler *smp);
/* One texel for u,v in 16.16, nearest neighbour, clamped: 0..FX_ONE spans the image. */
uint32_t vk_sample(const struct vk_image *img, const struct vk_sampler *smp, int32_t u, int32_t v);

/* A swapchain over caller-owned images: acquire the back one, draw into it, present it to a
 * surface. Present copies pixel for pixel and clips to the surface's own clip rectangle. */
bool vk_swapchain_create(struct vk_swapchain *sc, struct vk_image *images, unsigned count);
struct vk_image *vk_swapchain_acquire(struct vk_swapchain *sc);
bool vk_swapchain_present(struct vk_swapchain *sc, struct surface *target, int x, int y);
/* Rebuild it over a new set of images, the way a window resize does: the back image goes back to
 * the first, the present count starts again, and a bad new set leaves the old swapchain exactly
 * as it was, so a resize that cannot be served does not take the window down. */
bool vk_swapchain_recreate(struct vk_swapchain *sc, struct vk_image *images, unsigned count);

/* 16.16 row-major matrices, the same maths the rasteriser's own state uses. */
void vk_mat_identity(int32_t m[16]);
void vk_mat_mul(int32_t out[16], const int32_t a[16], const int32_t b[16]);
void vk_mat_translate(int32_t m[16], int32_t x, int32_t y, int32_t z);
/* `axis` is 0 for x, 1 for y, 2 for z; the angle is in whole degrees. */
void vk_mat_rotate(int32_t m[16], int axis, int degrees);

void vk_cmd_begin(struct vk_cmdbuf *cb);
/* True when the recording finished inside its limits. */
bool vk_cmd_end(struct vk_cmdbuf *cb);
bool vk_cmd_clear(struct vk_cmdbuf *cb, uint32_t colour);
bool vk_cmd_pipeline(struct vk_cmdbuf *cb, const struct vk_pipeline *p);
/* Bind a descriptor set: 0 is the uniform block, 1 is the image and sampler. */
bool vk_cmd_desc(struct vk_cmdbuf *cb, const struct vk_desc *d);
bool vk_cmd_desc_set(struct vk_cmdbuf *cb, unsigned set, const struct vk_desc *d);
bool vk_cmd_draw(struct vk_cmdbuf *cb, uint32_t colour, const int32_t v[9]);
/* A draw with texture coordinates: it samples the image its descriptor set carries. */
bool vk_cmd_draw_textured(struct vk_cmdbuf *cb, uint32_t colour, const int32_t v[9],
			  const int32_t uv[6]);

/* Run the recording through the rasteriser. A draw recorded before a pipeline or before
 * descriptor set 0 was bound is refused and counted in `dropped`, with the reason in last_error;
 * set 1 is optional, and without it a textured draw falls back to its flat colour. Returns the
 * triangles drawn, and signals `fence` when one is given. */
unsigned vk_queue_submit(struct vk_device *d, const struct vk_cmdbuf *cb, struct vk_fence *fence);
/* True when the fence is signaled. A software device runs the work inside submit, so a fence
 * that is not signaled was never submitted, and that is what last_error then says. */
bool vk_fence_wait(struct vk_device *d, struct vk_fence *fence);
void vk_fence_reset(struct vk_fence *fence);
const char *vk_last_error(const struct vk_device *d);

#endif
