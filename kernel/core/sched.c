/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The scheduler. One CPU runs today; every structure here is per-CPU and the switch path
 * takes no lock, so bringing up a second CPU means giving it its own `struct cpu` and a
 * GS base that points at it, not rewriting this file.
 */
#include <kernel.h>
#include "../mm/pmm.h"
#include "../mm/heap.h"
#include "../time/eclock.h"
#include "sched.h"

#ifndef HOST_TEST
void tss_set_rsp0(uint64_t rsp0);              /* arch/x86_64/gdt.c */
#include "../arch/x86_64/syscall.h"
void cup_switch_space(struct thread *next);    /* core/cup.c */
#endif

/* ---------------------------------------------------------------- interrupt masking
 *
 * The run queue and the switch itself are only touched with interrupts masked.
 *
 * 0.4.1-m4 panicked on real hardware right after the first scheduler line: a #PF with
 * cr2 = 0 and a fetch at rip 0, i.e. a `ret` that popped a zero. The switch ran with
 * interrupts enabled, so a timer tick could land between `c->current = next` and the
 * `mov %rsi,%rsp` that actually changes stacks. That tick runs schedule() again, sees the
 * thread that has not started running yet as current, queues it and may switch to a third
 * thread: two live contexts end up sharing one stack, and whichever resumes next pops
 * whatever the other one left behind - including a zeroed return address.
 *
 * Masking around the whole critical section (state changes, queue edits, and the stack
 * switch) makes the switch atomic. Each thread's own RFLAGS is saved with its frame and
 * restored when it is switched back in, so nothing is left running with interrupts off.
 */
#ifndef HOST_TEST
static inline uint64_t irq_save(void)
{
	uint64_t flags;
	__asm__ volatile("pushfq; popq %0; cli" : "=r"(flags) :: "memory");
	return flags;
}
static inline void irq_restore(uint64_t flags)
{
	__asm__ volatile("pushq %0; popfq" :: "r"(flags) : "memory");
}
#else
static uint64_t irq_save(void) { return 1; }
static void irq_restore(uint64_t flags) { (void)flags; }
#endif

static void thread_trampoline(void);

static struct cpu cpus[SCHED_MAX_CPUS];
static struct thread *all_threads;
static uint32_t next_id = 1;
static bool preempt = true;
static bool started;

/* ---------------------------------------------------------------- per-CPU */
struct cpu *sched_cpu(void)
{
	/* One CPU today. SMP: read the per-CPU pointer from GS, set at AP bring-up. */
	return &cpus[0];
}

struct thread *sched_current(void) { return cpus[0].current; }
uint32_t sched_ready_count(void) { return cpus[0].runq_len; }
uint64_t sched_switch_count(void) { return cpus[0].switches; }
void sched_set_preempt(bool on) { preempt = on; }
bool sched_preempt(void) { return preempt; }

/* ---------------------------------------------------------------- run queue */
static void runq_push(struct thread *t)
{
	struct cpu *c = sched_cpu();
	t->next = NULL;
	if (c->runq_tail)
		c->runq_tail->next = t;
	else
		c->runq_head = t;
	c->runq_tail = t;
	c->runq_len++;
}

static struct thread *runq_pop(void)
{
	struct cpu *c = sched_cpu();
	struct thread *t = c->runq_head;
	if (!t)
		return NULL;
	c->runq_head = t->next;
	if (!c->runq_head)
		c->runq_tail = NULL;
	t->next = NULL;
	c->runq_len--;
	return t;
}

static bool runq_remove(struct thread *t)
{
	struct cpu *c = sched_cpu();
	struct thread *prev = NULL, *cur = c->runq_head;
	while (cur && cur != t) {
		prev = cur;
		cur = cur->next;
	}
	if (!cur)
		return false;
	if (prev)
		prev->next = cur->next;
	else
		c->runq_head = cur->next;
	if (c->runq_tail == cur)
		c->runq_tail = prev;
	cur->next = NULL;
	c->runq_len--;
	return true;
}

