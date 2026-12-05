# A program in a Cup

Milestone 4, first cut: a static ELF program runs in ring 3, in its own address space, and
talks to the kernel only through `syscall`. This document is the contract it runs under.

## The Cup

A **Cup** is one place for one app: its own page tables, its own kernel stack, its own
capabilities, its own Shape routes and API map.

* `cup_create` clones the kernel's top-level table and gives the Cup a private PDPT, so a
  Cup can add mappings without touching the kernel's or another Cup's.
* Kernel memory stays supervisor-only in every Cup. The app's own pages are user pages and
  are never writable and executable at the same time.
* A user thread has a 16 KiB kernel stack of its own. Interrupts from ring 3 land on it
  (TSS rsp0 is updated on every switch) and so does every syscall.

Not there yet, and the code says so: one Cup at a time, no memory quota, no CPU budget, no
filesystem namespace, no `cup.create` from inside a Cup.

## Where a program lives

| what | address |
|---|---|
| user base | `0x0000008000000000` (512 GiB, in its own PML4 slot) |
| stack top | user base + 1 MiB, one page of stack below it |
| entry | whatever the ELF header says, inside an executable segment |

Because the program sits far above 4 GiB, 32-bit absolute relocations overflow: the demo is built
with `-mcmodel=large`. That is a linker fact, not a kernel rule, and it is the one build
flag a program has to know about.

## What the loader accepts

`elf_parse` is a pure function over a byte buffer, so every rule is fuzzable on the host:

* ELF64, little endian, `ET_EXEC`, `EM_X86_64`, `e_ehsize` 64, `e_phentsize` 56.
* 1 to 32 program headers, of which at most 8 may be `PT_LOAD`.
* Each segment: `filesz <= memsz`, `memsz > 0`, bytes inside the file, address inside user
  space, `vaddr & 0xFFF == offset & 0xFFF`, never writable and executable, segments in
  ascending address order and not overlapping.
* The entry point must lie inside an executable segment.

Anything else is refused with a sentence, not half-loaded: `tests/test_elf.c` truncates a
valid file at every length and flips every byte, and asserts that a parse which says OK
really is loadable.

No interpreter, no dynamic linking, no relocations. A program is one file that is already
in its final place.

## The call ABI

A call returns two words in `rax` and `rdx` and **preserves every other register**. That is a
contract, not an accident: a program makes a call from an inline asm block inside a normal C
function, so from its side the call must behave like a function call that keeps everything but
the two results. `rcx` and `r11` are the CPU's own scratch for the instruction and are the
only other registers a program may see changed.

`0.4.4-m4` broke that: the entry stub saved only the callee-saved set, so a program with a
live pointer in `rdi`, `rsi`, `r8`, `r9` or `r10` found a kernel value there after the call.
The demo printed its first line, then called `put()` with `0x20d850`, the kernel's own
read-only data, and took a `#PF` with error `0x5`. The stub now saves and restores those five
registers around the dispatch, and the program declares `rdx` in and out because it carries
the second result.


```
rax = selector      a Spark call number, or bit 63 set + rdi = pointer to a foreign name
rdi rsi rdx r10 r8  up to five arguments
result: rax (value), rdx (second word: time.now returns seconds and nanoseconds)
```

`SYSCALL` does not switch stacks, so `syscall_entry` saves the user rsp, loads this thread's
kernel stack top, pushes the return frame (user rsp, rcx, r11, rbx, rbp, r12-r15), and
calls `syscall_dispatch`. `SYSRET` returns through `rcx` and `r11`. `MSR_SFMASK` clears IF
on entry, so a Spark call is atomic with respect to the timer; a long call that wants to be
preemptible will have to re-enable interrupts itself, and none does today.

The selector with bit 63 set is the interesting half: the name is looked up in the Cup's
API map, which answers **Deny** (`PROHIBITED`), **Route** (one Spark call, its number fixed
at compile time) or **Synthesize** (a named stand-in inside the Cup). A name nobody mapped
is denied. Nothing is interpreted at run time.

## What the dispatch enforces

Every call checks the Cup's capability bitmap first, so a Shape can route a call the Cup
was never granted and the answer is still `PROHIBITED`. Then:

| call | what it really does today |
|---|---|
| `sys.write` | copies up to 256 bytes from the Cup and prints them |
| `cup.self` | returns the Cup id and its capability mask |
| `cup.exit` | ends the thread, wakes the boot thread, never returns |
| `time.now` / `time.mono` | reads Ember Time (epoch 2000-01-01 UTC) |
| `route.decide` | normalizes the path, probes the Shape, returns Deny/Route/Synthesize |
| `file.open` | the Shape's answer is real; the open itself is `UNSUPPORTED` (no filesystem yet) |
| anything else | `UNSUPPORTED`, counted, never faked |

