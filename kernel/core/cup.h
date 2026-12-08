/* SPDX-License-Identifier: Apache-2.0 */
/*
 * A Cup: one isolated place for one app to run (Milestone 4, first cut).
 *
 * What is enforced here today:
 *   - its own page tables: kernel memory stays supervisor-only, the app's pages are user
 *     pages with W^X (never writable and executable at the same time)
 *   - its own kernel stack, so interrupts and syscalls from ring 3 never run on another
 *     Cup's stack
 *   - a user-memory check on every pointer an app passes in (copy_from_user discipline)
 *   - a capability bitmap: a Spark call whose capability the Cup was not granted returns
 *     PROHIBITED, whatever the app asks
 *   - a Shape route table and an API map: a foreign call is denied, routed or synthesized
 *
 * What is NOT here yet, and the docs say so: no scheduler time limits, no per-Cup memory
 * quota, no separate filesystem namespace, no more than one Cup at a time.
 */
#ifndef CORE_CUP_H
#define CORE_CUP_H
#include <emberix/types.h>
#include <emberix/spark.h>
#include "../mm/vmm.h"
#include "../route/route.h"
#include "../route/apimap.h"
#include "sched.h"
#include "cup_mem.h"
#include "msgq.h"

#define CUP_NAME_MAX   24
#define CUP_MAX_RANGES 16
/* 512 GiB: the second PML4 slot, which the kernel identity map never touches (it stops at
 * 64 GiB). A Cup's user pages therefore hang off a PML4 entry of their own, created with U=1,
 * instead of sharing slot 0 with the identity map and inheriting its U=0. That was the
 * 0.4.3-m4 #PF: the page was present, but the walk hit a U=0 PML4 entry on the way to it. */
/* The highest address a 32-bit program can name. Its pages have to live below this, which is
 * where the kernel's identity map lives too - the private walk in vmm_map_private is what lets
 * both exist at once. */
#define USER32_LIMIT   0x0000000100000000ULL
#define USER_BASE      0x0000008000000000ULL
#define USER_STACK_TOP (USER_BASE + 0x00100000ULL) /* 1 MiB into the Cup's space */


struct cup {
	uint32_t id;
	char name[CUP_NAME_MAX + 1];
	struct vmm_space space;
	const struct route_table *routes;
	const struct apimap *api;
	uint32_t caps;                        /* bit per enum spark_cap */
	struct thread *thread;
	uint64_t entry, stack_top;
	bool exited;                          /* the program left through cup_exit */
	bool kill_pending;                    /* the kernel has been asked to end this Cup */
	bool faulted;                         /* it left through cup_kill instead */
	int64_t exit_code;                    /* what ExitProcess (or the ELF's exit) was given */
	uint64_t calls, routed, synthesized, denied;
	struct msgq msgs;                     /* the window messages waiting for this program */
	bool user32;                          /* a 32-bit program: pages below 4 GiB */
	bool waiting_msg;                     /* a thread is blocked in cup_wait_msg */
	struct cup_range range[CUP_MAX_RANGES];
	unsigned ranges;
	/* One page of the program's own memory it did not ask for, for values the kernel has to hand
	 * back as a pointer: glGetString's strings are the first user (see kernel/gpu/glapi.c). */
	uint64_t scratch;
	uint32_t scratch_used;                /* bytes of the scratch page already handed out */
	uint64_t cmdline_a, cmdline_w;        /* the process's own command lines, once built */
	uint64_t heap_meta, heap_base;        /* the heap's bookkeeping page and its blocks */
	uint32_t heap_size;
	uint64_t image_base;                  /* where a PE image was mapped, for the boot log */
	uint64_t gate_va;                     /* the Win32 gate's entry page, read-only and executable */
	uint32_t gate_slots;                  /* fixed-stride entries it holds, one per import */
};

/* Makes an empty Cup with its own page tables (the kernel mapping is shared, read-only to apps). */
bool cup_create(struct cup *c, const char *name, const struct route_table *routes,
		const struct apimap *api, uint32_t caps);
/* Loads a static ET_EXEC ELF into the Cup and maps its stack. False + reason on any problem. */
bool cup_load(struct cup *c, const void *blob, size_t size, const char **err);
/*
 * Loads a PE image the way Windows maps one: at USER_BASE, its pages user accessible with W^X,
 * its base relocations applied and every imported function turned into a `syscall` thunk. The
 * stack is mapped the same way the ELF path maps it, so a Cup does not care which kind of
 * program it is running. False + reason on any problem; nothing is left mapped on failure.
 */
bool cup_load_pe(struct cup *c, const void *blob, size_t size, const char **err);

/* Map part of a file into a Cup's space, filling each page from the file through pmm_p2v. */
bool cup_map_file_range(struct cup *c, int node, uint64_t va, size_t len, const char **err);

