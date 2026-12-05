# The pointer, the keyboard, and what changed after the first real boot

The user booted 0.5.7-m5 in QEMU on Windows and found three things the host tests could not:
the mouse did nothing at all, Space and Tab did nothing on the keyboard, and the screen
flickered between a plain blue frame and the desktop. This document is the record of what was
wrong and what was done about it.

## The mouse

`kernel/gui/mouse.c` is the decoder, written the same way as the keyboard's: a pure function of
one byte and a small state, reached through the same two calls the keyboard uses (a status port
and a data port). That is what makes it testable on the host against a fake controller.

- **The controller.** `mouse_controller_init()` in `kernel/gui/desktop.c` enables the aux port
  (0xA8), sets the mouse's interrupt line in the configuration byte, sends 0xF6 (defaults:
  100 samples/s, 3-byte packets) and 0xF4 (enable reporting). Every wait is bounded, so a
  controller that never answers costs a fixed number of reads and the boot goes on.
- **The packets.** Three bytes: flags (three buttons, two sign bits, two overflow bits, and the
  bit that says "this is a packet"), then X and Y. Motion is nine bits wide, so the sign lives
  in the flags and the value is `byte - 256` when it is set. Y grows upwards on the mouse and
  downwards on the screen, so it is subtracted.
- **A lost byte costs one packet.** A first byte without bit 3 is dropped and counted as a
  resync instead of garbling every packet after it.
- **Overflow.** When a motion counter overflows, the packet's motion is dropped and its buttons
  are kept; the packet is counted.
- **The pump** takes at most `MOUSE_PUMP_BUDGET` (64) bytes per frame and drops keyboard bytes,
  exactly as the keyboard's pump drops mouse bytes. That split is why a mouse byte can no longer
  be read as a key press, and why the keyboard fix from 0.5.4-m5 still holds.
- **The cursor** is an arrow drawn from a mask, white with a black outline, drawn last in the
  frame. The desktop redraws the whole frame under it, so there is no save-under buffer to keep
  in step with the drawing code.
- **Clicks.** A press on the taskbar is hit tested first: the start button (which brings the
  shell up) and the task buttons (which raise their window). Otherwise the press goes to the
  topmost window under the pointer: the close box closes it, the title bar starts a drag that is
  clamped so a window cannot be lost off the screen, and anywhere else just focuses it.

Not done: **the wheel**. The mouse is put into its default three-byte mode, so there is no wheel
byte to read. A wheel needs the IntelliMouse negotiation (0xF3 200, 0xF3 100, 0xF3 80, then
0xF2 to read the id) and a four-byte packet. That is the next step, and PageUp/PageDown already
scroll without it.

## The keyboard: Space and Tab

Letters typed and Space and Tab did nothing. Both were dispatch bugs, not decoding bugs:

- Space decoded correctly to `KBD_SPACE`, and then `desktop_key` only passed *characters* to the
  focused app, so a key that arrived as a special was dropped. Space is now turned back into the
  character `' '` before dispatch.
- Tab decoded correctly and then `desktop_key` stole it for the window switcher, so the shell's
  Tab completion was unreachable. Tab now goes to the focused app; Ctrl+Tab and Alt+Tab switch
  windows.

The whole set-1 table that has a character is now walked by `tests/test_kbd.c`, so a gap in the
table fails on the host instead of on a screen.

New keys: Ctrl+C clears the shell's line, Ctrl+L clears its window, PageUp/PageDown scroll the
focused window, Alt+Tab and Ctrl+Tab switch windows. The sidebar's system card shows the last
raw scancode, so a report of "this key does nothing" can name the byte that arrived.

## Scrollback

Every window already kept its lines and drew a windowful of them. `wm_scroll()`,
`wm_scroll_end()` and `wm_scrolled()` make that reachable: PageUp/PageDown move it, typing
returns to the newest line, and a window showing older text than its last line is a window that
can be scrolled. The shell's output is what this was for.

## The flicker

`wm_render` began by filling the surface with the theme's desktop colour and then drew the
wallpaper and the windows over it. That surface *was* the framebuffer, so every frame put a
plain blue field on the screen before the desktop arrived on top of it.

The desktop now draws into a back buffer (a 3 MB static, `back_pixels`, 1024x768 at 32 bpp) and
copies it to the framebuffer row by row in one pass. If the screen is larger than the buffer the
desktop says so in the log and draws straight to the screen as before, so a big screen cannot
stop the boot.