/* ---------------------------------------------------------------- threads */
static void stack_frame(struct thread *t, uint64_t stack_top, void (*fn)(void *), void *arg)
{
	/* The switch pops six callee-saved registers and then `ret`s into the entry point,
	 * so the new stack is laid out the way switch_context expects to find it. */
	uint64_t *top = (uint64_t *)(uintptr_t)stack_top;
	t->fn = fn;
	t->arg = arg;
	/* Ascending from rsp: r15, r14, r13, r12, rbx, rbp, then the return address. After
	 * `ret`, rsp is 8 mod 16, which is what the C ABI expects at a function entry. */
	top[-1] = 0;                              /* padding, keeps the frame 16-byte aligned */
	top[-2] = (uint64_t)(uintptr_t)thread_trampoline;
	top[-3] = 0;                              /* rbp  */
	top[-4] = 0;                              /* rbx  */
	top[-5] = 0;                              /* r12  */
	top[-6] = 0;                              /* r13  */
	top[-7] = 0;                              /* r14  */
	top[-8] = 0;                              /* r15  */
	t->rsp = (uint64_t)(uintptr_t)&top[-8];
	t->kstack_top = stack_top;
}

static struct thread *thread_alloc(const char *name, uint8_t kind, void (*fn)(void *), void *arg)
{
	struct thread *t = kmalloc(sizeof(*t));
	if (!t)
		return NULL;
	memset(t, 0, sizeof(*t));
	uint64_t phys = pmm_alloc_zero(SCHED_KSTACK_ORDER);
	if (!phys) {
		kfree(t);
		return NULL;
	}
	uint64_t top = (uint64_t)(uintptr_t)pmm_p2v(phys) + (PAGE_SIZE << SCHED_KSTACK_ORDER);
	t->id = next_id++;
	t->kind = kind;
	t->state = THREAD_UNUSED;
	t->cup = NULL;
	stack_frame(t, top, fn, arg);
	size_t i = 0;
	for (; name && name[i] && i + 1 < SCHED_NAME_MAX; i++)
		t->name[i] = name[i];
	t->name[i] = '\0';
	t->all_next = all_threads;
	all_threads = t;
	return t;
}

struct thread *thread_create_raw(const char *name, uint8_t kind)
{
	return thread_alloc(name, kind, NULL, NULL);
}

void sched_ready(struct thread *t)
{
	if (!t || t->state == THREAD_READY || t->state == THREAD_RUNNING || t->state == THREAD_DEAD)
		return;
	uint64_t flags = irq_save();
	t->state = THREAD_READY;
	runq_push(t);
	irq_restore(flags);
}

void sched_block(void)
{
	struct cpu *c = sched_cpu();
	if (!started || !c->current)
		return;
	/* A wake that arrived while this thread was still running must not be lost: that is the
	 * classic lost wakeup, and it would leave the thread asleep with nothing left to wake it.
	 * sched_wake records it in wake_pending, and the block is then a no-op. */
	if (c->current->wake_pending) {
		c->current->wake_pending = 0;
		return;
	}
	uint64_t flags = irq_save();
	c->current->state = THREAD_BLOCKED;
	runq_remove(c->current);
	sched_yield();                  /* schedule() saves and restores the flags itself */
	irq_restore(flags);
}

/*
 * Sleep: the thread leaves the run queue with a deadline and the tick puts it back. This is what a
 * program that waits for the person costs - nothing - instead of a spin that burns the CPU the
 * desktop is drawing with.
 */
void sched_sleep_ns(uint64_t ns)
{
	struct cpu *c = sched_cpu();
	if (!started || !c->current || ns == 0)
		return;
	uint64_t flags = irq_save();
	c->current->wake_at_ns = eclock_monotonic_ns() + ns;
	c->current->state = THREAD_BLOCKED;
	runq_remove(c->current);
	sched_yield();
	irq_restore(flags);
}

void sched_wake(struct thread *t)
{
	if (!t || t->state == THREAD_DEAD)
		return;
	uint64_t flags = irq_save();
	t->wake_at_ns = 0;
	if (t->state == THREAD_RUNNING)
		t->wake_pending = 1;      /* it is on a CPU: remember the wake for its next block */
	else
		sched_ready(t);
	irq_restore(flags);
}

