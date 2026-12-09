# HANDOFF: 0.6.0-m1 (cut): the taskbar

STATE: cut on 8 December 2026 from `wip/0.6.0`. `make all` green; `make test` green - 72 sections,
0 failed, all host tests passed, all Lua tests passed. Booted here: the BIOS image, 800x600, QEMU
6.2 under TCG, which is the same rig as every frame in the worklog. `make test-qemu` does not run in
this sandbox (qemu not on PATH: exit 126; no OVMF, so the UEFI path was skipped), so the boot
evidence is the BIOS boot whose output is pasted below, not that gate.

DONE and booted: the bar is a table (dock, thickness, locked) that the parts, the hit tests and the
drawing all read from; four docks with the start button, the task buttons, the tray and the clock
following the edge, the clock turned bottom-to-top on a side dock; a thickness floor of one row of
the target's bar and a ceiling of half the screen; a lock toggle and an inner-edge drag, both
refused when locked; `wm_work_area()` with every caller converted, so a maximized window's client
area ends at the bar's inner edge at every dock; the bar's own right-click menu with Lock the
Taskbar, ticked against the live state, opening away from the edge the bar is on; menus painted as
a panel with a border, padding, a gradient selection and a shadow, from the theme's own menu
entries.

HOST-TESTED, NOT FRAME-PROVEN: the lock toggle's gestures and the drag-resize. The pointer does not
reach the guest in this harness, so no frame can show a drag - test_gui drives the same mouse entry
point the desktop uses, 414 checks. The desktop's own right-click menu is the same painter as the
bar's, but it needs a right-click and has no frame of its own; only the bar's menu was shot.

The shipped image's own output, typed at the prompt and pasted from four boots:

    hearth> taskbar
    Taskbar: docked bottom, 29 px thick, locked
    hearth> taskbar height 40
    Taskbar is 40 px thick
    hearth> taskbar
    Taskbar: docked bottom, 40 px thick, locked
    hearth> taskbar lock on
    Taskbar is locked
    hearth> taskbar lock off
    Taskbar is unlocked
    hearth> taskbar
    Taskbar: docked bottom, 29 px thick, unlocked
    hearth> max
    window 1 is maximized
    hearth> taskbar dock left
    Taskbar is docked left
    hearth> taskbar
    Taskbar: docked left, 29 px thick, locked
    hearth> taskbar dock top
    Taskbar is docked top
    hearth> taskbar
    Taskbar: docked top, 29 px thick, locked
    hearth> taskbar dock right
    Taskbar is docked right
    hearth> taskbar
    Taskbar: docked right, 29 px thick, locked
    hearth> taskbar menu
    Taskbar menu is open at the bar, ticked

Known and left alone: the clock's last pixel can sit one pixel off centre at some thicknesses; the
error is bounded at a pixel and the line box is not to be touched (see the worklog). The space-bug
correction and the content-rect correction are kept in the worklog rather than tidied out.

