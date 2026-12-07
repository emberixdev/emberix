/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The logon screen.
 *
 * It is a chooser. There is no password, no hash and no salt here, because this machine has one
 * kernel, one filesystem and no isolation between the people who use it - a password would be a
 * pause and a promise it cannot keep. The screen says so out loud rather than letting the shape of
 * a logon imply otherwise.
 *
 * It carries its own hint line for the same reason the band carries Ctrl+Alt+F10: this is the one
 * screen where the person may be sitting at a machine whose mouse and arrows do nothing, and an
 * escape hatch nobody knows about is not an escape hatch.
 */
#include <kernel.h>
#include "../console/fbcon.h"
#include "../core/profile.h"
#include "../arch/x86_64/cpu.h"
#include "../drivers/i8042.h"
#include "kbd.h"
#include "logon.h"
#include "surface.h"
#include "text.h"
#include "mark.h"
#include "mouse.h"

#define LOGON_FG 0xE8E8E8u
#define LOGON_BG 0x101820u
#define LOGON_SEL_FG 0xFFFFFFu
#define LOGON_SEL_BG 0x1F6FB2u
#define LOGON_DIM 0x9AA4AEu

static struct kbd_state ks;
static struct mouse_state ms;
static int sel;
static int width, height;
static unsigned first_row;          /* the grid row the first profile sits on */
static uint32_t mbytes, mpackets;   /* what the mouse path has actually delivered */

static struct surface scr;
static int sw, sh;
struct lrect { int x, y, w, h; };
static struct lrect tile[EB_PROFILE_MAX];
static struct lrect off_btn, rst_btn;
static unsigned tile_count;

/* One place decides where everything is, so the painter and the click arithmetic cannot
 * disagree about it. */
static void welcome_place(void)
{
	tile_count = eb_profile_count();
	const int tile_w = 104, tile_h = 104, gap = 40;
	int total = (int)tile_count * tile_w + (int)(tile_count > 0 ? tile_count - 1 : 0) * gap;
	int x = (sw - total) / 2;
	int y = sh / 2 - tile_h / 2 - 20;
	for (unsigned i = 0; i < tile_count; i++) {
		tile[i].x = x + (int)i * (tile_w + gap);
		tile[i].y = y;
		tile[i].w = tile_w;
		tile[i].h = tile_h;
	}
	const int bw = 132, bh = 34, by = sh - 56 + (56 - bh) / 2;
	off_btn = (struct lrect){ sw - 2 * bw - 40, by, bw, bh };
	rst_btn = (struct lrect){ sw - bw - 24, by, bw, bh };
}

