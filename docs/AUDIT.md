# The m5.4 audit: the frame measured against the reference

The direction supplied two real Windows 7 screenshots and asked for the frame to be measured,
not eyeballed. What was measured off `win7-reference-desktop-3c8e4362.png` (a maximised Aero
window, 1366 wide): the title bar spans 22 rows, from (89,109,131) at its top edge through
(152,164,177) two thirds down to (109,128,146) where it meets the client; a 1 px bright line
sits above it and a dark line (36,47,58) below it; the caption capsule is 103 px wide for three
buttons, about 34 px each with 1 px dividers, 3 px in from the right edge, and the close is red
at rest, about (190,76,53).

The other reference, `win7-reference-7zip-18c818a4.png`, is **not** Aero glass: its bar is a
flat (232,232,232) with black text and separate XP-shaped buttons. It is Windows 7 Basic. The
frame is therefore measured against the first image, and the second is only a cross-check for
the caption order and the red close.

## The bug this turned up

`gui_blend_rect(s, x, y, w, h, colour, a)` does not take a coverage. It computes
`gui_mix(colour, dst, a, 255)`, and `gui_mix(a, b, num, den)` weights its *second* argument by
`num`, so `a` is how much of the pixels already there to keep: 0 replaces, 255 does nothing.
Every overlay in the tree was written as if `a` were coverage, so the frame's "light" passes
were nearly solid and its "strong" passes were nearly invisible. Measured proof: a pass at 210
over a dark blue backdrop landed at (174,193,210) where the arithmetic for a coverage predicts
(89,109,131); a marker colour at 255 replaced the pixels, and at 210 it did not.

Fixed at the cause for the frame: a new `gui_paint_rect()` takes a coverage and is what the
frame now uses, and the frame's numbers were rebuilt on it (bar at 88% coverage in the
reference's colours, tint 62%, gradient 22%, specular lines 30-55%). The existing
`gui_blend_rect` call sites elsewhere are left as they are on purpose: they were tuned by eye
against this behaviour, so flipping the helper would move every panel in the system at once.
The trap is documented on both functions, and this is the one place a reader has to know it.

## Also changed

- The caption buttons are 29x20 px, 3 px in from the frame's right edge, with the close
  carrying the reference's dull red at rest and a bright red on hover.
- The Ember theme's wallpaper is now generated artwork (`tools/mkwall.py`, original, drawn at
  build time) instead of a CC0 photograph. The photograph was a bright sky, and glass over a
  bright sky is a white bar with white text on it; the reference's own wallpaper is a mid-tone
  blue field. `docs/THIRD_PARTY.md` records the change.
- `tests/test_gui.c`'s frame check asserted "brighter at the top than at the bottom", which was
  the old assumption. It now asserts the reference's shape: the band two thirds down is
  brighter than both the top edge and the bottom edge, sampled left of the centred title.
  test_gui 340 checks, 0 failed.

## Known defects after this pass

- The shell's first visible line is clipped mid-glyph when its output is scrolled (seen in the
  desktop screenshot). Not fixed.
- A window's client pad shows as a dark inset around a light page, so the settings window reads
  as if framed in black. Not fixed.
- The bar is 34 px tall at 1024 wide; the reference's is 22 px at 1366. The height was kept
  because the smaller bar leaves no room for a 13 px title with a 20 px button in it.

# The m5.3 audit

What was looked for, what was found, what was fixed, and what proves it. Every fix has a
regression test, and every claim here is something the host test suite runs: `make test`
builds with AddressSanitizer and UndefinedBehaviorSanitizer, so a write past a buffer or a
signed overflow fails the suite instead of passing quietly.

Nothing in this file was measured on a real machine. The system cannot be booted in the build
sandbox (there is no QEMU), so everything is host-tested; the numbers below are the host's.

## The tools

`tests/fuzz_parsers.c` - a deterministic mutation fuzzer over the image decoders and the PE
reader. Seeded xorshift, so a failure is reproducible from `./build/tests/fuzz_parsers
<iterations> <seed>`; PNG mutants have their chunk CRCs repaired so they reach the decoder
instead of stopping at the checksum; every mutant is decoded from an exactly-sized heap copy,
so a read past the end is an ASan error and not a lucky hit on slack in a static buffer. Two
pool sizes, so the "does not fit" path is exercised too.

`tests/fuzz_peload.c` - the same idea for loading: mutate the test DLL, parse it, load it into
a real address space over an arena physical allocator, then unload it, and check after every
round that no page was left mapped, that no page is writable and executable at once, and that
the free-page count came back to where it started. Eight seeds x 40000 mutants came back clean
(about 123000 checks each).

`tests/test_stress.c` - the desktop under shapes it does not choose: 8 resolutions from 320x200
to 1920x1080, a framebuffer whose pitch is wider than the screen (w+16 and 2w, so a row that
runs past its stride is caught), the window list filled and overfilled, lines far past
`WM_MAX_COLS` and `WM_MAX_LINES`, windows set by hand to 0x0, 1x1, negative and 20000x20000,
the shell typed 5000 characters past `SHELL_INPUT_MAX`, the editor past `EDIT_MAX_LINES` and
`EDIT_COLS`, the tree filled to `VFS_MAX_NODES` and the writable pool to its 8 x 8192 bytes,
and app-open rollback when the window table is full. 2691 checks.

## The bugs

1. **BMP: `-biHeight` on INT32_MIN.** A bitmap with `biHeight = 0x80000000` had its height
   negated, which is signed overflow (UBSan, and undefined in C). The height is far past
   `IMG_MAX_DIM` either way, so the image is now refused before the negation.
   *Test:* `test_image`, "biHeight = INT32_MIN".

2. **BMP: `14 + biSize` wrapping.** A `biSize` near `UINT32_MAX` wrapped the 32-bit addition
   that checks whether the header fits, so the check passed and the palette read used a wild
   offset. The arithmetic is now `size_t`.
   *Test:* `test_image`, "biSize = 0xFFFFFFF0".

3. **PE: the export directory was read past the end of the file.** `export_dir` read the
   40-byte export header before checking that 40 bytes were there, which ASan caught as a heap
   buffer overflow. It now requires both that the header fits in the file and that the RVA maps
   inside its section, and the "is the name inside the directory" comparison is 64-bit.
   *Test:* `test_pe`, two shapes: the header does not fit its section, and the file ends inside
   the header.

4. **PE loader: signed overflow in the relocations.** `(int64_t)v + delta` could overflow, and
   several `off + used + 8`-style comparisons could wrap in 32 bits. The add is unsigned now
   and the comparisons are 64-bit.
   *Test:* the relocation paths in `test_peload`, plus `fuzz_peload`.

5. **PE loader: unload assumed the sections were contiguous.** `pe_unload` walked
   `base + i * PAGE_SIZE` for `i < pages`, so a gap between two sections was never unmapped,
   and the appended thunk page of a *failed* load was never unmapped at all: pages leaked, and
   an execute-only page stayed mapped. Loaded pages are now recorded as runs (start, length) in
   `struct pe_loaded`, `pe_load` opens a new run whenever the next page is not adjacent and
   refuses rather than overflowing the run table, and `pe_unload` walks the runs.
   *Test:* `fuzz_peload` checks the free-page delta and the stray mappings after every mutant.

6. **Window manager: more visible rows than the buffer has.** `rows_of` returned the rows a
   window's height could hold, which for a tall window is more than the 20 lines a window
   stores. Nothing indexed past the end today (the draw loop stops at `w->lines`), but the
   function's answer was wrong and the next caller would have trusted it. It is clamped.
   *Test:* `test_stress`, `wm_visible_rows(w) <= WM_MAX_LINES` at every resolution.

## The optimization

`tests/bench_frame.c` renders 200 frames of a 800x600 desktop with four windows and reports the
mean. Before and after, same machine, same build flags:

| | ms per frame |
| --- | --- |
| m5.2 | 7.94 |
| m5.3 | 2.86 |

2.8x, from three changes, none of which changes a pixel:

* `gui_mix` divided by 255 three times per pixel. The alpha-255 case, which is every blend the
  shadow and the antialiased corners do, now divides by 255 with an exact shift-based form.
* `gui_blit_stretch` divided twice per pixel to find the source texel of the wallpaper. The
  source position is now stepped with an accumulator, which gives the same answer exactly
  (floor(dx * w_src / w_dst)) for one add and one compare.
* `gui_shadow` blended three full rectangles the size of the window plus the falloff, and then
  the window was painted over most of it. It now blends only the ring that stays visible: four
  strips around the window, plus the four corner boxes the window's own rounding leaves open,
  each drawn through a clip so the result is the same rectangle as before. `gui_shadow_full` is
  kept for the taskbar's two-row shadow, whose "body" is below it and not on top.

The proof that the output did not change is not an opinion: `mkshot` was rendered for all three
themes and compared pixel by pixel against the m5.2 screenshots. 0 differing pixels of 480000 in
each. (Two intermediate versions did differ, by 23208 pixels from the wallpaper rounding and by
1668 from a double-blended strip overlap; both were fixed rather than accepted, and the second
is why the strips are disjoint.)

## What was looked at and found sound

* Allocation failure paths: `kmalloc`, `pmm_alloc_zero` and `vmm_new_space` are checked at every
  call site in `cup.c`, `pe_load.c`, `sched.c`, `vmm.c` and `heap.c`.
* The shell's input buffer (`SHELL_INPUT_MAX`) and history are bounded; `shell_key` refuses at
  the limit.
* The window's text buffer is bounded by `wm_putc` (column count from the window's width,
  clamped to `WM_MAX_COLS`) and `new_line` (which scrolls rather than overrunning).
* The editor's lines and columns are bounded in `app_key`.
* The tree's node table, name length and writable pool refuse rather than overrun
  (`test_vfs`, `test_stress`).
* The desktop loop's timer read is a 64-bit aligned load of a counter the interrupt only
  increments, and the loop subtracts tick counts, so a wrap is not a fault.

## Not done

* No boot: the sandbox has no QEMU, so nothing here was seen running on the machine the image
  is for. The desktop, the games and the .exe demo are host renders.
* The two keyboard items that were open here (no scan-code fuzz, an unbounded key drain) are
  done at 0.5.4-m5: see "The keyboard" below.

## The keyboard (0.5.4-m5)

The last two open items from the audit above, plus what reading that code closely turned up.

**The drain was unbounded.** The desktop loop read the controller with `while (inb(0x64) & 1)`,
so a controller with a byte permanently waiting (a stuck or emulated 8042, or a device that keeps
the output buffer full) would keep the loop from ever drawing, and the clock would stop. The read
is now `kbd_pump` in `kernel/gui/kbd.c`, which takes the controller as two function calls and
moves at most `KBD_PUMP_BUDGET` (64) bytes per frame; whatever is left waits for the next frame.
`tests/fuzz_kbd.c` drives it against a fake controller that never empties: 100 frames, each
bounded at 64 bytes and 64 events, which the old loop would have hung on.