# HANDOFF: 0.5.27-m5 (cut): the Win32 port, steps 1 to 4, and the mark on the wallpaper
Build is final. make all + make test green: 69 suites, 0 failed, test_exe 102 checks. Image 1,048,576 B (1 MiB),
kernel 893,596 B (+ a 128 KiB R/W/X arena in bss, which is not in the binary). Host-tested only; nothing here has booted.
DONE (host-tested): personality manager; Lua translator; Ember API + Cinder apps (/Apps/lights.cin, pad.cin); GL window + `gl`;
opengl32.dll as a native library (34 GL 1.1 entry points over the software rasteriser, /Apps/glcube.exe draws a cube);
netstack/pcm with `ping`/`beep`; the e1000 driver on those rings; the AC'97 stream behind `beep`;
the Vulkan shape (pipelines, a descriptor set, a command buffer, a fence) behind `vk`;
boot smoke test (`smoke` command, runs at desktop init).
PARTIAL: Win32 PE programs run in-kernel twice over: ring 0 (`exe`, interactive, NO isolation) and ring 3 in the program's
own Cup (`exe3`, isolated, batch). Ring 3 has never executed on a CPU (no QEMU here), so fault containment is proven as
policy on the host only. The kernel path itself has never executed either. Past notepad-class now: 40 kernel32 imports are
bound, 31 of them reached and checked by a real PE program, the loader applies relocations, and the shell's old 64 KiB
image cap is gone (`EXE_FILE_MAX`, 16 MiB). Network: e1000 driver with 32-slot tx/rx rings wired into `ping`; audio: an AC'97 stream path behind `beep`.
Both are host-tested only (no QEMU here), so nothing has met the real cards. The ring-3 route (win32_start_in_cup) remains.
NOT DONE: the e1000 interrupt vector (polling only, e1000_irq is written and waiting); rtl8139 is identified but not
driven; a boot that confirms the ring-3 page-fault kill; any actual boot on real QEMU (unknown whether it boots, whether
vmmouse/Bochs-VBE/e1000/AC'97 registers match his setup); real Windows programs beyond notepad-class (more imports needed).
Smoke test: ten lines (cinder, ember, gl, vulkan, personality, pe-load, pe-run, gdi, network, audio). Host 8 pass/0 fail/2 unsupported (network, audio).
Kernel at boot (expected, not run): 6 pass, 4 unsupported (pe-run, gdi skipped at boot, network, audio). `smoke` in the shell (expected): 8 pass, 2 unsupported.

## 0.5.27-m5 (cut): the Win32 port, steps 1 to 4, and the mark on the wallpaper

STATE: cut from the preserved tree on 6 December 2026. `make all` and `make test` are green: 69
suites, 0 failed, test_exe 102 checks, kernel 893,596 B of the 1 MiB budget, image 1,048,576 B.
Host-tested only; nothing in this build has booted.

The mark is on the wallpaper (`kernel/gui/wm.c`, `draw_desktop_mark()`): the waving mark, at a
quarter of the shorter side of the free desktop (184 px at 1024x768, held between 96 and 224 px),
centred in the work area and clear of the Start menu and of the version label in the bottom-right
corner. It is drawn, not decoded. The square PNGs in `media/mark` are the mark on a plate of its
own colour, so a blit would put a blue square on the photograph, and the desktop's decode pool and
blit box were sized for a 96 px logo besides. Its ink is mixed from the wallpaper under it -
toward white on a dark field, toward black on a light one - so one drawing reads as a watermark on
all three theme photographs, and the word is the wallpaper itself knocked out of the band.
`wm_desktop_mark_rect()` is the one place the box is worked out; `test_gui` pins it (387 checks:
above the wave threshold, the cloth's top edge moving column to column while the pole does not,
and nothing drawn outside the box). It costs nothing measurable: `bench_frame` at 800x600 with four
windows is 8.69 ms/frame with the mark and 8.74 ms without, which is noise. The version reads
`0.5.27 ALPHA` on the desktop, in the shell and in the about panel; the milestone suffix `-m5`
stays in the build log and the source tarball.

40 kernel32 imports are bound. 31 of them are imported and checked by a real PE program
(`tools/wintest/api.S` and `api2.S`, run by `tests/test_exe.c`): the heap and string group, five
file calls over a sixteen-slot handle table onto the VFS, and the sync and identity group
(critical-section quartet, interlocked pair, TLS triad, and `WaitForSingleObject`, which refuses
with `WAIT_FAILED` and `ERROR_NOT_SUPPORTED` because there is no scheduler behind it). The other
nine - `GetCommandLineW`, `GetModuleHandleW`, the two LCIDs, `GetTickCount`, `Sleep`, `LocalAlloc`,
`LocalFree`, `OutputDebugStringW` - are bound for programs not written yet and are named here so
nobody counts them as proven. Against Firefox's measurement in `docs/FIREFOX-GAP.md`, 66 of its
520 Windows functions are now bound.
Not done: registry, COM, GDI objects, the window class table - step 5, and then `firefox.exe`
itself. Host-tested only; none of this has booted. `docs/WIN32-PORT.md` has the step-by-step
record and `docs/AUDIT.md` item 17 the review.

## 0.5.25-m5 (in progress): the shell restyle, then texture filtering, mipmaps, lighting, blending

STATE: the Aero frame is rebuilt on measurements taken from the Windows 7 reference the
direction supplied, the network stack is complete through HTTP and `wget`, and the tree is
green: `make test` runs 62 suites, 3,865,824 checks, 0 failed. Host-tested only: `0.5.7-m5` is
the last build known to have booted, and everything after it, this build included, has not been
booted (the build sandbox has no QEMU).
DONE (host-tested): a control set with real XP Luna buttons, text fields, checkboxes, radios,
groupboxes, menubars and menus, all measuring their text and clipping to their box; the Aero
frame with a live blurred backdrop, the reference's bar shape, one caption capsule with three
buttons and a red close at rest, an unfocused variant that is greyer and more see-through; the
taskbar and the side panel on the same live blur; word wrap at spaces in the shell; the
settings window as a real control panel; the Ember theme's wallpaper is now generated artwork
(tools/mkwall.py) so the glass sits on a mid-tone field.
PARTIAL: the frame is compared against a maximised 1366-wide reference at 1024 wide, so the
bar's height is a proportion, not the reference's 22 px.
NOT DONE: the shell's top visible line is still clipped mid-glyph when its output is scrolled;
the window's client pad shows as a dark inset around a light page; nothing has been booted.

### The shell restyle (host-tested, not booted)
The owner said the shell looks wrong: text against the window edge, one loud orange on the title
bar, the scrollbar and the border alike, a fat scrollbar, and no visible difference between what
he typed and what the shell printed.

- kernel/gui/wm.{c,h}: `WM_PAD` 4 to 8, so every line has an inner margin; `WM_LINE_H` 17 to 20, so
  lines breathe; `WM_SCROLL_W` 13 to 8, a thin scrollback indicator instead of a slab.
- kernel/gui/wm.{c,h}: **line kinds.** A window now remembers, per line, whether the line is plain
  output or an input line (`wm_set_line_kind`, `WM_LINE_INPUT`). Input lines are drawn in the
  theme accent, output in the window text colour, so an echo can never be mistaken for output.
  `wm_clear` resets the array; `wm_end_line` stamps the pending kind onto the finished line and
  then returns the pending kind to plain, so one call cannot colour everything after it.
- kernel/gui/wm.c: a **block cursor** at the insertion point (an accent cell with the character
  under it drawn in `accent_text`), so there is somewhere visible for typing to happen.
- kernel/gui/theme.c: two new themes, **Slate** (near-black, one teal accent) and **Paper** (warm
  light, one blue accent). `THEME_COUNT` is 5. Ember, Graphite and Luna are unchanged, so the
  theme he is running keeps working.
- kernel/gui/shell.c: the shell marks its prompt line as an input line; the window is 620x320 so
  the first screenful is a normal amount of text rather than a slot.
- tests: test_gui 298, test_apps 600, test_glapi 22563, test_games 543, all 0 failed.
  test_apps went 606 to 600 because the taller Cinder window now fits the whole demo output, so
  the overflow block no longer runs; the scroll path is still covered by test_gui.

### The network stack and wget (host-tested, not booted)

The owner's acceptance test is a real download: `http://10.0.2.2:8000/probe.bin`, 1 MiB of a
fixed pattern, and the shell must print the md5 the host computed. That test needs a boot. What
is built and proven on the host is everything it depends on:

- ARP (16-slot cache, 60 s ageing, a four-frame queue while a lookup is out), IPv4, UDP with a
  checksum over the pseudo-header.
- A DHCP client: DISCOVER/OFFER/REQUEST/ACK/NAK, the lease renewed at half its life, and the
  offer kept separate from the bound lease (the first version sent a REQUEST with no address
  because it read the lease before the ACK had filled it).
- A DNS resolver: one A query, compression pointers followed only backwards with a 16-hop
  limit, CNAMEs skipped.
- TCP: SYN through FIN, a 4 KiB window each way, retransmit on doubling timeouts (200 ms, five
  tries), a two-slot out-of-order queue drained in order, one function that advances `snd_nxt`.
- HTTP/1.0: the header parsed as it arrives, the body handed to a sink, Content-Length or
  read-to-close, and a refusal with a reason for chunked, gzip, a non-200 or a failing sink.
- `netif`: one link, one lease, one name, one download at a time.
- `wget <url> [file]`: the body goes straight into the file system as it arrives, then the file
  is read back and digested, so the md5 is of what landed on the disk and not of what came off
  the wire. On the host build it says there is no card and points at the test; on a machine it
  uses the real monotonic clock, so its timeouts are seconds.

The proof is `tests/test_netstack.c`, 264 checks: the whole path against a scripted server on a
simulated link (lease 10.0.2.15/24, router and DNS 10.0.2.2, resolve, connect, GET, body in
order), then `wget` writing `/Home/dl.bin`, the file read back byte for byte, and its md5 equal
to the host's md5 for the same 200-byte pattern (`4c79b81ac94bad7a875519ce6b964c66`). md5 is
also checked against RFC 1321's vectors and against a feed split into three pieces.

A transfer long enough to move the window is now in the suite, and it found a real defect: the
client drained its 4 KiB receive buffer and never told the peer the window had reopened, so a
download stopped dead after the first 4 KiB and waited for a deadline that never came. `netif_get`
now sends an ACK after draining. That bug would have stopped every real download, Firefox's
installer included, and it was invisible to a 200-byte body.

Not done: the 1 MiB acceptance boot. No TLS, so https is refused by name rather than attempted.

### The loader's size cap (found and lifted, host-tested)

There was never one 128 KiB constant. The cap was a 64 KiB static buffer in `cmd_exe` in
`kernel/gui/shell.c` (`static uint8_t blob[65536]`), which refused any file larger than itself
with "exe: not a program"; the other 64 KiB was `pe_stack` in `kernel/core/win32.c`, which is a
stack, not an image limit. `kernel/core/pe.c` itself allows an image up to 1 GiB.

The shell now reads the file into a heap buffer sized for it, up to `EXE_FILE_MAX` (16 MiB, in
`kernel/gui/shell.c`), and keeps one program image at a time because the personality reads its
bytes for the life of the window; the previous image is released before the next load. A file
over the limit is refused by name with its size.

Not yet proven: nothing in the suite loads a program larger than 64 KiB, so the lift is green
under `test_apps` (603 checks) but untested at the size that matters. The next run adds that
test with a synthesized PE.

### A writable file is megabytes now (host-tested, not booted)

The 10 KiB ceiling is gone. `VFS_OWNED_CAP` was a static pool of twenty 10 KiB slots in the
kernel's bss, so nothing this system wrote could be bigger - every download stopped at 10 KiB.
A writable file is now a list of extents, each one a 64 KiB frame from the page allocator, and
`VFS_MAX_EXT` is 480 of them: 30 MiB per file, with the extent table inside one heap slab
(480 x 4 bytes = 1920, and the largest slab is 2016). An empty file holds no frames at all.

The failure path is the part that matters: `ext_reserve` takes the extent table room first and
then the frames one at a time, giving back every frame it took if one cannot be had, so a write
that does not fit leaves the file exactly as it was - no short file, no half-grown table. A
download that fails is removed rather than left behind (`wget_to_file`), and that removal is
proven by a 404 in the test rather than assumed.

The kernel can write through a frame because `vmm_build_kernel_space` identity maps RAM in 2 MiB
pages with `VM_W` up to the top of the memory map, and `pmm_p2v` is the identity on the kernel.
That is the one assumption in this change that a boot would confirm and the host cannot: if the
kernel's mapping ever stops covering usable RAM, the first big file page-faults.

Proven on the host: `test_vfs` (68 checks) writes 200 KiB and reads it back byte for byte,
including a write that straddles an extent boundary, a read past the end that returns only what
is there, and a removed file that is gone by path and whose name can be used again.
`test_apps` (627 checks) puts a 100 KiB program on the disk and runs it through the shell's
`exe` end to end - the command that had no test at all before this. `test_netstack` (275 checks)
downloads 200 KiB a window at a time and compares every byte on the disk with what the server
sent.

## 0.5.24-m5: GL textures, blending, lighting and Vulkan image formats (host-tested, not booted)
The image in /downloads is this build. 0.5.23-m5 is the same tree without any of this and is
superseded.

- kernel/gpu/vk.{c,h}: `vk_swapchain_recreate`, the resize path. It rebuilds the swapchain over a
  new set of images, puts the back image back on the first one and restarts the present count; a
  new set it cannot serve (an image that is not valid, a count of zero, more than the device
  holds) leaves the old swapchain exactly as it was, so a resize that cannot be served does not
  take the window down. tests/test_vk, 346 checks.
- kernel/gpu/glapi.{c,h}, kernel/core/win32.c and kernel/gpu/gl.c: **GL textures through the
  OpenGL entry points.** glBindTexture, glTexImage2D (RGBA8, up to 128x128, four names),
  glTexCoord2f, glTexParameteri (nearest only; linear is refused with GL_INVALID_ENUM rather than
  faked) and glTexEnvi (GL_MODULATE) are in the binding table, and glEnable/glDisable
  (GL_TEXTURE_2D) turn the path on and off. Texture coordinates are carried per vertex through the
  immediate-mode triangles, quads, triangle strips and quad strips, so a textured draw samples the
  bound image and the texel is multiplied by the triangle's colour. The pixels come from the
  program's own memory through a new hook, glapi_user_read, which the window layer answers with the
  same cup_user_ok check every app pointer goes through and then a plain copy, so a texture never
  points into memory the kernel has not validated. tests/test_glapi: the four texels of a 2x2
  image all reach the screen through the pipeline, the same quad with the texture off comes out
  flat, and the error cases (no name bound, a name past the table, a linear filter) report through
  glGetError. 22327 checks.
  Honest limits: no glGenTextures (a program binds a name it chooses, 1..4), no mipmaps, no
  filtering, no alpha in the stored texels (a fragment's alpha is the tint's), no
  glCopyTexImage2D and no client arrays.
- kernel/gpu/glapi.c and kernel/core/win32.c: **GL blending through the entry points.**
  glBlendFunc accepts the three combinations the rasteriser has - GL_SRC_ALPHA with
  GL_ONE_MINUS_SRC_ALPHA, GL_ONE with GL_ONE (additive) and GL_ONE with GL_ZERO (opaque) - and
  reports GL_INVALID_ENUM for anything else instead of drawing a blend nobody asked for.
  glEnable/glDisable(GL_BLEND) turn it on and off, and glColor4f's alpha is now kept per vertex, so
  a half-transparent draw really is half transparent. tests/test_glapi: half-alpha red over a known
  clear colour lands in the expected range and leaves no opaque red on the surface, and with
  blending off the same draw is plain red. 22372 checks.
  Honest limits: three blend functions, no glBlendFuncSeparate, no constant colour or alpha, and
  the source alpha is the triangle's first vertex.
- kernel/gpu/glapi.c and kernel/core/win32.c: **GL lighting, one light, per vertex.**
  glNormal3f now carries a normal instead of being accepted and ignored, glLightfv sets
  GL_LIGHT0's GL_POSITION (point or, with w = 0, directional), GL_AMBIENT and GL_DIFFUSE, and
  glMaterialfv sets the front material's GL_AMBIENT and GL_DIFFUSE. With GL_LIGHTING and GL_LIGHT0
  enabled, a vertex's colour is material ambient times light ambient plus material diffuse times
  light diffuse times max(0, n . l), all in 16.16 with an integer square root, because the kernel
  has no floating point. tests/test_glapi: a quad whose vertex colour is black and which faces the
  light comes out white, the same quad turned away comes out black (83790 black pixels), a second
  light reports GL_INVALID_ENUM, and with lighting off the vertex colour is drawn again. 22429
  checks.
  Honest limits: one light, no specular, no attenuation, no spotlights, no two-sided lighting, no
  glColorMaterial, no GL_LIGHT_MODEL_*, no glShadeModel-driven per-vertex gradients from lighting
  (the lit colour is computed per vertex and then shaded as before), and a positional light's
  direction is recomputed per vertex without any attenuation term.
- kernel/gui/smoke.{c,h} and tests/test_apps.c: the judgement the two ring 3 lines make is now
  `smoke_ring3_verdict`, apart from the running, and the host suite checks every branch of it:
  ran and exited, faulted when it should not have, did not fault when it should have, still
  running, never started with the Cup's reason, and a caller with no facts. That is the strongest
  host-side proof the lines can have. What it does not prove is that a CPU really delivers the
  page fault from ring 3 and that `idt.c`'s `cup_kill` really ends the Cup: no host build has a
  ring 3, and that link is still unproven.

- kernel/gpu/vk.{c,h} and kernel/gpu/gl.{c,h}: **Vulkan image formats.** An image now carries a
  pixel format instead of being assumed to hold surface pixels: VK_FORMAT_R8G8B8A8_UNORM (the
  surface's own layout, and what vk_image_create still makes), VK_FORMAT_B8G8R8A8_UNORM (red and
  blue swapped inside the word) and VK_FORMAT_R5G6B5_UNORM_PACK16 (one 16-bit 5:6:5 word per
  pixel). `vk_format_props_get` says what a format may be used for and refuses a format the device
  does not have, `vk_image_create_fmt` refuses it at creation and leaves the image invalid rather
  than converting later, `vk_image_fill` stores in the image's own layout, `vk_sample` and
  `vk_swapchain_present` convert back to 0x00RRGGBB, and a pipeline names the colour format it
  draws into. The conversions live in one pair, `gl_texel_unpack`/`gl_texel_pack`, and the
  rasteriser's own texture sampling uses them too, so a sampled image and a bound texture read the
  same pixels the same way. tests/test_vk: the stored word and the sampled colour of all three
  formats, a 5:6:5 image filling the screen through a textured draw, present from a 5:6:5 and from
  a B8G8R8A8 swapchain landing as surface pixels, and every refusal (unknown format at creation,
  in the format query and in a pipeline). 404 checks.
  Honest limits: no sRGB, no depth or stencil formats, no conversion between two images, no
  blit, and a pipeline's colour format is checked for being a format the device has but not
  against the image a draw lands in, because there is no render pass to name one.

## 0.5.23-m5: the self-test that reports the whole picture (host-tested, not booted)
0.5.22-m5 is the same code without this and is superseded.
The self-test is twelve lines, one per thing a person needs to know after a boot, and every line
that cannot run says why in the line itself:

- `network` names the card that started and says whether its packet path started: "card e1000,
  packet path started (MAC read, ...)" or "no card: ...". `net_card_name()` is new in
  kernel/drivers/net.c so the line can name it instead of describing it.
- `audio` says whether the codec answered, with the codec's own note when it did not.
- `vulkan` now proves the swapchain as well as the frame: an image is acquired, filled, presented
  onto the surface, and the pixel is read back after the present, so a present that copied nothing
  cannot pass. The line reports the triangle count, the pipelines, the two descriptor sets and the
  presented frame.
- `ring3` runs /Apps/notepad.exe in its own Cup through the same `win32_start_in_cup` the shell's
  `exe3` uses, renders frames until the program leaves, and reports the exit code and how many
  frames it took. A fault in it is a failure with the frame count.
- `fault` runs /Apps/fault-low.exe, a program that writes to an address it does not own, and passes
  only when the Cup was killed by the fault and the kernel reached the next line. This is the
  containment claim, made by the machine rather than by the docs.
- A host build cannot run the last two and says so; the host run is 8 pass, 4 unsupported, 0 fail.
- Honest limit: the two ring-3 lines are written and compile, and the host suite pins their place,
  their names and their reason, but no line of them has run on a CPU here (there is no QEMU in this
  build sandbox). If the boot disagrees with them, the boot is right.

## 0.5.22-m5: the 8139, the receive vector, the Vulkan sets and images (host-tested, not booted)
The image in /downloads is this build. None of it has been booted: everything below is host-tested
and host-rendered only.

- kernel/drivers/rtl8139.{c,h}: the Realtek 8139 packet path, PIO only. An 8 KiB receive ring with
  the 16-byte gap and one frame of slack after it, so a packet that crosses the 8 KiB boundary is
  read contiguously; the read pointer is published 16 bytes behind, rounded down to 4. Four 2 KiB
  transmit buffers behind TSAD/TSD with a bounded completion poll. net_start handles the card and
  net_active_link returns whichever card started, so `ping` works on the e1000 or the 8139.
  tests/test_rtl8139, 52 checks against a fake card.
- kernel/drivers/net.c and kernel/arch/x86_64/idt.c: the e1000 receive interrupt behind a switch
  that is OFF by default. `net` prints the card and the vector state, `net irq on|off` is the only
  thing that unmasks the card's PCI line (vector 0x2B), and the handler acknowledges the card and
  counts the interrupt while the poll path keeps draining the ring, so a boot that works today
  cannot be broken by it. The 8139 has no vector: `net irq on` says so.
- kernel/gpu/vk.{c,h} and kernel/gpu/gl.{c,h}: a swapchain (caller-owned images, acquire and
  present), images, a sampler (nearest, clamped) and textured draws through the pipeline - a draw
  with texture coordinates samples the image its descriptor set binds, and the draw's colour
  multiplies the texel. `vk` now records into a swapchain image and presents it to the window, and
  the frame carries a textured checker quad so the path is visible.
- kernel/gpu/vk.{c,h}, kernel/gui/vkapp.c: two descriptor sets, the way a program separates its
  uniforms from its texture. Set 0 is the uniform block every draw needs, set 1 is the image and
  sampler; `vk_cmd_desc_set(cb, set, d)` binds either, and inside one command buffer set 0 stays
  bound while set 1 changes, so one transform serves several images. A draw with no set 0 is
  refused with the reason in last_error, and a textured draw with no set 1 falls back to its flat
  colour. A set index past the two is refused. tests/test_vk, 330 checks.
- Honest limits: the 8139 is PIO with no interrupt vector and has never met hardware; the Vulkan
  layer still has no swapchain recreate, no image formats, no filtering, no mip chains, no
  descriptor pools and no asynchronous submission.

## 0.5.21-m5: the network card, the sound card, and the Vulkan shape (host-tested, not booted)
kernel/drivers/e1000.{c,h}: the Intel 8254x registers, legacy 32-entry tx and rx descriptor rings,
the MAC read, a polled link check, and e1000_irq written but not wired to a vector - polling is
enough for now and an untestable vector is the one thing that could take the machine down.
net.c/netstack.c put ARP and ICMP echo on the ring; the shell's `ping` sends on the active link and
says so when there is none, and the smoke network line turns PASS only when a link exists.
tests/test_e1000, 241 checks.
kernel/drivers/ac97.{c,h}: the AC'97 mixer and bus-master maps, the reset handshake, a sample rate
inside the codec's own range, volumes, a static 8-byte-aligned descriptor list, and run/poll/stop.
audio.c drives it from the device the driver manager found: audio_start after a successful probe,
audio_play hands a PCM buffer to the engine and waits for it, bounded. The shell's `beep` plays the
2205-sample sine it renders and prints what the stream did ("played it: played 2205 samples", or
"not played: <reason>"). The smoke audio line turns PASS only when the stream is up, which needs a
codec that answers. tests/test_ac97, 34 checks.
kernel/gpu/vk.{c,h}: a Vulkan-shaped layer over the same rasteriser - a device, immutable pipelines
(depth test, depth write, depth function, cull winding, blend mode, flat or smooth), a descriptor
set holding one uniform block (16.16 model matrix, colour tint, alpha), command buffers recording
clear/bind-pipeline/bind-descriptor/draw, submission, and a fence. `vk [pause]` opens a window that
records one command buffer a frame with two pipelines (an opaque depth-writing cube, then an
additive glow with depth writes off) and a descriptor set carrying the model matrix, submits, and
waits on the fence; its status line reports triangles, draws and the fence. gl.c gained the state
the pipelines need: depth write on and off, culling by winding, alpha and additive blending. The
smoke test gained a tenth line, `vulkan`, which records that frame off screen and passes on pixels.
tests/test_vk, 241 checks.
Honest limits: none of this has run on hardware. The e1000 and AC'97 sequences follow their specs
and their host models, not real cards. The Vulkan layer has no swapchain, images, samplers,
shaders, descriptor pools, multiple queues or semaphores, and submission is synchronous because a
software device has nothing to run asynchronously, so its fence is signaled when submit returns and
waiting on it is a formality the API still asks for.

## 0.5.20-m5: opengl32.dll as a native library (host-tested, not booted)
kernel/gpu/glapi.{c,h}: the real Windows OpenGL 1.1 entry points, compiled into the system and
registered in the binding table next to user32/gdi32/kernel32, calling kernel/gpu/gl.c directly.
No Cinder machine, no Lua translator, no interpreter between the program and the rasteriser.
34 entry points: glClear/glClearColor/glClearDepth, glViewport, glMatrixMode, glLoadIdentity,
glPushMatrix/glPopMatrix (8 deep), glFrustum/glOrtho, glTranslatef/glRotatef/glScalef,
glBegin/glEnd, glVertex2f/glVertex3f, glColor3f/glColor4f, glEnable/glDisable (GL_DEPTH_TEST),
glDepthFunc (LESS/LEQUAL/ALWAYS), glShadeModel (flat/smooth), glGetError, glGetString,
wglCreateContext/wglMakeCurrent/wglGetCurrentContext/wglDeleteContext/wglSwapBuffers. glNormal3f,
glFlush and glFinish are accepted and ignored; everything else is missing and the loader names the
import it refused. docs/AUDIT.md has the table, real / ignored / missing.
The float ABI: a Windows GL function takes floats in xmm0-xmm3 and this kernel has no FPU state, so
the ring-3 import stub spills the four xmm registers below the return address, the gate reads them
as four more argument slots, and f2fix converts the bits to 16.16 in integers only. cpu.c clears
CR0.EM and sets MP|OSFXSR|OSXMMEXCPT so a program's own SSE works. The Cup maps one extra page
under the user stack for the spill and hands the program a page for glGetString's text.
Rasteriser: depth test with a function against the window's depth buffer, modelview and projection
stacks, quad strips, smooth shading. Measured on the host (same at -O2 without sanitizers): about
810000 vertices/s on small triangles, about 2300 triangles/s when each covers the viewport (about
170M pixels/s).
gdi32 ChoosePixelFormat/SetPixelFormat/DescribePixelFormat are bound too: GlCube fills a
PIXELFORMATDESCRIPTOR and calls both before wglCreateContext, and exits 7 if either fails, so its
exit 0 proves the path. The PE writer now gives a program four libraries and 8192 bytes of code,
and a program's file is the same size whatever its code size (.rdata's offset follows the code):
glcube.exe 5120 bytes, notepad.exe 7168, both inside the image's 10240-byte writable pool.
tests/test_glapi.c, 22272 checks, all reading pixels: version string, quad, strips, depth order
both ways, smooth against flat, matrix stack, every error case, no-current-context, then
/Apps/glcube.exe (32 imports) run through win32_run, exit 0, front face 18029 pixels.
Screenshots: mkshot scene `glcube` renders the program's own window (/downloads/glcube.png).

