# Emberix

A free, open-source, consumer-focused operating system written in C: the reference
implementation of **FLUX** (Fluid Layered User eXecution). Mascot: **Ember**, an orange tabby.

> *Water takes the shape of the cup. Route, don't emulate.*

Emberix has no native application model. A tiny kernel exposes the **Spark** interface, and
each kind of app lives in a **Cup** whose view of the system is described by a **Shape** (a Lua
file compiled to flat route tables: Deny, Route, or Synthesize). An **API map** does the same
for calls: a foreign `CreateFileW` becomes one Spark call, a stand-in, or a clean refusal.

## Status: `0.5.27-m5` (host-tested only)

The table below is the `0.4.5-m4` record of what the first four milestones proved; `docs/STATUS.md`
is the live handoff and carries what is current.

| area | state |
|------|-------|
| Milestone 1, boot (UEFI loader, BIOS MBR + stage 2, GDT/IDT, console, ACPI, panic screen) | **booted** on the target machine under QEMU, both firmware paths |
| Milestone 2, memory (buddy PMM, W^X paging, slab heap) | **booted**; paging on |
| Ember Time (one exact counter, field view, `docs/TIME.md`) | booted |
| Route engine + Shape compiler (Deny/Route/Synthesize, `docs/SHAPE.md`) | booted |
| **Spark** (49 calls, one definition in Lua, generated into the kernel, `docs/SPARK.md`) | table verified at boot; the call path dispatches from ring 3 |
| **API maps** (`win32`, `posix` -> Spark calls, `docs/API-MAP.md`) | compiled, loaded and resolved at boot; no trap dispatches them yet |
| **Shared core Lua** (`ember.time`, `ember.unixtime`, `ember.path`, `ember.strict`, `ember.spark`, `ember.apimap`) | tested on a real Lua 5.4 |
| **Cinder**, the scripting language (`docs/LANGUAGE.md`) | compiler + two system scripts + rule tests |
| Milestone 3, timer + scheduler (LAPIC timer, per-CPU run queues, preemption, `docs/SCHED.md`) | the tick is **booted**: 100 Hz, preemption on, 144 real switches in `0.4.0-m4`. The switch itself is fixed in `0.4.2-m4` (interrupts masked across it) and has not been booted yet |
| Milestone 4, first program in a Cup (`SYSCALL`/`SYSRET`, ELF loader, ring 3, capability checks, `docs/USERSPACE.md`) | **booted** in `0.4.5-m4`: the demo ran in ring 3, made 41 Spark calls through `syscall`/`sysret`, exited with code 0, and the kernel carried on to the benchmarks |
| Host tests | 20 C suites under ASan/UBSan, plus the program checks and the Lua suite (550+ checks) |
| SMP, filesystem, embedded Lua Shape Manager, drivers, desktop | not started (Milestones 5-11) |

This build was assembled in an environment with **no QEMU**, so `0.4.3-m4` is host-tested
only: `make test` passes and the images build. What has booted on the target machine is
`0.3.0-m3` (all of milestones 1 and 2), `0.4.0-m4` up to the scheduler self-test (a real
100 Hz tick, real preemption, 144 real context switches), and `0.4.1-m4`'s fallback image
(a clean boot to `EMBERIX BOOT OK`). The main and `noring3` images of `0.4.1-m4` panicked in
the switch itself, which `0.4.2-m4` fixes: interrupts are now masked across the whole schedule
critical section, so a tick can no longer land between `c->current = next` and the stack
switch, and it does: the user booted `0.4.2-m4` and the self-test passed with 4000 switches in
133-153 ms. That build then stopped at the ring 3 `iretq` with #GP(0x28), because the frame
carried selector `0x28` (RPL 0) instead of `0x2B`; `0.4.3-m4` fixes that. Boot with
`make run-bios` and read the log; every check prints its own line. `make noring3` leaves
out the ring 3 entry and `make fallback` leaves out both the ring 3 entry and the scheduler
self-test, so a failure can be bisected.

The builds known to have booted are `0.3.0-m3`, `0.4.0-m4`, `0.4.1-m4`, `0.4.2-m4`, `0.4.5-m4`,
`0.5.7-m5` - the last one the user booted himself, who reported the desktop up with the mouse not
working - and `0.6.0-m1`, which booted here under QEMU 6.2 with TCG and ran the taskbar commands
pasted in `docs/STATUS.md`. Everything else, including `0.5.26-m5` and `0.5.27-m5`, is host-tested
only.

## Build and run

```sh
make            # kernel, UEFI loader, BIOS disk image   (needs gcc, binutils, python3)
make test       # C host tests under ASan/UBSan, the Lua suite, and determinism checks
make lua-test   # just the Lua suite (needs lua5.4, or `pip install lupa`)
make run        # UEFI under QEMU  (needs qemu-system-x86_64 and OVMF; or OVMF=/path/OVMF.fd)
make run-bios   # legacy BIOS under QEMU
make test-qemu  # boots both paths headless, checks serial output for "EMBERIX BOOT OK"
make run PANIC_TEST=1   # see Ember's panic screen (kernel runs ud2 on purpose)
```

Everything prints to the serial port (QEMU `-serial stdio`) and to the framebuffer.
On a non-x86 host use a cross compiler: `make CC=x86_64-elf-gcc LD=x86_64-elf-ld OBJCOPY=x86_64-elf-objcopy`.

## Layout

```
include/emberix/   boot protocol, layout, types, spark.h (generated ids live in build/gen)
boot/uefi/         UEFI loader (C)       boot/bios/   MBR + stage 2 (assembly)
kernel/            arch/x86_64, console, core, lib, mm, time, route (route + apimap)
core/lua/          the shared core Lua: ember/*.lua, maps/*.lua, scripts/*.cinder
tools/             shapec.py, sparkgen.py, apimapc.py, cinderc.py, luatest.py, loaders
tests/             host C tests (tests/*.c) and the Lua suite (tests/lua/*.lua)
user/              the first program that runs in a Cup (static ELF, no libc)
docs/              BOOT, MEMORY, TIME, SHAPE, SPARK, API-MAP, LANGUAGE, SCHED, USERSPACE, THIRD_PARTY
```

## Design decisions worth knowing

- **Frame pointers stay on** (`-fno-omit-frame-pointer`): a few percent of speed traded for
  usable panic backtraces this early. Revisit at the Milestone 11 tuning pass, with numbers.
- **Kernel uses `-mgeneral-regs-only`**: no SSE/FPU state to save in the kernel, cheaper interrupts.
- **Stack protector with a global canary**, seeded from RDRAND/TSC before `kmain`.
- **One list per fact.** Spark is defined in `core/lua/ember/spark.lua` and generated into the
  kernel, so the two cannot drift. Shapes and API maps are data, loaded in a locked Lua
  environment, compiled to flat tables the kernel verifies field by field.
- **Policy: all firmware data is untrusted.** ACPI tables, UEFI/E820 maps and ELF headers are
  bounds-checked and checksummed; failures stop boot with a specific, human-readable reason.
- **Numbers are measured, not guessed.** The benchmark harness prints cycles and nanoseconds
  per operation. Under QEMU (TCG) those numbers are emulator cost, not hardware speed, and
  the log says so.

## License

Apache 2.0 (see `LICENSE`); SPDX header on every file. Third-party notes: `docs/THIRD_PARTY.md`.