## QEMU

No flags are needed: PS/2 is QEMU's default mouse. The QEMU window has to *grab* the pointer for
the guest to see motion - click into the window, or press Ctrl+Alt+G, and release it with the
same keys. A grabbed pointer is a QEMU behaviour, not an Emberix one.

## The pointer's speed, and why it carries a remainder (0.5.10-m5)

`mouse speed <1-10>` sets how far a packet's motion moves the cursor. The scale is
`speed * boost / 6`, where the boost is 3 for a fast flick and 2 otherwise, so 6 is roughly
one-to-one and 10 is about three pixels per count.

The first cut scaled each packet and truncated the result, which is a bug at the bottom of the
range: at speed 1 a one-count packet comes to 2/6 of a pixel, truncates to zero, and the pointer
never moves for small hand movements. The decoder now keeps the remainder in sixths of a pixel
(`acc_x`, `acc_y` in `struct mouse_state`) and carries it into the next packet, so the average
speed is what the setting says at every speed, and a slow setting is slow rather than dead.

## The absolute pointer, on for real (0.5.13-m5)

A virtual machine can hand the guest a *screen coordinate* instead of a motion count. That is the
difference between a cursor the guest has to steer (which drifts, and leaves the host's window)
and a cursor that is simply where the host's pointer is.

The guest asks through VMware's backdoor: magic `0x564D5868` in EAX, a command in ECX, an argument
in EBX, port `0x5658`, and the magic echoed back in EBX when the hypervisor is there. QEMU answers
it too, which is why it is worth asking. The commands this system uses:

| ECX | EBX | what it does |
|-----|-----|--------------|
| 10  | 0   | get version; the echo in EBX says whether the backdoor is there |
| 3   | `0x45414552` | enable the absolute pointer |
| 3   | `0x53424152` | request absolute packets |
| 3   | `0x000000F5` | disable it |
| 3   | `0x4C455252` | ask for relative motion again |
| 2   | 0   | status: the low 16 bits are how many data dwords are queued (`0xFFFF` = overflow) |
| 1   | 1   | take one packet: four dwords, read from the same port |

A packet is flags, X, Y, Z. X and Y run 0..0xFFFF across the screen and are scaled to pixels;
bits 0, 1 and 2 of the flags are the left, right and middle buttons; Z is the wheel's motion.

What happens at boot: `desktop_pointer_mode(true)` probes, enables, and logs exactly one line -
`pointer mode absolute (vmmouse N)` or `pointer mode PS/2 relative (no VMware backdoor on this
machine)`. A machine without the backdoor answers all ones on the port, the echo check fails, and
the PS/2 path is untouched.

**Switching it.** `mouse mode ps2` and `mouse mode abs` at the shell, or **Ctrl+Alt+M** anywhere on
the desktop. `mouse` with no argument prints the speed and which pointer is in use.

**When it falls back by itself.** If the backdoor stops echoing the magic in the middle of a poll,
the desktop logs it and goes back to PS/2 relative motion for the rest of the session. The switch
is one-way per session on purpose: a hypervisor that lied once is not asked again.

**What is tested, and what is not.** The protocol code is behind `struct vmmouse_io`, so
`tests/test_vmmouse.c` runs it against a fake hypervisor: a well-behaved one (corner and centre
coordinates, buttons, wheel, several queued packets), a silent one, and a hostile one that claims
65532 dwords are queued or answers all ones in the middle of a packet. Every loop has a bound
(`VMMOUSE_MAX_PACKETS`, one packet per status check), so a lying hypervisor costs one frame. What
no host test can say is whether the protocol numbers above match the hypervisor in front of you;
only a boot can. If absolute mode misbehaves, `mouse mode ps2` is the way back, and the PS/2 path
is the one that has been booted.

## The cursor leaving the QEMU window

The pointer is a guest-side cursor moved by relative motion, so it is not clamped to the QEMU
window by anything on the guest side; the window manager clamps it to the screen, but QEMU's
window and the guest screen are not the same rectangle once the host pointer leaves the window.

QEMU's own answer is the grab. In the GTK and SDL front ends, **Ctrl+Alt+G** grabs and releases
the pointer, and while it is grabbed the host pointer stays inside the window. `-display
gtk,grab-on-hover=on` was reported not to work in the user's QEMU build, so the keyboard shortcut
is the one to use; `-display sdl` has the same shortcut. There is nothing for the guest to fix
here beyond the absolute pointer, which is the note above.