## Personality manager (step a) done, host-tested
kernel/core/personality.{c,h}: win32 (default, Windows 11 24H2), win32-7, winxp. Selecting one sets the ntver version; dll_resolve refuses an export that arrived in a later Windows with error 127 (age table: GetTickCount64 Vista, etc). Shell: `personality [name]`, `ver` shows it, `resolve` says why. ntver gained XP. kernel32 module now exports GetTickCount64 (routed to time.mono). Shell capture buffer raised to 8192 (help output was truncated at 1024 inside the pipeline front end). make test green.
Next: (b) Lua translator managers + a Lua-implemented DLL called by a Win32 program, (c) real Cinder apps on a shared Ember API, (d) rasteriser in a window + `gl` command, (e) network/audio, docs/SHELL.md; then bump version, AUDIT, tarball/img, final screenshots. Tarball in /downloads is 0.5.17 but pre-personality.
## Shared Ember API (step c) - host-tested and host-rendered, not booted
kernel/gui/ember.{c,h}: Cinder builtins rgb, clear, rect, frame, line, text, key, clickx, clicky,
time, get, set, width, height (documented in ember.h; the compiler's builtin list in
tools/cinderbc.py gained them, CI_BUILTINS is 32). A program runs once per event/paint; state lives
in 256 get/set slots. A program that makes any drawing call in its headless first run is a graphical
app; the desktop then runs it per paint with pending key/click. /Apps/lights.cin (Lights Out) and
/Apps/pad.cin are real Cinder code on this API. Tests: tests/test_ember.c (194 checks: slot-for-slot
against a C oracle, pixel colours, key/click, solved state, recovery) and test_apps (a window painted,
keyed and clicked through the real routing). Limits: the games in kernel/gui/games.c are still the
native C ones (the Cinder twins in core/lua/games use the older table model); time() is a 16 ms
per-run counter, not a clock; the kernel build compiles the same code but this was not booted.