/* The same, for a 32-bit program: below 4 GiB, where the kernel's identity map also lives, so
 * every table on the way down is a private copy. Refuses, by name, a range that does not fit. */
bool cup_map_file_range_low(struct cup *c, int node, uint64_t va, size_t len, const char **err);
/*
 * The pages a file range covers, mapped at va with the flags the caller names, starting at file
 * offset foff. No range record is kept: an image's sections do not share one permission, so the
 * caller records one range over the whole image with cup_add_range once every section is in.
 */
bool cup_map_file_at(struct cup *c, int node, uint64_t va, size_t foff, size_t len,
                     uint64_t flags, const char **err);
/* Record a range the Cup's pages cover. False when the Cup has no room left to record it. */
bool cup_add_range(struct cup *c, uint64_t start, uint64_t end, uint64_t flags);
/* Put a 32-bit Cup's gate page below 4 GiB, where a 32-bit program can call it. */
bool cup_place_gate32(struct cup *c, const char **err);
/* Creates the thread, enters ring 3 on it, and returns: the caller keeps running while the
 * program does. The desktop uses this so a .exe does not freeze it. */
void cup_start(struct cup *c);
/* True while the Cup's thread is alive (it has neither exited nor faulted). */
bool cup_running(const struct cup *c);
uint64_t cup_scratch_put(struct cup *c, const void *src, size_t len, size_t align);
/* The heap a Cup's program allocates from: bookkeeping in a page it cannot write, blocks below.
 * `top` is where the heap ends; the meta page is the page under it. */
bool cup_heap_setup(struct cup *c, uint64_t top, const char **err);
uint64_t cup_heap_alloc(struct cup *c, size_t n, bool zero);
bool cup_heap_free(struct cup *c, uint64_t va);
size_t cup_heap_size_of(struct cup *c, uint64_t va);
uint32_t cup_heap_refused(struct cup *c);
/* Creates the thread and enters ring 3 on it. Does not return until the Cup exits. */
void cup_run(struct cup *c);
void cup_wait(struct cup *c);
/* Adds a message to the Cup's queue and wakes it if it is waiting for one. False when the queue
 * is full, which is a program's bug and is reported by the caller, not swallowed. */
bool cup_post(struct cup *c, const struct msg *m);
/* Blocks until there is a message. False when the Cup is going away instead. */
bool cup_wait_msg(struct cup *c, struct msg *out);
/* The Cup with this id, or NULL. One Cup runs at a time, so this is a comparison, not a search. */
struct cup *cup_by_id(uint32_t id);
/* Called from Spark cup.exit: ends this Cup's thread and never returns. */
void cup_exit(int64_t code) __noreturn;

/* A fault taken in ring 3 (page fault, general protection, invalid opcode, ...): print what
 * happened, drop the Cup, wake whoever waits for it, and leave this thread. Does not return,
 * so the kernel keeps running with one Cup fewer instead of panicking. */
void cup_kill(unsigned vector, uint64_t error, uint64_t rip, uint64_t cr2, uint64_t rsp,
              uint64_t cs) __noreturn;
/* The CS of the last fault: 0x1b is a 32-bit program, 0x2b a 64-bit one. */
uint64_t cup_last_fault_cs(void);

/* Ending a Cup that will not stop by itself. The request only sets a flag: the scheduler owns the
 * thing that runs a Cup, so it owns the thing that ends one, and the flag is honoured on the next
 * interrupt - which is the Cup's own thread context, the same place a fault ends it. Nothing here
 * asks the program to cooperate. */
#define CUP_KILLED (-2)
bool cup_request_kill(uint32_t id);
bool cup_kill_pending(void);
void cup_kill_deliberate(void) __noreturn;
/* The id of the Cup that is running, or 0. */
uint32_t cup_live_id(void);
/* What the last ring 3 fault was, so a smoke line can say it instead of only that one happened. */
void cup_last_fault(uint32_t *vector, uint64_t *error, uint64_t *rip, uint64_t *cr2);
struct cup *cup_current(void);
void cup_set_current(struct cup *c);
/* The scratch page: a writable page in this Cup's own space, or 0 when there is none. */
uint64_t cup_scratch(const struct cup *c);
/* True when [ptr, ptr+len) lies entirely inside one of the Cup's user ranges. */
bool cup_user_ok(const struct cup *c, uint64_t ptr, uint64_t len);
/* Copies from user memory into a kernel buffer; false if the range is not the Cup's. */
bool cup_copy_in(const struct cup *c, void *dst, uint64_t src, size_t len);
/* Copies to user memory; false if the range is not the Cup's. */
bool cup_copy_out(const struct cup *c, uint64_t dst, const void *src, size_t len);
/* True when the Cup holds the capability a Spark call needs. */
bool cup_has_cap(const struct cup *c, uint8_t cap);
uint32_t cup_cap_bit(uint8_t cap);

#endif
