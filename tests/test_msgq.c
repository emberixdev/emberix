/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The message queue on its own: order, wrap-around, and a full queue that refuses instead of
 * growing. The blocking and the waking are the Cup's job; this is the ring underneath them.
 */
#include <stdio.h>
#include <string.h>
#include "../kernel/core/msgq.h"
#include "harness.h"

static struct msg mk(uint32_t id, uint64_t w)
{
	struct msg m;
	memset(&m, 0, sizeof(m));
	m.id = id;
	m.wparam = w;
	return m;
}

int main(void)
{
	struct msgq q;
	msgq_init(&q);
	CHECK(msgq_empty(&q));
	CHECK(msgq_count(&q) == 0);
	struct msg out;
	CHECK(!msgq_pop(&q, &out));
	CHECK(!msgq_peek(&q, &out));

	/* order: first in, first out */
	struct msg a = mk(0x0201, 1), b = mk(0x0102, 2), c = mk(MSGQ_WM_QUIT, 3);
	CHECK(msgq_push(&q, &a));
	CHECK(msgq_push(&q, &b));
	CHECK(msgq_push(&q, &c));
	CHECK(msgq_count(&q) == 3);
	/* peeking does not take it */
	CHECK(msgq_peek(&q, &out));
	CHECK(out.id == 0x0201 && out.wparam == 1);
	CHECK(msgq_count(&q) == 3);
	CHECK(msgq_pop(&q, &out) && out.id == 0x0201 && out.wparam == 1);
	CHECK(msgq_pop(&q, &out) && out.id == 0x0102 && out.wparam == 2);
	CHECK(msgq_pop(&q, &out) && out.id == MSGQ_WM_QUIT);
	CHECK(msgq_empty(&q));

	/* a full queue refuses the ninth rather than dropping the oldest */
	for (unsigned i = 0; i < MSGQ_MAX; i++) {
		struct msg m = mk(0x0100, i);
		CHECK(msgq_push(&q, &m));
	}
	CHECK(msgq_count(&q) == MSGQ_MAX);
	struct msg ninth = mk(0x0100, 99);
	CHECK(!msgq_push(&q, &ninth));
	CHECK(msgq_count(&q) == MSGQ_MAX);
	/* and the first one is still the first one */
	CHECK(msgq_pop(&q, &out) && out.wparam == 0);

	/* wrap-around: twenty push/pop pairs through the same ring keep their order */
	msgq_init(&q);
	for (unsigned i = 0; i < 20; i++) {
		struct msg m = mk(0x0100, 1000 + i);
		CHECK(msgq_push(&q, &m));
		CHECK(msgq_pop(&q, &out));
		CHECK(out.wparam == 1000 + i);
	}
	CHECK(msgq_empty(&q));

	/* a queue that is half full and wraps keeps order across the seam */
	msgq_init(&q);
	for (unsigned i = 0; i < 5; i++) {
		struct msg m = mk(0x0100, i);
		CHECK(msgq_push(&q, &m));
	}
	for (unsigned i = 0; i < 5; i++)
		CHECK(msgq_pop(&q, &out) && out.wparam == i);
	for (unsigned i = 0; i < 6; i++) {
		struct msg m = mk(0x0100, 100 + i);
		CHECK(msgq_push(&q, &m));
	}
	for (unsigned i = 0; i < 6; i++)
		CHECK(msgq_pop(&q, &out) && out.wparam == 100 + i);

	/* NULL is a mistake, not a crash */
	CHECK(!msgq_push(NULL, &a));
	CHECK(!msgq_pop(NULL, &out));
	CHECK(msgq_empty(NULL));
	CHECK(msgq_count(NULL) == 0);
	msgq_init(NULL);

	printf("test_msgq: order, wrap-around and a bounded queue\n");
	TEST_DONE();
}