## Lua translator managers (step b) - host-tested, not booted

System DLLs can now be written in Cinder. `core/cinder/dll/luamath.cin` implements luamath.dll
(Add, Mul, Shout, Boom). `kernel/core/ltrans.{c,h}` loads a module per call, gives it export(),
arg(n), ret(v), turns integers and strings into Cinder values and back (string results are
copied into the caller's buffer), and turns any Cinder error into a failed call (return 0,
lt_failures(), lt_last_error()). The host import binder (`host_import_thunk` in win32.c) falls
back to the translator, so a Win32 PE's import table reaches Lua code.
Proof: `tools/wintest/luacall.S` (a real PE) calls all four exports and exits with 442042;
tests/test_exe.c asserts that, the string result, truncation, the divide-by-zero failure and
recovery, and that an unregistered DLL names itself in `failed`.
Not done: the kernel (ring 3) loader does not bind these yet (needs a syscall route and
copy-in of string pointers); at most 4 register arguments; module reloaded per call (slow but
bounded by a 20000-step budget); no shell command lists the exports yet.

## 0.5.17-m5: the shell and the rasteriser (current)

`make all` builds the kernel and image (kernel.bin 860360 B, image 1048576 B); `make test` is green
across every host suite including the Lua one. tests/test_apps is 139 checks, tests/test_gl is 95.
Version is 0.5.17-m5. The tarball, the .img and the .txt twin in /downloads are this version.

