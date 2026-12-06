# Hearth: the desktop, its apps, and the Win32 library layer under them

This document records what Emberix 0.5.2-m5 adds, what is host-tested, what is not booted yet,
and the decisions behind it. Honesty first: **every check in this document runs on the host.
Nothing in this build has been booted on real hardware or in QEMU yet.** The boot log names
each layer as it comes up, and a layer that cannot start says so and is skipped.

## The name and the style

The desktop and its shell are called **Hearth**: the warm place the machine keeps. The shell
window is the Hearth Shell, the prompt is `hearth>`, and the version command prints both.

Style decision (recorded as changeable, like every design decision in this tree): **Windows
XP's layout, Haiku's restraint.** From XP: a green start button in a single taskbar along the
bottom, one rounded task button per window, a recessed tray with the clock at the right, blue
gradient title bars in the Luna theme, rounded corners and soft shadows on every window and
button, and dialog boxes for errors with a right-aligned OK button. All text on the desktop is
a proportional, antialiased font generated at build time (see `docs/LOOK.md`); the boot log
keeps the console's bitmap font. From Haiku: the desktop does a few things and
does them properly; there is no registry editor, no control panel of twenty pages, no
animation. It is not a clone of either: the shell is a real command window with the system's
own commands, and the apps are the smallest useful set.

## What is in this build, layer by layer

The order is the order the layers were built, because each one is what the next one needs.

1. **DLL registry and resolution** (`kernel/core/dll.{h,c}`). A program asks for a library by
   name (`KERNEL32.dll`, `kernel32`, or a path ending in it) and for an export. Three answers
   are distinct, and the difference is what the program sees:
   - the library is not a system library: `ERROR_MOD_NOT_FOUND` (126)
   - the library exists, the export does not: `ERROR_PROC_NOT_FOUND` (127)
   - the export exists but the call is denied: `SPARK_E_PROHIBITED` from the API map
   A missing library is never stood in for. System libraries are Cinder modules compiled into
   the image (`core/lua/dll/kernel32.lua`, `user32.lua` -> FLXM tables), not files on disk.
2. **PE reader** (`kernel/core/pe.{h,c}`). PE32+ only, validated as it goes: sections, data
   directories, RVA to file offset, exports by name and by ordinal, forwarders. It refuses a
   malformed image with a reason instead of trusting it until it faults.
3. **PE loader** (`kernel/core/pe_load.{h,c}`). W^X mapping (per-page permissions from the
   section flags, write+execute refused), DIR64 relocations, import resolution through the
   registry, generated thunks for routed and synthesized calls, and one appended thunk page.
   A real DLL produced by this tree (`tools/mkpedll.py`, 3 sections, 4 exports, 3 relocations,
   1 import) is mapped at a non-preferred base and its entry point is called, on the host.
4. **The Windows version the system reports** (`kernel/core/ntver.{h,c}`). Five versions:
   Windows 11 24H2 (default), 11 23H2, 10 22H2, 8.1, 7 SP1. Selectable at run time from the
   shell (`ntver 10`) and from the settings window, and every path that reports a version reads
   the same selection.
5. **The drawing library and the window manager** (`kernel/gui/surface.h`, `draw.c`, `wm.{h,c}`).
   Colours, clipping, rectangles, lines, an 8x16 font, an image blit and a stretch blit;
   windows with a title bar, z-order, focus, wrapping, scrolling, a dialog frame and a caret.
6. **The image library** (`kernel/image/`). BMP (uncompressed, 1/8/24/32 bits per pixel, both
   orientations) and PNG (non-interlaced, 8 bits per channel, greyscale/RGB/RGBA, all five row
   filters, every chunk CRC, the zlib Adler-32). Every decoded pixel is checked against
   arithmetic in `tests/test_image.c`, not against another decoder.
7. **The system tree** (`kernel/fs/vfs.{h,c}`). Not a filesystem: the tree the running system
   actually has, in memory. Files compiled into the image (`/Media/*.bmp`, `/Media/*.png`,
   `/System/Libraries/test.dll`) and files the system generates (one file per system library,
   named like the library, holding its export list), plus `/Home` where the editor saves.
8. **The apps and the shell** (`kernel/gui/apps.{h,c}`, `shell.{h,c}`): shell with 17 commands,
   file manager, text editor that saves, image viewer, settings (the reported version and the
   theme), and the error dialog. The missing-DLL error is a dialog, not a log line.
   The wallpaper is a designed picture (`wall.png`), not one of the decoder test pictures, and
   it is decoded by the same PNG decoder at boot.
9. **Hearth itself** (`kernel/gui/desktop.{h,c}`): decodes the wallpaper and the icons through
   the image library, builds the window manager on the framebuffer, starts the shell, and runs
   one loop that polls the keyboard, hands keys to the focused window and redraws. The mark on the
   wallpaper is not decoded: the window manager draws it (`draw_desktop_mark()` in `wm.c`), so it
   needs no picture and no plate behind it. F10 returns to the text console.

## Themes

`kernel/gui/theme.{h,c}` holds every colour the desktop uses. Three ship:

| Theme | Look |
| --- | --- |
| Luna (default) | Windows XP's blue gradients and green start button, light window body |
| Ember | dark, with the orange accent |
| Graphite | neutral greys |

Switch with `theme ember` in the shell or Left/Right in the settings window. Luna is the
default because the user asked for the XP shell look; every colour, gradient endpoint, button
face and tray lives in the theme table, so a theme switch is still only a data change.

## Where the code lives: Cinder and C

The design decision for this milestone, recorded as changeable:

- **System apps and shell glue are Cinder (Lua) on the shared runtime.** The shell, the file
  manager, the editor, the settings window and the dialogs are the sort of code that should be
  written in the system's own language.
- **The heavy parts are compiled C, reached through Spark**: the drawing library, the image
  decoders, the window server, the PE loader.
- **Win32 programs run through the Win32 personality**, and the Linux personality comes later.

Honest state of that decision today: the embedded Lua 5.4 Shape Manager is milestone 7 and is
not in this build, so the apps and the shell are **written in C, in the shape Cinder code will
take** (one function per command, one key at a time, no allocation). When the Shape Manager
lands they move over without changing their behaviour. `tools/cinderc.py` compiles Cinder
sources on the host today, and the shell's command set is what its script will call.

## Keyboard input

The desktop polls the i8042 output port in its idle loop (`kernel/gui/desktop.c`) rather than
taking an interrupt: this build has no IRQ routing set up beyond the timer, and a polled
keyboard cannot be broken by a firmware that routes IRQ1 elsewhere. The decoder
(`kernel/gui/kbd.{h,c}`) is a pure function of one scancode and a small state, so the whole key
map is checked on the host. Interrupt-driven input is the next step and will replace the poll
without changing the decoder.

## What was studied, and what was not copied

The rules for this layer: read Wine and Linux source for design and behaviour, never copy it
(Wine is LGPL, Linux is GPL), write our own, and say in the docs what was studied.

Studied for behaviour only:

- **Wine's PE loading sequence**: the order in which the loader checks the DOS header, the NT
  headers, the machine type, the section table and the data directories; the fact that Windows
  is lenient about overlapping sections and about VirtualSize exceeding SizeOfRawData; the
  shape of the import thunk the loader writes. Our reader and loader are written from the
  published Microsoft PE/COFF specification, with Wine's behaviour as a check on the cases the
  specification leaves loose.
- **Wine's DLL search order** (the application directory before the system directory, the
  extension added when it is missing, the case folding): our `dll_canon` and the planned native
  library search follow the same rules.
- **Linux's keyboard driver** for the scancode set 1 tables, which are hardware facts, not
  code.

Not copied: no Wine or Linux source, headers, comments or tables of code are in this tree. The
scancode tables are the published set 1 layout.

## Tested on the host, not booted

| Suite | Checks | What it covers |
| --- | --- | --- |
| test_dll | 67 | registry, canonical names, references, the three answers, per-program last error |
| test_pe | 87 | headers, sections, RVAs, exports, forwarders, every refusal |
| test_peload | 77 | W^X mapping, relocations, imports, thunks, unload |
| test_ntver | 41 | the five versions, selection, packing |
| test_gui | 232 | colours, clipping, rounded corners, gradients, shadows, windows, z-order, wrapping, scrolling, caret, the taskbar |
| test_text | 32 | the antialiased font tables, measuring, fitting, drawing |
| test_icons | 45 | every embedded icon decodes and has its designed colours |
| test_vfs | 54 | the tree, writable files, paths, limits |
| test_image | 36 | BMP and PNG decoders, pixel by pixel, and every refusal |
| test_apps | 82 | the shell's commands, the editor's save, the viewer, settings, themes, dialogs |
| test_theme | 68 | the three themes, selection by index and by name, gradient endpoints |
| test_kbd | 73 | the whole key map, modifiers, extended keys |

**Not verified:** that the kernel boots with the desktop on it, that the wallpaper appears, that
typing at a QEMU window reaches the shell, and that the framebuffer is usable at whatever
resolution the firmware picks. Those need a boot, which this run did not have. The boot log
prints a line for the tree, a line for the desktop with the wallpaper decode result and the
icon count (`icons n/8`), and a line when the desktop is left, so a failure names itself.

## Two assumptions, recorded as changeable

1. A default app gets **its own address space** mapping the shared system DLL code; the Cup is
   the isolated option for a program that needs its own world.
2. The registry **knows the full DLL name set but implements a few exports**, and a known but
   unimplemented export answers distinctly (`ERROR_PROC_NOT_FOUND`), never silently.

## Next steps

1. Boot this image and fix what the log says is wrong.
2. Interrupt-driven keyboard input, and a mouse.
3. Run a real `.exe`: the image loads and resolves today, and the host test bed runs its code
   with the personality behind its imports (`docs/WIN32.md`). What is left is the ring-3 gate
   for a program's imports, passing the Win64 argument registers through to the providers, and
   a message loop, so `GetMessageW` can stop being denied.
4. The embedded Lua 5.4 Shape Manager, then the apps in Cinder.
5. A disk filesystem behind the same calls the in-memory tree already answers.
