# Threads and the scheduler

Milestone 3. One CPU runs today; every structure here is per-CPU already, so the second
CPU is a start-up job rather than a rewrite.

## The two structures

```c
struct cpu     current thread, idle thread, run-queue head/tail, counters, APIC id
struct thread  saved rsp, kernel-stack top, state, kind, cup, wake deadline, counters
```

`struct cpu` is 64-byte aligned so two CPUs never share a cache line once there are two.
`struct thread` holds only what the switch itself needs plus bookkeeping the tick reads.

## The run queue

An intrusive singly-linked list with head and tail: `push` is O(1), `pop` is O(1), and a
thread is in at most one queue because the queue link is the thread's own `next` field.
There is no priority and no time slicing within a tick, which is deliberate for the first
cut: the manifesto's promise is a short path, not a fair-share policy. Adding priority
means a second queue per level and a bitmap of non-empty levels; the switch path does not
change.

A blocked thread leaves the queue. `sched_wake` puts it back at the tail, so a woken
thread never jumps ahead of work that was already waiting.

## A new thread's stack

`thread_create` takes 4 pages (16 KiB) from the physical allocator for a kernel stack and
writes a frame the switch code can pop:

```
rsp -> r15 r14 r13 r12 rbx rbp  <return address: thread_trampoline>  padding
```

`switch_context` (in `arch/x86_64/switch.S`) pushes rbp, rbx and r12-r15, stores rsp, loads
the next thread's rsp, pops the same six registers and `ret`s. A brand-new thread therefore
"returns" into `thread_trampoline`, which calls the entry point with the saved argument and
exits the thread if it returns. After the `ret`, rsp is 8 mod 16, which is what the C ABI
expects at a function entry, so the entry point runs with correct alignment without any
trampoline shim in C.

The saved state is six registers and a stack pointer. Everything else a thread owns is
already on its own kernel stack: the interrupted context, the syscall frame, the C locals.
That is why the switch is short, and it is also why a thread may only block from a context
whose stack can be resumed later.

## What happens on a switch

`sched_on_switch(prev, next)` runs before the stack changes:

1. `tss_set_rsp0(next->kstack_top)`: an interrupt taken in ring 3 lands on the next
   thread's kernel stack, never on the previous thread's.
2. `syscall_set_kernel_stack(next->kstack_top)`: `syscall` does not switch stacks by
   itself, so the entry stub loads this value; it has to follow the current thread.
3. `cup_switch_space(next)`: a user thread runs in its Cup's page tables, a kernel thread
   in the kernel's.

Then `switch_context` saves and loads. `prev` may be NULL (the first switch out of the boot
context, which has no saved rsp yet).

## The tick

The local APIC timer runs at `TIMER_HZ` (100 Hz today) on vector `0x40`; without a local
APIC the PIT falls back to IRQ0. `sched_tick` does three things in order:

1. Counts the tick for the CPU and for the running thread.
2. Wakes any blocked thread whose `wake_at_ns` has passed, comparing against
   `eclock_monotonic_ns()` (the same counter Ember Time exposes, so a sleep and a timestamp
   never disagree).
3. If preemption is on and something is ready, yields to it.

The sleeping scan walks every thread ever created. That is cheap at this size and needs no
second list; a proper sleeper queue (ordered by deadline) arrives with blocking I/O.

`sched_set_preempt(false)` turns step 3 off. The boot sequence uses it to keep a
measurement honest and to print a warning instead of hanging if the timer never fires.

## What is measured at boot

`bringup_sched` prints the ticks seen in a 50 ms window (with the expected count, so a
mis-calibrated timer shows up as a number, not a hang), then runs two threads that yield to
each other and reports cycles per switch and nanoseconds per switch. Under QEMU (TCG) those
numbers are emulator cost, not hardware speed, and the log says so.

## What the first boot found

`0.4.0-m4` was the first build with a scheduler in it, and it booted far enough to be useful:
the tick arrived (5 ticks in 50 ms, preemption on) and two threads switched 144 times. Then
the self-test's own check fired.

The scheduler was fine. The test was wrong in two ways:

