/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The scheduler, on the host: run-queue order, the shape of a fresh thread's stack frame,
 * blocking and waking, deadline wake-up on a tick, and the preemption gate.
 *
 * The switch itself is replaced by a recorder (tests/schedstubs.c), so these tests prove the
 * decisions the scheduler makes, not the register save/restore in switch.S. That part only
 * runs on real hardware and the docs say so.
 */
#include <string.h>
#include <emberix/types.h>
#include "sched.h"
#include "harness.h"

#define SCHED_TEST_SWITCH_MAX 64

extern uint64_t sched_test_now_ns;
extern struct thread *sched_test_prev[SCHED_TEST_SWITCH_MAX];
extern struct thread *sched_test_next[SCHED_TEST_SWITCH_MAX];
extern unsigned sched_test_switch_count;

static void dummy(void *arg) { (void)arg; }

static void expect_switch(unsigned i, struct thread *from, struct thread *to)
{
	CHECK(sched_test_switch_count > i);
	if (sched_test_switch_count > i) {
		CHECK(sched_test_prev[i] == from);
		CHECK(sched_test_next[i] == to);
	}
}

int main(void)
{
	/* ---- bring-up ---- */
	sched_init();
	struct cpu *c = sched_cpu();
	struct thread *boot = sched_current();
	CHECK(c != NULL);
	CHECK(c->online == 1);
	CHECK(boot != NULL);
	CHECK_STR(boot->name, "boot");
	CHECK(boot->state == THREAD_RUNNING);
	CHECK(boot->kind == THREAD_KERNEL);
	CHECK(c->idle != NULL);
	CHECK_STR(c->idle->name, "idle");
	CHECK(c->idle->state == THREAD_READY);
	CHECK(sched_ready_count() == 0);
	CHECK(sched_preempt());
	CHECK(sched_switch_count() == 0);

	/* ---- a new thread: state, name, and a stack frame the switch can pop ---- */
	struct thread *a = thread_create("worker-a", dummy, (void *)0x1234);
	CHECK(a != NULL);
	CHECK(a->state == THREAD_READY);
	CHECK(a->kind == THREAD_KERNEL);
	CHECK(a->cup == NULL);
	CHECK(a->id > boot->id);
	CHECK_STR(a->name, "worker-a");
	CHECK(a->fn == dummy);
	CHECK(a->arg == (void *)0x1234);
	CHECK(a->kstack_top % PAGE_SIZE == 0);
	CHECK(a->kstack_top - a->rsp == 8 * sizeof(uint64_t));
	CHECK(a->rsp % 16 == 0);
	uint64_t *frame = (uint64_t *)(uintptr_t)a->rsp;
	for (int i = 0; i < 6; i++)
		CHECK(frame[i] == 0);           /* r15..rbp, all zero on a fresh thread */
	CHECK(frame[6] != 0);                   /* the return address: thread_trampoline */
	CHECK(sched_ready_count() == 1);

	/* ---- readying a thread that is already ready does not queue it twice ---- */
	sched_ready(a);
	CHECK(sched_ready_count() == 1);

	/* ---- names are truncated, not overflowed ---- */
	struct thread *longname = thread_create("a-very-long-thread-name", dummy, NULL);
	CHECK(longname != NULL);
	CHECK(strlen(longname->name) == SCHED_NAME_MAX - 1);
	CHECK(sched_ready_count() == 2);
	CHECK(longname->id == a->id + 1);

	/* ---- the run queue is FIFO and a yield hands the CPU to the head ---- */
	sched_start();
	sched_test_switch_count = 0;
	uint64_t switches0 = sched_switch_count();
	sched_yield();
	CHECK(sched_current() == a);
	CHECK(a->state == THREAD_RUNNING);
	CHECK(boot->state == THREAD_READY);
	CHECK(sched_ready_count() == 2);        /* longname, boot */
	expect_switch(0, boot, a);

	sched_yield();
	CHECK(sched_current() == longname);
	expect_switch(1, a, longname);
	CHECK(sched_ready_count() == 2);        /* boot, a */

	sched_yield();
	CHECK(sched_current() == boot);
	expect_switch(2, longname, boot);
	CHECK(sched_ready_count() == 2);        /* a, longname */
	CHECK(sched_test_switch_count == 3);
	CHECK(sched_switch_count() == switches0 + 3);
	CHECK(a->switches == 1 && longname->switches == 1 && boot->switches == 1);

	/* ---- blocking leaves the queue; waking puts the thread at the tail ---- */
	sched_block();                          /* boot blocks */
	CHECK(boot->state == THREAD_BLOCKED);
	CHECK(sched_current() == a);
	CHECK(sched_ready_count() == 1);        /* longname */
	sched_wake(boot);
	CHECK(boot->state == THREAD_READY);
	CHECK(boot->wake_at_ns == 0);
	CHECK(sched_ready_count() == 2);        /* longname, boot */
	sched_wake(boot);                       /* already ready: no second entry */
	CHECK(sched_ready_count() == 2);

	/* ---- a dead thread cannot be made runnable again ---- */
	uint32_t queued = sched_ready_count();
	longname->state = THREAD_DEAD;
	sched_ready(longname);
	sched_wake(longname);
	CHECK(sched_ready_count() == queued);
	CHECK(longname->state == THREAD_DEAD);
	longname->state = THREAD_READY;         /* still queued from before; restore the state */

	/* ---- a sleeping thread wakes only once its deadline has passed ---- */
	sched_set_preempt(false);               /* keep the tick from switching under us */
	sched_test_now_ns = 1000000;
	sched_block();                          /* a blocks: current becomes longname */
	CHECK(a->state == THREAD_BLOCKED);
	CHECK(sched_current() == longname);
	a->wake_at_ns = 2000000;
	sched_test_now_ns = 1999999;
	sched_tick();
	CHECK(a->state == THREAD_BLOCKED);
	CHECK(sched_ready_count() == 1);        /* boot */
	sched_test_now_ns = 2000000;
	sched_tick();
	CHECK(a->state == THREAD_READY);
	CHECK(a->wake_at_ns == 0);
	CHECK(sched_ready_count() == 2);        /* boot, a */

	/* ---- the preemption gate ---- */
	unsigned switches_before = sched_test_switch_count;
	sched_tick();                           /* preempt off: no switch, however ready */
	CHECK(sched_test_switch_count == switches_before);
	CHECK(sched_current() == longname);
	sched_set_preempt(true);
	sched_tick();                           /* preempt on: the tick yields */
	CHECK(sched_test_switch_count == switches_before + 1);
	CHECK(sched_current() == boot);
	CHECK(sched_ready_count() == 2);        /* a, longname */

	/* ---- tick accounting ---- */
	sched_set_preempt(false);               /* keep the tick from switching under us */
	struct cpu *cpu = sched_cpu();
	struct thread *cur = sched_current();
	uint64_t ticks_before = cpu->ticks, mine = cur->ticks;
	sched_tick();
	CHECK(cpu->ticks == ticks_before + 1);
	CHECK(cur->ticks == mine + 1);
	CHECK(sched_current() == cur);

	/* ---- with nothing left to run, the CPU falls back to the idle thread ---- */
	unsigned idle_switches = sched_test_switch_count;
	for (int i = 0; i < 8 && sched_current() != cpu->idle; i++) {
		struct thread *me = sched_current();
		sched_block();                  /* me parks; the head of the queue runs */
		CHECK(sched_current() != me);
	}
	CHECK(sched_current() == cpu->idle);
	CHECK(sched_ready_count() == 0);
	CHECK(sched_test_switch_count > idle_switches);
	CHECK(a->state == THREAD_BLOCKED && longname->state == THREAD_BLOCKED);
	CHECK(boot->state == THREAD_BLOCKED);
	CHECK(cpu->idle->state == THREAD_RUNNING);

	/* ---- waking one of them brings the CPU back out of idle ---- */
	sched_wake(a);
	CHECK(a->state == THREAD_READY);
	CHECK(sched_ready_count() == 1);
	sched_set_preempt(true);
	sched_tick();
	CHECK(sched_current() == a);
	CHECK(cpu->idle->state == THREAD_READY);

	/* ---- the 0.4.0-m4 boot failure, reproduced -----------------------------------
	 *
	 * The self-test timed the pair from the boot thread while it spun in a busy loop. A
	 * spinning thread stays in the run queue, so the round-robin order became ping-a,
	 * ping-b, boot and the pair could only advance once per timer tick: the boot log showed
	 * 120 yields and 144 switches in one second, 8.6 ms per yield. Re-initialise the
	 * scheduler to model a fresh boot, then replay both designs. */
	sched_init();
	boot = sched_current();
	CHECK_STR(boot->name, "boot");
	sched_test_switch_count = 0;
	sched_set_preempt(true);
	struct thread *w1 = thread_create("ping-a", dummy, NULL);
	struct thread *w2 = thread_create("ping-b", dummy, NULL);
	CHECK(w1 != NULL && w2 != NULL);
	CHECK(sched_ready_count() == 2);
	sched_start();

	/* Spinning measurer: one tick buys exactly one round, three switches and two yields. */
	unsigned sw = sched_test_switch_count;
	sched_tick();                            /* the tick takes the CPU away from boot */
	CHECK(sched_current() == w1);
	sched_yield();                           /* w1 -> w2 */
	CHECK(sched_current() == w2);
	sched_yield();                           /* w2 -> boot */
	CHECK(sched_current() == boot);
	CHECK(sched_test_switch_count == sw + 3);
	CHECK(sched_ready_count() == 2);

	/* Sleeping measurer: the pair runs head to head and needs no tick at all. */
	sched_set_preempt(false);
	uint64_t ticks_at_block = sched_cpu()->ticks;
	sw = sched_test_switch_count;
	boot->wake_at_ns = 5000000;
	sched_block();                           /* boot leaves the queue */
	CHECK(boot->state == THREAD_BLOCKED);
	CHECK(sched_current() != boot);
	for (int i = 0; i < 6; i++) {
		sched_yield();
		CHECK(sched_current() != boot);
	}
	CHECK(sched_test_switch_count == sw + 7);
	CHECK(sched_cpu()->ticks == ticks_at_block);   /* not one tick was needed */
	CHECK(sched_ready_count() == 1);               /* only the other worker */
	sched_wake(boot);                              /* a worker finishing wakes the measurer */
	CHECK(boot->state == THREAD_READY);
	CHECK(boot->wake_at_ns == 0);
	CHECK(sched_ready_count() == 2);

	/* ---- a wake that arrives while the thread is still running is not lost ---- */
	struct thread *cur2 = sched_current();
	CHECK(cur2 != NULL && cur2 != boot);
	sched_wake(cur2);                        /* it is RUNNING, so nothing can be queued */
	CHECK(cur2->wake_pending == 1);
	CHECK(cur2->state == THREAD_RUNNING);
	unsigned sw_before = sched_test_switch_count;
	sched_block();                           /* must return at once, without switching away */
	CHECK(sched_test_switch_count == sw_before);
	CHECK(cur2->wake_pending == 0);
	CHECK(cur2->state == THREAD_RUNNING);
	CHECK(sched_current() == cur2);

	TEST_DONE();
}
