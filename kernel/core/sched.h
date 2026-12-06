/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Threads and the scheduler (Milestone 3).
 *
 * Design, in the manifesto's terms: a tiny kernel with short paths, per-CPU state and no
 * global lock on the switch. One CPU runs today; the structures are already per-CPU so SMP
 * is a matter of starting the other CPUs with their own `struct cpu`, not a rewrite.
 *
 *   struct cpu     one per CPU: current thread, idle thread, run queue, counters
 *   struct thread  saved kernel stack pointer + state + which cup it belongs to
 *
 * The run queue is an intrusive singly-linked list with head and tail, so enqueue and
 * dequeue are O(1) and a thread lives in at most one queue at a time. Switching saves the
 * callee-saved registers and the stack pointer only; everything else is already on the
 * thread's own kernel stack.
 *
 * A user thread has a kernel stack of its own: interrupts and syscalls from ring 3 land on
 * it (TSS rsp0 is updated on every switch), so a Cup can never run on another Cup's stack.
 */
#ifndef CORE_SCHED_H
#define CORE_SCHED_H
#include <emberix/types.h>

#define SCHED_MAX_CPUS   8
#define SCHED_MAX_THREADS 64          /* the run queue can never be longer than this */
#define SCHED_NAME_MAX   16
#define SCHED_KSTACK_ORDER 2          /* 4 pages = 16 KiB per thread */

enum thread_state { THREAD_UNUSED = 0, THREAD_READY, THREAD_RUNNING, THREAD_BLOCKED, THREAD_DEAD };
enum thread_kind { THREAD_KERNEL = 0, THREAD_USER = 1 };

struct cup;

struct thread {
	uint64_t rsp;                 /* kernel stack pointer while switched out */
	uint64_t kstack_top;          /* top of the kernel stack: TSS rsp0, syscall stack */
	struct thread *next;          /* run-queue link */
	struct cup *cup;              /* NULL for a kernel thread */
	uint64_t wake_at_ns;          /* 0 = not sleeping */
	uint64_t rflags;              /* RFLAGS saved when this thread was switched out */
	uint8_t wake_pending;         /* a wake arrived while this thread was still running */
	uint64_t switches, ticks;
	uint32_t id;
	uint8_t state, kind;
	void (*fn)(void *);           /* entry point for a new thread */
	void *arg;
	struct thread *all_next;      /* every thread ever created, for the tick to walk */
	char name[SCHED_NAME_MAX];
};

struct cpu {
	struct thread *current;
	struct thread *idle;
	struct thread *runq_head, *runq_tail;
	uint32_t runq_len;
	uint32_t online;
	uint64_t ticks, switches;
	uint8_t apic_id;
} __aligned(64);

void sched_init(void);
/* Enables interrupts and hands the CPU over to the scheduler; the calling thread keeps running. */
void sched_start(void);
/* Creates a kernel thread that starts in `fn(arg)` on its own kernel stack. */
struct thread *thread_create(const char *name, void (*fn)(void *), void *arg);
/* Creates an empty thread record with a kernel stack; the caller sets kind/cup and starts it. */
struct thread *thread_create_raw(const char *name, uint8_t kind);
/* Marks a thread runnable (no-op if it is already ready or running). */
void sched_ready(struct thread *t);
void sched_block(void);
void sched_wake(struct thread *t);
/* Blocks the calling thread until `ns` has passed. The timer tick wakes it. */
void sched_sleep_ns(uint64_t ns);
/* Hands the CPU to the next ready thread. Safe from a thread and from an interrupt. */
void sched_yield(void);
/* Timer tick: accounting, sleeping threads, and preemption. */
void sched_tick(void);
void sched_exit_current(void) __noreturn;
struct thread *sched_current(void);
struct cpu *sched_cpu(void);
uint32_t sched_ready_count(void);
uint64_t sched_switch_count(void);
void sched_set_preempt(bool on);
bool sched_preempt(void);

/* Called by the switch code when the CPU changes threads (TSS rsp0, syscall stack, CR3). */
void sched_on_switch(struct thread *prev, struct thread *next);
/* arch/x86_64/switch.S: saves the callee-saved registers, then switches stacks. */
void switch_context(uint64_t *save_rsp, uint64_t new_rsp);

#endif
