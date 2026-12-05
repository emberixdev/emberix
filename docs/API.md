# The Ember API

One shared layer that everything else sits on. Apps written in Cinder, apps written in C, and
Windows programs running under the Win32 personality all end up calling the same functions, so a
feature is written once and behaves the same whichever language asked for it.

```
   Cinder apps (.cin)      C apps                 Win32 programs (.exe)
        |                     |                          |
   Cinder binding        Ember API (C)            translators: kernel32.lua, user32.lua, ...
        \_____________________|__________________________/
                              |
                        Spark (kernel calls, 49 of them today)
                              |
                     the kernel: memory, Cups, files, time, devices
```

Status labels: **exists** (in the tree, host-tested), **planned** (designed, not written),
**no** (decided against, with the reason).

## Rules the whole layer follows

1. **Integers only.** No floating point anywhere in the kernel or the API: the kernel is built
   with `-mgeneral-regs-only -mno-80387`. Colours are `0xRRGGBB`, positions are `int`, times are
   microseconds in a `uint64_t`.
2. **Every call returns a status.** `0` is success, a negative `EB_E_*` is a refusal with a name
   (`EB_E_NOENT`, `EB_E_NOSPC`, `EB_E_BADARG`, `EB_E_PERM`, `EB_E_BUSY`, `EB_E_AGAIN`). No call
   returns a pointer that can be NULL without saying so in its name.
3. **Handles are small integers**, not pointers: a window, a Cup, a file, a surface. A stale
   handle is refused, never dereferenced.
4. **Structs are passed by pointer with a size and a version** in their first two fields, so a
   later version can grow a struct without breaking a caller compiled against the old one.
5. **Nothing on the hot path allocates.** Drawing, input and message calls take memory the caller
   already owns; the allocator is only reachable through `eb_mem_*`.
6. **A bad argument cannot crash the system.** Every entry point checks its handles, its sizes and
   its ranges, and returns a refusal. The tests feed each one a NULL, a stale handle and an
   absurd size.

## Graphics - `eb_gfx_*` (surface and drawing)

A surface is `{width, height, pitch, pixels, clip}`: 32-bit pixels, `0x00RRGGBB`, one row per
`pitch` bytes.

| call | status | notes |
| --- | --- | --- |
| `eb_surface_init(s, pixels, w, h, pitch)` | exists (`surf_init`) | the caller owns the memory |
| `eb_gfx_fill(s, x, y, w, h, colour)` | exists (`gui_fill_rect`) | clipped to the surface and its clip rect |
| `eb_gfx_frame(s, x, y, w, h, colour)` | exists (`gui_frame`) | one pixel |
| `eb_gfx_round(s, x, y, w, h, r, hi, lo, colour, corners)` | exists (`gui_round_rect`) | the window frames and buttons are built from it |
| `eb_gfx_gradient(s, x, y, w, h, top, bottom, vertical)` | exists (`gui_vgradient` family) | title bars |
| `eb_gfx_shadow(s, x, y, w, h, r, strength)` | exists (`gui_shadow`) | soft drop shadow |
| `eb_gfx_blit(s, src, dst_x, dst_y)` | exists (`gui_blit_image`) | no scaling yet |
| `eb_gfx_blit_scaled(s, src, dst_x, dst_y, w, h)` | planned | needs a sampling rule (nearest, then bilinear) |
| `eb_gfx_blend(s, x, y, w, h, colour, alpha)` | exists (`gui_blend_rect`) | what a glass body is made of |
| `eb_gfx_box_blur(s, x, y, w, h, radius, buf)` | exists (`gui_box_blur`) | sliding-sum box blur, two passes, no allocation, radius clamped to 16 |
| `eb_gfx_blit_alpha(s, src, dst_x, dst_y, alpha)` | planned | `gui_blit_image` already blends per-pixel alpha; a global alpha is not written |
| `eb_gfx_text(s, font, x, y, text, len, colour)` | exists (`fnt_draw`) | one bitmap font, hard pixels |
| `eb_gfx_text_aa(...)` | planned | grey-scale coverage so glyph edges are not stairs |
| `eb_gfx_line`, `eb_gfx_circle` | planned | |