static void welcome_draw(void)
{
	const int band = 56;
	/* the field: XP's welcome is a blue that deepens downward, with a bar across the top and
	 * another along the bottom that carries what the machine can do */
	for (int gy = 0; gy < sh; gy++)
		gui_fill_rect(&scr, 0, gy, sw, 1,
			      gui_mix(0x1E63C8u, 0x0A2E72u, gy * 255 / (sh > 0 ? sh : 1), 255));
	gui_fill_rect(&scr, 0, 0, sw, band, 0x0A2E72u);
	gui_fill_rect(&scr, 0, band, sw, 2, 0x5A97E8u);
	fnt_draw(&scr, &font_bold, 18, (band - font_bold.line_height) / 2, "Emberix", 7,
		 0xFFFFFFu);
	const char *sub = "To begin, click your name";
	fnt_draw(&scr, &font_ui, sw - 18 - (int)fnt_width(&font_ui, sub, strlen(sub)),
		 (band - font_ui.line_height) / 2, sub, strlen(sub), 0xBBD2F2u);
	const int bot = sh - 56;
	gui_fill_rect(&scr, 0, bot, sw, 56, 0x0A2E72u);
	gui_fill_rect(&scr, 0, bot - 2, sw, 2, 0x5A97E8u);

	welcome_place();
	for (unsigned i = 0; i < tile_count; i++) {
		const struct eb_profile *p = eb_profile_at(i);
		const int tx = tile[i].x, ty = tile[i].y;
		const bool on = (int)i == sel;
		/* A chosen tile is the bright one, with a white rim; the others sit back in the
		 * field. Both plates are blue, because the mark inside is white. */
		if (on)
			gui_round_rect(&scr, tx - 3, ty - 3, tile[i].w + 6, tile[i].h + 6, 10, 0xFFFFFFu,
				       0xBBD2F2u, 255, GUI_CORNER_ALL);
		gui_round_rect(&scr, tx, ty, tile[i].w, tile[i].h, 8, on ? 0x3C86E4u : 0x1B4E9Eu,
			       on ? 0x2F79D8u : 0x123C82u, 255, GUI_CORNER_ALL);
		mark_draw_spark48(&scr, tx + (tile[i].w - 48) / 2, ty + 14);
		int n = (int)strlen(p->name);
		int nx = tx + (tile[i].w - (int)fnt_width(&font_bold, p->name, (size_t)n)) / 2;
		fnt_draw(&scr, &font_bold, nx, ty + 70, p->name, (size_t)n,
			 on ? 0xFFFFFFu : 0xC9DCF5u);
	}
	/* the bottom bar: what the machine can do, and only what it can do */
	const char *off = "Turn off";
	const char *rst = "Restart";
	gui_round_rect(&scr, off_btn.x, off_btn.y, off_btn.w, off_btn.h, 5, 0xD8634Bu, 0x9E3520u,
		       255, GUI_CORNER_ALL);
	gui_round_rect(&scr, rst_btn.x, rst_btn.y, rst_btn.w, rst_btn.h, 5, 0x4E8FE0u, 0x1E4E9Au,
		       255, GUI_CORNER_ALL);
	fnt_draw(&scr, &font_bold, off_btn.x + (off_btn.w - (int)fnt_width(&font_bold, off, 8)) / 2,
		 off_btn.y + (off_btn.h - font_bold.line_height) / 2, off, 8, 0xFFFFFFu);
	fnt_draw(&scr, &font_bold, rst_btn.x + (rst_btn.w - (int)fnt_width(&font_bold, rst, 7)) / 2,
		 rst_btn.y + (rst_btn.h - font_bold.line_height) / 2, rst, 7, 0xFFFFFFu);
	/* the honest line, and it says what changed: a session now needs a name chosen, and that is
	 * still not authentication */
	const char *note = "This screen chooses a name. It is not a password and it protects nothing.";
	fnt_draw(&scr, &font_ui, (sw - (int)fnt_width(&font_ui, note, strlen(note))) / 2,
		 bot - 8 - font_ui.line_height, note, strlen(note), 0xBBD2F2u);
}


static bool done;
static bool dirty;

static bool on_key(const struct kbd_event *ev, void *ctx)
{
	(void)ctx;
	if (ev->special == KBD_UP || ev->special == KBD_LEFT) {
		if (sel > 0)
			sel--;
		dirty = true;
	} else if (ev->special == KBD_DOWN || ev->special == KBD_RIGHT) {
		if (sel + 1 < (int)eb_profile_count())
			sel++;
		dirty = true;
	} else if (ev->special == KBD_TAB) {
		sel = (sel + 1) % (int)eb_profile_count();
		dirty = true;
	} else if (ev->special == KBD_ENTER) {
		done = true;
		return false;
	} else if (ev->special == KBD_NONE && ev->ch >= '1' && ev->ch <= '9') {
		unsigned pick = (unsigned)(ev->ch - '1');
		if (pick < eb_profile_count()) {
			sel = (int)pick;
			dirty = true;
			done = true;
			return false;
		}
	}
	return true;
}

static uint8_t lport_status(void *ctx) { (void)ctx; return inb(0x64); }
static uint8_t lport_read(void *ctx) { (void)ctx; return inb(0x60); }

/* A click on a row chooses it. The row it lands on is compared with the row the list was drawn
 * on, so a change to the layout cannot silently move the click target - the constant 5 that used
 * to be here was already wrong once the block was centred vertically. */
static void power_off(void)
{
	kprintf("[ ok ] Logon: turn off chosen; halting the processor\n");
	for (;;)
		__asm__ volatile("cli; hlt");
}

static void restart(void)
{
	kprintf("[ ok ] Logon: restart chosen; resetting through the keyboard controller\n");
	for (unsigned i = 0; i < 10000 && (inb(0x64) & 0x02); i++)
		;
	outb(0x64, 0xFE);              /* the standard reset line, and it is real */
	power_off();
}

static void click(void)
{
	if (!ms.left)                  /* a hover is not a click */
		return;
	for (unsigned i = 0; i < tile_count; i++) {
		if (ms.x >= tile[i].x && ms.x < tile[i].x + tile[i].w && ms.y >= tile[i].y &&
		    ms.y < tile[i].y + tile[i].h) {
			sel = (int)i;
			done = true;
			kprintf("[ ok ] Logon: click at %d,%d -> profile %d\n", ms.x, ms.y, sel);
			return;
		}
	}
	if (ms.x >= off_btn.x && ms.x < off_btn.x + off_btn.w && ms.y >= off_btn.y &&
	    ms.y < off_btn.y + off_btn.h)
		power_off();
	if (ms.x >= rst_btn.x && ms.x < rst_btn.x + rst_btn.w && ms.y >= rst_btn.y &&
	    ms.y < rst_btn.y + rst_btn.h)
		restart();
}

