/* SPDX-License-Identifier: Apache-2.0 */
#include "smoke.h"
#include <kernel.h>
#include "../arch/x86_64/cpu.h"
#include "../arch/x86_64/apic.h"
#include "../console/fbcon.h"
#include "../fs/vfs.h"
#include "../image/image.h"
#include "../time/etime.h"
#include "../time/eclock.h"
#include "desktop.h"
#include "apps.h"
#include "shell.h"
#include "wm.h"
#include "theme.h"
#include "icons.h"
#include "mouse.h"
#include "pointer.h"
#include "sparkgui.h"
#include "vmmouse.h"
#include "../core/cup.h"

/* How many times one frame drains the keyboard before it draws. Bounded, so a controller that
 * never empties costs these rounds and not the frame. */
#define KBD_DRAIN_ROUNDS 8

/* The absolute pointer, when the machine underneath has one. Declared up here because the key
 * handler below switches it. */
static struct vmmouse absptr;
static bool abs_mode;
#include "startmenu.h"
#include "keyroute.h"

#define WP_MAX_PX  (400 * 300)   /* the wallpapers are 400x300 photographs */
#define IMG_BYTES_MAX 262144

extern bool rtc_read(struct ember_date *out);

static uint32_t wp_pixels[WP_MAX_PX];
static struct image wp_img;
static int wall_theme = -1;             /* which theme's wallpaper is decoded, or -1 */

/* One photograph per theme, in the theme table's order. Kept in the tree as real files, so the
 * shell can open them and the image viewer can show them. */
static const char *const wall_paths[THEME_COUNT] = {
	"/Media/wall-luna.png", "/Media/wall-ember.png", "/Media/wall-graphite.png",
};
static struct surface screen;      /* the framebuffer itself */
static struct surface back;        /* what the frame is drawn into before it is shown */
#define BACK_MAX_PX (1024 * 768)
static uint32_t back_pixels[BACK_MAX_PX];
static bool back_ok;
static struct kbd_state keys;
static bool active;
static uint8_t img_bytes[IMG_BYTES_MAX];

static bool load_image(const char *path, struct image *out, uint32_t *pool, size_t pool_px)
{
	int node = vfs_find(path);
	if (node < 0)
		return false;
	size_t size = vfs_size(node);
	if (size == 0 || size > sizeof(img_bytes))
		return false;
	if (vfs_read(node, 0, img_bytes, size) != size)
		return false;
	return img_decode(img_bytes, size, out, pool, pool_px) == IMG_OK;
}

void desktop_clock(void)
{
	struct ember_date d;
	char buf[24];
	if (rtc_read(&d)) {
		ksnprintf(buf, sizeof(buf), "%02u:%02u UTC", (unsigned)d.hour, (unsigned)d.minute);
		wm_set_clock(buf);
	} else {
		uint64_t secs = eclock_monotonic_ns() / 1000000000ULL;
		ksnprintf(buf, sizeof(buf), "up %llus", (unsigned long long)secs);
		wm_set_clock(buf);
	}
}

struct surface *desktop_surface(void)
{
	return active ? (back_ok ? &back : &screen) : NULL;
}

bool desktop_active(void)
{
	return active;
}