Done in this milestone:
- The shell is a shell: $NAME and ${NAME}, NAME=value, pipelines of up to four stages with a real
  capture buffer, > and >>, 8 variables, 8 aliases, `source` (depth limit 4), and set/unset/alias/
  unalias/wc/grep with help entries. Three pipeline/script bugs found by the tests and fixed; see
  docs/AUDIT.md.
- A software rasteriser with an OpenGL-shaped front end in kernel/gpu/: fixed-point matrices, a
  frustum and an ortho projection, immediate-mode triangles and quads, a viewport, flat colour and
  an optional depth buffer, plus a recorded command buffer in the Vulkan order (record, then
  submit) over the same rasteriser. Host test: triangle, rotation, a depth-tested cube, a
  perspective square that halves its pixel area when it doubles its distance, and the command
  buffer including its overflow path.
- Pictures: tests/mkshot.c scenes `shell` and `gl` render both into /downloads/shell.png and
  /downloads/gl.png.

Next run starts here, in this order:
1. Put the rasteriser in a window: an app kind that owns a surface and a zbuf and redraws a
   turning cube on a timer, and a `gl` shell command that opens it. That is the end-to-end path
   (window -> surface -> rasteriser -> pixels) that only the host test covers today.
2. Vulkan: what exists is the command-recording shape over the same rasteriser. A real Vulkan
   layer needs command buffers with bound pipelines, descriptor sets, queue submission and
   synchronisation; at this size that would be theatre, so it is documented as a shape, not as
   the API. If a Vulkan-shaped surface is wanted, extend gpu_cmd with pipeline state objects
   (blend/depth/cull flags) and submit them through the same rasteriser.
3. docs/SHELL.md: describe the new syntax, the limits (no control flow, no quoting, no globbing)
   and the four-stage pipeline cap.
4. Then the older queue: the network and audio paths, and anything the first boot turns up.

Still unproven, and only a boot can answer it: whether the image runs on his QEMU at all, whether
the vmmouse/Bochs-VBE/e1000 register numbers match his hypervisor and card, and whether the
kernel-side PE loader path holds up.
## Shell milestone: done and green

`make test` is green (all host tests, Lua suite included) and `build/tests/test_apps` is 139 checks,
0 failed. `make all` builds the kernel and image (kernel.bin 856264 B, image 1048576 B).

Three real bugs found by the new tests, all fixed:
- A pipeline stage's output was handed on by pointer to the same buffer the next stage clears, so a
  pipe carried nothing. Each stage's output is now copied out first.
- `echo hi > f` wrote "hi " with a trailing space (the space before `>` stayed in the stage text).
  Stages are trimmed, so a redirect writes exactly the text.
- `source` printed each script line's output twice: the nested shell call forced `capturing = true`,
  so the inner call emitted its output and left it in the buffer the outer call then emitted again.
  Capture buffers are now per nesting level (SHELL_CAP_DEPTH 5), so the outer buffer stays empty.

Screenshot: /downloads/shell.png (scene `shell` in tests/mkshot.c) shows a pipeline, `>` then `>>`
then a pipe into grep, `X=42` with `$X`, an alias used with an argument, and `source` of a script
written with redirects, with "Y is 7" printed once.

Next run starts here:
1. OpenGL/Vulkan software subset: a triangle and a rotating cube, host-tested and pixel-checked.
2. Version bump off 0.5.16-m5, full docs/AUDIT.md review entry, refresh /downloads (source tarball,
   .img, .txt twin), final checkpoint with 2 to 4 inspected screenshots.

## 2026-12-05, run 12 handoff: the shell is a shell

State: `make -s all` builds the kernel and image; `./build/tests/test_apps` is 138 checks, 0 failed.
Version is still 0.5.16-m5. The copies in /downloads are stale (Cinder milestone).

Done this run:
- Win32 paint bug: root cause was the PE builder, not the paint code (.rdata raw at 0x600 under .text
  raw at 0x400 overwrote any program past 512 bytes). Fixed in tools/mkpexe2.py, plus a build guard.
- Notepad-class app (tools/wintest/notepad.S): menu bar with WM_COMMAND, WM_CHAR editing, caret.
  Two bugs fixed on the way: clicks on a program window never became messages, and TextOutW ignored
  its length argument.
- Shell overhaul in kernel/gui/shell.c: variable expansion ($NAME, ${NAME}), NAME=value, pipelines of
  up to four stages with a real capture buffer copied between stages, > and >>, 8 variables and
  8 aliases, `source <script>` (depth limit 4), and set/unset/alias/unalias/wc/grep built-ins.
  The old dispatcher is `exec_one()`; `shell_exec()` is now the front end. Trailing spaces are
  trimmed off each stage so `echo hi | wc` counts 3 bytes, not 4. `peimports` is now host-test only
  (the kernel resolves imports through the api map), so the kernel link no longer needs the host
  binding table.
