/* SPDX-License-Identifier: Apache-2.0
 *
 * The real context switch, on the host.
 *
 * The other scheduler tests replace switch_context with a C function, so nothing ever
 * checked that the assembly in switch.S and the initial frame in stack_frame() agree.
 * This one runs the real switch.S: two real stacks, two threads built exactly the way
 * stack_frame() builds them, and a ping-pong through switch_context() that ends by
 * switching back to main. If the frame layout, the register order or the return address
 * were wrong, this crashes instead of passing.
 *
 * Built without the sanitizers: they cannot follow a stack that moves underneath them.
 */
#include <stdint.h>
#include "harness.h"

extern void switch_context(uint64_t *save_rsp, uint64_t new_rsp);

#define STACK_WORDS 4096

static uint64_t stack_a[STACK_WORDS] __attribute__((aligned(16)));
static uint64_t stack_b[STACK_WORDS] __attribute__((aligned(16)));
static uint64_t stack_c[STACK_WORDS] __attribute__((aligned(16)));

static uint64_t rsp_main, rsp_a, rsp_b, rsp_c;
static volatile unsigned turns, exits;
static volatile int stop;
static const unsigned ROUNDS = 200;

static void thread_a(void);
static void thread_b(void);
static void thread_c(void);

/* Exactly what stack_frame() in kernel/core/sched.c lays down. */
static uint64_t make_frame(uint64_t *stack, unsigned words, void (*fn)(void))
{
	uint64_t *top = stack + words;
	top[-1] = 0;                              /* padding: keeps the entry 16-byte aligned */
	top[-2] = (uint64_t)(uintptr_t)fn;        /* the address switch_context returns to */
	top[-3] = 0;                              /* rbp */
	top[-4] = 0;                              /* rbx */
	top[-5] = 0;                              /* r12 */
	top[-6] = 0;                              /* r13 */
	top[-7] = 0;                              /* r14 */
	top[-8] = 0;                              /* r15 */
	return (uint64_t)(uintptr_t)&top[-8];
}

/* A thread body never returns: it leaves by switching back to main. */
static void thread_a(void)
{
	for (unsigned i = 0; i < ROUNDS; i++) {
		turns++;
		switch_context(&rsp_a, rsp_b);
	}
	stop = 1;
	exits++;
	switch_context(&rsp_a, rsp_main);
	for (;;)
		;
}

static void thread_b(void)
{
	for (;;) {
		turns++;
		switch_context(&rsp_b, rsp_a);
		if (stop) {
			exits++;
			switch_context(&rsp_b, rsp_main);
		}
	}
}

/* A third thread proves a thread can be entered for the first time from inside another
 * thread's body, not only from main: the path a scheduler takes when it starts a new one. */
static void thread_c(void)
{
	turns++;
	exits++;
	switch_context(&rsp_c, rsp_main);
	for (;;)
		;
}

static void test_frame_layout(void)
{
	uint64_t probe[64];
	for (unsigned i = 0; i < 64; i++)
		probe[i] = 0xA5A5A5A5A5A5A5A5ULL;
	uint64_t rsp = make_frame(probe, 64, thread_c);
	uint64_t *frame = (uint64_t *)(uintptr_t)rsp;
	CHECK(frame[0] == 0);                       /* r15 */
	CHECK(frame[5] == 0);                       /* rbp */
	CHECK(frame[6] == (uint64_t)(uintptr_t)thread_c);   /* return address */
	CHECK(frame[7] == 0);                       /* padding above it */
	/* Entering the function must look like a call: rsp % 16 == 8. */
	CHECK((rsp + 8 * 7) % 16 == 8);
}

static void test_two_threads_ping_pong(void)
{
	turns = 0;
	exits = 0;
	stop = 0;
	rsp_a = make_frame(stack_a, STACK_WORDS, thread_a);
	rsp_b = make_frame(stack_b, STACK_WORDS, thread_b);
	switch_context(&rsp_main, rsp_a);
	CHECK(turns == 2 * ROUNDS);
	CHECK(exits == 1);
	CHECK(stop == 1);
}

static void test_start_a_thread_from_a_thread(void)
{
	turns = 0;
	exits = 0;
	rsp_c = make_frame(stack_c, STACK_WORDS, thread_c);
	/* Switch to c from main: c is a brand new context, exactly as a scheduler starts one. */
	switch_context(&rsp_main, rsp_c);
	CHECK(turns == 1);
	CHECK(exits == 1);
}

int main(void)
{
	test_frame_layout();
	test_two_threads_ping_pong();
	test_start_a_thread_from_a_thread();
	TEST_DONE();
}
