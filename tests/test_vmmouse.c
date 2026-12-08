/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The absolute pointer, against a fake hypervisor.
 *
 * The real thing cannot be tested here: it needs a VMware-compatible backdoor, which means a
 * hypervisor. So the port access goes through `struct vmmouse_io`, and this file puts a fake
 * behind it - a well-behaved one, a silent one, and a hostile one that claims 65535 dwords are
 * queued and answers all ones. The property under test is not "the protocol is right" (only a
 * boot can say that) but "a broken or lying hypervisor costs one frame, never the machine".
 */
#include <stdio.h>
#include <string.h>
#include "../kernel/gui/vmmouse.h"
#include "../kernel/gui/mouse.h"
#include "harness.h"

struct fake {
	uint32_t queue[64];
	unsigned count;
	unsigned pos;
	uint32_t status;          /* what STATUS reports; 0 means "count - pos" */
	bool echo;                /* answer the magic, like a real hypervisor */
	uint32_t cmds[16];
	unsigned ncmds;
	unsigned data_calls;
	unsigned read_calls;
};

static uint32_t f_call(void *ctx, uint32_t cmd, uint32_t in_ebx, uint32_t *ebx)
{
	struct fake *f = ctx;
	uint32_t echo = f->echo ? VMMOUSE_MAGIC : 0xFFFFFFFFu;
	if (ebx)
		*ebx = echo;
	switch (cmd) {
	case 10:                                  /* GETVERSION */
		return 0x00030001u;
	case 3:                                   /* COMMAND */
		if (f->ncmds < 16)
			f->cmds[f->ncmds++] = in_ebx;
		return 0;
	case 2:                                   /* STATUS */
		if (f->status)
			return f->status;
		return f->count > f->pos ? f->count - f->pos : 0;
	case 1:                                   /* DATA */
		f->data_calls++;
		return 0;
	default:
		return 0xFFFFFFFFu;
	}
}

static uint32_t f_read(void *ctx)
{
	struct fake *f = ctx;
	f->read_calls++;
	if (f->pos < f->count)
		return f->queue[f->pos++];
	return 0xDEADBEEFu;
}

static void fake_packet(struct fake *f, uint32_t flags, uint32_t x, uint32_t y, uint32_t z)
{
	if (f->count + 4 > 64)
		return;
	f->queue[f->count++] = flags;
	f->queue[f->count++] = x;
	f->queue[f->count++] = y;
	f->queue[f->count++] = z;
}