**The mouse shares the port, and its bytes were typed.** PS/2 mouse data arrives on the same
data port with status bit 5 set, and the old loop fed those bytes to the scancode decoder, so a
mouse moving over the desktop would inject characters into the focused window. The pump reads
the status byte once per byte, drops the byte when bit 5 (mouse) or bit 6 (controller timeout)
is set, and only then decodes. The desktop also no longer repaints on a dropped byte: a batch
records whether a key was actually delivered.

**The right-hand modifiers got stuck.** Releases behind the `0xE0` prefix were ignored by the
release branch, and the extended `0x1D`/`0x38` path only ever set Ctrl. Pressing the right Ctrl
therefore left Ctrl down for the rest of the session (every later character arrived as a
control character), and the right Shift did nothing at all. `struct kbd_state` now records which
of the two Shift and two Ctrl keys are down, a release clears only its own key, and the tests
press and release every scancode, plain and extended, and check the modifiers come back.

Tests: `tests/fuzz_kbd.c` (274082 checks at the default seed, 219k-236k across four more seeds:
random streams through the decoder with the state checked after every byte, and the pump against
stuck, mouse-only, timeout, idle and real controllers), and `tests/test_kbd.c` grew from 526 to
610 checks with the right-hand modifier regressions. Both are in `make test`.

Also at this version, the files in `/System/Libraries` carry the library's own name
(`kernel32.dll`, `user32.dll`) instead of a `.txt` suffix. They are the export listings the
system generates, not PE images, and each file's first line says so; `pe` on one reports that it
is not a PE, and `/System/Libraries/test.dll` remains the real image for that path.

## The heap (0.5.5-m5)

Two things the allocator could not have caught before.

**A double free was silent.** `kfree` checked that a pointer looked like a live object of its slab
(`inuse` non-zero, offset inside the bump pointer), but an object freed twice while the slab
still held another live object passed every check and went onto the freelist twice. Two later
`kmalloc`s then hand out the same memory, and the corruption shows up somewhere else entirely.
`kfree` now walks the slab's freelist before linking a freed object in, and panics naming the
pointer, the slab and the object size if it is already there. The walk is bounded by the number
of objects in one page (126 at most), and `test_heap` measures the whole 400000-allocation
workload at the same speed.

**Two constants that have to agree were only trusted to agree.** `heap_init` mapped sizes to
classes with `while (class_size[c] < i * 16) c++;` and no bound on `c`: raising
`HEAP_MAX_SLAB_SIZE` (or removing a class) would have walked off the end of `class_size` during
boot, before anything could report it. The loop is now bounded, and `heap_init` panics if the
largest class is not exactly `HEAP_MAX_SLAB_SIZE`, so the pair cannot drift apart silently. A
slab whose objects do not fit in a page (`capacity == 0`) is refused and its page returned
instead of being handed out.

Test: `tests/test_heap.c` forks a child that frees the same object twice while its slab still
has a live object, and checks the child died on the panic (`SIGABRT`) instead of continuing; the
KPANIC line names the pointer. 203198 checks, 0 failed, 0.35 s.

## Found by the first real boot (0.5.8-m5)

Three bugs that every host test passed over, found by the user booting 0.5.7-m5 in QEMU:

1. **No mouse at all.** There was no PS/2 mouse driver: the desktop never enabled the aux port
   and never read a packet. Fixed with `kernel/gui/mouse.c` (decoder, pump, resync, overflow,
   nine-bit deltas), a bounded controller setup, a cursor, and clicks that focus, drag, close and
   use the taskbar. Tests: `tests/test_mouse.c` and `tests/fuzz_mouse.c`.
2. **Space and Tab did nothing.** Both decoded correctly and were then lost in dispatch: Space
   arrived as a special key and only characters were forwarded, and Tab was taken by the window
   switcher before the shell saw it. Fixed in `desktop_key`; the whole printable set-1 table is
   now checked by a host test.
3. **The screen flickered.** The frame was drawn straight into the framebuffer, clear colour
   first, so every frame showed a flash of plain blue before the windows. Fixed with a back
   buffer and a single row-by-row copy per frame.

The lesson recorded: the host tests check the decoders and the drawing, and none of them can
tell you that nothing calls the decoder.

## Traced end to end (0.5.10-m5)

The rule for this pass was the one the user set after the third boot report: trace every
user-visible feature from the hardware event to the pixel, and do not call it done because its
unit test passes. `tests/test_e2e.c` is that trace written down. It feeds the byte sequences the
hardware sends - scancodes with their 0xE0 prefixes, three-byte and four-byte mouse packets - to
the same decoders and the same dispatch the desktop loop calls, and then checks what a person
would see: which window has the focus, where it is, whether it is still there, what the theme is,
whether a menu is open, what the shell window says. Four bugs fell out of it.

1. **A click tested the wrong rectangle.** `wm_mouse_buttons` took the window from `wm_hit()`,
   called `wm_raise()` on it, and then went on using that pointer. `wm_raise()` moves the array
   to put the raised window on top, so the pointer no longer addressed the window that was
   clicked: the close box and the title bar were hit tested against whatever window had been
   rotated into that slot. A click on the title bar of a window that was not already on top
   therefore did nothing, and a click near a close box could close a different window. The
   window is now looked up again by id after the raise. Every unit test passed over this because
   no test had ever clicked a window that was not the top one.
2. **The lowest pointer speeds froze the pointer.** The speed setting scaled each packet and
   threw away the remainder: at speed 1 a one-count move came to 2/6 of a pixel and was dropped,
   so small movements never moved the cursor at all. Sixths of a pixel are now carried between
   packets, which is what makes a slow setting slow instead of dead. The test moves twelve
   one-count packets at speed 1 (4 px), then the same at speed 10 (40 px).
3. **The Start menu lost its last two rows.** Its window was sized without the title bar, the
   frame and the padding, and it was opened as a dialog, whose bottom button row (the OK button
   no dialog asked for) covered three more rows. "About Emberix" and "Close menu" were never
   drawn and could not be clicked. Menus now set `wm_set_no_buttons()` and are sized to hold
   every row. The test checks the content height and clicks the last row with the mouse.
4. **A version number was hard-coded in a test.** `tests/test_apps.c` checked for the literal
   string "Emberix 0.5.9-m5", so bumping the version failed a test about the shell. It now
   compares against `EMBERIX_VERSION`.

The structural lesson, recorded because it will come up again: the wiring between two tested
pieces is where the bugs are, so the wiring has to be reachable by a test. The mouse's last step
(decoded packet -> cursor move -> window manager) lived inside the desktop's loop and no test
could call it; it is now `kernel/gui/pointer.c`, called by both the desktop and the test. The
same reasoning put the key dispatch in `kernel/gui/keyroute.c` in 0.5.9-m5.

Still not traced end to end: a `.exe` running in ring 3 inside the kernel. `win32_load()` parses
an image, maps it into an address space, fills its import thunks with `syscall` stubs and then
unmaps it, because nothing enters ring 3 with a PE image yet and the thunks have no gate to call.
That is the next milestone, and until it exists the docs say so in those words.

## Review: the driver layer and the scrollbar (0.5.15-m5)

Read through line by line after writing it, looking for the things that bite later.

| where | what was checked | result |
| --- | --- | --- |
| `pci.c` enumeration | loop bounds: 2 buses, 32 slots, 8 functions, 32 devices | bounded; a full table sets `truncated` and the boot says so |
| `pci.c` config access | a machine with no host bridge | answers all ones, detected first, `present = false`, nothing else runs |
| `pci.c` BARs | I/O bit, 64-bit BARs, empty BAR | type bits masked; an I/O or empty BAR returns 0, so a port number cannot be used as an address |
| `inf.c` parser | every field capped, values refused rather than truncated | a name or module that does not fit is refused, not shortened |
| `inf.c` parser | `vlen` computed from the untrimmed key length | fixed during the review: trimming the key first made the value start one byte late for `key = value` |
| `inf.c` errors | more errors than the array holds | the count keeps rising, the array stops; no overflow |
| `display.c` mode set | read back after the write; a card that refuses | old mode kept, call returns false |
| `display.c` sizes | 320..1920 by 200..1200, 32 bpp | checked before any port is written |
| `net.c` e1000 reset | poll bounded by `NET_POLL_MAX` | a card that never clears RST costs 200000 reads (tens of ms) and is refused |
| `net.c` rtl8139 | BAR truncated to 16 bits | correct for I/O space, which is 16-bit; noted in the header |
| `net.c` e1000 MAC | a card whose EEPROM has not loaded | reads zero, `mac_valid = false`, the note says "no MAC" instead of inventing one |
| `audio.c` ac97 | the 1000-read delay after a cold reset | bounded; no timing assumption beyond "some reads happen" |
| `audio.c` hda | GCTL poll in both directions | bounded both ways |
| `drvmgr.c` bind | more matching devices than the bind table holds | extra devices are skipped, not written past the array |
| `drvmgr.c` install | a file that names a module the kernel lacks | refused before the file lands |
| `drvmgr.c` remove | path built from the driver's own file name | the name comes from the directory listing, not from the INF's text |
| `drvmgr.c` rebind | install/remove no longer re-enumerates PCI | fewer reads at runtime, and a testbed bus survives a rebind |
| `bringup.c` mode set | `fbcon_init` fails at the new size | re-inits the old framebuffer and says so |
| `bringup.c` MMIO | a BAR that is not mapped | the kernel identity-maps all of 0..4 GiB (gaps uncached), so a 32-bit BAR cannot fault |
| `wm.c` scrollbar | `pos * most` and `track * rows` in 32-bit int | computed in `long`; worst case 2000 x 512, no overflow |
| `wm.c` scrollbar | the click arrives after `wm_raise` moved the array | the window is looked up again by id before use |
| `wm.c` text under the bar | long lines drawn across the bar | the text is clipped to the bar's left edge, and the wrap width reserves the strip |

Not reviewed yet, and named so it is not forgotten: the Cup/PE path (its own review is in the
0.5.10 section), the image decoders, the Lua VM's allocation bounds, and the scheduler's
preemption edges.

## 0.5.15-m5: the glass frame and the animation system

Reviewed: `kernel/gui/draw.c` (`gui_blit_region`), `kernel/gui/wm.c` (the wallpaper cache, the
glass frame, `wm_tick` and the animation state), `kernel/gui/desktop.c` (the frame loop's use of
them), `kernel/gui/shell.c` (the two commands), `tests/test_gui.c`, `tests/test_e2e.c`.

Bugs found in review and fixed before the milestone was called done:

| where | what was wrong | what it does now |
|---|---|---|
| `wm.c` `wm_set_animations(false)` | a window already in its closing animation kept `closing` set with `anim` cleared, so nothing ever moved it again: it stayed in the list and on the screen for ever | the ids are collected and closed after the walk; `test_gui` opens a window, starts its close, switches the animations off and checks it is gone |
| `wm.c` `glass_build()` | the cache was keyed on the wallpaper pointer only, so a display mode change kept a blur built for the old screen size | the cache also remembers the screen it was built for and rebuilds when that changes |
| `wm.c` `draw_glass_frame()` | a dialog's own frame colour was dropped: the tint used the window frame colour, so the gold dialog frame turned blue under glass | the tint is the frame colour the theme already chose for that window |
| `wm.c` `draw_glass_frame()` | the corner cut ran before the tint and the gloss, which painted over it, so the corner was a square of glass with a blurred pixel in it | the cut runs last; `test_gui` checks the corner pixel is the wallpaper |
| `wm.c` `wm_open()` | `anim_open()` was used above its definition | a prototype sits with the other statics |

Limits that are known and are not bugs:

| area | the limit | why it is acceptable |
|---|---|---|
| hit tests during an animation | `wm_hit`, `wm_content_rect` and the scrollbar use the window's final rectangle while the frame is drawn smaller | the animation is 150 ms and the mismatch is a few pixels; moving every hit test onto the animated rectangle would put the animation into the input path, which is where a click must never wait |
| a window narrower than 40 px | falls back to the classic frame for those frames of the open animation | the smallest window the manager allows is wider than 40 px, so only a window opened already tiny can reach it |
| the glass cache | 512x384 pixels of static memory, two copies | fixed size, no allocation, and the two copies are what make the corner sharp |
| the blur radius | 4 at a third of the screen | a bigger radius costs the same (sliding sum) but washes the frame out |
| `wm_tick` | the desktop calls it once per frame; nothing else does | the manager has no clock of its own, which is what makes it testable |

## 0.5.16-m5: Cinder apps, the machine and the loader

Reviewed: `kernel/cinder/vm.c`, `kernel/cinder/builtins.c`, `kernel/cinder/cinder.h`,
`tools/cinderbc.py`, `tools/cinderdis.py`, `kernel/gui/cinderapp.c`, `kernel/gui/startmenu.c`
(the menu that builds itself from the tree), `kernel/gui/apps.c` (the new app kind),
`kernel/core/bringup.c` (the embedded apps), `tests/test_cinder.c`, `tests/test_apps.c`.

The review here was mostly the test doing it: the machine was written, run against a compiled app,
and the wrong output led to each bug below. Two more came out of the disassembler and two from
looking at a rendered screenshot, which is why the list has both kinds in it.

| where | what was wrong | what it does now |
|---|---|---|
| `vm.c` `CI_GET`/`CI_SET` | the stack holds table, key, value, and the code popped two and treated the key as the table: every `t[k] = v` in every app stopped with a type error | the two cases are separate and pop what they need; `demo.cin` fills a table of squares |
| `vm.c` `CI_CALL` | a call reserved no slots for the callee's locals, so `is_prime`'s `d` wrote into the top level's locals: the app printed the wrong squares | `CALL` carries the callee's local count and the frame gets that many slots; the format went to version 2 and a version 1 file is refused by name |
| `vm.c` `cinder_make_str` | the string pool had no reclamation, so any loop that built strings died after about twenty turns | mark, sweep and compact on the pool, with the stack, the constants and the table fields as roots; 500 allocations out of 64 objects are in `test_cinder` |
| `vm.c` `cinder_load` | it `memset` the whole machine, so the builtin table and the output sink the launcher had just set were wiped: every app called builtin 0 of nothing | loading resets the app's state and keeps the machine's wiring |
| `vm.c` `cinder_run` | a step that failed without naming an error reported a type error, so a truncated instruction was reported as the app's mistake | a failure with no sentence of its own is the damaged-file sentence |
| `vm.c` division | `x / 0` reported a type error, and `INT64_MIN / -1` was signed overflow (undefined behaviour in C); `+`, `-` and `*` could overflow the same way | a named "the app divided by zero", the one undefined quotient guarded, and add/sub/mul in unsigned arithmetic so an overflow wraps and the app sees a number |
| `builtins.c` `str` | `str(true)` and `str(nil)` were type errors while `say(true)` printed `true`: the two printers disagreed | `str` prints any value through the machine's own printer, so `str` and `say` cannot drift apart |
| `tools/cinderbc.py` `for` | a descending `for` never ran: the step `-1` was not recognised as a negative literal, and the exit test jumped on the wrong polarity (`for i = 3, 1, -1` summed to 0) | the direction comes from a literal step, and a downward loop exits on `JNZ` of the `LT` test; `edges.cin` sums 6 and the test checks the line |
| `tools/cinderbc.py` `for` | a computed step silently chose the upward test, which is a loop that runs the wrong way with nothing said | a step that is not a number written in the loop is a compile error with a line number |
| `kernel/gui/startmenu.c` | the menu sized itself from the chrome constants, so its last row was drawn half off the bottom ("many.cin" and "Close menu" were the ones that went missing), and the context menu had the same bug | the menu asks the window manager for the content height and grows a row at a time until every row fits, then sits on the taskbar |

Limits that are known and are not bugs:

| area | the limit | why it is acceptable |
|---|---|---|
| one machine | `struct cinder` is 63 KB of fixed pools and there is one, so one app runs at a time | each window keeps its own captured output, so two Cinder windows still show their own app's result; a second machine would double the .bss for a case the desktop does not have |
| captured output | 40 lines of 78 columns per window | past that the window says more output was cut; an app that needs a transcript needs a file, which is the next layer |
| `CALL` targets | a function is an address, so there are no closures and no upvalues | named functions at the top level cover what the apps do; a closure would need a heap object the app could forge |
| the compiler | 60 locals per function, 256 constants, 16 KB of code | a compile error with a line number, not a runtime surprise |
| `for` steps | a literal number only | the direction decides the exit test; a computed step would have to be decided at run time, and the honest small-language answer is to refuse it |

## 0.5.16-m5 - review of the Win32 message loop and the shell's peimports

Reviewed: kernel/core/win32.c (the whole host runner), kernel/core/msgq.c, the binding table and
every host thunk it names, tools/wintest/loop.S, tools/wintest/loop.ld, tools/mkpexe2.py, the
new peimports command in kernel/gui/shell.c, and the new blocks in tests/test_exe.c.

Bugs found and fixed in this review:

| # | What was wrong | Why it was invisible | Fix |
|---|---|---|---|
| 1 | mkpexe2.py wrote the hint/name table at RVA 0x2200 while .rdata declared 0x200 bytes, so the table was past the section's end | pe_rva_to_off correctly refuses an RVA outside its section, so walk_imports silently resolved nothing and the program ran with an unbound IAT | .rdata declares RDATA_SIZE 0x400 and the file is sized to hold it |
| 2 | walk_imports returning 0 raised no error of its own | the loader then called the entry point anyway, and the first call jumped to a hint RVA (pc 0x2200) | imports is now reported and a zero count means every import is denied by name; the program cannot silently run unbound |
| 3 | no per-run reset: classes and windows accumulated, so the second program's class slot was full and its window got no WndProc | a single program per process looked fine | reset_run_state() at the top of win32_run |
| 4 | img_at rejected every pointer outside the image, so the program's own stack (its MSG, its WNDCLASSEXW) was refused | the failures looked like "no message" rather than "bad pointer" | the runner records this thread's stack (RLIMIT_STACK) and treats it as program memory; anything else is still refused, and GetMessageW now names a bad MSG pointer in result.failed |
| 5 | the program's WndProc was called through a plain (SysV) function pointer | the program read the wrong register as the message id, so it handled every message as "not mine" and the loop never quit | the pointer is declared __attribute__((ms_abi)), as every host-to-program call must be |
| 6 | loop.S called its imports without reserving the 32 bytes of shadow space and without RSP 16-byte aligned at the call | the callee's prologue (and the sanitizer's) spilled with movaps on a misaligned stack | RBX is the frame above the shadow space, and wndproc reserves 0x28 before it calls |
| 7 | the ExitProcess call used the wrong IAT slot (the first table's terminator, which is zero) | it only ran at the very end, and a null call under ASan reports pc 0 with no stack | ExitProcess is called through iat+80, the second table's first slot |

Added after that review, and reviewed with it: TranslateMessage now does what Windows does with
a printable key press - it queues the WM_CHAR the key types behind the WM_KEYDOWN - because a
text control reads characters, not key codes. win32_result.chars counts them and the test asserts
three characters for three keys, and none for the run with no keys.

Known limits, stated rather than hidden:
- Keyboard input is ASCII (0x20 to 0x7E) only: no keyboard layout, no dead keys, no WM_UNICHAR,
  no WM_SYSKEYDOWN, and no Ctrl/Alt chords yet.
- The host runner shares this process's stack with the program, so a wild pointer that lands
  inside the stack region is accepted and crashes the test process instead of being refused.
- No structured exception handling, no unwind information: a fault inside a program takes the
  host process down, which is loud but is not a Win32 exception dispatch.
- The binding table covers ten user32 imports and six kernel32 imports. A program that imports
  anything else is refused before its code runs, and the refusal names the import.
- GDI is not bound yet: a program can open a window and receive input, but cannot draw.

Not covered by this review: the kernel's own win32_load path shares walk_imports but has not
been exercised on a machine, and the kernel-side pe_load/vmm wiring is unchanged by this work.

### Addendum: the three-table import writer and the GDI bindings

Reviewed: tools/mkpexe2.py's import layout, the eleven new host thunks, the image-stays-mapped
change and reset_run_state().

One real bug found here: the INT blocks were spaced 0x80 bytes apart while a table can hold 24
entries (192 bytes), so the first table's null terminator landed on the second table's first
entry and every import from the second DLL resolved to the first DLL's name. Spacing is now
MAX_PER_DLL + 1 slots and the writer refuses a list that does not fit.

Still open, and named rather than hidden: a program that handles WM_PAINT corrupts the title and
size of the window it created, with the paint never delivered during the run. docs/STATUS.md
records the symptom and the next step.

### Addendum: file layout in the PE writer

Reviewed `tools/mkpexe2.py` section placement after the paint bug. .rdata now starts at raw
0x1000 (RVA 0x2000) so a code blob can grow to 0x1000 bytes before it can touch the import
descriptors, and the writer refuses to build a blob that would cross the boundary. Checked the
other hand-built PE writer (`mkpeexe.py`) for the same shape: its .rdata sits clear of .text.
Remaining risk: neither writer checks that the IAT RVA range and the descriptor range do not
overlap for unusually large import lists; the current 23-import ceiling is well inside.
## 0.5.17-m5: the shell as a shell, and a software rasteriser

Reviewed `kernel/gui/shell.c` (the whole file), `kernel/gpu/gl.c`, `kernel/gpu/gl.h`,
`kernel/gpu/gl_sin.h`, `tests/test_gl.c`, the shell section of `tests/test_apps.c`, and the
`shell` and `gl` scenes in `tests/mkshot.c`. `make test` is green with ASan and UBSan on;
`tests/test_apps` is 139 checks, `tests/test_gl` is 95.

### Bugs found by the new tests, and what proves each fix

1. A pipeline carried nothing. `shell_exec` handed each stage the address of the capture buffer,
   and the next stage clears that same buffer before running, so every stage after the first read
   an empty string. Now each stage's output is copied into a second buffer before the next stage
   starts. Test: `echo one two three | wc` reports "1 lines, 3 words, 14 bytes"; the byte count is
   exact, so a stray byte or a lost one fails it.
2. `echo hi > f` wrote a trailing space. The space before `>` stayed in the stage text, so the file
   was one byte longer than the text. Stages are now trimmed of trailing spaces after the redirect
   is cut off. Test: the file written with `>` and appended with `>>` is exactly 15 bytes and
   `wc` says so; `ls` shows 19 for the two-line file in the screenshot.
3. `source` ran each script line's output twice. The nested `shell_exec` set `capturing = true`,
   so the inner call collected the output, emitted it, and left it in the buffer the outer call
   then emitted again. Capture buffers are now per nesting level (SHELL_CAP_DEPTH 5) and the outer
   buffer stays empty. Test: the script's second line is counted in the window and must appear
   exactly once.
4. `grep <text> <file>` could not work: the needle was the whole remainder of the line, so it
   searched for "and /Home/note.txt". The needle is now the first word and the file the second,
   matching the help text. Test: `grep and /Home/pipe.txt` finds the line.

### The rasteriser, and the one bug the picture found

`kernel/gpu/gl.c` is integer only (16.16 fixed point, a 91-entry sine table with its symmetries).
Reviewed for the things that go wrong in this kind of code:

- The perspective divide multiplies before it divides and checks `w <= 0` first, so no division by
  zero and no triangle from behind the eye. What it does *not* do is clip: a triangle with one
  vertex behind the eye is dropped whole. That is stated in the header and tested.
- `mat_mul` builds into a temporary before copying, so `mat_mul(m, m, t)` is safe. The comment
  said otherwise and was corrected.
- The rasteriser works in doubled coordinates so pixel centres are whole numbers; `area`, the three
  edge functions and the depth interpolation all use the same space. Mixing pixel and doubled
  coordinates was the first version's bug: nothing drew at all.
- Depth is `(ndcz + 1) / 2` from the clip-space z, which is correct for a frustum and correct for an
  ortho whose near and far planes bracket the geometry in front of the eye. The test scene was
  wrong first (near behind the eye), not the matrix.
- The depth buffer belongs to the viewport: it holds `vw * vh` entries indexed from the viewport's
  own corner, and `gl_clear` resets them. Three panels drawn with one buffer and one clear hid each
  other's faces - the hollow cube in the first screenshot. Each panel now clears its own, and
  `gl.h` says so where a caller will read it.
- The `gl` scene's viewport was a tall rectangle at first, which stretched the cube; a square
  viewport fixed it. Both were picture bugs, not maths bugs, which is why the screenshot is part
  of the review and not a decoration.

### Still open, named rather than hidden

- No near-plane clipping, no back-face culling, no textures, no lighting, no blending, no client
  state beyond the two matrices. A face seen exactly edge-on can degenerate; the demo avoids it by
  turning the cube in steps.
- `gl_vertex` holds one primitive at a time (three or four vertices), so a long triangle strip has
  to be issued as separate `gl_begin`/`gl_end` pairs. Stated in the header.
- 16.16 multiply overflows silently for coordinates beyond about +/-32768 units. Nothing in the
  tree draws that far, and the tests do not cover it.
- The shell has no control flow: no `if`, no `while`, no `for`, no `&&`/`||`, no quoting, and no
  globbing. `source` runs a file of plain lines. docs/SHELL.md says so.
- Nothing here has run on a real machine. The rasteriser, the shell and the desktop are host-tested
  only; whether the image boots is still unknown.

## Addendum: personality manager and Lua translator
Reviewed kernel/core/personality.c, ltrans.c and the win32.c thunk fallback. Findings: ltrans
reads a string argument through the raw pointer (safe on the host, unsafe for ring 3 until a
copy-in exists, so the kernel path is left unwired on purpose); register count is clamped to 4;
result strings are capped at 255 bytes; every failure path returns 0 and counts. No defects
open beyond the listed limits. Tests: test_exe 92 checks, make test green.

## 0.5.18-m5 full review (final)
Reviewed: smoke.c, ember.c, glapp.c, cinderapp.c, netstack.c, pcm.c, ltrans.c, win32.c (check_imports), sysgen.c, vfs.c cap change.
Defect found by review: the smoke "pe-load" line first used win32_load, whose host build only parses and counts imports, so it
reported "24 bound, 0 denied" without asking anyone. Fixed: win32_check_imports() asks the DLL registry (personality gate
included) the same way the kernel loader does, in both builds. Truth: the registry answers 2 of notepad.exe's 24 imports (the
rest are gdi32/menu/window calls only the host binder knows). pe-load is therefore UNSUPPORTED with the first missing name
(user32.dll!RegisterClassExW), not PASS. Tested in test_apps.
Other findings and limits: ltrans reads string pointers raw (kernel path unwired); smoke buffers ~230 KB off[], 64 KB zb[],
16 KB blob[], 60 KB machine are static, plus a 3 MB host-only screen; VFS_OWNED_CAP raised 8192 -> 10240 so the 10240-byte PE fits;
one static Cinder machine is shared by apps (safe because runs are serial, not reentrant); glapp panels clear their own depth
region; Ember state resets on Enter/F5; smoke runs at desktop init and every failure is logged, never stops boot.
Results: host smoke 6 pass, 0 fail, 3 unsupported. Expected kernel: 4 pass, 0 fail, 5 unsupported (pe-load, pe-run, gdi, network, audio).
Not run on a kernel: no QEMU here.

### 0.5.18-m5 addendum: the Win32 path made real on the kernel (ring 0)
The earlier entry above says pe-load was UNSUPPORTED because the kernel DLL registry answered 2 of 24 imports. Closed:
the kernel now runs a PE the way the host test bed does. win32_run, the whole personality binding table and the Lua
translator fallback compile into the kernel (same source, `#ifdef HOST_TEST` only for mmap, getrlimit and printf).
win32_check_imports asks that same binding table in both builds, so pe-load is the same question everywhere.
How it runs: image copied into a 128 KiB arena the linker places in the first 4 MiB and the page mapper maps R/W/X (everything
else stays NX); the entry runs on a private 64 KiB stack through kenter(); ExitProcess unwinds with ksetjmp/klongjmp
(kernel/core/kjmp.h, x86-64 asm, checked on the host by tests/test_kjmp: round trip, stack switch, unwind from a nested
Microsoft-ABI call, callee-saved registers). After the entry returns, clicks and typed characters reach the window
procedure through win32_pump (keyroute sends WM_CHAR to a focused Win32 window); a posted quit closes it.
Risks, stated: ring 0 means NO ISOLATION, a bad program can overwrite the kernel; the program must fit 128 KiB and has no
relocations support beyond what the host bed has; pointer checks on the kernel accept the image and a window around the current stack.
Boot does not start a program unasked: boot smoke reports pe-run/gdi UNSUPPORTED ("type: smoke"); `smoke` and `exe` run it.
NONE of this kernel path has been executed on a CPU here: compiled and linked for the kernel, the asm primitives and the whole
personality are host-tested. A boot is the first real test.

## 0.5.19-m5: ring 3 for Win32 programs, and fault containment

Reviewed: `kernel/core/pe_load.c` (the hook), `kernel/core/win32.c` (the gate, the retained
backing stores, the checked pointer path), `kernel/core/spark_call.c` (selector dispatch),
`kernel/core/bringup.c` (`win32_start_in_cup`), `kernel/gui/shell.c` (`exe3`),
`kernel/fs/sysgen.c` (the two fault programs), `tests/test_gate.c`, `tests/test_peload.c`.

### The gate

A PE in its own Cup imports a name the same way as before. `pe_load` asks a global hook
(`pe_stub_hook`) first; if a hook is installed and claims the name, the thunk page receives
twelve bytes of stub code instead of an address in the kernel:

```
mov $SEL,%eax        ; the binding's selector: 0x10000 + 1 + index
syscall              ; the one syscall instruction the program is allowed
ret
```

`syscall_dispatch` routes selectors `0x10000..0x10FFF` to `w32_gate_call`, which finds the
binding by index, reads the four register arguments plus the stack arguments the stub left
above its return address, calls the real binding (12 argument slots, Microsoft ABI), and returns
with `rax` carrying the result and the stack untouched. `DispatchMessage` gets its own selector
(`BINDING_COUNT+1`) because the window procedure is program code and must be called in ring 3,
not from the kernel.