#ifndef HOST_TEST
static void switch_to(struct thread *prev, struct thread *next)
{
	sched_on_switch(prev, next);
	switch_context(&prev->rsp, next->rsp);
}
#else
/* The host test supplies this: it records the switch instead of changing stacks. */
void sched_test_switch(struct thread *prev, struct thread *next);
static void switch_to(struct thread *prev, struct thread *next)
{
	sched_on_switch(prev, next);
	sched_test_switch(prev, next);
}
#endif

void sched_on_switch(struct thread *prev, struct thread *next)
{
	(void)prev;
	(void)next;
#ifndef HOST_TEST
	tss_set_rsp0(next->kstack_top);           /* interrupts from ring 3 land here */
	syscall_set_kernel_stack(next->kstack_top);
	cup_switch_space(next);                   /* a Cup runs in its own page tables */
#endif
}

static void schedule(void)
{
	struct cpu *c = sched_cpu();
	if (!started)
		return;
	uint64_t flags = irq_save();      /* nothing below may be preempted */
	struct thread *prev = c->current;
	if (!prev) {                      /* no stack to save the outgoing context in */
		irq_restore(flags);
		return;
	}
	if (prev->state == THREAD_RUNNING) {
		prev->state = THREAD_READY;
		runq_push(prev);
	}
	struct thread *next = runq_pop();
	if (!next)
		next = c->idle;
	if (!next) {
		prev->state = THREAD_RUNNING;
		irq_restore(flags);
		return;
	}
#ifndef HOST_TEST
	if (!next->rsp)                   /* a corrupt state: say so, do not fault at 0 */
		kpanic("scheduler: switching to thread %u (%s) with no saved stack",
		       next->id, next->name);
#endif
	next->state = THREAD_RUNNING;
	next->wake_pending = 0;           /* a wake recorded before it was scheduled is moot */
	c->current = next;
	if (next == prev) {
		irq_restore(flags);
		return;
	}
	c->switches++;
	next->switches++;
	prev->rflags = flags;             /* restored on the line below when prev runs again */
	switch_to(prev, next);
	/* Back on this thread's stack, with this thread's own interrupt state. */
	irq_restore(prev->rflags);
}

void sched_yield(void)
{
	if (!started)
		return;
	schedule();
}

#ifndef HOST_TEST
/* Cheap invariant check, run from the tick (interrupts masked, at most a handful of
 * threads). A corrupt run queue is reported here with the numbers, instead of turning into
 * a jump to 0 three instructions later. */
static void sched_verify(void)
{
	struct cpu *c = sched_cpu();
	uint32_t n = 0;
	struct thread *prev = NULL;
	for (struct thread *t = c->runq_head; t; t = t->next) {
		if (t == c->current)
			kpanic("scheduler: the running thread is also in the run queue");
		if (t == prev)
			kpanic("scheduler: the run queue links back on itself");
		if (t->state != THREAD_READY)
			kpanic("scheduler: queued thread %u (%s) is in state %u, not READY",
			       t->id, t->name, (unsigned)t->state);
		if (++n > SCHED_MAX_THREADS)
			kpanic("scheduler: the run queue is longer than the thread limit");
		prev = t;
	}
	if (n != c->runq_len)
		kpanic("scheduler: runq_len says %u, the queue holds %u", c->runq_len, n);
	if ((c->runq_head == NULL) != (c->runq_tail == NULL))
		kpanic("scheduler: the run queue head and tail disagree");
}
#endif

void sched_tick(void)
{
	struct cpu *c = sched_cpu();
	c->ticks++;
	if (c->current && c->current->state == THREAD_RUNNING)
		c->current->ticks++;

	if (!started)
		return;

	/* Wake anything whose deadline has passed. Few threads, so a walk is cheap and needs
	 * no second list; a sleeper queue arrives with blocking I/O. */
	uint64_t now = eclock_monotonic_ns();
	for (struct thread *t = all_threads; t; t = t->all_next)
		if (t->state == THREAD_BLOCKED && t->wake_at_ns && now >= t->wake_at_ns) {
			t->wake_at_ns = 0;
			sched_ready(t);
		}

#ifndef HOST_TEST
	sched_verify();
#endif
	if (preempt && c->runq_len > 0 && c->current && c->current->state == THREAD_RUNNING)
		schedule();
}

