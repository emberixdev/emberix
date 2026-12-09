/* SPDX-License-Identifier: Apache-2.0 */
#include "smoke.h"
#include <kernel.h>
#include "../arch/x86_64/cpu.h"
#include "../arch/x86_64/apic.h"
#include "../console/fbcon.h"
#include "../fs/vfs.h"
#include "../mm/heap.h"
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
#include "../drivers/i8042.h"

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
	/* the bar's settings are keys in the store, so the bar comes up the way it was left */
	wm_registry_boot();
	/* The frames are XP's, not Aero's. The glass frame is a Windows 7 decoration: with it on,
	 * every window wears a blurred blue-grey bar whatever the theme says, and the measured Luna
	 * title bar never reaches the screen at all. It stays a setting (`glass on` in the shell)
	 * because it is a real thing the window manager can do, but it is not what this desktop is.
	 * The animations stay on: they are ours and they do not change what a window looks like. */
	wm_set_glass(false);
	wm_set_animations(true);
	/* the Spark gui.* calls get their window manager, so an app in a Cup can own a window */
	sparkgui_install();
	apps_init();
	unsigned icons_ok = icons_init();

	bool wall = load_image(wall_paths[theme_current_index() < THEME_COUNT ? theme_current_index() : 0],
			       &wp_img, wp_pixels, WP_MAX_PX);
	if (wall)
		wm_set_wallpaper(&wp_img);
	wm_set_start("start", icon_image(ICON_MARK));   /* Luna's word, still the user's to change in Settings */
	/* The notification area's own two icons go in through the same call an application uses, so
	 * the tray has no privileged path: the volume and the network are clients of it, registered
	 * here because the desktop is what owns them, and the shell's `tray add` is a third one. */
	wm_tray_add(icon_image(ICON_VOLUME), "Volume");
	wm_tray_add(icon_image(ICON_NETWORK), "Network");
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
static bool con_owned_now(void);   /* defined below; the console owns the screen */

static void desktop_present(void)
{
	if (!back_ok) {
		return;
	}
	/* A console program owns the screen: the desktop's frame must not reach it. The frame is
	 * drawn into the back buffer while the console is acquiring, so without this the last
	 * desktop frame lands on top of the band and the program's first line - which is exactly
	 * what a screendump showed. The console paints the screen itself; the desktop's pixels
	 * stay in the back buffer until the console is given back. */
	if (con_owned_now())
		return;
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
	/* A console program owns the screen: the desktop does not draw at all, into the back buffer
	 * or anywhere else. Without this, a machine with no back buffer would paint straight over
	 * the console - the same hole as the present, one layer up. */
	if (con_owned_now())
		return;
	desktop_wallpaper();
	desktop_clock();
	wm_render(back_ok ? &back : &screen);
	desktop_present();
}

/* The console object lives in the GUI's Spark side. Weak, so a build without it - and every host
 * test - simply has no console program, and the desktop keeps the screen. */
extern bool sparkgui_console_owned(void) __attribute__((weak));
extern unsigned sparkgui_console_owner(void) __attribute__((weak));
extern void sparkgui_console_force_release(void) __attribute__((weak));
extern void console_paint(const char *header) __attribute__((weak));

static bool con_owned_now(void)
{
	return sparkgui_console_owned && sparkgui_console_owned();
}


/*
 * A line for the log only. kprintf writes to the text console as well, and the text console is
 * behind the desktop: a liveness line every second would paint over the taskbar, which is the
 * machine telling the user something is wrong when nothing is. The serial port is where a
 * watchdog line belongs - read by whoever is watching the machine, not by whoever is using it.
 */