* **The measuring thread spun.** It sat in a busy loop waiting for the two test threads, so it
  stayed in the run queue, and the round-robin order became ping-a, ping-b, boot. The pair
  could then only advance once per timer tick: 120 yields and 144 switches in one second,
  8.6 ms per yield, which looked like a slow context switch but was really a tick per round.
* **The success line printed before the check.** It said "both test threads finished" and the
  next line panicked saying they had not.

`0.4.1-m4` blocks the measuring thread instead of spinning, so it leaves the run queue and the
pair runs head to head; the tick is now only a deadline that wakes the measurer if the pair
really is stuck, and a timeout prints a warning and skips ring 3 instead of panicking. The
switch cost is reported as cycles per switch over the real switch count, not over a
tick-bound loop.

`tests/test_sched.c` replays both designs, so the arithmetic is pinned: with the measurer in
the queue, one tick buys exactly one round (three switches, two yields); with the measurer
blocked, six yields cost six switches and zero ticks.

Fixing that exposed a second, quieter bug in the same path: a wake delivered to a thread that
was still running was dropped, because `sched_wake` only queued threads that were already
blocked. A thread could therefore arm a deadline, be preempted, be woken, and then block with
nothing left to wake it. `struct thread` now carries `wake_pending`: a wake that arrives while
the thread is running is remembered, and the next `sched_block` returns at once instead of
sleeping. Host-tested as well.

### 0.4.2-m4: the switch is atomic

`0.4.1-m4` panicked on the target machine right after the timer line, in both the main image
and `noring3`: a page fault with `cr2 = 0` and a fetch at `rip = 0`, so a `ret` popped a zero,
before the self-test printed anything about threads.

The cause was the switch running with interrupts enabled. `schedule()` set `c->current = next`
and then went through the TSS, the syscall stack and the address space before
`switch_context()` actually moved `rsp`. A timer tick landing in that window ran `schedule()`
again, saw a thread that had not started running as current, queued it, and could switch to a
third thread: two live contexts on one stack. Whichever resumed later popped whatever the
other had left there, and with a fresh frame in between that is a zeroed return address.

`0.4.2-m4` masks interrupts across the whole critical section: every run-queue edit and the
stack switch happen with `IF = 0`, and each thread's own `RFLAGS` is saved in its frame and
restored when it is switched back in, so nothing is left running with interrupts off. A new
thread turns them on at its entry point. `schedule()` also refuses to switch to a thread with
no saved stack, and says so, instead of jumping to whatever is at address 0.

Two more things came with it:

* `sched_verify()` runs from the tick: the queue length must match `runq_len`, no thread may
  appear twice, the running thread may not be queued, and every queued thread must be READY.
  A corrupt queue is now a named panic with numbers instead of a jump to 0.
* `tests/test_switch.c` runs the **real** `switch.S`: two real stacks, frames built the way
  `stack_frame()` builds them, 200 round trips through `switch_context()`, and a thread entered
  for the first time from inside another thread. The older suites replaced the switch with a C
  function, so the assembly and the frame layout had never been checked against each other.

The self-test now also prints each test thread as it finishes and how many times the measuring
thread blocked, so the next boot log pinpoints the step instead of stopping at the timer line.

## What is not here yet

* **SMP.** One CPU is started. `sched_cpu()` returns `&cpus[0]`; the honest version reads a
  per-CPU pointer from GS, which is what an AP's bring-up sets. The run queue needs no lock
  while there is one CPU; the first SMP step is a lock around push/pop, the second is a
  per-CPU queue with work stealing.
* **Priority and fairness.** No priorities, no per-Cup CPU budget. A thread that never
  blocks is only preempted by the tick, round-robin at 100 Hz.
* **Blocking I/O.** `sched_block` exists and the tick can wake a sleeper, but there is no
  wait queue object yet; the Cup's exit uses it directly.
* **Verified on hardware?** The decision logic is host-tested (`tests/test_sched.c`:
  queue order, frame layout, block/wake, deadline wake, preemption gate, idle fallback).
  The register save/restore in `switch.S` and the APIC timer only run on a real machine,
  and this build has never been booted. If the machine stops at the timer line, that is
  where to look first.