Every pointer an app passes is checked against the Cup's user ranges before the kernel
touches it (`cup_copy_in` / `cup_copy_out`), so a bad pointer is an error, not a fault in
kernel mode.

## The first program

`user/demo.c` is built into the kernel image and loaded at boot. It prints through
`sys.write`, asks for a route decision on `C:\Users\Sam\Documents\Letter.txt`, calls
`CreateFileW` (routed to `file.open`), `OpenProcess` (denied), `GetTickCount64`
(synthesized), `NtQueryTimerResolution` (unmapped, denied), reads the clock, and exits
through Spark. The kernel then prints how many calls were routed, synthesized and denied.

## If it stops

The ring 3 entry is the risky step, so there is a second image with it left out:

```sh
make noring3     # build/emberix-bios-noring3.img
```

That build does everything else, prints `[skip] Cup: this build has NO_RING3=1`, and carries
on to the benchmarks. `make fallback` leaves out both the ring 3 entry and the scheduler
self-test, which is the image to boot when the scheduler line is the one that fails. If the main image stops at `[ .. ] Cup: entering ring 3` and this one
boots, the ring 3 switch (selectors, `iretq`, page-table activation) is the culprit; if
both stop earlier, it is not ring 3.

Status: **booted** in `0.4.5-m4`. The demo ran in ring 3 on the target machine: it printed
through Spark calls, took a Shape route decision, had a foreign call routed and two denied,
read the clock, and exited with code 0 and 41 Spark calls. The kernel then carried on to the
benchmarks. Everything above was exercised on real hardware paths in that run: the `iretq`
into ring 3, `syscall`/`sysret`, the page-table switch on every thread switch, the timer
arriving in ring 3, the Cup's teardown and the return to the kernel's own space.

## 0.4.3-m4: the ring 3 frame needs RPL 3

`0.4.2-m4` reached `Cup: entering ring 3` and took a #GP with error code `0x28` at the `iretq`
in `enter_user()`. The error code is the selector the CPU refused: `0x28` is index 5 with
RPL 0.

Index 5 is the right entry (user code, 64-bit, DPL 3), and the descriptor was correct all
along. The fault is in the *selector*. On a return to an outer privilege level the CPU
requires the new `CS`'s RPL to equal the new CPL, so a frame that returns to DPL 3 with RPL 0
is refused even though the descriptor itself is DPL 3. `SS` follows the same rule. The frame
needs `0x2B` and `0x23`, not `0x28` and `0x20`.

SYSRET was never affected: it builds its selectors from STAR as `(base + 16) | 3` and
`(base + 8) | 3`, which is where the RPL comes from. Only the hand-built `iretq` frame in
`enter_user()` was missing it. `layout.h` now names both forms (`SEL_USER_CS64_3`,
`SEL_USER_DS3`) and says why.

`tests/test_gdt.c` builds the GDT from the same macros the kernel uses, decodes each
descriptor, and applies the architectural checks an `iretq` performs to the frame
`enter_user()` pushes: descriptor present, DPL equal to the new CPL, RPL equal to the new
CPL, 64-bit code segment, writable data segment for `SS`. The 0.4.2-m4 frame fails that check
and the 0.4.3-m4 frame passes, so the bug is pinned rather than described. The suite also
checks that the SYSRET selectors derived from STAR land on the same two entries, and pins the
six descriptor encodings so the table cannot drift.

## 0.4.4-m4: the audit of the first ring 3 path

`0.4.3-m4` entered ring 3 and faulted on the first instruction fetch with #PF error `0x15`:
the page was present, the access was a user access, and the walk was refused. The user page
was mapped `U` and executable; the **PML4 entry it hung off** was the one the kernel identity
map uses, and that entry kept `U=0`, so ring 3 could not reach anything under it. The user
base sat at 4 GiB, inside the identity map, which is mapped up to `max(4 GiB, top of RAM)`.

What changed:

* The user base moved to **512 GiB**, the second PML4 slot, which the identity map never
  touches (it stops at 64 GiB). A Cup's user pages now hang off a PML4 entry of their own,
  created `U=1`, and the kernel's identity map keeps `U=0` all the way down.
* `vmm_map()` sets `U` on an existing intermediate table when a user page is mapped under it,
  instead of only on tables it creates.
* `vmm_clone_kernel_mapping()` moved from `cup.c` into `vmm.c` so the host test can build a
  Cup's space the way the kernel does.