Fonts: `font_mono` and `font_ui` and `font_bold` are generated at build time by
`tools/mkfont.py` into `kernel/gui/font_ui.h`. They are the project's own bitmaps.

## Windows and input - `eb_win_*`, `eb_event_*`

The window manager exists in C (`kernel/gui/wm.c`, host-tested): open, close, raise, focus, move,
resize, text lines with wrapping and a scrollbar, a paint hook for programs that draw their own
content, a click hook, and window messages posted to a Cup.

| call | status | notes |
| --- | --- | --- |
| `eb_win_open(title, x, y, w, h, flags)` | exists in C (`wm_open`) | planned as a Spark call so Cinder can open one |
| `eb_win_close`, `eb_win_raise`, `eb_win_focus` | exists in C | same |
| `eb_win_set_paint(win, fn, ctx)` | exists in C | the games draw their boards through it |
| `eb_win_set_click(win, fn, ctx)` | exists in C | content coordinates |
| `eb_win_text(win, line)` | exists in C (`wm_write_line`) | |
| `eb_event_next(ev, timeout_us)` | planned | one event: key, click, wheel, close, timer |
| `eb_event_post(cup, msg, wparam, lparam)` | exists in C (`cup_post`) | the Win32 message loop uses it |
| keyboard, pointer | exists | PS/2 + vmmouse, drained every frame, host-tested end to end |

The event struct (planned): `{type, window, x, y, button, key, mods, wheel, time_us}`. A Cinder
app gets the same struct as a table with the same field names.

## Files - `eb_file_*`

| call | status |
| --- | --- |
| `eb_file_open(path, mode)`, `read`, `write`, `close`, `size`, `list` | exists in the tree API (`vfs_*`), in memory only |
| a real disk filesystem | planned: no block driver, no on-disk format yet |

## Time - `eb_time_*`

| call | status |
| --- | --- |
| `eb_time_us()` | exists (`etime`) |
| `eb_time_sleep_us(us)` | exists (`etime` / scheduler) |
| `eb_time_date(&date)` | exists (`rtc_read`) |
| frame timing for animations | planned: `eb_anim_tick()` returns the frame's microseconds so an animation can be time-based, not frame-count-based |

## Audio - `eb_audio_*`

AC'97 and HDA are reset and their codecs identified (`kernel/drivers/audio.c`). There is no PCM
path, so the honest status of every `eb_audio_*` call is **planned**, and a program that asks for
one gets `EB_E_NOSYS` rather than silence that looks like success.

## Network - `eb_net_*`

e1000 and rtl8139 both have a packet path - transmit and receive rings over the card's own
registers, wired into the same two-function `struct net_link` seam - and there is no stack above
them beyond ARP and ICMP echo. Every
`eb_net_*` call is **planned**.

## Memory - `eb_mem_*`

`eb_mem_alloc(size)`, `eb_mem_free(p)`, `eb_mem_stats()` exist (`kernel/mm/heap.c`). Per-Cup
limits exist in Spark (`cup.limit`). A script's allocation is bounded by its Cup's limit; a script
that exceeds it gets a refusal, not a dead machine.

## Spark: the calls underneath

`core/lua/ember/spark.lua` is the single definition, 49 calls in 9 groups: `cup`, `mem`, `file`,
`setting`, `message`, `time`, `device`, `route`, `sys`. `tools/sparkgen.py` generates the kernel's
table and its id header, and the build fails if the two ever disagree.

Adding a GUI group is the next Spark change: `gui.window`, `gui.close`, `gui.draw`, `gui.text`,
`gui.event`, so a Cinder app can open a window and paint in it without a C shim per call.

## How Win32 lands on this

Every Windows export is one of three things, and the table in `docs/WIN32.md` says which, per
export, per DLL:

* **routed** - the call becomes an Ember API call (`CreateFileW` -> `eb_file_open`).
* **synthesized** - the answer is built from state the system already has (`GetVersionExW` from
  the personality table, `GetSystemInfo` from the CPU and memory map).
* **denied** - it returns the error a real system would return (`ERROR_CALL_NOT_IMPLEMENTED`),
  and says so in the log the first time, rather than pretending.

That table is the contract with the user: nothing is claimed as working that is not in it.