void sched_exit_current(void)
{
	struct cpu *c = sched_cpu();
	uint64_t flags = irq_save();
	struct thread *t = c->current;
	if (t)
		t->state = THREAD_DEAD;
	runq_remove(t);
	c->current = NULL;
	for (;;) {
		struct thread *next = runq_pop();
		if (!next)
			next = c->idle;
		if (!next) {
			/* Nothing left at all: idle forever with interrupts on. */
			irq_restore(flags);
			__asm__ volatile("sti; hlt");
			flags = irq_save();
			continue;
		}
#ifndef HOST_TEST
		if (!next->rsp)
			kpanic("scheduler: exiting to thread %u (%s) with no saved stack",
			       next->id, next->name);
#endif
		next->state = THREAD_RUNNING;
		next->wake_pending = 0;
		c->current = next;
		if (!t)
			kpanic("scheduler: exiting with no current thread");
		t->rflags = flags;
		switch_to(t, next);
		/* Only reached if a dead thread is ever resumed: start the loop again. */
		flags = irq_save();
	}
}

/* ---------------------------------------------------------------- boot */
static void idle_main(void *arg)
{
	(void)arg;
	for (;;) {
		__asm__ volatile("sti; hlt");
		if (sched_cpu()->runq_len)
			sched_yield();
	}
}

static void thread_trampoline(void)
{
#ifndef HOST_TEST
	/* A new thread is entered from the middle of a switch, which runs with interrupts
	 * masked. Its own state is "running", so interrupts go back on here. */
	__asm__ volatile("sti" : : : "memory");
#endif
	struct thread *t = sched_cpu()->current;
	if (!t || !t->fn) {
		kpanic("scheduler: a thread started without an entry point");
	}
	void (*fn)(void *) = t->fn;
	void *arg = t->arg;
	t->fn = NULL;
	fn(arg);
	/* A kernel thread that returns ends here, like a process exiting. */
	sched_exit_current();
}

void sched_init(void)
{
	memset(cpus, 0, sizeof(cpus));
	cpus[0].online = 1;
	cpus[0].apic_id = 0;
	started = false;

	/* The boot context becomes thread 0: it is already running on the boot stack. */
	struct thread *boot = kmalloc(sizeof(*boot));
	if (!boot)
		kpanic("scheduler: no memory for the boot thread");
	memset(boot, 0, sizeof(*boot));
	boot->id = next_id++;
	boot->state = THREAD_RUNNING;
	boot->kind = THREAD_KERNEL;
	boot->kstack_top = 0;                     /* filled in by the first switch out */
	for (size_t i = 0; i < 5; i++)
		boot->name[i] = "boot"[i];
	boot->all_next = all_threads;
	all_threads = boot;
	cpus[0].current = boot;

	cpus[0].idle = thread_alloc("idle", THREAD_KERNEL, idle_main, NULL);
	if (!cpus[0].idle)
		kpanic("scheduler: no memory for the idle thread");
	cpus[0].idle->state = THREAD_READY;       /* never queued: it is the fallback */
}

void sched_start(void)
{
	started = true;
#ifndef HOST_TEST
	/* The boot thread is already running on the boot stack, so its stack top is wherever
	 * that stack is now. TSS rsp0 is loaded from this on every switch; a zero would be a
	 * landmine for anything that reaches ring 3 on this thread. The boot thread never does
	 * (a Cup runs on its own thread), but a real value costs nothing. */
	if (cpus[0].current && !cpus[0].current->kstack_top) {
		uint64_t rsp;
		__asm__ volatile("movq %%rsp, %0" : "=r"(rsp));
		cpus[0].current->kstack_top = rsp;
	}
	__asm__ volatile("sti" : : : "memory");
#endif
}

struct thread *thread_create(const char *name, void (*fn)(void *), void *arg)
{
	struct thread *t = thread_alloc(name, THREAD_KERNEL, fn, arg);
	if (t)
		sched_ready(t);
	return t;
}