- tests/test_apps.c has a shell section: pipe through wc, > then cat, >> then wc, grep on a pipe and
  on a file, $X and ${X}, `set`, unset leaving $X as written, alias then use, unalias, `source` of a
  two-line script, and a bad command through a pipe.

Open, small: the byte count for a file written with `>` then appended with `>>` comes out one more
than the text (`keep me\n` + `and me\n` should be 15, it reports 16), which looks like the write path
storing a terminator. The two checks now assert "2 lines, 4 words" only. Fix the write path, then put
the byte count back in the assertion.

Next run starts here:
1. Fix the append/write byte count above, restore the assertion.
2. Render a shell screenshot (tests/mkshot.c: a `shell` scene showing a pipeline, a variable and an
   alias), inspect it with tools read, and report the shell milestone.
3. OpenGL/Vulkan software subset: a triangle and a rotating cube, host-tested and pixel-checked.
4. Version bump, docs/AUDIT.md full review entry, refresh /downloads (tarball + .img + .txt twin),
   final checkpoint with 2 to 4 inspected screenshots.
# Emberix status

Updated: 0.5.16-m5, 5 December 2026, 05:00 Cairo. Written to be read by whoever picks this up
next: what exists, what is proven, what is claimed without proof, and what is next in order.

## How to read the labels

* **host-tested** - a test in `tests/` drives the code on the host and checks the result.
* **built** - it compiles into the image and the image is built; nobody has run it.
* **booted** - the person with the machine booted the image and saw it work. Nothing below is
  booted unless it says so, because the build sandbox has no QEMU. The last build known to have
  booted is `0.5.7-m5`: the user booted it and reported the desktop up, with the mouse not
  working. Everything after it is host-tested only.

The rule for this tree: no feature is called done until something traces it end to end, from the
hardware event (a scancode, a mouse packet, a PCI read) to the pixel or the log line.

## Where the tree is

```
kernel/core/pci.c          PCI enumeration through 0xCF8/0xCFC
kernel/drivers/inf.c       the INF reader and the match rule
kernel/drivers/drvmgr.c    the manager: enumerate, read files, bind, install, remove
kernel/drivers/display.c   bochs VBE mode setting, generic fallback
kernel/drivers/net.c       e1000 and rtl8139: reset, MAC, link
kernel/drivers/audio.c     ac97 and hda: reset, codec identity
kernel/fs/sysgen.c         writes /System/Drivers/*.inf at boot
kernel/core/bringup.c      bringup_drivers(): bus, files, bind, display mode
kernel/gui/*               the desktop, window manager, shell, apps, games
docs/DRIVERS.md            the driver layer in full
docs/API.md                the Ember API: the one layer apps, Cinder and Win32 sit on
docs/AUDIT.md              the reviews, milestone by milestone
```

`make -s test` runs every host test binary plus the Lua suite, and passes.
`make -s all` builds `build/emberix-bios.img`.

## Done and host-tested

**Boot, memory, time, scheduler** - milestones 1 to 4: paging with W^X, heap, PIT/LAPIC time,
per-CPU scheduler, the SYSCALL path, a static ELF running in a Cup in ring 3.

**The desktop** - Hearth: three themes with photograph wallpapers, the shared icon pack
(`/System/icons.icx`), a window manager with a z-order, title bars, a taskbar, a Start menu, a
context menu, a status sidebar with the clock, the theme, the modifiers and now a frame rate.

**Glass frames and animations** - the Aero look, host-tested and built, not booted. A window's
frame ring and title bar are the wallpaper behind the window, blurred and tinted with the theme's
frame colour, with a gloss band across the bar and the rounded corner cut showing the wallpaper
sharp; the client area stays opaque, because text on glass is not readable. The blur is made once
into a cached copy a third of the screen's size and rebuilt only when the wallpaper or the screen
changes, so a glass frame costs one scaled blit (`gui_blit_region`) and no blur per frame. With no
wallpaper to blur, the classic opaque frame comes back by itself. Windows open by growing from 70%
of their size about their own centre and close by shrinking back: the manager never reads a clock,
the desktop hands it milliseconds through `wm_tick()`, and it only draws while something moves, at
most every 15 ms. Both are settings: `glass on|off` and `anim on|off` in the shell, on by default
on the desktop and off in `wm_init()` so the host tests stay deterministic. `test_gui` checks the
glass pixels (the ring is neither the wallpaper nor the opaque frame, the corner is the wallpaper,
switching it off reproduces the old frame byte for byte, no wallpaper falls back) and steps an
animation frame by frame; `test_e2e` types both commands at the shell and checks the manager took
them.

**The shell** - 40+ commands, history, Tab completion, `more` pager, PageUp/PageDown plus
Shift+Up/Ctrl+Down, `mouse`, `pci`, `drivers`, `driver`, `display`, `theme`, `glass`, `anim`, `exe`, `pe`, `dlls`.
A window with more text than fits now draws a scrollbar in its content area: arrows step a line,
the track pages, the thumb jumps, and the text wraps a character early rather than running under
the bar. Not yet: pipes, redirection, variables, aliases, scripting.

**Input** - PS/2 keyboard with the full set-1 table (host-tested), PS/2 mouse with the IntelliMouse
wheel negotiation, the VMware absolute pointer with an automatic fallback to relative, a bounded
drain of the controller every frame (`KBD_DRAIN_ROUNDS`), pointer speed with a fractional
accumulator.

**The games** - Minesweeper, Snake, Lights Out in C with a Cinder twin the Lua suite holds to the
same state dump. A click now uncovers the cell under the pointer: the renderer and the hit test
share one geometry function (`board_geom`), and `test_e2e` clicks a cell through the real mouse
path and checks the game acted on that cell.

**Cinder apps** (this build) - the compiled app format, `docs/CINDER.md`: a `.cin` file is a
header, a constant pool and bytecode for a stack machine inside the kernel (`kernel/cinder/`),
compiled by `tools/cinderbc.py` and read back by `tools/cinderdis.py`. The machine has a fixed
stack, string arena, table pool, six builtins and a 2,000,000-instruction budget, so a bad app
fills its own pools and stops with a sentence instead of taking the kernel with it; the string pool
has a mark/sweep/compact collector, so a loop that builds strings does not run out. Compiled apps
live in `/Apps` (demo, hello, many, edges), the Start menu builds its rows from that directory, and
one runs in its own window: the app's own output, scrolled to the end, arrows to walk back, Enter or
F5 to run again, and the machine's stop sentence printed after the output. `test_cinder` (52 checks)
runs the compiled apps and the failure paths; `test_apps` (121 checks) opens three of them from the
tree through the file manager and a Start menu row, and checks the error window and the scrolling.
Not yet: a `.cin` app cannot read a key or a click, cannot call Spark, and there is one machine, so
one app runs at a time.

**The Win32 path so far** - PE/COFF reader (Microsoft spec, no copied code), the DLL registry with
`kernel32.dll`/`user32.dll` as Cinder modules, an API map for routing, a real PE loaded into a Cup
at USER_BASE and started in ring 3 without blocking the desktop, a message queue with a
`WM_LBUTTONDOWN` posted to the owning Cup on a click.

**The glass primitives** (this build) - `gui_blend_rect` (a translucent fill) and `gui_box_blur`
(a sliding-sum box blur, two passes, no allocation, radius clamped), both host-tested with the
clip rect, the radius edge cases and a NULL buffer. These are what the Aero-style frames will be
drawn with; the frames themselves are not done.

**The driver layer** (this build) - PCI enumeration, INF files in `/System/Drivers` written at
boot, the manager with install/remove/list, the display driver with bochs VBE mode setting and a
generic fallback, e1000 and rtl8139 identification, ac97 and hda identification. Five host tests,
one of them the whole chain: bus -> INF file -> module -> fake card -> bind records.