Checked pointers: while a gate call is active every pointer the binding takes is validated
against the program's arena with `gate_ok` before a byte is read or written. `wide_at`,
`text_out` and the window-procedure argument walk all use that path. A bad pointer returns
FALSE (or the binding's failure value); the memory outside the arena is never touched, which
`test_gate` asserts byte for byte.

Painting without the kernel on the program's stack: a window now keeps a backing store
(`back`, `bsurf`, `bw`, `bh`). BeginPaint/EndPaint and the paint callback draw into it,
`win32_paint_window` blits it, and ShowWindow/UpdateWindow/InvalidateRect queue a WM_PAINT so the
program can paint the way a real one does. The buffers are freed in `reset_run_state`.

`exe3` runs a program this way. It is batch mode: GetMessage ends the loop when the queue is
dry, so the window keeps the last frame it painted and input typed after it returns does not
reach it. `exe` keeps the ring-0 interactive path, deliberately, as the fallback.

### Fault containment

Two real PEs are generated into the image: `/Apps/fault-low.exe` writes one byte to address
0x1000 (below the image), `/Apps/fault-kernel.exe` writes to 0x200000 (the kernel's own text).
Both then call ExitProcess with 99, so if the write is contained the exit code is the only
visible effect.

What is proven on the host: the gate refuses the pointers, the run reports the fault, the kernel
structures the test then reads and writes are unchanged, and the exit hook fires. What is NOT
proven anywhere: that a real page fault in ring 3 kills only the program. There is no QEMU in
this sandbox, so ring 3 has never executed on a CPU. The page-fault handler, the Cup's faulted
flag and the `cup_kill` path are the mechanism that would do it; a boot is the first test of it.

### Test results

`tests/test_gate.c`, 45 checks: the stub bytes and selector patching, the DispatchMessage stub
differing from a binding's, a full RegisterClass/CreateWindow/ShowWindow/GetMessage/BeginPaint/
TextOut/EndPaint cycle through the gate, a render showing the retained pixels, out-of-arena
pointers refused with the memory outside untouched, ExitProcess routed to the exit hook, and a
call with the gate inactive returning 0 instead of reaching a binding.
`tests/test_peload.c` gained a hook section (85 checks now): a hook's bytes become the thunk, the
IAT points at it, and a declining hook falls back to the registry.
`make test` green: 7 host suites pass, 2 report unsupported (they need the machine).

### Limits, stated plainly

- Ring 3 is batch mode and has never run on a CPU here.
- The gate dispatch is a weak-extern lookup in `syscall_dispatch`, so a kernel built without
  `win32.c` still links.
- The two fault programs are proven as policy on the host; the page-fault kill needs a boot.
- A ring-3 program still has to fit the 128 KiB arena and still gets the 24-import notepad-class
  surface (plus the gdi32/user32 set the binding table now covers).

## 0.5.20-m5: opengl32.dll as a native library

Reviewed: `kernel/gpu/glapi.c` (every entry point), `kernel/gpu/gl.c` (what the entry points
needed from the rasteriser), `kernel/core/win32.c` (the `abi` column of the binding table, the
stub's xmm spill, `w32_gate_call`, `glapi_drawable`), `kernel/core/cup.c` and `cup.h` (the scratch
page), `kernel/arch/x86_64/cpu.c` (SSE for the float ABI), `kernel/fs/sysgen.c`
(`/Apps/glcube.exe`), `tools/wintest/glcube.S`, `tests/test_glapi.c`, `tests/test_gate.c`.

`opengl32.dll` is a native library: 34 entry points compiled into the kernel, registered in the
personality's binding table next to user32, gdi32 and kernel32, and calling `kernel/gpu/gl.c`
directly. There is no Cinder machine, no Lua translator and no interpreter between a program's
`opengl32.dll!glVertex3f` and the rasteriser: it goes through the same ring-3 gate as
`user32!CreateWindowExW`, one syscall in, pixels out.

### The float ABI, which was the hard part

A Windows OpenGL function takes its float arguments in xmm0-xmm3, and this kernel is built with
`-mgeneral-regs-only` and keeps no FPU state. So both call paths put the raw bits where an integer
argument can reach them:

- **Ring 3.** The import stub now starts with `sub $32,%rsp` and spills xmm0-xmm3 below the return
  address; the gate copies them into the last four of sixteen argument slots, so a handler reads
  `(a0..a3, x0..x3, s0..s7)`. The Cup maps one extra page under the user stack for that spill, and
  `win32_gate_scratch` gives the program a page for the text `glGetString` returns.
- **Host test bed.** A generated stub per import, `movabs $handler,%r11; movabs $tramp,%rax;
  jmp *%rax`, in a 32-byte slot of one RWX page, into a shared trampoline that spills the four xmm
  registers and the eight stack arguments.

`f2fix` turns the bits of an IEEE-754 single into the 16.16 the rasteriser works in, in integer
arithmetic only (denormals, infinities and NaN become 0). `cpu_enable_protections` now clears
CR0.EM and sets CR0.MP and CR4.OSFXSR|CR4.OSXMMEXCPT: without those, the first SSE instruction a
program executes faults, and every float argument goes through one.

Three bugs this cost, each found by a test rather than by reading:

1. A binding declared without `ms_abi`. The gate then shifted every argument by one, and
   `wglMakeCurrent` received the stack pointer as its window.
2. The host stub jumped to the trampoline with a relative `jmp`. The stub page and the kernel's
   text can be further apart than a 32-bit displacement reaches, and the call landed in unmapped
   memory. Both addresses are absolute now, and the page is kept for the life of the process
   because a program's import table still points into it.
3. `sync_drawable` reset `depth_test` from the presence of the depth buffer on every call, so the
   `glEnable(GL_DEPTH_TEST)` a program made was silently undone by its next `glClear`.

### The entry points, as they really are

| entry point | real / accepted and ignored / missing |
| --- | --- |
| `glClear` | real: colour and depth, from `glClearColor` and `glClearDepth` |
| `glClearColor`, `glClearDepth` | real: the colour and the depth value `glClear` uses |
| `glViewport` | real: the pixel rectangle drawing lands in |
| `glMatrixMode` | real: modelview and projection; `GL_TEXTURE` is `GL_INVALID_ENUM` |
| `glLoadIdentity` | real |
| `glPushMatrix`, `glPopMatrix` | real: 8 deep, the GL minimum; a ninth push is `GL_INVALID_OPERATION` |
| `glFrustum`, `glOrtho` | real: perspective and orthographic projections |
| `glTranslatef`, `glRotatef`, `glScalef` | real: post-multiplied, so the order is GL's order |
| `glBegin`, `glEnd` | real: `GL_TRIANGLES`, `GL_QUADS`, `GL_TRIANGLE_STRIP`, `GL_QUAD_STRIP` |
| `glVertex2f`, `glVertex3f` | real |
| `glColor3f`, `glColor4f` | real; alpha is parsed and ignored |
| `glEnable`, `glDisable` | real for `GL_DEPTH_TEST`; the caps below are accepted and do nothing |
| `glDepthFunc` | real: `GL_LESS`, `GL_LEQUAL`, `GL_ALWAYS`; anything else is `GL_INVALID_ENUM` |
| `glShadeModel` | real: `GL_FLAT` and `GL_SMOOTH` |
| `glGetError` | real, and reading it clears it |
| `glGetString` | real: VENDOR `Emberix`, RENDERER `Emberix software rasteriser`, VERSION `1.1 Emberix`, EXTENSIONS empty |
| `wglCreateContext` | real: one context; a second returns 0 |
| `wglMakeCurrent` | real: binds it to a window and gives it a depth buffer |
| `wglGetCurrentContext`, `wglDeleteContext` | real: the handle, and dropping it with its depth buffer |
| `wglSwapBuffers` | real: the window repaints what was drawn |
| `glNormal3f` | accepted and ignored: there is no lighting |
| `glFlush`, `glFinish` | accepted and ignored: every triangle is drawn when `glEnd` returns |
| `glEnable`/`glDisable` of `GL_BLEND`, `GL_LINE_SMOOTH`, `GL_POLYGON_SMOOTH`, `GL_LIGHTING`, `GL_NORMALIZE`, `GL_SCISSOR_TEST`, `GL_AUTO_NORMAL`, `GL_TEXTURE_2D` | accepted and ignored, so a program that sets up for them still runs |
| textures, lighting, blending, stencil, display lists, eval/feedback/selection, client arrays, `glDrawPixels`, `glReadPixels`, `glBitmap`, `glLineWidth`, `glPointSize`, `glPolygonMode`, `glCullFace`, `glFrontFace`, `glDepthMask`, every `glGet*` but string and error, `wglShareLists`, `wglGetProcAddress` (returns 0), the layer-plane calls | missing. An unsupported entry point is not in the table at all, so the program does not load and the loader names the import that was refused. |
| `ChoosePixelFormat` (gdi32) | real: reads the program's `PIXELFORMATDESCRIPTOR` through the gate, refuses one that does not ask for `PFD_SUPPORT_OPENGL`, and answers with the one format there is |
| `SetPixelFormat` (gdi32) | real: accepts that format on the window, `FALSE` for any other |
| `DescribePixelFormat` (gdi32) | real: writes the 40-byte descriptor back into the program's own memory |

A bad state or a bad enum sets a GL error instead of corrupting anything: `glBegin` inside
`glBegin`, `glEnd` alone, a vertex outside `glBegin`, a matrix stack overflow or underflow, a
negative frustum, `glEnable` of an unknown cap, `GL_POINTS`/lines/fans/polygons. `test_glapi`
checks each one, and checks that drawing still works after all of them.

### What the rasteriser gained

Depth testing with a function (`GL_LESS`, `GL_LEQUAL`, `GL_ALWAYS`) against the window's own depth
buffer, sized to the drawable when the context is bound and freed with it; a modelview and a
projection matrix stack eight deep; quad strips assembled in pairs; and smooth shading, where the
three vertex colours are weighted by the same edge functions as the depth, so a face with three
different corner colours shows a gradient instead of one flat colour.

### The PE writer, for the program side of this

Three things had to change in `tools/mkpexe2.py` before a hand-written program could exercise the
pixel-format path, and each of them is a real limit a program writer meets:

- **Four libraries per image, not three.** A GL program imports opengl32, user32, kernel32 and
  gdi32. The writer now lays out four import tables, at 0x30A0, 0x3160, 0x3220 and 0x32E0, with
  the name tables and the hint/name strings after them, and `tools/wintest/loop.ld` places the
  matching sections so `call *iat4+0(%rip)` is a symbol and not a number. The first attempt put a
  DLL name string on top of the first import table, which the loader then patched over: the
  program loaded and called through a zero slot.
- **Eight kilobytes of code, not four.** `.text` is two 4 KiB pages now, so `.rdata` moved to RVA
  0x3000.
- **A file whose size does not depend on the code size.** `.rdata`'s file offset follows the code,
  aligned, so every program is 5 to 8 KiB on disk whatever its code size. That matters because the
  image's writable pool holds these programs: the earlier layout grew every PE past the pool's
  10240-byte cap and the notepad stopped fitting, which is how the cap was found.

`tests/test_apps` caught the last one (18 failures, all from a file that would not fit). It also
caught the paint bug below.

### A stack window that was one page too tight

`host_begin_paint` writes the program's `PAINTSTRUCT` through `img_at`, which accepts a program
stack address only inside the window `note_host_stack` records. That window ended one page above
the frame that started the run, and a paint happens later, inside `wm_render()` from a shallower
caller: the `PAINTSTRUCT` was above the ceiling, the write was refused, `BeginPaint` returned 0 and
the program passed its uninitialised `hdc` 0 to `TextOutW`, which drew nothing. GDI text stopped
existing and the smoke self-test's `gdi` line failed. The window is a megabyte above that frame now
down to the rlimit, with the reason written at the site. `tests/test_apps`, 568 checks, covers it.

### The test, and the numbers

`tests/test_glapi.c`, 22272 checks. Every check that matters reads pixels: the state machine is
driven through the real gate with the floats where a Windows program leaves them, the window is
rendered, and the frame buffer is counted. It covers the version string, a quad and its two
triangles, strip and quad-strip assembly, the depth test deciding the same way whichever order the
triangles arrive in and the last one winning when the test is off, smooth against flat shading, the
matrix stack's depth and its restore, every error case above, and a call with no current context.

Then it runs `/Apps/glcube.exe`, a real PE with 32 imports, through `win32_run`: the program
registers a class, opens its window, creates a GL context, checks `glGetString(GL_VERSION)` starts
with `1`, and paints six coloured quads as a turning cube in a message loop. It exits 0 and the
front face covers 18029 pixels of the window.

Measured on the host, and the same at `-O2` without sanitizers, so these are the rasteriser's
numbers and not the sanitizer's:

- **about 810000 vertices/s** (270000 triangles/s) when the triangles are too small to be fill
  bound: this is what the gate call, the float conversion, the transform and the setup cost per
  vertex.
- **about 2300 triangles/s** when each triangle covers the viewport, which is about 170 million
  pixels a second: at that size the fill and the depth test are the cost, not the vertex path.

### Limits, stated plainly

- No textures, lighting, blending, stencil, display lists or client arrays. Alpha is ignored.
- One context, bound to one window. No `wglShareLists`, and `wglGetProcAddress` returns 0 because
  only the 1.1 core is there.
- There is one pixel format, not a list: a program that asks for 16 colour bits, no depth buffer or
  a single-buffered window is told format 1 anyway, because that is what the rasteriser and the
  window layer can give it.
- Only triangles and quads: no points, lines, fans or polygons.
- The depth buffer is allocated per window up to 1024x768 and the drawable is the window's client
  area; there is no scissor, and no clipping beyond the viewport.
- All of this is host-tested. A ring-3 program has never drawn through it on a CPU: the gate, the
  xmm spill and the scratch page are proven by the host test bed's trampoline and by `test_gate`'s
  stub bytes, not by a boot.

## 0.5.21-m5: the e1000 ring, the AC'97 stream and the Vulkan shape

Reviewed: kernel/drivers/{e1000.c,e1000.h,ac97.c,ac97.h,audio.c,audio.h,net.c,net.h,drvmgr.c},
kernel/gpu/{vk.c,vk.h,gl.c,gl.h}, kernel/gui/{vkapp.c,vkapp.h,smoke.c,shell.c},
tests/{test_e1000.c,test_ac97.c,test_vk.c,test_drvmgr.c,test_apps.c}.

Bugs found and fixed in this milestone, in the order they bit:

- `audio.c` formatted the failure note into its own buffer: the call passed `ac97_why` as both the
  destination and the `%s` argument, so a failed play would have printed whatever that overlap
  produced. Start and play keep separate notes now, and a flag says which one `audio_note` returns.
- `tests/test_drvmgr.c`'s fake audio port set stopped compiling when `struct audio_io` grew byte
  accessors: `error: missing initializer for field 'in8' of 'const struct audio_io'`. The fake
  needed them because the AC'97 bus-master registers are byte wide.
- `tests/test_vk.c` counted culling at the wrong layer: a culled triangle is still emitted, so the
  number of triangles drawn says nothing about it. The test counts pixels.
- `tests/test_vk.c` multiplied a rotation matrix that had never been set to the identity, and read a
  row-major matrix's translation from index 12 (it is column 3, index 3).
- `kernel/gui/vkapp.c` put a 1.3 KiB `struct vk_device` on the paint stack. A paint runs on the
  kernel stack, which is the stack a PAINTSTRUCT overflowed once before; the device is file-static
  next to the depth buffer now.
- The smoke report's tenth line broke two assertions that counted nine; the counts, and the fact
  that the `vulkan` line is a PASS rather than a skip, are asserted explicitly.

### The tests, and the numbers

`tests/test_vk.c`, 241 checks. Every state change is read back as pixels: depth writes off let a
far triangle repaint what a near one drew, each cull mode drops exactly one winding, an alpha blend
lands strictly between the two colours, an additive blend saturates to white, a translated
descriptor moves the triangle a quarter of the screen, a half tint halves the colour exactly, a
draw with no pipeline bound is refused and counted, a command buffer still recording refuses to
submit, an overfull buffer reports instead of overrunning, and a two-pipeline frame draws five
triangles with the additive one brightening the centre pixel from e02020 to f050ff.

`tests/test_e1000.c` 241 checks, `tests/test_ac97.c` 34, `tests/test_apps.c` 575 (including the
`vk` window: 13 triangles, fence signaled, cube colours on its pixels), `tests/test_gl.c` 95,
`tests/test_glapi.c` 22272, `tests/test_drvmgr.c` 57. `make -s all` exit 0, kernel 950800 B, image
1048576 B; `make -s test` prints "all host tests passed" and "all Lua tests passed".

### Limits, stated plainly

- No boot has run any of it. The e1000 and AC'97 sequences are checked against their host models,
  not against silicon; the driver's own note says which stage it reached when something does not
  answer, and the smoke lines stay UNSUPPORTED rather than passing on a guess.
- The Vulkan layer is a shape, not the API: no instances, layers, swapchains, images, samplers,
  shaders, descriptor pools, memory types, semaphores or multiple queues, and submission is
  synchronous, so the fence is signaled when submit returns.
- The rasteriser still does no clipping beyond dropping a triangle with a vertex behind the eye, so
  a large triangle that crosses the eye plane disappears instead of being clipped.

## After 0.5.21-m5: the 8139, the receive vector and Vulkan images

Reviewed: kernel/drivers/{rtl8139.c,rtl8139.h,net.c,net.h,e1000.c,e1000.h}, kernel/arch/x86_64/idt.c,
kernel/gpu/{gl.c,gl.h,vk.c,vk.h}, kernel/gui/{vkapp.c,smoke.c,shell.c},
tests/{test_rtl8139.c,test_vk.c,test_net.c,test_apps.c}.

Bugs found and fixed, in the order they bit:

- `tests/test_rtl8139.c` carried a helper it stopped using: `error: 'wr32p' defined but not used`.
- `kernel/drivers/net.c`'s new port accessors were outside the `#ifndef HOST_TEST` block, so a host
  build saw `error: 'hw_in16' defined but not used`; they moved inside it, where the only caller is.
- `kernel/gui/vkapp.c` recorded the textured draws AFTER `vk_cmd_end`, so they were refused and the
  frame drew 13 triangles instead of 15 while the status line still said what it expected. The
  recording now closes after every draw, which is the rule the layer enforces.
- The same file needed `frames_init()` inside the frame recorder: the boot self-test calls the
  recorder without ever opening a window, so the texture and the swapchain did not exist there.
- `tests/test_vk.c` expected the wrong texel at a known pixel: texture v grows upward in object
  space, so the image's second row lands at the top of the screen. The assertion now names that.
- Both card probes still wrote "no packet path yet" in their note, which stopped being true when
  the e1000 ring landed. They say "packet path started by net_start" now, and test_net asserts it.

### The tests, and the numbers

`tests/test_rtl8139.c` 52 checks (init programming and the RBSTART echo, transmit slot rotation
with the bytes really in the slot, a card that never finishes costing the bounded wait, a short
frame refused, receive through CBR with the published CAPR, a bad packet counted and skipped, a
small caller buffer dropping the packet, a packet across the 8 KiB boundary returned whole with
the read pointer wrapped, and the net_link seam both ways). `tests/test_vk.c` 330 checks now,
including images, the sampler's clamped edges, a textured quad whose four texels all reach the
screen, a half tint halving every texel exactly, the fallback to flat colour when a set carries no
image, a swapchain acquire/present pair with pixel-for-pixel comparison, and the two descriptor sets:
one transform, two images, one submit. test_apps 593,
test_gl 95, all suites green, kernel 959088 B, image 1048576 B.

## Milestone: 0.5.22-m5, the two descriptor sets

Reviewed with the rest of the Vulkan work: `vk_cmd_desc_set`, the set table in `vk_queue_submit`,
`draw_one`'s merged view, and `vkapp_frame`'s recording.

Found and fixed:

1. **`vk_desc_texture()` does not make a descriptor set valid.** It fills in the image and the
   sampler and leaves `valid` alone, so a set built only by `vk_desc_texture` was refused by
   `vk_cmd_desc_set` with no reason a caller could see. The rule is now written down where the
   function is declared: a set starts from `vk_desc_uniform` or `vk_desc_identity`. The test that
   caught it built a set exactly that way.
   *Test:* `test_vk`, "two descriptor sets", the `vk_cmd_desc_set(&cb, 1, &t_set)` checks.

2. **Descriptor state does not survive a submit.** The first version of the test changed set 1
   between two submits and expected set 0 to still be bound; it is not, and that is the correct
   behaviour for this device (a submit starts with no sets bound, the same way it starts with no
   pipeline). The test now proves the real property: one set 0, two different set 1 images, two
   draws, one submit.
   *Test:* `test_vk`, "inside one command buffer, set 0 stays bound while set 1 changes".

3. **A third set index was silently accepted.** `vk_cmd_desc_set` checked the descriptor but not
   the set number, so a set 2 landed in the same single slot as set 0 and overwrote the uniforms
   of the next draw. It now refuses anything past `VK_DESC_SETS`.
   *Test:* `test_vk`, "a third set index is not a set this device has".

## Milestone: 0.5.23-m5, the twelve-line self-test

Reviewed: `check_net_audio`, `check_vk`, the new `check_ring3`, `smoke.h`'s line count, and
`tests/test_apps.c`'s smoke assertions.

Found and fixed:

1. **The self-test told a partial story on a real boot.** `pe-run` and `gdi` were host-only, and
   nothing at all covered ring 3, so a person booting the image could not tell from the report
   whether a program had ever run in its own address space. Two lines now do it through the real
   Cup path (`win32_start_in_cup`), and the containment claim is made by running a program that
   faults on purpose.
2. **`net_note()` does not name the card.** It carries the reason, not the device, so the network
   line could not answer "which card was found". `net_card_name()` answers it and returns "none"
   when no card started.
3. **The Vulkan line claimed a frame, not a present.** The frame check read the device's own
   surface, which the swapchain present never touches. The line now acquires, fills, presents and
   reads the presented pixel back, so a broken present is a red line instead of an untested claim.
4. **The smoke assertions pinned counts, not names.** `test_apps` checked `sr.n == 10` and a pass
   count, so adding a line broke the test without checking anything about the new line. It now
   pins all twelve names in order and requires every skip to carry a reason.

## Milestone: after 0.5.23-m5, the swapchain recreate and the ring 3 verdict tests

Reviewed: `vk_swapchain_recreate`, `smoke_ring3_verdict` and the way `check_ring3` fills its facts.

Found and fixed:

1. **The recreate had to be all-or-nothing.** A first version cleared the swapchain and then
   checked the new images, so a bad image left the window with no swapchain at all. It now builds
   the next one in a copy and only assigns when every image is valid.
   *Test:* `test_vk`, "a recreate the device cannot serve leaves the swapchain as it was".

2. **The two ring 3 lines made their judgement inside the loop that ran the program**, so no host
   build could check any of it. The judgement is now a pure function of the facts, and
   `test_apps` checks all six branches plus the two refusal cases.
   *Test:* `test_apps`, "the ring 3 and fault judgements, every branch".

3. **`win32_stop()` was called twice on the notepad path** (once inside the branch, once after),
   which is harmless today and would not stay harmless if stop ever grew state to clear. One call
   per program now, in the loop's single exit path.

## Milestone: after 0.5.23-m5, GL textures through the entry points

Reviewed: the five new entry points in `kernel/gpu/glapi.c`, the per-vertex coordinate plumbing
through `flush_triangles`, `flush_quads`, `strip_vertex` and `quad_strip_vertex`, the binding-table
rows in `kernel/core/win32.c`, and the upload hook `glapi_user_read`.

Found and fixed:

1. **Every textured fragment was fully transparent.** `tex_sample` multiplied the texel by the tint
   and dropped the alpha byte, so a textured draw with blending on kept the pixel underneath and
   looked like nothing had been drawn at all. The fragment's alpha is now the tint's.
   *Test:* `test_glapi`, the textured quad's four texel counts.

2. **A textured draw at the same depth as what is already there is rejected, correctly.** The first
   version of the test drew the textured quad over the flat one from the previous check, at the
   same z, with GL_LESS and a depth buffer nobody had cleared: every fragment failed the test and
   the texels never appeared. The bug was in the test, not the driver, and the lesson is worth
   keeping: a frame starts with a colour and depth clear, and a test that draws the same geometry
   twice must clear in between.
   *Test:* `test_glapi`, the same textured quad, now after `glClear(GL_COLOR_BUFFER_BIT |
   GL_DEPTH_BUFFER_BIT)`.

3. **`glTexImage2D` had no way to read a program's pixels.** It needs a user-pointer check plus a
   copy, and nothing in the GL layer could do that. It is now a weak hook the window layer answers
   (`glapi_user_read`, built on the gate's `cup_user_ok`), and the host test bed answers it with a
   plain copy, so the same code runs in a Cup and in the suite.

## Milestone: after 0.5.23-m5, GL blending

Reviewed: `api_gl_blend_func`, the enable/disable branches, the per-vertex alpha the immediate-mode
paths now carry, and the test's expectations against `put_pixel`'s blend arithmetic.

Found and fixed:

1. **glColor4f threw its alpha away.** The entry point was documented as "the same, alpha ignored",
   so every vertex was opaque and GL_SRC_ALPHA had nothing to mix with: a half-transparent draw
   came out solid. The alpha is kept per vertex now and reaches the rasteriser with the triangle.
   *Test:* `test_glapi`, the half-alpha quad lands in the blended range and leaves no opaque red.

2. **The test read the wrong pixel.** The first version scanned for the first pixel that was not
   the clear colour and checked that; the first such pixel is the desktop, not the drawable. It now
   counts the pixels in the blended range across the surface, which cannot pass by accident.
   *Test:* `test_glapi`, `blended > 20000` and `plain_red == 0`.

3. **An unsupported blend function was silently ignored.** GL_SRC_ALPHA with GL_ONE is not one of
   the three the rasteriser has; it now reports GL_INVALID_ENUM rather than drawing with whatever
   mode was set before.
   *Test:* `test_glapi`, the four glBlendFunc calls and their glGetError results.

## Milestone: after 0.5.23-m5, GL lighting

Reviewed: `unit16`, `lit_colour`, the per-vertex normal plumbing, `glLightfv`/`glMaterialfv`'s
float-array reads, and the enable/disable branches.

Found and fixed:

1. **glNormal3f was documented as going nowhere and did.** Its body discarded x, y and z, so every
   vertex was lit with the default normal (0, 0, 1): a face turned away from the light came out
   fully lit. The normal is stored now and the lighting path normalises it once per vertex.
   *Test:* `test_glapi`, the away-facing quad comes out black.

2. **A directional light pointed the wrong way.** With w = 0 the vector towards the light is the
   position itself; the first version negated it, so every face was lit from behind.
   *Test:* the same two quads, one towards the light and one away.

3. **Two signed shifts were undefined behaviour.** `(int64_t)x << 16` on a negative component and
   `>> 16` on a dot product that can be negative: UBSan caught the first at the first negative
   normal, and both are multiplications and divisions now.
   *Test:* the suite runs under `-fsanitize=undefined -fno-sanitize-recover=all`, so any of them
   aborts the run.

## Milestone: after 0.5.23-m5, Vulkan image formats

Reviewed: `vk_format_props_get`, `vk_image_create_fmt`, `vk_image_fill`, `vk_sample`,
`vk_swapchain_present`, the pipeline's colour format, and every caller of `vk_image_create`.

Found and fixed:

1. **Two places assumed the surface's layout.** `vk_sample` and `vk_swapchain_present` each masked
   a word with `& 0xFFFFFF` on their own, which is the shape that lets one path learn about a new
   format and the other silently keep handing raw words to a window. Both now go through
   `gl_texel_unpack`, and `vk_image_fill` through `gl_texel_pack`, so there is one conversion per
   direction and a format is added in one place. The rasteriser's `tex_sample` uses the same pair.
   *Test:* `test_vk`, a 5:6:5 image presented to a surface arrives as 0x00FF0000 while the image
   itself still holds 0xF800, which fails if either direction is missed.

2. **The header claimed the layer had no images.** `vk.h`'s opening comment still said "there are
   no instances, layers, swapchains, images, samplers...", which had been untrue since the
   swapchain landed and would have told the next reader to look elsewhere for the image path. It
   now names what exists and what a sampler is not (it has no state beyond being valid).
   *Test:* none; documentation only, corrected in the same commit as the code it describes.

3. **A format could be named where it cannot work.** Nothing stopped a pipeline from naming a
   colour format the device does not have, so the refusal had to happen at creation or not at
   all. `vk_pipeline_create` now refuses it, the same way it refuses a bad depth function.
   *Test:* `test_vk`, `colour_format = GL_TEX_FORMATS` leaves the pipeline invalid and
   `VK_FORMAT_R5G6B5_UNORM_PACK16` is accepted.

## 0.5.25-m5, the network stack and wget: full review

Reviewed: `netip.c`, `netdhcp.c`, `netdns.c`, `nettcp.c`, `nethttp.c`, `netif.c`, `netwget.c`,
`md5.c` and their headers, `tests/test_netstack.c`, the shell's `wget` command, and the theme
table it sits next to.

Found and fixed:

1. **A DHCP REQUEST that carried no address.** `netif_dhcp` filled the lease from the ACK only,
   but the REQUEST it sent has to name the address the offer gave. The offer now lives in its
   own fields and the REQUEST is built from them.
   *Test:* `test_netstack`, the scripted server refuses a REQUEST with 0.0.0.0 and the lease
   never binds, so the end-to-end path fails if the offer is read from the wrong place.

2. **A clock hook that called itself.** `netif_tick` is the one place the wait loops advance
   time: the real clock when the caller gave one, one poll otherwise. The first version's
   otherwise branch called `netif_tick` again. It compiled, and every test that did not set a
   clock died of stack overflow - which is how it was caught.
   *Test:* the whole of `test_netstack` runs without a clock, so the branch is exercised by
   every check in it.

3. **`theme_names()` was a hand-written list of three themes.** The table had grown to five
   (Slate and Paper), so the shell's theme help named three. It is now built from the table,
   and a test walks every theme and requires its name to appear in the list.
   *Test:* `test_theme`, 105 checks.

4. **`tests/test_theme.c` had drifted with the table** (it still asserted three themes and
   refused index 3). The assertions were wrong, not the code, and were corrected to the five
   themes with their own palettes, plus selection by name in either case.
   *Test:* itself.

5. **A digest that could have been of the wire rather than the disk.** `wget_to_file` writes
   through a sink and then re-reads the file to digest it, so a short write shows up as a short
   file and a different hash instead of a correct hash over bytes that never landed.
   *Test:* `test_netstack` compares the file's bytes, its size and its md5; the refusing-sink
   check in the same file proves a sink that cannot write stops the transfer.

6. **The kernel grew.** 873,116 B to 877,212 B with md5, the URL parser and the sink. That is
   4 KiB of the ~175 KiB headroom, and the budget is still the 1 MiB image.

7. **The program size cap was a buffer, not a constant.** `cmd_exe` read every program into
   `static uint8_t blob[65536]` and refused anything larger, so the note in STATUS.md calling it
   a 128 KiB limit named a constant that does not exist. The file is now read into a heap buffer
   sized for it (`EXE_FILE_MAX`, 16 MiB), with one image held at a time and released before the
   next load, because the personality keeps a pointer to those bytes while a window lives.
   *Test:* `test_apps` (603 checks) covers the load path at program sizes; a file over 64 KiB is
   not yet in the suite, and that is named in STATUS.md rather than implied to be tested.

8. **Every writable file is capped at 10 KiB, and nothing said so.** `VFS_OWNED_CAP` is 10240
   (`kernel/fs/vfs.h:21`) and the store is a static pool of twenty such slots (`kernel/fs/vfs.c:6`).
   A `wget` of anything real stops at 10 KiB, and the shell's `exe` cannot be tested with a
   program over that size. Found by writing the 100 KiB program test and watching
   `vfs_set_contents` refuse it.
   *Test:* none yet - the failing assertion is the evidence, and the fix (heap-backed, growing
   file buffers) lands with its own test rather than being half-done here.

9. **A removed file could still be opened.** `vfs_find` (`kernel/fs/vfs.c`) matched a child by
   name and parent without checking `nodes[i].used`, so after `vfs_remove` the path still
   resolved. Every caller that resolves a path was affected, including the shell and the driver
   manager's file removal. `vfs_child` had always checked `used`, so directory listing looked
   right while path lookup was wrong - which is why nothing noticed.
   *Test:* `test_vfs`, a created file is found, removed, then not found by path and not found by
   `vfs_child`, and its name can be created again. `test_netstack`, a 404 download leaves no file
   behind and leaves its neighbour alone.

10. **A writable file was capped at 10 KiB by a static pool.** `VFS_OWNED_CAP` and the pool in
    `kernel/fs/vfs.c` were the real ceiling on everything the system could write. Files are now
    extent lists over 64 KiB frames (`VFS_EXT_SIZE`, `VFS_MAX_EXT`, `ext_reserve`, `ext_release`),
    with the table in one heap slab and no frames held by an empty file.
    *Test:* `test_vfs`, 200 KiB written and read back, a straddling write, a read past the end, and
    a removal that frees the frames and lets the name be reused.

11. **The client never reopened its window, so a download stopped after 4 KiB.** `netif_get`
    drained the receive buffer with `tcp_read` and sent nothing, so the peer kept the window it
    had last been told about. A 200-byte body hid it; a 200 KiB one stalled at 4096 bytes and hit
    the deadline. It now emits an ACK after draining.
    *Test:* `test_netstack`, 200 KiB streamed a window at a time against a server that respects the
    advertised window, every byte on the disk compared with the pattern the server sent.

12. **The failure rule for a partial file.** `wget_to_file` removes the file when the transfer
    fails, so a truncated download cannot look complete. `vfs_remove` also frees the frames.
    *Test:* `test_netstack`, a 404 leaves no file behind and leaves its neighbour untouched.

13. **The start orb carried a copy of the Windows mark, and the system had no mark of its own.**
    The taskbar's start orb drew a four-pane window in white - four `gui_fill_rect` calls in
    `draw_taskbar` (`kernel/gui/wm.c`) - which is Microsoft's logo, not ours, and it was the only
    mark anywhere in the system. There is now one mark, a checkered flag with an ember on it,
    drawn by `mark_draw()` in `kernel/gui/mark.c` from the size it is given: one piece of code
    serves the 18 px mark in the 24 px orb, the 16 px watermark, the sidebar card, the about
    panel and the PNG assets, so nothing can drift from what the system shows. Proportions are
    picked for the small end - a 2 px pole, three columns of two squares, four squares below
    18 px and six at and above it - and nothing is antialiased, because a soft edge is what turns
    a flag into a grey smudge at these sizes. Two colourways flip: a dark cloth with a bright
    amber ember, and a bright cloth with a dark ember, chosen per background.
    *Test:* `test_gui` draws the mark into a sentinel-filled surface at 18 px and pins the
    geometry: the pole pixel, four cloth pixels alternating, all three inks with real area, the
    second colourway's own colours, and nothing written outside the box it was handed. It also
    samples a real render for the orb's blue field, for white and near-black mark pixels, and for
    the amber ember, which is the only amber on the desktop.

14. **The version a person reads was the build's own string.** `EMBERIX_VERSION` is
    `"0.5.26-m5"`, and the desktop watermark, the shell and the about panel printed that, suffix
    and all. `emberix_version_public()` (`kernel/core/version.c`) cuts the milestone suffix off and
    `emberix_version_label()` adds `" ALPHA"`, so what a person sees is `0.5.26 ALPHA`; the build
    log and the tarball keep the full string. The label is drawn in the bitmap face by
    `mark_label()` (`kernel/gui/mark.c`) - fixed width, all caps, every edge on a whole pixel, a
    hard shadow behind it - the way an old game's frame counter sat in the corner.
    *Test:* `test_gui` checks both strings, the exact label width at scale 2, that the glyphs and
    the shadow both carry ink, that nothing is drawn below the label's own box, and that the
    desktop carries the label and the mark in a real render.

## 15. The mark is the word, and the loader relocates a second module

*Fixed:*
- The mark carried a flame. It should not: the user's mark is a checkered flag with the word EMBER
  set on it. `flame_rows`, `small_flame`, `small_core`, `flame_curve()` and `flame_small()` are gone
  from `kernel/gui/mark.c`, and `struct mark_ink` carries `band` and `letter` where it carried
  `ember` and `core`.
- The word over a checker fought the checker, and the first fix fought back in three ways, each
  found by looking at the render rather than at the code:
  * The cloth was a token row of squares and a band half the cloth tall, so at 512 the checker had
    almost vanished. The cloth is now a real grid - six columns by five rows at 64 px and above,
    four and four below - and the band is given a whole number of squares: two rows of checker above
    the word and one below, always on the grid, never cutting a square in half.
  * The band was white and the light checks are white, so the band merged with them and the checker
    read as loose dots. The band is `#DCE6F1` in both colourways, so the plate separates from the
    checks without going dark enough to swallow the word.
  * `cloth_word()` picked the form by scale, and the 3 x 5 face at scale 1 is five pixels tall where
    the 8 x 16 face at scale 1 is sixteen, so "EMBER in the small face" beat a much larger EMBR and
    the 48 px asset read as garbage. It now compares drawn heights in pixels, keeps the fixed order
    EMBER, EMBR, EMR, and only skips a form when the height it can reach is under two thirds of the
    best form's height. So 512 sets EMBER in the 8 x 16 face, 48 sets EMBR in the same face at one
    pixel per font pixel, and 32 and 16 fall back to EMR in the 3 x 5 face. The 8 x 16 face also
    gets one font pixel of tracking, because without it the M crowds the E.
  * At 16 px the band takes the whole cloth and the word is EMR: the checker gives way rather than
    the word becoming unreadable. `tools/mkmark.c` renders the square assets from `mark_ink_dark` on
    a `#1B3E63` plate, because a near-black cloth on a near-black plate lost the checker entirely.
- `kernel/core/pemod_disk.c` keyed the module table by the name it was handed, so "libb" and
  "libb.dll" were two entries and the same file loaded twice; names are normalised to the bare
  lowercase stem before both the already-loaded check and the table insert.
- A second module whose preferred base was already taken failed outright. `pemod_load()` now retries
  `pe_load()` at preferred + i * 16 MiB, eight times, before giving up, so two modules that both
  prefer `0x180000000` both load, the second relocated.

*Test:* `test_gui` (373 checks) pins the band's tint and the word's ink, the pole, a checker row
still showing below the band, the colourway flip, and that nothing spills outside the box it was
given. `test_pemod_disk` (55 checks) proves the name
normalisation, the already-loaded refusal, the relocation to `0x181000000` with its text mapped,
and a clean re-load in a fresh address space.

## 16. The flutter is part of the mark, not a picture of it

*Fixed:*
- The waving still was a private render outside the tree. It is now `mark_draw_wave()` in
  `kernel/gui/mark.c`, the same drawing path as the flat mark with one wave displacement applied:
  the checker, the band and the word all go through `cloth_fill()`, so no part of the mark can be
  left un-displaced and the asset cannot drift from what the system draws. The pole is excluded from
  the displacement by construction - it is drawn left of the cloth's first column.
- A per-column displacement of a rect would have drawn one column at a time anyway, so the wave
  costs no buffer and no allocation: `cloth_fill()` splits a rect into columns only when the wave is
  on, and draws it as one rect when it is off.

*Test:* `test_gui` (373 checks) still passes with the badge and the watermark on the waving path;
the flat mark's checks are unchanged, because `mark_draw()` is `mark_draw_impl(..., amp = 0)`.

## 17. Win32 memory, strings and identity, reached by a real program

*Fixed:*
- Nineteen kernel32 imports Firefox needs were unbound: the heap quartet, the global and local
  allocators, the last-error pair, `lstrlenW`, `GetACP`, the two LCIDs and the two ids. They are
  bound now, each with a one-line account in the table that `dlls` and `resolve` print.
- The host build had no kernel heap, so `win32.c` carries a `HOST_TEST` shim with the same contract
  as `kmalloc`/`kzalloc`/`kfree`/`ksize`; the kernel build uses the heap itself. Without it the
  personality could not be tested on the host at all.

- Files: `CreateFileW`, `ReadFile`, `WriteFile`, `SetFilePointer` and `CloseHandle` are bound over
  a sixteen-slot handle table onto the VFS. A handle is a slot with a fixed high word, a slot holds
  the node and the position, and a path directly in the root now creates under the root - the test
  program found that one, because the test bed has no `/Home`.
- Sync and identity: the critical-section quartet counts in the program's own structure (one
  thread, so nothing to block, and the count a program reads is the truth), `InterlockedIncrement`
  and `InterlockedDecrement` are real atomics on the program's memory, and `TlsAlloc` /
  `TlsSetValue` / `TlsGetValue` work on a 64-slot table that `win32_sync_reset()` clears per run,
  with `0xFFFFFFFF` for no free slot and `ERROR_INVALID_PARAMETER` for an index never allocated.
- `WaitForSingleObject` refuses instead of pretending: `WAIT_FAILED` with `ERROR_NOT_SUPPORTED`.
  There is no scheduler behind it, and returning `WAIT_OBJECT_0` would let a program run ahead of
  state it thought it had waited for. It is the loud failure the honesty rule asks for.

*Test:* `tools/wintest/api2.S` is a second Win32 program for the sync half - one import section
holds 23 names and the file test uses 21 slots - with twelve imports, every answer checked inside
it, and the exit code set to the number of the check that failed so a red run names itself. It
proves the counter goes 1, 2, 1, 0, that the interlocked pair returns 8 then 7 and really changes
the word, that a TLS slot round-trips 1234, and that the wait returns `WAIT_FAILED` with
`ERROR_NOT_SUPPORTED` from `GetLastError`. `tests/test_exe.c` runs it and checks that it ran, that
nothing was denied, that twelve imports resolved and that it exited 0.

The one bug it found was in the test: the program stored the TLS index as 32 bits and read it back
as 64, so `TlsGetValue` got an index that was never allocated and correctly refused it. The handler
was right and the caller was wrong, and only running a real program could tell the two apart -
which is the whole reason this test bed exists.

*Test:* `tools/wintest/api.S` is a Win32 program that calls sixteen of them and checks every
answer - zeroed blocks, sizes at least what was asked, `GlobalLock` returning the block itself,
`lstrlenW("ABC")` three, `GetACP` 1252, the last-error round trip, and the ids - then exits 0 only
if all passed. `tests/test_exe.c` runs it and checks that it ran, that nothing was denied, that all
twenty-one imports resolved and that it exited 0, and it round-trips a file: create `/api.txt`,
write two bytes, rewind, read them back, close (test_exe is 102 checks with both programs). This is the point of the
program: a name that is bound but never reached has no check, so it cannot pass by absence.

## 18. The watermark is drawn on the wallpaper, not decoded onto it

*Found:* the desktop carried no mark on its wallpaper at all. `wm_set_desktop_logo()` existed in
`kernel/gui/wm.c` and `kernel/gui/desktop.c` never called it, and the only candidate picture was
`/Media/logo.bmp`, the decoder's test ramp. `docs/BRAND.md`, `docs/LOOK.md` and the 0.5.25 handoff
all described a watermark that was not there.

*Fixed:*
- The mark is drawn: `draw_desktop_mark()` in `wm.c` calls `mark_draw_wave()` at a quarter of the
  shorter side of the free desktop (184 px at 1024x768, held between 96 and 224 px), centred in the
  work area. That is above `MARK_WAVE_MIN`, so the cloth flutters, and it is the same code
  `tools/mkmark.c` renders the PNG assets from, so the wallpaper and the assets cannot drift.
- The picture route was rejected on the pixels, not on effort: `mark-256-wave.png` is the mark on an
  opaque `#1B3E63` plate, so a blit would put a blue square on the photograph, and the desktop's
  logo path was a 96 x 96 pool with a 160 x 120 blit box (`LOGO_MAX_PX`, `gui_blit_image`) - below
  the wave threshold anyway. Shrinking the mark until it fit was the one answer ruled out.
- The ink is derived from the wallpaper pixel under the middle of the mark: toward white when that
  pixel is dark, toward black when it is light, with the word left as the wallpaper itself knocked
  out of the band. The first cut mixed toward white only, and on the Graphite photograph - a pale
  sky - the mark disappeared; the luminance test is what fixed that, and the three themes were
  rendered and looked at afterwards.
- `wm_set_desktop_logo()` and its static are gone, with the `logo.bmp` decode and its 36 KiB pool in
  `desktop.c`: one path instead of a hook nothing called. The boot log's desktop line now prints the
  mark's size and position.
- `EMBERIX_VERSION` is `0.5.27-m5`, so the desktop, the shell and the about panel read `0.5.27 ALPHA`
  (they read `0.5.26` before this cut), and `test_gui`'s version checks moved with it.

*Test:* `test_gui` (387 checks) renders the desktop at 800x480 over a flat wallpaper and pins the box
`wm_desktop_mark_rect()` returns: above the wave threshold, centred within a pixel, clear of the
version label, more than 2000 pixels changed inside the box and nothing changed outside it, the
cloth's top edge moving from column to column while the pole stays one straight column.
`mkshot desk` renders it at 1024x768 on all three themes, and those images were inspected before
this was called done.
