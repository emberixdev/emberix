# The PE loader, in the order it has to be built

The goal this serves: a real Windows program - Firefox 2.0.0.20 - downloading, installing and
running. That needs a loader that can map a library from disk, find its exports, and bind another
module's imports to them. What exists and what does not, as of 0.5.26-m5: two of the three are
in place, and the third is the next thing built.

## Done

- `kernel/core/pe.c` - parses headers, sections, data directories; maps an RVA to a file offset.
- `kernel/core/pe_load.c` - maps one image into a `struct vmm_space`: pages with each section's
  protection, W^X, base relocations, a thunk page for imports, `pe_loaded_export()` by name.
- `kernel/core/dll.c` - the native module table (the DLLs built into this system).
- `kernel/core/pemod.c` - the PE module table: name, base, parsed headers, export lookup by name,
  and forwarders followed up to eight hops. `tests/test_pemod.c` (37 checks) proves it against a
  real export table: `tools/mkpedll.py` emits eight exports, four of them forwarders, and writes
  `build/gen/testdll_layout.h` so the test can name the exact RVAs it expects. A forwarder naming
  a loaded module resolves to that module's address; one naming an unloaded module fails with a
  reason rather than an address.
- `kernel/core/pemod_disk.c` - loading a module from the file system: `pemod_locate()` searches
  the program's own directory first and `PEMOD_SYS_DIR` (`/System/Libraries`) second, with or
  without the `.dll` extension, so a program that ships its own `nspr4.dll` gets that one and not
  someone else's. `pemod_load()` reads the image, maps it, registers it under a normalised name
  (lower case, extension stripped) and retries the base at `preferred + i * 0x1000000` when the
  preferred one is taken. `pemod_disk_reset()` frees the image copies. `tests/test_peload.c` (85
  checks) proves a second module lands at `0x181000000` with its text mapped and its name
  resolving.

## Next, in this order

1. **Bind one module's imports to another module's exports.** Today imports go to thunks that the
   personality answers. With `pemod` in place, an import naming a loaded module resolves to that
   module's address instead, and only an unbound name falls through to a thunk. This is the piece
   that turns "two modules are loaded" into "one module can call the other".
2. **Per-module data.** A loaded DLL needs its own writable data (relocated, private per module)
   and its `DllMain` called with `DLL_PROCESS_ATTACH`, including the failure path when it returns
   false.
3. **The size cap.** Lifted: `EXE_FILE_MAX` is 16 MiB in `kernel/gui/shell.c`, and a writable
   file is up to 30 MiB (`VFS_MAX_EXT` x `VFS_EXT_SIZE`). The old 64 KiB static buffer that
   refused big programs is gone; there was never a 128 KiB constant, and STATUS.md used to say
   there was. A module read from disk is capped separately at `PEMOD_IMAGE_MAX` (4 MiB) and is
   refused by name above that.

## What a boot would prove and the host cannot

The kernel writes to frames through the identity mapping built by `vmm_build_kernel_space`, which
maps usable RAM in 2 MiB pages with `VM_W`. Every host test relies on `pmm_p2v` and an arena, so
the first thing a boot would settle is that the mapping really covers the frames the page
allocator hands out.