## Built, not booted

Everything above. The driver layer in particular has never seen a real card: the bochs VBE
register numbers, the e1000 reset poll and the HDA controller reset are from public datasheets and
tested against fakes, and only a boot can say whether the numbers match the machine.

## Not done

| area | state |
| --- | --- |
| Driver manager | done as above. No binary module loading: an INF names a module compiled into the kernel. |
| Display | bochs VBE only. Intel HD 520 (the T460) is documented, not driven: no modesetting driver, no 3D. |
| Network | e1000 (8086:100E): registers, legacy 32-slot tx/rx rings, MAC read, link polled; ARP and ICMP echo over the ring. rtl8139 identified only. Host-tested, not booted. |
| Audio | AC'97 (8086:2415): reset handshake, rate, volume, a static bus-master descriptor list and a polled play of a PCM buffer. The stream runs only when a codec answers; with no codec `beep` says "not played" and why. Host-tested, not booted. |
| Storage | the block seam (`kernel/block`), an ATA PIO driver, an MBR partition parser and a read-only FAT12/16/32 reader (`kernel/fs/fat.c`) are in, and the reader is mounted into the system tree: `mount hd1 /Disk` puts a volume on a folder and `ls`, `cd` and `cat` then read it. The ATA probe runs at boot, fail-soft, and `disk` prints what was found, each disk's sector 0 and its partition table by type. Every boot also runs a three-step storage smoke against the first disk after `hd0` that holds a FAT volume - mount, list the root, read `BIG.BIN` and check its MD5 - and prints one line per step; with no second disk the three lines say UNSUPPORTED and the boot carries on. The reader is checked against real `mkfs.fat` volumes holding a long name, a subdirectory two levels down and a fragmented file. Nothing writes to a volume and there is no unmount. `docs/STORAGE.md` has the plan, the state of each step, the boot smoke's real output and the QEMU line for a second disk. The mount and the smoke are booted (QEMU/TCG); the FAT reader's own checks are host tests. |
| Interrupts | input is polled; no device interrupts (IRQ1/IRQ12 rings are a plan, not code). |
| Win32 | message loop not closed: `GetMessageW`/`DispatchMessageW`/`WNDPROC` dispatch, `CreateWindowExW` opening a Hearth window with `owner = cup->id`, keys posted to the owning Cup. No GDI, no controls, no dialogs. |
| Personalities | one NT version table, switchable by `ntver`. No personality manager, no Lua translator manager. |
| Graphics | no dirty-rect rendering (a full repaint per frame), no anti-aliased text, one bitmap font. Gradients and shadows exist in the theme. |
| OpenGL/Vulkan | not started. The honest plan is a software rasteriser behind a small OpenGL 1.x/2.x subset and a Vulkan-shaped entry layer, written from the Khronos specs, no Mesa code. |
| Shell | pipes, redirection, variables, aliases and scripting are not written. |

## Fixed ceilings, and why they stay fixed
Every table below is a fixed array with one number in a `#define`. None of them is a placeholder for a
dynamic one. This is an OS whose whole claim is memory it can account for on a constrained chip, so a
table sized to the machine and a clean refusal beats an array that grows because four felt tight. What
was missing was the refusal: a program asking for one slot too many got a zero back and nothing else, so
the person in front of the screen saw nothing happen. Each of them now names the limit it hit and what to
do about it.

| limit | where | value | hit by | the line it logs |
| --- | --- | --- | --- | --- |
| `WM_MAX_WINDOWS` | `kernel/gui/wm.c` | 8 | a ninth window, any program | `wm: no window left: the window manager keeps 8 at once; close one and try again` |
| `APP_MAX` | `kernel/gui/apps.c` | 8 | the shell's ninth app | `apps: no app slot left: the shell keeps 8 at once; close one and try again` |
| `SG_MAX_APPS` | `kernel/gui/sparkgui.c` | 4 | a Spark program's fifth `gui.open` | `gui: no app window left: 4 Spark apps at once; close one and open another` |
| `WIN32_WINDOWS` | `kernel/core/win32.c` | 4 | a PE program's fifth `CreateWindowExW` | `win32: no window slot left: a PE program may have 4 windows at once` |

test_gui fills the window table and asserts the refusal is not silent: `wm_open` returns NULL and the
last log line says which limit was hit.

## Order of work from here

0. Cinder as the app language. **Done:** the compiled app format and the machine, `/Apps` and the
   Start menu, the window, the sandbox (fixed pools plus an instruction budget), `docs/CINDER.md`.
   **Not done:** the bridge from a `.cin` app to Spark (so no drawing, windows, input, files or
   timers from inside one), app input, and the system apps rewritten in Cinder.
1. Win32 message loop: `GetMessageW`, `TranslateMessage`, `DispatchMessageW`, `PostQuitMessage`,
   `CreateWindowExW`, `WNDPROC` dispatch, keys posted to the owning Cup. Tests: a windowed test
   program that receives a click and a key and writes what it saw.
2. More Win32 API in the order real programs import it: kernel32 file I/O and heap, user32 window
   and message calls, gdi32 text and rectangles, then msvcrt/ucrtbase console. A Notepad-class test
   app of our own, built with a cross compiler if one exists here, else hand-assembled.
3. Graphics: dirty rectangles, a better text renderer (grey-scale coverage, so glyph edges are not
   hard pixels), window open/close/minimise animation, menu fades, a smoothed cursor.
4. Personality manager and the Lua translator manager: selectable personalities, translators in
   Cinder that map API calls to Spark calls.
5. OpenGL/Vulkan software subset, scoped and documented, with a triangle and a rotating cube test.
6. Drivers continued: virtio-gpu, packet path, PCM path, then the rest of the QEMU devices.

## The target, as the user set it

A complete, stable version: C provides the whole shared API (graphics, input, windows, audio,
files, timers, networking) as one documented layer - the Ember API, `docs/API.md` - with the
Cinder binding included; apps sit on top, written in Cinder, in C, or as Win32 programs.

Named for the interface work:

* Aero-style desktop, own design, no Microsoft assets - one original mark, a checkered flag with
  the word EMBER set on it (`mark_draw()`, `kernel/gui/mark.c`), drawn from its size rather than
  from an image, in the taskbar orb, the desktop watermark, the sidebar and the about panel, and
  fluttering (`mark_draw_wave()`) at 64 px and above - the badge, the watermark and the 256 and 512
  px assets - while the small sizes stay flat and legible; the version
  reads `0.5.26 ALPHA` in a bitmap face; the PNG assets are in `media/mark/`: translucent glass frames with a cheap blur
  of the cached wallpaper region behind them, soft shadows, glossy highlights, rounded corners,
  taskbar hover glow, glass Start menu, and a classic/no-glass setting.
* Animations everywhere - window open/close/minimise/maximise, menus, dialogs, taskbar hover and
  press, theme-switch fade - driven by frame time so they degrade gracefully under emulation,
  with a settings toggle.
* A complete shell: pipes, redirection, variables, aliases, scripting, completion, history.
* Real graphics: sprites and blitting, a proper text renderer with alpha, animation.
* Win32 as far as it honestly goes, with a documented table of every export of every system DLL
  (kernel32, user32, gdi32, advapi32, ntdll, shell32, comctl32, comdlg32, msvcrt): implemented,
  synthesized, or denied.

## Standing instructions from the user, in force

* Full code review after every milestone, logged in `docs/AUDIT.md`.
* A checkpoint report to the parent at each real milestone, with 2 to 4 fresh host-rendered
  screenshots that were inspected first. No builds to the user until the whole thing is finished.
* Keep this file and the tree current: a successor continues from them.

## Standing rules (do not drift)

* Never fake a result. Label host-tested versus booted. An incomplete layer is skipped, named in
  the log, and never breaks the boot.
