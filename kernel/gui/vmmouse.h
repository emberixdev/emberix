/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The absolute pointer: a virtual machine can hand the guest a screen coordinate instead of a
 * motion count, which is the only way a guest cursor can stay inside the host's window without
 * the host grabbing the pointer.
 *
 * VMware's backdoor is how the guest asks. The protocol, as VMware documents it and as Linux's
 * vmmouse driver uses it:
 *
 *   EAX = 0x564D5868 ("VMXh"), ECX = command, EBX = argument, port 0x5658, and the hypervisor
 *   echoes the magic in EBX when it is there. Command 10 returns the version in EAX.
 *
 *   With the absolute pointer: command 3 is a sub-command (EBX = 0x45414552 enable, 0x000000F5
 *   disable, 0x53424152 request absolute, 0x4C455252 request relative); command 2 returns the
 *   number of data dwords waiting in the low 16 bits of EAX (0xFFFF means the queue overflowed);
 *   command 1 with EBX = the number of dwords wanted returns that many dwords, each read from the
 *   same port. A packet is four dwords: flags, X, Y, Z, where X and Y run 0..0xFFFF across the
 *   screen, bits 0..2 of the flags are the buttons, and Z is the wheel's motion.
 *
 * Everything here is bounded and testable. The port access goes through `struct vmmouse_io` so a
 * host test can put a fake hypervisor behind it - including a hostile one that reports a queue of
 * 65535 dwords or all ones - and check that this code never loops past its budget. A machine
 * without the backdoor answers all ones on the port, the echo check fails, and nothing else in
 * the system changes.
 */
#ifndef GUI_VMMOUSE_H
#define GUI_VMMOUSE_H

#include <emberix/types.h>
#include "mouse.h"

#define VMMOUSE_MAGIC 0x564D5868u
#define VMMOUSE_PORT  0x5658u

/* How many dwords one poll may take out of the queue, and how many reads it may do. Bounded on
 * purpose: a broken hypervisor must cost one frame, not the machine. */
#define VMMOUSE_MAX_PACKETS 16

struct vmmouse_io {
	/* One backdoor call. Returns EAX; *ebx gets the returned EBX. */
	uint32_t (*call)(void *ctx, uint32_t cmd, uint32_t in_ebx, uint32_t *ebx);
	/* One dword out of the data port. */
	uint32_t (*read)(void *ctx);
	void *ctx;
};

struct vmmouse {
	const struct vmmouse_io *io;
	bool present;        /* the backdoor answered */
	bool enabled;        /* absolute mode was accepted */
	bool alive;          /* the backdoor still answers; false means fall back to PS/2 */
	unsigned version;
	uint32_t packets;    /* absolute packets taken */
	uint32_t dropped;    /* packets refused because the queue looked wrong */
	uint32_t errors;     /* status said the queue had overflowed */
};

/* Asks the backdoor whether it is there. Leaves everything alone when it is not. */
bool vmmouse_probe(struct vmmouse *v, const struct vmmouse_io *io);
/* Enables absolute mode. False when the hypervisor refused, and then the PS/2 path stays as it
 * was - this function never touches the controller itself. */
bool vmmouse_enable(struct vmmouse *v);
/* Asks for relative motion again, so a caller can hand the pointer back to PS/2. */
void vmmouse_disable(struct vmmouse *v);

/*
 * Takes up to VMMOUSE_MAX_PACKETS absolute packets and folds them into `m`: the cursor position
 * scaled from 0..0xFFFF to the screen, the buttons, and the wheel. Returns how many packets it
 * used; 0 means nothing was waiting. Never loops without a bound.
 */
unsigned vmmouse_poll(struct vmmouse *v, struct mouse_state *m, int screen_w, int screen_h);

/* The real hardware path: the port backdoor and the data port. */
const struct vmmouse_io *vmmouse_hardware_io(void);

#endif