* The stack pointer at entry is `USER_STACK_TOP - 8`, not `- 16`, so the program starts with
  `rsp % 16 == 8` as the ABI promises at a function entry.

Three more defects came out of the audit:

* **A fault in ring 3 panicked the whole kernel.** `interrupt_dispatch` sent every exception
  to `exception_panic`. Now a fault taken with CPL 3 is classified as the program's and calls
  `cup_kill()`: it prints the vector, `rip`, the faulting address for a #PF and the error
  code, drops the Cup, wakes whoever waits for it, and leaves that thread. The kernel carries
  on. A fault in ring 0 still panics.
* **A copy-out could write a Cup's read-only text.** The range check looked at the address
  only, so a program could pass a text pointer to a call that writes and patch its own code,
  because ring 0 ignores the page's write bit. `cup_range_allows()` now requires the range to
  be mapped writable for a write, and the check lives in `cup_mem.h` where the host test can
  reach it.
* **A zero-length buffer was PROHIBITED.** It is a no-op now.

`tests/test_usermap.c` builds a kernel space with RAM above 4 GiB, clones it into a Cup, maps
a user page and walks all four levels asserting present and `U` at every one, with the leaf
executable; it also pins that the kernel's own space never gains the user page, that two Cups
mapping the same address keep their own frames, and that a kernel page inside a Cup stays
`U=0` at the leaf. `tests/test_cupmem.c` and `tests/test_trap.c` cover the pointer rule and
the fault classification.

### Audited and found correct (no change)

* The timer acknowledges the APIC **before** `sched_tick()`, so a preemption inside the tick
  cannot leave the timer unacknowledged and silent.
* `isr_common` pushes and pops a uniform frame: in long mode the CPU pushes `SS:RSP` on every
  interrupt, so the same epilogue serves ring 0 and ring 3.
* TSS `rsp0` is set from the incoming thread's `kstack_top` on every switch, and a Cup's
  kernel stack is 16 KiB and 16-byte aligned, so an interrupt taken in ring 3 starts at the
  top of an empty stack.
* `EFER.NXE` is set in `cpu.c` before any page with the NX bit is loaded; `EFER.SCE`, `STAR`
  (kernel `0x08`/`0x10`, user `0x2B`/`0x23` via base `0x18`), `LSTAR` and `SFMASK`
  (IF, TF, DF, AC) are all set in `syscall_init()`.
* The syscall entry stub leaves `rsp % 16 == 0` at the `call syscall_dispatch`, and the return
  path pops the user stack pointer and `sysretq`s with the `rcx`/`r11` the CPU saved.
* `elf_parse` already rejects a writable+executable segment, a misaligned segment and an entry
  point outside an executable segment (`ELF_E_WX`, `ELF_E_ALIGN`, `ELF_E_ENTRY`).
* A Cup that exits through `sys.exit` and a Cup that is killed take the same teardown: wake
  the waiting thread, switch back to the kernel's own page tables, and leave the thread.

## 0.4.5-m4: the register contract

`0.4.4-m4` reached ring 3, printed through a Spark call, killed the Cup on a fault and
returned to the kernel. Then the demo's second call failed: `route.decide ` printed, and the
next `put()` faulted with `#PF` error `0x5` at `rip 0x8000000006`, the first byte of the
string loop inside `put`, with `cr2 = 0x20d850`.

`0x20d850` is the kernel's `__rodata_start`. The program was not linked against it and did not
compute it: it was left in a register. The syscall entry stub saved and restored the
callee-saved registers, which is what a C callee must do, but a syscall is entered from an
inline asm block in the middle of a C function, and that block only listed `rcx`, `r11` and
`memory` as clobbered. So the compiler kept a live pointer in `rdi` across the call, the
kernel's dispatch used `rdi` for its own argument, and the program resumed with a pointer into
kernel rodata.

The stub now preserves `rdi`, `rsi`, `r8`, `r9` and `r10` as well, and `rax`/`rdx` carry the
two result words. The demo declares `rdx` in and out. The stack stays 16-byte aligned at the
dispatch: fourteen pushes are a multiple of sixteen.

`tests/test_demoptr.c` checks the other half from the artifact's side: it parses the real
`demo.elf`, rebuilds the ranges a Cup is given from its segments plus the stack page, and
checks every pointer the demo actually passes: the path buffer is readable and writable, the
output buffer in `.bss` is writable, the printed strings are readable and *not* writable, the
stack buffer is writable, `0x20d850` and the kernel image range are refused, and no eight-byte
word anywhere in the program's data looks like a kernel address.
