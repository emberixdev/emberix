# The look: plan for the Hearth shell's visual overhaul (m5.2)

Recorded from the user's direction: the desktop as it stands looks like a DOS program - chunky
pixelated text, flat boxes. It should read as a Windows XP shell. This document is the plan and
the record of what is done, so the work is a checklist and not a memory.

Rule that does not change: **performance first**, every piece host-tested, and the boot stays
safe - a layer that cannot start is skipped and named in the log.

## 1. The font (the biggest single change)

Today's text is the console's 8x16 bitmap font: fixed width, hard pixels, no antialiasing. That
is what makes the shell look like DOS.

Plan: a **proportional, antialiased text font**, generated at build time, not hand-drawn.

- Source typeface: **DejaVu Sans** (installed on the build host, `/usr/share/fonts/truetype/dejavu`).
  License: the **Bitstream Vera license** (DejaVu's derivation), permissive, allows
  redistribution and modification, requires the copyright notice to travel with the font, and
  is **not** GPL. The notice and the licence text go into `docs/THIRD_PARTY.md` and next to the
  generated table.
- `tools/mkfont.py` renders every printable ASCII glyph (0x20..0x7E) at 13 px with PIL's
  antialiasing into 8-bit coverage bitmaps, one row-major block per glyph, plus a table of
  (offset, width, height, advance, bearing). Output: `build/gen/font_ui.c` (one array + one
  table), about 12-16 KB for the set.
- `kernel/gui/text.c` blits a glyph by multiplying the destination colour by the coverage, so
  text is antialiased in any theme colour without a second set of bitmaps.
- `gui_text` / `gui_text_width` / `gui_text_fit` move to the new font; the console keeps its 8x16
  font for the boot log (the boot log must stay readable on serial-only boots too).
- Sizes: one size (13 px) for now; the metrics table leaves room for a bold variant and a
  second size later.
- Cost: one multiply per pixel of ink, ~40-60 px of ink per glyph, so a full 800x600 frame with
  a shell full of text is well under a millisecond of work on real hardware. Measured on the
  host with `tools/benchtext` and printed in the report, not assumed.

Host tests: `tests/test_text.c` - the metrics table is internally consistent (every offset in
range, every advance sane, no empty glyph for a printable character), a rendered 'A' has ink in
the top row and none in the bottom row, 'i' is narrower than 'm', a space has no ink, and a
rendered string's ink matches the sum of its advances within a pixel.

## 2. Window chrome

- **Gradient title bars**: a vertical gradient from the theme's `title_top` to `title_bottom`,
  with a lighter one-pixel highlight along the top edge and a darker line under the bar. Focused
  and unfocused are two gradients, as XP has.
- **Rounded corners**: a corner radius of 6 px on the outer frame, drawn by masking the corner
  pixels with a coverage value computed from the circle equation, so the corner is antialiased
  rather than stepped.
- **Soft shadows**: two passes under each window - a 4 px offset, 40% black rounded rect, and a
  2 px offset, 25% black one - drawn before the window so the desktop shows through the edges.
  A shadow is skipped for a dialog that has no room for it (window at the screen edge).
- **Buttons**: raised look with a gradient face, a 1 px light top edge and dark bottom edge,
  pressed state inverted; used by the dialog's default button and the taskbar's task buttons.
- **Dialog styling**: the XP arrangement - title bar, body text with 12 px padding, a right
  aligned button row at the bottom, the default button with a focus ring. The error dialog
  becomes `[ OK ]` rather than "Enter: close".

## 3. The taskbar (deck), XP style

- Full-width bar at the bottom, 30 px tall (it grows from 16), with a vertical gradient.
- **Start button** at the left: rounded on its right side, a green gradient (XP's start button),
  with the Emberix icon and the word "start"; a lighter top half and a darker bottom half.
- **Task buttons**: one per window, raised, with the window's title, the focused one pressed in.
- **Tray**: a recessed panel at the right holding the clock, and a small icon slot for later
  (network, sound). The clock is the RTC's UTC time.
- The top bar disappears; its clock and banner move into the taskbar's tray and the shell's
  title. This is the XP layout, not a two-bar layout.

That last point changes window geometry: the content area grows by 18 px at the top and shrinks
by 14 px at the bottom. `WM_TOP_BAR` becomes 0 for windows and the taskbar height becomes its
own constant, so `wm_content_rect` and the tests move with it in one place.

## 4. Icons

- Generated at build time by `tools/mkicons.py` as 16x16 and 24x24 RGBA PNGs with antialiased
  edges: a folder, a text file, a picture, a program, a library, a dialog warning, and the
  Emberix mark for the start button. Drawn from primitives (rounded rects, circles, a fold on
  the folder), not hand-painted, so they stay crisp at both sizes and can be re-tinted per
  theme.
- The file manager and the taskbar use them: a folder icon per folder row, a picture icon for
  images, a program icon for `.exe`.

## 5. Themes

`kernel/gui/theme.{h,c}` gains gradient endpoints, a button face pair, a shadow colour and an
icon tint per theme:

| Theme | Intent |
| --- | --- |
| **Luna** (the XP look, and the one to get right) | blue gradient title bars, olive-green start button, light grey-blue window body, beige desktop with the XP wallpaper feel, blue taskbar |
| Ember | the current dark palette, warmed: ember gradient title bars |
| Graphite | neutral greys, quiet |

Luna is the default after this milestone, because the user asked for the XP shell look.

## 6. What stays the same

The window manager's model (windows own lines of text, keys go to the focused window, apps are
driven one key at a time), the apps, the shell's commands, the image library, the DLL and PE
layers. This milestone is skin and typography plus the geometry the taskbar forces; it is not a
new window model.

## 7. Tests to update and add

- `test_gui`: every pixel expectation that names a flat colour at a corner or a title bar moves
  to the gradient/corner functions, and new checks assert the properties that matter: the title
  bar's top row is lighter than its bottom row, the corner pixel at the radius is not the frame
  colour while the pixel one in is, a shadow pixel outside the window is darker than the
  desktop, and a window at the screen edge draws no shadow outside the screen.
- `test_text` (new): as above.
- `test_icons` (new): every generated icon decodes through the image library at both sizes.
- `test_apps`, `test_theme`: the new theme fields, and the dialog's button row.
- The screenshot tool renders 800x600 in all three themes, and the report carries them side by
  side with m5.1's, so the change is visible rather than claimed.

## 8. Order of work (each step leaves a bootable tree)

1. Font generator, atlas, `text.c`, metrics; console keeps its own font.
2. Title bar gradients, rounded corners, shadows, buttons.
3. Taskbar with start button, task buttons, tray and clock; geometry moves.
4. Icons and the file manager's rows.
5. Luna first among the themes, then Ember and Graphite.
6. Screenshots, docs, one image plus source, report with what is unbooted.

## 9. What shipped (0.5.2-m5), against the plan

Every step above is in and host-tested. Where the build differs from the plan, the difference
is recorded here and not smoothed over:

- **Fonts**: three, not one. `font_ui` (DejaVu Sans 13px: taskbar, buttons, dialog text),
  `font_bold` (titles, the start button), `font_mono` (window content, so the shell and the
  listings keep their columns; every glyph advance is 8). Each is an 8-bit coverage table in
  `build/gen/font_ui.c`, drawn by `fnt_draw` multiplying the destination colour by coverage.
  `gui_text` keeps the console's 8x16 font for the boot log; the window manager's text is the
  new renderer. `tests/test_text.c`: 32 checks.
- **Chrome**: rounded corners use `gui_corner_cover` (4x subpixel, integer square root, no
  floats). Windows: radius 8 border ring in the theme's edge colour, gradient title bar with
  rounded top corners, bold title text, a working close-button *look* on the right of every
  title bar (it is drawn; closing stays on the keyboard, as before). Dialogs carry the
  warning icon and a right-aligned `OK` button row instead of the "Enter: close" line.
- **Shadows**: three passes, not two (`gui_shadow`: growing size, falling opacity), offset 3,
  under every window and a faint one over the taskbar's top edge.
- **Taskbar**: one bar at the bottom, 30 px, rounded top corners, gradient with a highlight
  line. Green-gradient start button with the Emberix mark, one rounded task button per window
  (the focused one pressed in: its gradient flips and darkens), the status text right-aligned
  ahead of the tray (capped at a third of the bar so a long hint can never eat the task
  buttons), and a recessed tray with the clock. The top bar is gone; the version label sits in
  the desktop's bottom-right corner, and the mark itself is a watermark in the middle of the
  wallpaper, drawn rather than blitted and inked from the wallpaper under it.
- **Icons**: `tools/mkicons.py` draws eight original RGBA PNGs at 4x and downscales
  (folder, file, picture, program, library, warning, the mark at 16 and 32 px). The plan said
  24 px for the second mark; it ships at 32 px, which reads better on the start button's 24 px
  face. They decode through the kernel's own PNG decoder at boot (`kernel/gui/icons.c`), an
  icon that fails to decode stays empty and is named by the boot log's `icons n/8`, and the
  file manager's rows and the dialog carry them. `tests/test_icons.c`: 45 checks.
- **Themes**: the theme struct is gradient endpoints throughout (taskbar, titles, buttons,
  start button, tray). **Luna is the default**; Ember and Graphite keep their identities.
  `tests/test_theme.c`: 68 checks.
- **Geometry**: `WM_TOP_BAR` is 0 (the top bar is gone), the taskbar is `WM_TASKBAR_H` 30,
  title bars are 22 px, the content line height is the font's 17 px. `wm_content_rect`,
  `wm_visible_rows` and the caret (now at the proportional width of what is typed) follow.
- **Performance**: `tests/bench_frame.c` renders the full desktop (wallpaper, four windows,
  taskbar) on the host: **~10 ms per 800x600 frame** (about 100 fps) on the build host, all
  antialiasing and gradients included. A keystroke redraws one frame, so input stays instant;
  the QEMU TCG number on the user's machine will differ and should be measured there.

Host tests after the milestone: full suite green, including test_gui (232), test_text (32),
test_icons (45), test_theme (68), test_apps (82). Nothing in this milestone has been booted;
the boot log will name the font and icon layers as they come up.

## 0.5.3-m5: three games, a .exe, and a faster frame

- **Games**: Minesweeper, Snake and Lights Out, opened from the shell with `mines`, `snake` and
  `lights`. A window can now carry a paint callback (`wm_set_paint`), so a program that draws
  pixels instead of text gets the content rectangle every frame and its status line stays on
  top. `kernel/gui/games.c` is the C version the desktop runs; `core/lua/games` is the same
  three games in Cinder, compiled by `tools/cinderc.py` and tested on a real Lua 5.4 by
  `tests/lua/test_games.lua` (634 checks). `tests/test_games.c` drives the C version (543
  checks). The desktop runs the C version because the Shape Manager is M7, and the docs say so.
- **A windowed .exe**: `tools/mkpeexe.py` builds a real PE32+ GUI executable whose own entry
  point calls `user32!MessageBoxW`, `user32!CreateWindowExW` and `kernel32!ExitProcess`. It is
  in the tree at `/Programs/test.exe`; `exe` loads it, maps it and resolves its imports, and
  says in the log that it does not run it yet (no ring-3 gate for a program's imports). On the
  host its own code runs and its two windows appear in the desktop. `docs/WIN32.md`.
- **Performance**: `tests/bench_frame.c` is now **2.86 ms per 800x600 frame** where m5.2 was
  7.94, and the frames are pixel-identical to m5.2's (checked for all three themes). The three
  changes are in `docs/AUDIT.md`, with the bugs the audit found and the tests that hold them.

## 0.5.4-m5: the keyboard holds up

- **The key drain is bounded.** The desktop takes at most 64 bytes from the controller per frame
  instead of draining it until it is empty, so a controller with a byte permanently waiting can
  no longer stop the screen from drawing or the clock from moving. `kbd_pump` in
  `kernel/gui/kbd.c` takes the controller as two calls, which is what lets `tests/fuzz_kbd.c`
  hold it against a fake controller that never empties.
- **The mouse no longer types.** Its bytes share the keyboard's port with status bit 5 set, and
  the old loop decoded them as scancodes. They are read and dropped now, and a dropped byte does
  not repaint the screen.
- **The right-hand modifiers work.** Right Ctrl used to stay down after its release (every later
  character arrived as a control character) and right Shift did nothing. The state records which
  of the two Shift and two Ctrl keys are down, and a release clears only its own key.
- **The system libraries are named like libraries**: `/System/Libraries/kernel32.dll` and
  `user32.dll` rather than `.txt`, each holding that module's export list and saying so on its
  first line. `pe /System/Libraries/test.dll` is still the real image to parse.
- **Tests**: `tests/fuzz_kbd.c` new (274082 checks at the default seed), `test_kbd` 526 -> 610,
  `test_sysgen` updated for the new names. Full suite green, frames still pixel-identical to
  0.5.3-m5 (the key path draws nothing on its own), `bench_frame` unchanged at 2.86 ms.

## 0.5.5-m5: the heap says so

- **A double free is named.** It used to pass every check when the slab still held another live
  object, leaving the block on the freelist twice, so two later allocations got the same memory.
  `kfree` now walks the slab's freelist first and panics with the pointer, the slab and the object
  size. `tests/test_heap.c` forks a child that does exactly that and checks it died on the panic.
- **The class table is checked against `HEAP_MAX_SLAB_SIZE`** at boot instead of assumed, so a
  future edit to one cannot walk off the table in the other.
- **Tests**: `test_heap` 203167 -> 203198 checks (and the same runtime), full suite green,
  `bench_frame` unchanged.

## 0.5.6-m5: the look gets its windows

Recorded after 0.5.5-m5, from the direction: real photographs behind each theme, the shared
icon file, a friendlier command line, and a shell that reads as Windows XP with Aero touches
rather than as a flat mockup.

**Wallpapers.** One photograph per theme, mountains and lakes as asked, all three CC0 from
Wikimedia Commons and credited in `THIRD_PARTY.md`. They are 400x300 crops embedded as
`/Media/wall-<theme>.png` and decoded at boot. This exposed a real bug: the decoder's raw
buffer was 96 KB and a 400x300 RGB picture needs 360300 bytes, so every photo came back
`IMG_E_UNSUPPORTED` and the desktop fell back to a flat colour. The limit is now 384 KB and
`docs/AUDIT.md` records it as a bug found by using the feature, not by reading it.

**The sidebar.** The status line used to be drawn over the taskbar, under the window buttons,
where it overlapped them. It now lives in a glass sidebar on the right: a clock card, a status
card that wraps its text, and a system card with the version and the theme in use. Windows are
placed inside the work area the sidebar leaves (`wm_open` clamps to it), so nothing opens
underneath it. On screens narrower than 640 px the sidebar does not appear and the taskbar
keeps the whole width.

**XP, with Aero touches.** The frame is 3 px of blue, rounded at the top corners only, with a
light bevel inside and a red close box; the title text is embossed with a dark shadow; the
title bar keeps a bright Aero line under its top edge; the taskbar is translucent glass over
the wallpaper with a lit top edge. The three themes share all of it: Luna is XP's blue and
green, Ember is the dark theme with the orange accent, Graphite is neutral for reading.

**The shared icon file.** The icons are no longer eight separate symbols. `tools/mkiconpack.py`
packs what `tools/mkicons.py` draws into one resource, `icons.icx` (magic, count, a directory
of id/offset/length, then the PNGs), the way Windows keeps its standard icons inside one
library. The kernel writes it to `/System/icons.icx` at boot and reads it back from there,
falling back to the copy inside the kernel image if the file is missing or damaged. `icons`
in the shell reports which copy was used and how many icons decoded.

**The command line** is documented in `docs/SHELL.md`: a command table that drives help, Tab
completion and `help <command>`; Up/Down history; eight new commands (`pwd`, `write`, `mkdir`,
`icons`, `mem`, `date`, `history`, `which`); and errors that name the command and say what was
wrong instead of "unknown command".