static void log_line(const char *s)
{
	for (const char *p = s; *p; p++)
		serial_putc(*p);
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
	/* Ctrl+Alt+F10: the unconditional way back from a full-screen console program. It is handled
	 * here, before the key is routed anywhere, and it does not depend on the program cooperating:
	 * a program that is wedged rather than dead must not be able to keep the screen. Ctrl+Alt is
	 * deliberate - plain F10 is the program's key while it owns the screen. */
	if (ev.ctrl && ev.alt && ev.special == KBD_F10) {
		if (con_owned_now()) {
			unsigned owner = 0;
			if (sparkgui_console_owner)
				owner = sparkgui_console_owner();
			if (sparkgui_console_force_release)
				sparkgui_console_force_release();
			/* The screen comes back whatever happens next, and the program that would not
			 * let go is ended: a wedged Cup must not keep burning a core where nobody can
			 * see it. The kill is honoured on the next tick. */
			if (owner)
				(void)cup_request_kill(owner);
			char line[160];
			ksnprintf(line, sizeof(line),
				  "Console: Ctrl+Alt+F10 took the screen back from Cup %u; the program keeps "
				  "running and its console calls now fail\n", owner);
			log_line(line);
		}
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

/*
 * The same two calls, reading the rings the interrupts fill instead of the controller. Once the
 * lines are open this is the only reader of the keyboard's bytes: the interrupt reads port 0x60
 * once and pushes, and the pump pops. Nothing polls, so nothing can miss a byte that arrived
 * between two frames.
 */

static uint8_t irq_key_status(void *ctx)
{
	(void)ctx;
	return i8042_key_pending() ? KBD_STATUS_DATA : 0;
}
static uint8_t irq_key_read(void *ctx)
{
	(void)ctx;
	uint8_t b = i8042_key_pop();
	last_scancode = b;
	return b;
}
static uint8_t irq_mouse_status(void *ctx)
{
	(void)ctx;
	/* The AUX bit is not decoration: mouse_pump skips a byte whose status does not say it came
	 * from the aux port, because that is how it tells a mouse byte from a key byte. Without it
	 * every mouse byte was read and thrown away - the pump counted them, the decoder saw none,
	 * and the pointer never moved on any build. */
	return i8042_mouse_pending() ? (KBD_STATUS_DATA | KBD_STATUS_AUX) : 0;
}
static uint8_t irq_mouse_read(void *ctx)
{
	(void)ctx;
	return i8042_mouse_pop();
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
		/* F10 leaves the desktop for the text console - but not while a console program owns
		 * the screen: the system does not get to take the screen away from the program that
		 * owns it. The key is the program's, and a program that dies gives the console back
		 * on its own (cup_teardown), so the escape hatch is not needed to get out. */
		if (!con_owned_now()) {
			b->quit = true;
			return false;          /* the rest of the batch waits for the next run */
		}
	}
	desktop_key(*ev);
	b->key = true;
	return true;
}

static struct mouse_state mouse;
static bool mouse_has_wheel;

/* A click in a window a program owns: the owner is a Cup id, and the message goes in its queue. */
static void post_message_to_cup(uint32_t owner, int win, uint32_t msg, uint64_t wparam,
				uint64_t lparam)
{
	(void)win;      /* a Cup's queue is its own: the window is the program's business */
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
	/* A right-click on the bar is the bar's menu, not the desktop's: the two act on different
	 * things, and the bar's menu has to know which edge it is opening away from. */
	int bx = 0, by = 0, bw = 0, bh = 0;
	wm_taskbar_rect(&bx, &by, &bw, &bh);
	if (x >= bx && x < bx + bw && y >= by && y < by + bh)
		contextmenu_open_taskbar(x, y);
	else
		contextmenu_open(x, y);
}

static void desktop_start_clicked(void)
{
	startmenu_open();
}

/*
 * The machine boots into the console shell. It is a program, not the kernel: it is read from the
 * tree and started the way every .exe is, it takes the console with the Spark call a program uses,
 * and the kernel draws the band above it. If it is missing the desktop is the whole machine and
 * the log says so - a machine with no shell is a fact to state, not a crash.
 *
 * NOT CALLED YET, on purpose: a program started from the running desktop reaches its first Spark
 * call and gets no answer - and it is not the program, because /Apps/onespark.exe, whose whole
 * body is one gui.console call with no arguments, does the same. The gate's Win32 calls from the
 * same program work, so what is broken is the raw Spark call from ring 3 once the desktop is
 * running, not the shell. Put the call back at the end of desktop_run's set-up when that is fixed.
 */
extern uint32_t apic_timer_lvt(void);
extern uint32_t apic_timer_count(void);
extern bool apic_in_service(uint8_t vec);
extern bool win32_start_in_cup(const uint8_t *image, size_t size, const char *path, char *why,
			       size_t whycap);

static void launch_console_shell(void)
{
	char note[192];
	int node = vfs_find("/Apps/shell.exe");
	if (node < 0) {
		log_line("Console shell: /Apps/shell.exe is not in the tree; the desktop is the whole "
			 "machine\n");
		return;
	}
	size_t size = vfs_size(node);
	if (size == 0 || size > (8u << 20)) {
		ksnprintf(note, sizeof(note), "Console shell: /Apps/shell.exe is %u bytes, which is not "
			  "a program\n", (unsigned)size);
		log_line(note);
		return;
	}
	uint8_t *blob = kmalloc(size);
	if (!blob) {
		log_line("Console shell: no room in the heap for the image\n");
		return;
	}
	if (vfs_read(node, 0, blob, size) != size) {
		kfree(blob);
		log_line("Console shell: /Apps/shell.exe could not be read\n");
		return;
	}
	char why[64];
	if (!win32_start_in_cup(blob, size, "/Apps/shell.exe", why, sizeof(why))) {
		/* the image is the program's for as long as it runs, so it is only freed when it did not
		 * start at all */
		kfree(blob);
		ksnprintf(note, sizeof(note), "Console shell: /Apps/shell.exe did not start: %s\n", why);
		log_line(note);
		return;
	}
	/* The screen is not claimed here. Starting a program is not the same as that program taking
	 * the screen: the line that says the screen is a program's belongs to the moment the program
	 * answers gui.console, and the line that gives it back belongs to the moment its Cup ends.
	 * This one says only what happened. */
	log_line("Console shell: /Apps/shell.exe started in its own Cup\n");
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
	launch_console_shell();          /* TEMPORARY: the probe, while the stack rule is checked */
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
	/* The desktop has painted over the log: from here the kernel's lines are the log's alone. */
	console_screen_handoff();
	const struct kbd_port polled_port = { port_status, port_read, NULL };
	const struct kbd_port irq_key = { irq_key_status, irq_key_read, NULL };
	const struct kbd_port irq_mouse = { irq_mouse_status, irq_mouse_read, NULL };
	/* The interrupts are opened last, after the controller is configured and the pointer mode is
	 * settled, so a byte the setup itself caused is not delivered as a keypress. When the local
	 * APIC cannot take the 8259's line the polled port stays and everything still works, only
	 * without waking the processor. */
	bool input_irq = i8042_irq_init();
	const struct kbd_port *port = input_irq ? &irq_key : &polled_port;
	const struct kbd_port *mport = input_irq ? &irq_mouse : &polled_port;
	/* Whatever the setup itself left in the controller is not motion: drop it here, so the first
	 * real move decodes instead of resyncing on a stray byte. */
	(void)i8042_mouse_drain(I8042_MOUSE_RING);
	uint64_t last = timer_ticks();
	uint64_t last_anim = 0;
	unsigned frames = 0;
	/* The idle measurement, for the first few seconds only: how much of an untouched desktop
	 * is real work. It stops reporting on its own, so a boot log is not full of it. */
	unsigned idle_waits = 0, idle_report = 5, passes = 0;
	/* The idle watchdog: how often the processor was told to stop, and what brought it back.
	 * A halt that returns with no timer tick and no input is counted as "neither" - it is not
	 * proof of a fault on its own (any interrupt returns a halt), but a run of them with the
	 * tick standing still is exactly what a dead machine would look like if it could speak. */
	unsigned idle_halts = 0, idle_tick_wakes = 0, idle_input_wakes = 0, idle_other_wakes = 0;
	unsigned idle_input_sec = 0;
	unsigned idle_lines = 0;
	uint64_t idle_last_line = 0;
	bool con_screen = false;         /* whether the console program currently owns the screen */
	char key_note[32];
	key_note[0] = '\0';
	char mods_note[32];
	mods_note[0] = '\0';
	for (;;) {
		passes++;
		bool dirty = false;
		struct desktop_batch batch = { false, false };
		/* Drain the controller before drawing. Under slow emulation one frame takes longer
		 * than a person takes to type the next letter, and a single pump per frame lost the
		 * bytes that arrived meanwhile - which is what "I have to press the key many times"
		 * looked like. Bounded rounds, so a controller that never empties cannot hold up the
		 * frame, and every round still draws once at the end. */
		for (unsigned round = 0; round < KBD_DRAIN_ROUNDS; round++) {
			unsigned got = kbd_pump(&keys, port, KBD_PUMP_BUDGET, desktop_event, &batch);
			if (batch.key) {
				/* F12: the pointer instrument. It has to run from here, because the shell is
				 * a program and cannot touch the controller's ports. */
				if (last_scancode == 0x58) {
					unsigned p0 = mouse.packets, r0 = mouse.resyncs;
					i8042_probe(3);
					unsigned pumped = mouse_pump(&mouse, mport, 64);
					(void)pointer_apply(&mouse);
					kprintf("ps2probe: pump %u, packets %u -> %u, resyncs %u -> %u, "
						"pointer %d,%d, ring %u; mods alt %d shift %d ctrl %d\n", pumped,
						p0, mouse.packets, r0, mouse.resyncs, mouse.x, mouse.y,
						i8042_mouse_pending(), keys.alt, keys.shift, keys.ctrl);
				}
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
		/* The modifier line follows the modifiers, not the last key that arrived. It used to be
		 * written only when a key came in, so a released Alt left the panel saying "alt" until
		 * the next keystroke - and Alt-Tab, which presses and releases Alt around a key, left it
		 * showing every time. */
		{
			char now_mods[32];
			ksnprintf(now_mods, sizeof(now_mods), "%s%s%s%s", keys.shift ? "shift " : "",
				  keys.ctrl ? "ctrl " : "", keys.alt ? "alt " : "",
				  keys.caps ? "caps" : "");
			if (strcmp(now_mods, mods_note) != 0) {
				ksnprintf(mods_note, sizeof(mods_note), "%s", now_mods);
				wm_set_mods(mods_note);
				dirty = true;
			}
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
			/* The controller streams anyway while the absolute pointer drives the
			 * cursor. Those bytes are not read as motion, so they are thrown away
			 * here: an unread ring would fill and start counting drops that mean
			 * nothing. */
			if (input_irq)
				(void)i8042_mouse_drain(MOUSE_PUMP_BUDGET);
		} else {
			/* The mouse's bytes are read by its own pump, in the same bounded way. */
			unsigned n = mouse_pump(&mouse, mport, MOUSE_PUMP_BUDGET);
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
			if (idle_report) {
				idle_report--;
				char line[192];
				ksnprintf(line, sizeof(line),
					  "Desktop idle: %u frames drawn, %u waits for the timer, %u passes, "
					  "in one second; %u of the waits ended on input\n",
					  frames, idle_waits, passes, idle_input_sec);
				log_line(line);
			}
			frames = 0;
			idle_waits = 0;
			passes = 0;
			idle_input_sec = 0;
			dirty = true;                  /* the clock moves once a second */
		}
		/* The screen handover. While a console program owns the console it owns the screen
		 * too: the desktop stops drawing, so nothing of it can appear over the program, and
		 * the kernel's own messages go to the log only (printk asks the same question). When
		 * the console is released - including by a program that died - the desktop paints
		 * the whole screen again. */
		bool con = con_owned_now();
		if (con != con_screen) {
			con_screen = con;
			if (con) {
				/* The system's band goes at the top and the grid starts under it: the
				 * program gets the screen below the band and never the band. */
				log_line("Console: screen handed over; the desktop stops drawing\n");
				/* One paint, from the console's own state: band and grid together. */
				if (console_paint)
					console_paint(NULL);   /* the band the program asked for */
			} else {
				log_line("Console: screen returned to the desktop\n");
				dirty = true;
			}
		}
		if (con)
			dirty = false;           /* nothing of the desktop goes to the screen */
		if (dirty) {
			desktop_render();
			frames++;
		} else if (!wm_animating() || con) {
			/* Nothing to draw and nothing moving: stop the processor until the next
			 * timer tick or a keypress instead of spinning through the pumps again. A
			 * desktop with nobody touching it must cost nothing - under an emulator a
			 * spin loop is the most expensive thing the machine can do. Every pump
			 * above is bounded and leaves its bytes where they are, so the interrupt
			 * that ends the halt finds them: the timer tick, or IRQ1/IRQ12. */
			uint64_t t0 = timer_ticks();
			unsigned k0 = i8042_key_irqs(), m0 = i8042_mouse_irqs();
			__asm__ volatile("sti; hlt");
			idle_waits++;
			idle_halts++;
			if (timer_ticks() != t0)
				idle_tick_wakes++;
			else if (i8042_key_irqs() != k0 || i8042_mouse_irqs() != m0) {
				idle_input_wakes++;
				idle_input_sec++;
			}
			else
				idle_other_wakes++;
			/* The proof that a halted machine is alive rather than dead: the tick number
			 * moves. Once a second for the first twenty lines, then once a minute, so an
			 * idle machine is not a stream of them. */
			uint64_t it = timer_ticks();
			uint64_t gap = idle_lines < 20 ? TIMER_HZ : (uint64_t)TIMER_HZ * 60;
			if (it - idle_last_line >= gap) {
				idle_last_line = it;
				idle_lines++;
				char line[192];
				ksnprintf(line, sizeof(line),
					  "Desktop idle watchdog: halting at tick %llu, %u halts, "
					  "%u woke on the timer, %u on input, %u on neither\n",
					  (unsigned long long)it, idle_halts, idle_tick_wakes,
					  idle_input_wakes, idle_other_wakes);
				log_line(line);
			}
		}
		cpu_relax();
	}
}
