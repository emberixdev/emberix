# Memory (Milestone 2)

Design, in the order the code uses it.

**PMM** (`kernel/mm/pmm.c`): buddy allocator, blocks of 2^0..2^10 pages (4 KiB to 4 MiB), naturally aligned.
One metadata byte per page (free head / allocated head / other). Free blocks keep their list links inside
themselves. Alloc and free are O(10) steps with no page scans. Double frees, wrong orders and bad addresses are
refused (`pmm_free` returns false). Only `MEM_USABLE` above 1 MiB is managed; ACPI-reclaim and loader memory are not
reclaimed yet. Limit: 64 GiB managed.

**Paging** (`kernel/mm/vmm.c`, `arch/x86_64/paging.c`): the kernel builds its own 4-level tables and loads CR3.
Everything is identity mapped (RAM and MMIO up to max(4 GiB, top of memory)) with 2 MiB pages. The first 4 MiB use
4 KiB pages so the kernel image is W^X (text R-X, rodata R--, data/bss RW-, NX on everything else) and page 0 is
unmapped. Addresses the memory map does not list (MMIO such as the APIC) are mapped uncached. If the CPU has no NX the
bit is never set. The tables are verified in software before CR3 is loaded. Live firmware page tables are reserved
first so the allocator cannot overwrite them.
Not done: higher-half kernel, 1 GiB pages, huge-page API, demand paging, copy-on-write, ASLR (these need userspace).

**Heap** (`kernel/mm/heap.c`): slab caches for 16..2016 B (14 classes, O(1) size lookup), page blocks for larger
sizes up to 4 MiB minus 64 B. Each slab/block starts with a 64-byte header, so `kfree` finds its owner by masking
the pointer. Empty slabs go back to the PMM (one spare per cache stays). A bad `kfree` panics instead of corrupting.
No locks and no per-CPU magazines yet: single CPU until the scheduler/SMP milestone.

Tests: `tests/test_pmm.c`, `test_vmm.c`, `test_heap.c` (host, ASan+UBSan): exhaustion, coalescing, random workloads
with content checks, W^X, table discovery.