* Wine and Linux sources may be read for behaviour, never copied. The Microsoft PE/COFF
  specification is the primary source for the image format. No Microsoft visual assets.
* Fonts and photographs must be redistributable, and are recorded in `docs/THIRD_PARTY.md`.
* Every user-visible feature needs a test from the hardware event to the pixel.
* The user is not messaged directly; reports go to the parent agent.

## Win32 message loop and peimports (host-tested, not booted)

A real PE32+ program written in assembly (`tools/wintest/loop.S`, wrapped by `tools/mkpexe2.py`)
now runs its own message loop on the host: RegisterClassExW records the program's WndProc,
CreateWindowExW opens a Hearth window, GetMessageW drains the queue and hands over the keys the
test bed was given, DispatchMessageW calls the program's WndProc through a Microsoft-x64 function
pointer, PostQuitMessage ends the loop, and ExitProcess(42) ends the run. `tests/test_exe.c`
checks the whole path (49 checks, including TranslateMessage turning each key press into the
WM_CHAR a text control reads) and the shell's `peimports` command reads the same binding
table the loader uses, so the two cannot drift.

Four bugs this exposed, all fixed:
- the import hint/name table sat past the end of .rdata's declared size, so no import resolved
  at all (walk_imports returned 0 and the program called address 0);
- the runner had no per-run reset, so a second program found the class table full;
- pointers into the program's stack (a MSG, a WNDCLASSEXW) were rejected because only the image
  was addressable; the host runner now knows this thread's stack is the program's stack;
- the WndProc was called with the SysV convention instead of Microsoft x64 (arguments in the
  wrong registers, so the program saw the wrong message id), and the loop's own code did not
  reserve the 32 bytes of shadow space or keep RSP aligned before its calls.

Not done yet: a Notepad-class Win32 app with GDI text, menus and keyboard editing; the shell
overhaul (pipes, redirection, variables, aliases, scripting); the OpenGL/Vulkan software subset.

Next step, and the pointer a successor needs: the window manager already has a real pixel paint
callback (`wm_set_paint(win, fn, ctx)` in kernel/gui/wm.h, called from wm_render with a surface
and a rectangle), so a Win32 window can genuinely draw rather than only print text lines. GDI
belongs there: BeginPaint/EndPaint bracket a paint that runs the program's WndProc with WM_PAINT
while the renderer is drawing that window, and TextOutW/Rectangle/FillRect draw into the surface.
That is the shape the Notepad-class app needs, and it is the next piece of work.

The tarball and image in /downloads are from before this milestone (0.5.16-m5, the Cinder work).
The next checkpoint bumps the version and ships both fresh.

## GDI painting: bound and hooked, the program's own paint still to come (host-tested)

Green now, 49 checks in tests/test_exe and the whole host suite passing:
- tools/mkpexe2.py writes one import address table per DLL (three tables, 23 imports each, at RVA
  0x2080, 0x2140 and 0x2200). tools/wintest/loop.S imports 21 calls through three tables, and the
  loader binds all 21 with none denied.
- The personality binds eleven more calls: user32!BeginPaint, EndPaint, GetClientRect, FillRect,
  InvalidateRect, SetTextColor, SetBkColor and gdi32!TextOutW, Rectangle, CreateSolidBrush,
  DeleteObject. Text uses the console's 8x16 font; a brush handle is its colour; a device context
  is the surface the window is being painted into and is 1 only while a paint is running.
- A program's image now stays mapped after its entry point returns, because its windows keep
  painting from its code. The next run unmaps it and closes the windows the last program opened.
- win32_paint_window() is hooked onto every window the personality opens, so the desktop's render
  delivers WM_PAINT to the program's own window procedure. The loop program has no WM_PAINT case,
  so it falls through to DefWindowProcW and nothing changes on screen.

The one thing that does not work yet: giving the program a WM_PAINT branch that fills its client
area (BeginPaint, GetClientRect, FillRect, EndPaint) makes the window it created come back with a
corrupted title ("Emberix ?") and size (0 x -30) once the run is over, even though the loop itself
still runs (three keys, three characters, quit 7, exit 42). The paint is not delivered during the
run - the personality's paint counter stays at zero - so the corruption comes from the code being
present, not from it running, which points at the program's frame or data layout rather than at
the GDI calls. Next run: reproduce it with a standalone paint program (mkpexe2 already supports
the imports), print the window's rectangle before and after each of the four calls, and check
whether the corruption follows the code size (the blob grew from 418 to 522 bytes) or the frame.

## Paint path proven (0.5.16-m5)

The Win32 paint bug is fixed and the path is now asserted by `tests/test_exe.c`.

- **Root cause:** `tools/mkpexe2.py` laid .rdata's raw data at file offset 0x600 while .text's
  raw region began at 0x400. A code blob longer than 0x200 bytes therefore ran into .rdata and
  the import descriptors were written over the program's own data (the title string at 0x5d0 got
  `80 22 00 00`). Symptom: corrupted window title, no painting, no error anywhere.
- **Fix:** `RDATA_RVA, RDATA_RAW = 0x2000, 0x1000`, plus a build-time guard that refuses a blob
  that would pass .text's raw size. File-layout bugs of this shape now fail at build time.
- **Asserted end to end** in `tests/test_exe.c`: after the run the test renders with `wm_render`
  into a calloc'd framebuffer and counts pixels inside the loop window's client rect:
  1 paint delivered to the program's wndproc, 11 glyphs, 71,227 white pixels (FillRect),
  1,334 pixels of the program's text colour (SetTextColor + Rectangle + TextOutW).
  `win32.c` exposes `dbg_paints` / `dbg_glyphs` (HOST_TEST only) so the counters survive the end
  of a run; `win32_result.paints` is only live while a run is in progress.
- **Still host-tested only.** The kernel-side PE loader shares this import walker but has never
  run on a machine.

Next in the order: the Notepad-class Win32 app, then the shell overhaul, then the
OpenGL/Vulkan software subset.

## Plan recorded (parent, 10:07)
Order: (c) shared Ember API for Cinder games and apps, (d) rasteriser window + `gl` command, (e) net/audio + docs/SHELL.md, then a BOOT SMOKE TEST (runs at startup with no typing: PE program opens a window, draws via GDI, a Cinder app from /Apps runs; one-line PASS/FAIL on the desktop with imports bound, paints delivered, steps run; any kernel path that differs from the host-tested path is routed through tested code or reported UNSUPPORTED, never silently passed), then version bump, AUDIT, tarball+image, final screenshots.
Known gap that the smoke test must report: ring-3 PE path (win32_run_user) is not host-tested; the translator is not bound in the kernel.

## Rasteriser window (step d) - host-tested and host-rendered, not booted
kernel/gui/glapp.{c,h}: APP_GL, a window whose paint callback draws a turning depth-tested cube with
kernel/gpu/gl.c into the window's own surface (one shared 320x320 depth buffer, 3 degrees a paint).
Shell: `gl [pause]`. Space pauses, left/right turn by hand. test_apps asserts 12 triangles, face colours
on the pixels, a paused repaint pixel-identical, a running repaint differing, and the key handling.

## Network and sound (step e) - host-tested, not booted
kernel/drivers/netstack.{c,h} (Ethernet/ARP/ICMP echo, ping over a two-function link),
kernel/drivers/pcm.{c,h} (integer sine), kernel/drivers/e1000.{c,h} (registers, legacy 32-slot tx/rx
rings, MAC read, polled link) and kernel/drivers/ac97.{c,h} (reset, rate, volume, BDL, run/poll/stop).
Shell: `ping` and `beep`, documented in docs/SHELL.md; `beep` now hands the sine to the codec and
prints what the stream did.
NOT done: the e1000 interrupt vector (e1000_irq is written and waiting, polling is enough for now);
rtl8139 is identified but not driven; the codec path has never met real hardware.
test_e1000 241 checks, test_ac97 34, test_netstack 61; shell paths asserted in test_apps.
