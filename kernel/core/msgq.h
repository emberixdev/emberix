/* SPDX-License-Identifier: Apache-2.0 */
/*
 * A window message queue, one per Cup.
 *
 * A Windows program does not run and exit: it runs, then waits in GetMessageW until the window
 * manager hands it something, and leaves when it gets WM_QUIT. This is the queue that wait reads
 * from. It is deliberately its own small file with no dependencies, because it is the part that
 * can be tested on the host and because the blocking, the waking and the capability checks all
 * belong to the caller, not to a ring of bytes.
 *
 * The ring holds MSGQ_MAX messages and refuses a ninth rather than growing: a program that floods
 * its own queue has a bug, and the caller reports it (the same reasoning as the bounded packet
 * pumps in the mouse and keyboard decoders).
 */
#ifndef CORE_MSGQ_H
#define CORE_MSGQ_H

#include <emberix/types.h>

#define MSGQ_MAX 8

/* The two messages the kernel posts by itself. Everything else is a window message number the
 * personality passes through untouched. */
#define MSGQ_WM_QUIT 0x0012u

struct msg {
	uint32_t id;        /* the window message number */
	uint64_t wparam;
	uint64_t lparam;
	uint64_t hwnd;      /* the window it belongs to, 0 for the queue's own */
};

struct msgq {
	struct msg m[MSGQ_MAX];
	unsigned head;      /* where the next take reads */
	unsigned count;
};

void msgq_init(struct msgq *q);
/* Adds one message. False when the queue is full. */
bool msgq_push(struct msgq *q, const struct msg *m);
/* Takes the oldest message. False when there is nothing to take. */
bool msgq_pop(struct msgq *q, struct msg *out);
/* What the oldest message is, without taking it. False when the queue is empty. */
bool msgq_peek(const struct msgq *q, struct msg *out);
bool msgq_empty(const struct msgq *q);
unsigned msgq_count(const struct msgq *q);

#endif
