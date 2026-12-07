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

static unsigned cols_now(void)
{
	unsigned c = fbcon_cols();
	return c ? c : 80;
}

/* Every line is centred on the grid, and the block starts a few rows down: the screen is the first
 * thing a person sees, and a list pinned to the top-left corner reads as unfinished. */
static void centred(uint32_t fg, uint32_t bg, const char *s)
{
	unsigned cols = cols_now();
	unsigned len = 0;
	while (s[len])
		len++;
	unsigned pad = len < cols ? (cols - len) / 2 : 0;
	fbcon_set_color(fg, bg);
	while (pad--)
		fbcon_putc(' ');
	while (*s)
		fbcon_putc(*s++);
	fbcon_putc('\n');
}

static void draw(void)
{
	static const char title[] = "Emberix 0.5.29-m5";
	static const char rule[] = "---------------";
	fbcon_set_top(0);
	fbcon_set_color(LOGON_FG, LOGON_BG);
	fbcon_clear();
	/* Vertically centred too: twelve lines of block, so the first line is half the slack down. */
	unsigned rows = fbcon_rows();
	unsigned block = 12;
	unsigned lead = 0;
	for (unsigned i = 0; rows > block && i < (rows - block) / 2; i++, lead++)
		centred(LOGON_FG, LOGON_BG, "");
	first_row = lead + 4;          /* title, rule, "Choose a profile", blank */
	centred(LOGON_FG, LOGON_BG, title);
	centred(LOGON_DIM, LOGON_BG, rule);        /* the same shape the band uses under its title */
	centred(LOGON_DIM, LOGON_BG, "Choose a profile");
	centred(LOGON_FG, LOGON_BG, "");
	/* The list is one column, not a row of captions: every entry starts at the same edge and the
	 * bar is the width of the longest entry. Numbers under numbers, names under names. */
	char text[EB_PROFILE_MAX][64];
	unsigned list_w = 0;
	for (unsigned i = 0; i < eb_profile_count(); i++) {
		const struct eb_profile *p = eb_profile_at(i);
		ksnprintf(text[i], sizeof text[i], "%u. %s%s", i + 1, p->name,
			  p->admin ? "   (may change settings)" : "");
		unsigned len = 0;
		while (text[i][len])
			len++;
		if (len > list_w)
			list_w = len;
	}
	unsigned cols = cols_now();
	unsigned left = list_w < cols ? (cols - list_w) / 2 : 0;
	for (unsigned i = 0; i < eb_profile_count(); i++) {
		unsigned len = 0;
		while (text[i][len])
			len++;
		if ((int)i == sel) {
			/* The margin advances the cursor in the normal colours, so the bar starts at
			 * the column's edge: painting the margin in the bar colour is what made the
			 * bar run from the framebuffer's left edge to the right of the column. */
			fbcon_set_color(LOGON_FG, LOGON_BG);
			for (unsigned k = 0; k < left; k++)
				fbcon_putc(' ');
			fbcon_set_color(LOGON_SEL_FG, LOGON_SEL_BG);
			for (unsigned k = 0; k < list_w; k++)
				fbcon_putc(k < len ? text[i][k] : ' ');
			fbcon_putc('\n');
		} else {
			fbcon_set_color(LOGON_FG, LOGON_BG);
			for (unsigned k = 0; k < left; k++)
				fbcon_putc(' ');
			for (const char *q = text[i]; *q; q++)
				fbcon_putc(*q);
			fbcon_putc('\n');
		}
	}
	centred(LOGON_FG, LOGON_BG, "");
	centred(LOGON_DIM, LOGON_BG, "Enter select  |  1-9 choose  |  Esc continue");
	centred(LOGON_FG, LOGON_BG, "");
	centred(LOGON_DIM, LOGON_BG, "This screen does not protect anything. It chooses a name.");
}


static bool done;
static bool dirty;

static bool on_key(const struct kbd_event *ev, void *ctx)
{
	(void)ctx;
	if (ev->special == KBD_UP) {
		if (sel > 0)
			sel--;
		dirty = true;
	} else if (ev->special == KBD_DOWN) {
		if (sel + 1 < (int)eb_profile_count())
			sel++;
		dirty = true;
	} else if (ev->special == KBD_TAB) {
		sel = (sel + 1) % (int)eb_profile_count();
		dirty = true;
	} else if (ev->special == KBD_ESC) {
		sel = 0;                     /* one scancode, no modifier, no layout */
		done = true;
		return false;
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
static void click(void)
{
	unsigned rows = fbcon_rows();
	if (!ms.left)                  /* a hover is not a click */
		return;
	if (!rows || height <= 0)
		return;
	int hit = logon_row_at(ms.y, height, rows, first_row, eb_profile_count());
	if (hit < 0)
		return;
	sel = hit;
	kprintf("[ ok ] Logon: click at %d,%d -> profile %d\n", ms.x, ms.y, sel);
	done = true;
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
	sel = (int)eb_profile_current();
	if (sel < 0 || sel >= (int)eb_profile_count())
		sel = 0;
	done = false;
	draw();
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
			draw();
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