int main(void)
{
	struct fake f;
	struct vmmouse v;
	struct mouse_state m;
	const struct vmmouse_io io = { f_call, f_read, &f };

	/* ---------- a machine with no backdoor ---------- */
	memset(&f, 0, sizeof(f));
	f.echo = false;
	CHECK(!vmmouse_probe(&v, &io));
	CHECK(!v.present);
	CHECK(!vmmouse_enable(&v));
	CHECK(!v.enabled);
	/* and the PS/2 path is untouched: poll does nothing at all */
	mouse_init(&m, 800, 600);
	int px = m.x, py = m.y;
	CHECK(vmmouse_poll(&v, &m, 800, 600) == 0);
	CHECK(m.x == px && m.y == py);
	CHECK(!m.moved);

	/* ---------- a well-behaved hypervisor ---------- */
	memset(&f, 0, sizeof(f));
	f.echo = true;
	CHECK(vmmouse_probe(&v, &io));
	CHECK(v.present);
	CHECK(v.version == 1);
	CHECK(vmmouse_enable(&v));
	CHECK(v.enabled);
	CHECK(f.ncmds == 2);
	CHECK(f.cmds[0] == 0x45414552u);          /* enable */
	CHECK(f.cmds[1] == 0x53424152u);          /* request absolute */

	/* one packet at the far corner, left button down, one wheel notch */
	mouse_init(&m, 800, 600);
	m.moved = false;
	fake_packet(&f, 0x01, 0xFFFF, 0x0000, 0x01);
	CHECK(vmmouse_poll(&v, &m, 800, 600) == 1);
	CHECK(m.x == 799);
	CHECK(m.y == 0);
	CHECK(m.left);
	CHECK(!m.right);
	CHECK(m.wheel == 1);
	CHECK(m.moved);
	CHECK(v.packets == 1);

	/* the middle of the screen, no buttons, wheel back */
	memset(&f, 0, sizeof(f));
	f.echo = true;
	fake_packet(&f, 0x00, 0x8000, 0x8000, 0xFF);
	CHECK(vmmouse_poll(&v, &m, 800, 600) == 1);
	CHECK(m.x > 390 && m.x < 410);
	CHECK(m.y > 290 && m.y < 310);
	CHECK(!m.left);
	CHECK(m.wheel == -1);

	/* a queue of several packets: all of them are taken, in order */
	memset(&f, 0, sizeof(f));
	f.echo = true;
	fake_packet(&f, 0, 0, 0, 0);
	fake_packet(&f, 0, 0xFFFF, 0xFFFF, 0);
	unsigned got = vmmouse_poll(&v, &m, 800, 600);
	CHECK(got == 2);
	CHECK(m.x == 799 && m.y == 599);

	/* ---------- a hostile hypervisor ---------- */
	/* it says the queue overflowed */
	memset(&f, 0, sizeof(f));
	f.echo = true;
	f.status = 0xFFFF;
	uint32_t errors_before = v.errors;
	CHECK(vmmouse_poll(&v, &m, 800, 600) == 0);
	CHECK(v.errors == errors_before + 1);
	CHECK(f.read_calls == 0);

	/* it claims 65532 dwords are queued: the loop still has a bound */
	memset(&f, 0, sizeof(f));
	f.echo = true;
	f.status = 0xFFFC;
	for (int i = 0; i < 16; i++)
		fake_packet(&f, 0, 0x1000, 0x1000, 0);
	got = vmmouse_poll(&v, &m, 800, 600);
	CHECK(got <= VMMOUSE_MAX_PACKETS);
	CHECK(f.data_calls <= VMMOUSE_MAX_PACKETS);

	/* it answers all ones in the middle of a packet: the packet is refused, no loop */
	memset(&f, 0, sizeof(f));
	f.echo = true;
	fake_packet(&f, 0, 0x10000, 0x10000, 0);   /* out of range */
	uint32_t dropped_before = v.dropped;
	CHECK(vmmouse_poll(&v, &m, 800, 600) == 0);
	CHECK(v.dropped == dropped_before + 1);

	/* the backdoor stops answering after it was enabled */
	memset(&f, 0, sizeof(f));
	f.echo = true;
	fake_packet(&f, 0, 0, 0, 0);
	f.echo = false;
	CHECK(vmmouse_poll(&v, &m, 800, 600) == 0);

	/* ---------- switching back ---------- */
	memset(&f, 0, sizeof(f));
	f.echo = true;
	CHECK(vmmouse_probe(&v, &io));
	CHECK(vmmouse_enable(&v));
	f.ncmds = 0;
	vmmouse_disable(&v);
	CHECK(!v.enabled);
	CHECK(f.ncmds == 2);
	CHECK(f.cmds[0] == 0x000000F5u);          /* disable */
	CHECK(f.cmds[1] == 0x4C455252u);          /* request relative */
	CHECK(vmmouse_poll(&v, &m, 800, 600) == 0);

	/* ---------- fuzz: random dwords, never a runaway ---------- */
	uint32_t seed = 12345;
	for (int round = 0; round < 400; round++) {
		memset(&f, 0, sizeof(f));
		f.echo = (round & 1) != 0;
		seed = seed * 1103515245u + 12345u;
		f.status = (round % 5 == 0) ? 0 : (seed >> 3);
		for (unsigned i = 0; i < 64; i++) {
			seed = seed * 1103515245u + 12345u;
			f.queue[i] = seed;
		}
		f.count = 64;
		CHECK(vmmouse_probe(&v, &io) == f.echo);
		if (v.present) {
			(void)vmmouse_enable(&v);
			unsigned n = vmmouse_poll(&v, &m, 800, 600);
			CHECK(n <= VMMOUSE_MAX_PACKETS);
			CHECK(f.read_calls <= 4 * VMMOUSE_MAX_PACKETS);
			/* whatever it did, the cursor is still on the screen */
			CHECK(m.x >= 0 && m.x < 800);
			CHECK(m.y >= 0 && m.y < 600);
		}
	}

	printf("test_vmmouse: absolute pointer bounded and refused safely\n");
	TEST_DONE();
}