bool desktop_start(void)
{
	int w = 0, h = 0, pitch = 0;
	uint32_t *px = fbcon_framebuffer(&w, &h, &pitch);
	if (!px || w < 320 || h < 200 || pitch < w * 4)
		return false;
	surf_init(&screen, px, w, h, pitch / 4);
	/* the back buffer: the frame is drawn here and copied to the screen in one pass, so the
	 * clear colour never reaches the screen before the windows do */
	if ((size_t)w * (size_t)h <= BACK_MAX_PX) {
		surf_init(&back, back_pixels, w, h, w);
		back_ok = true;
	} else {
		back_ok = false;
		kprintf("[warn] Desktop: %dx%d is too large for the back buffer, drawing straight to the screen\n", w, h);
	}
	active = true;
	kbd_state_init(&keys);

	theme_init();
	wall_theme = theme_current_index();
	wm_init(w, h);
	/* the Aero look and the animations are settings, not compile-time choices: the shell's
	 * `glass` and `anim` commands switch them at run time, and both fall back gracefully (no
	 * wallpaper means the classic frame; a slow machine just draws fewer animation frames) */
	wm_set_glass(true);
	wm_set_animations(true);
	/* the Spark gui.* calls get their window manager, so an app in a Cup can own a window */
	sparkgui_install();
	apps_init();
	unsigned icons_ok = icons_init();

	bool wall = load_image(wall_paths[theme_current_index() < THEME_COUNT ? theme_current_index() : 0],
			       &wp_img, wp_pixels, WP_MAX_PX);
	if (wall)
		wm_set_wallpaper(&wp_img);
	wm_set_start("Hearth", icon_image(ICON_MARK));
	wm_set_title_icon(icon_image(ICON_MARK));
	/* The mark on the wallpaper is drawn by the window manager, not decoded: the square PNGs in
	 * media/mark are the mark on a plate of its own colour, and /Media/logo.bmp is the decoder's
	 * test picture (a colour ramp). wm_desktop_mark_rect() is the box it lands in. */
	int mk_x = 0, mk_y = 0, mk_size = 0;
	bool mark = wm_desktop_mark_rect(w, h, &mk_x, &mk_y, &mk_size);
	desktop_clock();
	wm_set_banner("Emberix " EMBERIX_VERSION);

	shell_start();
	wm_set_status("Hearth: Tab switches windows, Enter opens, F10 text console");
	smoke_boot();                  /* the self-test: what works on this machine, on screen */
	kprintf("Desktop: Hearth, %dx%d, wallpaper %s, mark %d px at %d,%d, icons %u/%u from %s, "
		"theme %s, glass %s, animations %s, %u window(s)\n",
		w, h, wall ? "decoded" : "missing", mark ? mk_size : 0, mk_x, mk_y, icons_ok,
		(unsigned)ICON_COUNT, icons_source(), theme_current()->name,
		wm_glass() ? "on" : "off", wm_animations() ? "on" : "off", wm_count());
	if (icons_ok < ICON_COUNT)
		kprintf("Desktop: icon set incomplete (%s)\n", icons_note());
	return true;
}

/* Decode the wallpaper for the current theme when it is not the one on screen. Cheap to call
 * every frame: it compares two integers unless the theme changed. */
static void desktop_wallpaper(void)
{
	if (!active || wall_theme == (int)theme_current_index())
		return;
	unsigned i = theme_current_index() < THEME_COUNT ? theme_current_index() : 0;
	if (load_image(wall_paths[i], &wp_img, wp_pixels, WP_MAX_PX)) {
		wm_set_wallpaper(&wp_img);
		wall_theme = (int)i;
	}
}

/* Show the frame: one pass, row by row, from the back buffer to the framebuffer. Drawing
 * straight into the framebuffer is what made the screen flicker - the clear colour went up
 * first and the windows arrived after it, so every frame showed a flash of plain blue. */
static void desktop_present(void)
{
	if (!back_ok) {
		return;
	}
	for (int y = 0; y < screen.h; y++) {
		uint32_t *dst = screen.px + (size_t)y * (size_t)screen.pitch;
		const uint32_t *src = back.px + (size_t)y * (size_t)back.pitch;
		for (int x = 0; x < screen.w; x++)
			dst[x] = src[x];
	}
}

void desktop_render(void)
{
	if (!active)
		return;
	desktop_wallpaper();
	desktop_clock();
	wm_render(back_ok ? &back : &screen);
	desktop_present();
}

void desktop_key(struct kbd_event ev)
{
	if (!active)
		return;
	/* Ctrl+Alt+M switches the pointer between absolute and relative, for a machine where the
	 * absolute mode turns out to misbehave: the keyboard is the one path that always works. */
	if (ev.ctrl && ev.alt && ev.ch == 'm') {
		(void)desktop_pointer_mode(!abs_mode);
		return;
	}
	keyroute_dispatch(ev);
}

/* The real controller: the status port at 0x64, the data port at 0x60. */
static uint8_t port_status(void *ctx)
{
	(void)ctx;
	return inb(0x64);
}

static uint8_t last_scancode;

static uint8_t port_read(void *ctx)
{
	(void)ctx;
	uint8_t b = inb(0x60);
	last_scancode = b;
	return b;
}

/* What a batch of keys did: whether a key was delivered (which needs a redraw) and whether it
 * was F10 (which leaves). Mouse bytes are dropped by the pump and are not a key, so a mouse
 * cannot make the desktop repaint the whole screen. */
struct desktop_batch {
	bool key;
	bool quit;
};

static bool desktop_event(const struct kbd_event *ev, void *ctx)
{
	struct desktop_batch *b = ctx;
	if (ev->special == KBD_F10) {
		b->quit = true;
		return false;                  /* the rest of the batch waits for the next run */
	}
	desktop_key(*ev);
	b->key = true;
	return true;
}

static struct mouse_state mouse;
static bool mouse_has_wheel;

/* A click in a window a program owns: the owner is a Cup id, and the message goes in its queue. */
static void post_message_to_cup(uint32_t owner, uint32_t msg, uint64_t wparam, uint64_t lparam)
{
	struct cup *c = cup_by_id(owner);
	if (!c)
		return;
	struct msg m;
	m.id = msg;
	m.wparam = wparam;
	m.lparam = lparam;
	m.hwnd = 0;
	if (!cup_post(c, &m))
		kprintf("Desktop: a program's message queue is full; a click was dropped\n");
}

