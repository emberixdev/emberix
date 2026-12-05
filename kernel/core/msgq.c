/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "msgq.h"

void msgq_init(struct msgq *q)
{
	if (q)
		memset(q, 0, sizeof(*q));
}

bool msgq_push(struct msgq *q, const struct msg *m)
{
	if (!q || !m || q->count >= MSGQ_MAX)
		return false;
	unsigned slot = (q->head + q->count) % MSGQ_MAX;
	q->m[slot] = *m;
	q->count++;
	return true;
}

bool msgq_pop(struct msgq *q, struct msg *out)
{
	if (!q || q->count == 0)
		return false;
	if (out)
		*out = q->m[q->head];
	q->head = (q->head + 1) % MSGQ_MAX;
	q->count--;
	return true;
}

bool msgq_peek(const struct msgq *q, struct msg *out)
{
	if (!q || q->count == 0)
		return false;
	if (out)
		*out = q->m[q->head];
	return true;
}

bool msgq_empty(const struct msgq *q)
{
	return !q || q->count == 0;
}

unsigned msgq_count(const struct msgq *q)
{
	return q ? q->count : 0;
}
