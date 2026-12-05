/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "vmmouse.h"

/* The commands, in the backdoor's own numbering. */
#define VM_CMD_DATA       1
#define VM_CMD_STATUS     2
#define VM_CMD_COMMAND    3
#define VM_CMD_GETVERSION 10

/* The absolute pointer's sub-commands. */
#define VM_ABS_ENABLE           0x45414552u
#define VM_ABS_DISABLE          0x000000F5u
#define VM_ABS_REQUEST_ABSOLUTE 0x53424152u
#define VM_ABS_REQUEST_RELATIVE 0x4C455252u

#define VM_QUEUE_ERROR 0xFFFFu

static uint32_t hw_call(void *ctx, uint32_t cmd, uint32_t in_ebx, uint32_t *ebx)
{
	(void)ctx;
#ifdef HOST_TEST
	(void)cmd;
	(void)in_ebx;
	if (ebx)
		*ebx = 0;
	return 0xFFFFFFFFu;
#else
	uint32_t eax = VMMOUSE_MAGIC, ebx_v = in_ebx, ecx = cmd, edx = VMMOUSE_PORT;
	__asm__ volatile("inl %%dx, %%eax"
			 : "+a"(eax), "+b"(ebx_v), "+c"(ecx), "+d"(edx)
			 :
			 : "memory");
	if (ebx)
		*ebx = ebx_v;
	return eax;
#endif
}

static uint32_t hw_read(void *ctx)
{
	(void)ctx;
#ifdef HOST_TEST
	return 0;
#else
	uint32_t v = 0;
	__asm__ volatile("inl %%dx, %0" : "=a"(v) : "d"((uint16_t)VMMOUSE_PORT) : "memory");
	return v;
#endif
}

static const struct vmmouse_io hardware = { hw_call, hw_read, NULL };

const struct vmmouse_io *vmmouse_hardware_io(void)
{
	return &hardware;
}

bool vmmouse_probe(struct vmmouse *v, const struct vmmouse_io *io)
{
	if (!v)
		return false;
	memset(v, 0, sizeof(*v));
	if (!io || !io->call || !io->read)
		return false;
	v->io = io;
	uint32_t ebx = 0;
	uint32_t eax = io->call(io->ctx, VM_CMD_GETVERSION, 0, &ebx);
	if (ebx != VMMOUSE_MAGIC)
		return false;           /* no hypervisor: the port answered all ones */
	v->present = true;
	v->version = eax & 0xFFFFu;
	return true;
}

bool vmmouse_enable(struct vmmouse *v)
{
	if (!v || !v->present || !v->io)
		return false;
	uint32_t ebx = 0;
	(void)v->io->call(v->io->ctx, VM_CMD_COMMAND, VM_ABS_ENABLE, &ebx);
	if (ebx != VMMOUSE_MAGIC) {
		v->enabled = false;
		return false;
	}
	(void)v->io->call(v->io->ctx, VM_CMD_COMMAND, VM_ABS_REQUEST_ABSOLUTE, &ebx);
	if (ebx != VMMOUSE_MAGIC) {
		(void)v->io->call(v->io->ctx, VM_CMD_COMMAND, VM_ABS_REQUEST_RELATIVE, &ebx);
		v->enabled = false;
		return false;
	}
	v->enabled = true;
	v->alive = true;
	return true;
}

void vmmouse_disable(struct vmmouse *v)
{
	if (!v || !v->present || !v->io || !v->enabled)
		return;
	uint32_t ebx = 0;
	(void)v->io->call(v->io->ctx, VM_CMD_COMMAND, VM_ABS_DISABLE, &ebx);
	(void)v->io->call(v->io->ctx, VM_CMD_COMMAND, VM_ABS_REQUEST_RELATIVE, &ebx);
	v->enabled = false;
}

unsigned vmmouse_poll(struct vmmouse *v, struct mouse_state *m, int screen_w, int screen_h)
{
	if (!v || !v->enabled || !v->io || !m || screen_w < 2 || screen_h < 2)
		return 0;
	unsigned used = 0;
	for (unsigned guard = 0; guard < VMMOUSE_MAX_PACKETS; guard++) {
		uint32_t ebx = 0;
		uint32_t status = v->io->call(v->io->ctx, VM_CMD_STATUS, 0, &ebx);
		if (ebx != VMMOUSE_MAGIC) {
			v->alive = false;       /* the backdoor stopped answering: fall back */
			break;
		}
		unsigned dwords = status & 0xFFFFu;
		if (dwords == VM_QUEUE_ERROR) {
			v->errors++;            /* the queue overflowed: start again clean */
			break;
		}
		if (dwords < 4)
			break;                  /* nothing waiting, or half a packet */
		/* One packet at a time, so the loop has a bound even if the hypervisor lies about
		 * how much is queued. */
		(void)v->io->call(v->io->ctx, VM_CMD_DATA, 1, &ebx);
		if (ebx != VMMOUSE_MAGIC)
			break;
		uint32_t flags = v->io->read(v->io->ctx);
		uint32_t ax = v->io->read(v->io->ctx);
		uint32_t ay = v->io->read(v->io->ctx);
		uint32_t az = v->io->read(v->io->ctx);
		if (ax > 0xFFFFu || ay > 0xFFFFu) {
			v->dropped++;           /* not a coordinate: refuse the packet */
			break;
		}
		m->x = (int)((uint64_t)ax * (uint64_t)(screen_w - 1) / 0xFFFFu);
		m->y = (int)((uint64_t)ay * (uint64_t)(screen_h - 1) / 0xFFFFu);
		m->left = (flags & 0x01u) != 0;
		m->right = (flags & 0x02u) != 0;
		m->middle = (flags & 0x04u) != 0;
		int8_t wheel = (int8_t)(az & 0xFFu);
		if (wheel)
			m->wheel = wheel;
		m->moved = true;
		v->packets++;
		used++;
	}
	return used;
}
