/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The Vulkan-shaped device in a window: one command buffer a frame, recorded with two pipelines
 * and a descriptor set carrying the model matrix, submitted to the device's queue and waited on
 * through a fence. Space pauses, the arrows turn it by hand.
 */
#ifndef GUI_VKAPP_H
#define GUI_VKAPP_H
#include "apps.h"
#include "../gpu/vk.h"

struct app *app_open_vk(void);
void vkapp_redraw(struct app *a);
bool vkapp_key(struct app *a, char c);
bool vkapp_special(struct app *a, enum gui_key k);
/* Triangles the last submitted frame drew, and whether its fence was signaled. */
unsigned vkapp_last_triangles(void);
bool vkapp_last_fence(void);
/* Record and submit one frame into a ready device: the same recording the window makes, so the
 * boot self-test and the host test run the real path. Returns the triangles drawn. */
unsigned vkapp_frame(struct vk_device *d, struct vk_cmdbuf *cb, struct vk_fence *fence,
		     unsigned angle, bool *fence_ok);
#endif