bool desktop_pointer_absolute(void)
{
	return abs_mode;
}

bool desktop_pointer_mode(bool want_absolute)
{
	if (want_absolute) {
		if (!absptr.present && !vmmouse_probe(&absptr, vmmouse_hardware_io()))
			return false;
		if (!vmmouse_enable(&absptr))
			return false;
		absptr.alive = true;
		abs_mode = true;
		kprintf("Desktop: pointer mode absolute (vmmouse %u): the cursor is the host's own "
			"position, so it cannot drift or leave the screen\n", absptr.version);
		return true;
	}
	if (abs_mode) {
		vmmouse_disable(&absptr);
		abs_mode = false;
		kprintf("Desktop: pointer mode PS/2 relative\n");
	}
	return true;
}

void desktop_mouse_speed(unsigned speed)
{
	mouse_set_speed(&mouse, speed);
}

unsigned desktop_mouse_speed_get(void)
{
	return mouse.speed;
}

/*
 * The controller's own setup, done once: enable the aux (mouse) port, let its interrupt line
 * through the configuration byte, then put the mouse into streaming mode. Every wait is bounded,
 * because a controller that never answers must not hold up the boot. Nothing here is required
 * for the machine to run: a controller that ignores all of it simply leaves the cursor still.
 */
static void mouse_controller_init(void)
{
	for (unsigned i = 0; i < 100000; i++) {
		if (!(inb(0x64) & 0x02))
			break;
	}
	outb(0x64, 0xA8);              /* enable the aux port */
	for (unsigned i = 0; i < 100000; i++) {
		if (!(inb(0x64) & 0x02))
			break;
	}
	outb(0x64, 0x20);              /* read the configuration byte */
	unsigned spins = 0;
	while (!(inb(0x64) & 0x01) && spins++ < 100000)
		;
	uint8_t cfg = inb(0x60);
	cfg |= 0x02;                   /* IRQ12: the mouse's interrupt */
	cfg &= (uint8_t)~0x20;         /* the mouse's clock is not disabled */
	outb(0x64, 0x60);
	for (unsigned i = 0; i < 100000; i++) {
		if (!(inb(0x64) & 0x02))
			break;
	}
	outb(0x60, cfg);
	outb(0x64, 0xD4);              /* the next byte goes to the mouse */
	for (unsigned i = 0; i < 100000; i++) {
		if (!(inb(0x64) & 0x02))
			break;
	}
	outb(0x60, 0xF6);              /* set defaults: 100 samples/s, 3-byte packets */
	spins = 0;
	while (!(inb(0x64) & 0x01) && spins++ < 100000)
		;
	(void)inb(0x60);               /* the acknowledge byte */
	/* The IntelliMouse negotiation: the sample-rate sequence 200, 100, 80 followed by "get id"
	 * makes a wheel mouse answer id 3 (or 4); a plain mouse keeps id 0. Only then does the
	 * fourth packet byte mean the wheel. */
	const uint8_t magic[3] = { 200, 100, 80 };
	for (unsigned k = 0; k < 3; k++) {
		outb(0x64, 0xD4);
		for (unsigned i = 0; i < 100000; i++) {
			if (!(inb(0x64) & 0x02))
				break;
		}
		outb(0x60, 0xF3);
		spins = 0;
		while (!(inb(0x64) & 0x01) && spins++ < 100000)
			;
		(void)inb(0x60);
		outb(0x64, 0xD4);
		for (unsigned i = 0; i < 100000; i++) {
			if (!(inb(0x64) & 0x02))
				break;
		}
		outb(0x60, magic[k]);
		spins = 0;
		while (!(inb(0x64) & 0x01) && spins++ < 100000)
			;
		(void)inb(0x60);
	}
	outb(0x64, 0xD4);
	for (unsigned i = 0; i < 100000; i++) {
		if (!(inb(0x64) & 0x02))
			break;
	}
	outb(0x60, 0xF2);              /* get the device id */
	spins = 0;
	while (!(inb(0x64) & 0x01) && spins++ < 100000)
		;
	(void)inb(0x60);               /* the acknowledge */
	spins = 0;
	while (!(inb(0x64) & 0x01) && spins++ < 100000)
		;
	uint8_t id = inb(0x60);
	mouse_has_wheel = (id == 3 || id == 4);

	outb(0x64, 0xD4);
	for (unsigned i = 0; i < 100000; i++) {
		if (!(inb(0x64) & 0x02))
			break;
	}
	outb(0x60, 0xF4);              /* enable data reporting */
	spins = 0;
	while (!(inb(0x64) & 0x01) && spins++ < 100000)
		;
	(void)inb(0x60);
}