int logon_run(void)
{
	int w = 0, h = 0, pitch = 0;
	if (!fbcon_active() || !fbcon_framebuffer(&w, &h, &pitch) || w < 320 || h < 200)
		return -1;
	width = w;
	height = h;
	kbd_state_init(&ks);
	mouse_init(&ms, w, h);
	/* The controller is opened here, not left to the desktop: a logon screen that only works
	 * after the desktop has started is a logon screen with an ordering bug in it. */
	{
		bool irq = i8042_irq_init();
		/* Enable the aux port and its data reporting, with the controller's own handshake. */
		for (unsigned i = 0; i < 10000 && (inb(0x64) & 0x02); i++)
			;
		outb(0x64, 0xA8);
		for (unsigned i = 0; i < 10000 && (inb(0x64) & 0x02); i++)
			;
		outb(0x64, 0xD4);
		for (unsigned i = 0; i < 10000 && (inb(0x64) & 0x02); i++)
			;
		outb(0x60, 0xF4);
		for (unsigned i = 0; i < 10000 && (inb(0x64) & 0x01); i++)
			(void)inb(0x60);
		kprintf("[ ok ] Logon: the mouse is live before the chooser draws (irq %s)\n",
			irq ? "yes" : "no, polling");
	}
	/* From here the screen is the chooser's: kernel lines go to the serial log. */
	console_screen_handoff();
	{
		int fw = 0, fh = 0, fp = 0;
		uint32_t *px = fbcon_framebuffer(&fw, &fh, &fp);
		if (!px)
			return -1;
		sw = fw;
		sh = fh;
		surf_init(&scr, px, fw, fh, fp / 4);
	}
	sel = (int)eb_profile_current();
	if (sel < 0 || sel >= (int)eb_profile_count())
		sel = 0;
	done = false;
	welcome_place();
	welcome_draw();
	const struct kbd_port port = { lport_status, lport_read, NULL };
	uint32_t seen_bytes = 0, seen_packets = 0;
	while (!done) {
		/* Both paths: the controller may be delivering into the interrupt rings or answering
		 * the port directly, depending on how it was opened. */
		while (!done && i8042_key_pending()) {
			struct kbd_event ev;
			if (kbd_decode(&ks, i8042_key_pop(), &ev))
				on_key(&ev, NULL);
		}
		while (i8042_mouse_pending()) {
			if (!mbytes)
				kprintf("[ ok ] Logon: first mouse byte arrived on the ring\n");
			mbytes++;
			if (mouse_packet(&ms, i8042_mouse_pop())) {
				mpackets++;
				click();
				dirty = true;
			}
		}
		if (done)
			break;
		unsigned got = kbd_pump(&ks, &port, KBD_PUMP_BUDGET, on_key, NULL);
		if (got == 0) {
			uint8_t st = inb(0x64);
			if ((st & 0x21) == 0x21) {         /* a byte is waiting and it is the mouse's */
				if (!mbytes)
					kprintf("[ ok ] Logon: first mouse byte read from the port\n");
				mbytes++;
				if (mouse_packet(&ms, inb(0x60))) {
					mpackets++;
					click();
					dirty = true;
				}
			}
		}
		if (dirty && !done) {
			dirty = false;
			welcome_draw();
		}
		/* The pointer line is printed when the numbers change, not on a spin count: on a spin
		 * count it printed thousands of lines a second and painted over the screen it was
		 * describing, so a screendump of this screen showed the log instead of the chooser. */
		if (mbytes != seen_bytes || mpackets != seen_packets) {
			seen_bytes = mbytes;
			seen_packets = mpackets;
			kprintf("[ .. ] Logon: pointer %d,%d left %d, %u bytes, %u packets, port %u, irqs %u, dropped %u, row %u\n",
				ms.x, ms.y, ms.left, mbytes, mpackets, i8042_port_bytes(),
				i8042_mouse_irqs(), i8042_mouse_dropped(), first_row);
		}
	}
	kprintf("[ ok ] Logon: mouse %u bytes, %u packets, port %u, irqs %u, dropped %u, pointer %d,%d, row %u\n",
		mbytes, mpackets, i8042_port_bytes(), i8042_mouse_irqs(), i8042_mouse_dropped(),
		ms.x, ms.y, first_row);
	(void)eb_profile_choose((unsigned)sel);
	return sel;
}