/* The start button's click: the shell is the start menu for now, so it comes to the front. */
static void desktop_context_clicked(int x, int y)
{
	contextmenu_open(x, y);
}

static void desktop_start_clicked(void)
{
	startmenu_open();
}

void desktop_run(void)
{
	if (!active)
		return;
	mouse_init(&mouse, screen.w, screen.h);
	wm_cursor_show(true);
	wm_set_message_hook(post_message_to_cup);
	wm_set_close_hook(apps_window_closed);
	wm_set_start_hook(desktop_start_clicked);
	wm_set_context_hook(desktop_context_clicked);
	mouse_controller_init();
	mouse_set_wheel(&mouse, mouse_has_wheel);
	mouse_set_speed(&mouse, 6);      /* a little quicker than the plain scale */
	if (mouse_has_wheel)
		kprintf("Desktop: the mouse has a wheel, its motion scrolls the focused window\n");
	/* The absolute pointer first: a hypervisor that offers one makes the cursor the host's own
	 * position, which is the only way it stops leaving the window. When it is not there, or it
	 * refuses, the PS/2 path carries on untouched. */
	if (!desktop_pointer_mode(true))
		kprintf("Desktop: pointer mode PS/2 relative (%s)\n",
			absptr.present ? "the backdoor refused absolute mode"
				       : "no VMware backdoor on this machine");
	desktop_render();
	const struct kbd_port port = { port_status, port_read, NULL };
	uint64_t last = timer_ticks();
	uint64_t last_anim = 0;
	unsigned frames = 0;
	char key_note[32];
	key_note[0] = '\0';
	for (;;) {
		bool dirty = false;
		struct desktop_batch batch = { false, false };
		/* Drain the controller before drawing. Under slow emulation one frame takes longer
		 * than a person takes to type the next letter, and a single pump per frame lost the
		 * bytes that arrived meanwhile - which is what "I have to press the key many times"
		 * looked like. Bounded rounds, so a controller that never empties cannot hold up the
		 * frame, and every round still draws once at the end. */
		for (unsigned round = 0; round < KBD_DRAIN_ROUNDS; round++) {
			unsigned got = kbd_pump(&keys, &port, KBD_PUMP_BUDGET, desktop_event, &batch);
			if (batch.key) {
				dirty = true;
				ksnprintf(key_note, sizeof(key_note), "key 0x%02x",
					  (unsigned)last_scancode);
				wm_set_key_debug(key_note);
				char mods[32];
				ksnprintf(mods, sizeof(mods), "%s%s%s%s", keys.shift ? "shift " : "",
					  keys.ctrl ? "ctrl " : "", keys.alt ? "alt " : "",
					  keys.caps ? "caps" : "");
				wm_set_mods(mods);
			}
			if (batch.quit)
				return;
			if (!got)
				break;
		}
		if (abs_mode) {
			/* The absolute pointer: the host says where the cursor is. The relative stream
			 * is not read at all in this mode, because two sources of position would fight
			 * over the same cursor. */
			unsigned got = vmmouse_poll(&absptr, &mouse, screen.w, screen.h);
			if (got && pointer_apply(&mouse))
				dirty = true;
			if (!absptr.alive) {
				kprintf("Desktop: the absolute pointer stopped answering; "
					"falling back to PS/2 relative motion\n");
				abs_mode = false;
			}
		} else {
			/* The mouse's bytes are read by its own pump, in the same bounded way. */
			unsigned n = mouse_pump(&mouse, &port, MOUSE_PUMP_BUDGET);
			if (n && pointer_apply(&mouse))
				dirty = true;
		}
		if (pointer_wheel(&mouse))
			dirty = true;
		/* the animations: the manager is handed the time and moves its rectangles, and a
		 * frame is drawn while anything is moving, at most every 15 ms so a slow machine
		 * spends as little of the frame on the animation as it can */
		uint64_t ms = eclock_monotonic_ns() / 1000000ULL;
		wm_tick(ms);
		if (wm_animating() && ms - last_anim >= 15) {
			last_anim = ms;
			dirty = true;
		}
		uint64_t now = timer_ticks();
		if (now - last >= TIMER_HZ) {
			last = now;
			char perf[24];
			ksnprintf(perf, sizeof(perf), "%u fps", frames);
			wm_set_perf(perf);
			frames = 0;
			dirty = true;                  /* the clock moves once a second */
		}
		if (dirty) {
			desktop_render();
			frames++;
		}
		cpu_relax();
	}
}
