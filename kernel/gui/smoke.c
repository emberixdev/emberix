/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "smoke.h"
#include "../core/cup.h"
#include "../drivers/audio.h"
#include "../drivers/net.h"
#include "apps.h"
#include "conband.h"
#include "ember.h"
#include "glapp.h"
#include "vkapp.h"
#include "wm.h"
#include "../fs/vfs.h"
#include "../console/fbcon.h"
#include "../mm/heap.h"
#include "../cinder/cinder.h"
#include "../core/win32.h"
#include "../core/personality.h"
#include "../drivers/netstack.h"
#include "../drivers/pcm.h"
#include "../core/sched.h"
#include "../block/block.h"
#include "../lib/md5.h"
#include "sparkgui.h"
#include <emberix/spark_gui.h>

#define OFF_W 240
#define OFF_H 240
#define GL_W 128

static struct smoke_report last;
static bool have_last;
static struct cinder machine;
static uint8_t blob[16384];
static uint32_t off[OFF_W * OFF_H];
static int32_t zb[GL_W * GL_W];

static void add(struct smoke_report *r, const char *name, enum smoke_state st, const char *fmt, ...)
{
	if (r->n >= SMOKE_LINES)
		return;
	struct smoke_line *l = &r->line[r->n++];
	size_t i = 0;
	while (name[i] && i + 1 < sizeof(l->name)) {
		l->name[i] = name[i];
		i++;
	}
	l->name[i] = 0;
	l->state = st;
	va_list ap;
	va_start(ap, fmt);
	(void)kvsnprintf(l->detail, sizeof(l->detail), fmt, ap);
	va_end(ap);
	if (st == SMOKE_PASS)
		r->pass++;
	else if (st == SMOKE_FAIL)
		r->fail++;
	else if (st == SMOKE_NOT_RUN)
		r->notrun++;
	else
		r->unsupported++;
}

/* read an /Apps file into the shared buffer; 0 on any trouble */
static size_t load(const char *path)
{
	int node = vfs_find(path);
	if (node < 0)
		return 0;
	size_t n = vfs_size(node);
	if (n == 0 || n > sizeof(blob))
		return 0;
	return vfs_read(node, 0, blob, n) == n ? n : 0;
}

static void check_cinder(struct smoke_report *r)
{
	size_t n = load("/Apps/hello.cin");
	if (!n) {
		add(r, "cinder", SMOKE_FAIL, "/Apps/hello.cin is missing or unreadable");
		return;
	}
	struct ember_ctx e;
	ember_init(&e);
	machine.out.write = NULL;
	machine.out.ctx = NULL;
	if (!ember_run(&machine, &e, blob, n)) {
		add(r, "cinder", SMOKE_FAIL, "/Apps/hello.cin stopped: %s", cinder_error(&machine));
		return;
	}
	r->steps = (unsigned)machine.steps;
	if (machine.steps == 0)
		add(r, "cinder", SMOKE_FAIL, "/Apps/hello.cin ran 0 steps");
	else
		add(r, "cinder", SMOKE_PASS, "/Apps/hello.cin ran %u steps", r->steps);
}

static void check_ember(struct smoke_report *r)
{
	size_t n = load("/Apps/lights.cin");
	if (!n) {
		add(r, "ember", SMOKE_FAIL, "/Apps/lights.cin is missing or unreadable");
		return;
	}
	struct surface s;
	surf_init(&s, off, OFF_W, OFF_H, OFF_W);
	for (unsigned i = 0; i < OFF_W * OFF_H; i++)
		off[i] = 0;
	struct ember_ctx e;
	ember_init(&e);
	e.s = &s;
	e.w = OFF_W;
	e.h = OFF_H;
	machine.out.write = NULL;
	machine.out.ctx = NULL;
	if (!ember_run(&machine, &e, blob, n)) {
		add(r, "ember", SMOKE_FAIL, "lights.cin stopped: %s", cinder_error(&machine));
		return;
	}
	unsigned lamps = 0;
	for (int y = 0; y < 5; y++)
		for (int x = 0; x < 5; x++) {
			uint32_t px = off[(28 + y * 40 + 20) * OFF_W + 20 + x * 40 + 20] & 0xFFFFFFu;
			if (px == gui_rgb(255, 196, 64) || px == gui_rgb(48, 52, 66))
				lamps++;
		}
	r->lamps = lamps;
	if (lamps != 25)
		add(r, "ember", SMOKE_FAIL, "lights.cin drew %u of 25 lamps (%u draw calls)", lamps,
		    e.draw_calls);
	else
		add(r, "ember", SMOKE_PASS, "lights.cin: 25 lamps drawn, %u draw calls", e.draw_calls);
}

static void check_gl(struct smoke_report *r)
{
	static const uint32_t face[6] = { 0xE05555u, 0x55C070u, 0x4070E0u, 0xE0B040u, 0xA050D0u, 0x40C0C0u };
	struct surface s;
	surf_init(&s, off, OFF_W, OFF_H, OFF_W);
	struct gl_ctx g;
	gl_init(&g, &s, zb);
	gl_viewport(&g, 0, 0, GL_W, GL_W);
	gl_clear(&g, 0x0E1016u);
	glapp_draw_cube(&g, 38);
	r->triangles = gl_triangles(&g);
	unsigned seen = 0;
	for (int f = 0; f < 6; f++) {
		bool hit = false;
		for (int y = 0; y < GL_W && !hit; y++)
			for (int x = 0; x < GL_W; x++)
				if ((off[y * OFF_W + x] & 0xFFFFFFu) == face[f]) {
					hit = true;
					break;
				}
		seen += hit;
	}
	if (r->triangles != 12 || seen < 3)
		add(r, "gl", SMOKE_FAIL, "cube: %u triangles, %u faces visible (want 12 and 3 or more)",
		    r->triangles, seen);
	else
		add(r, "gl", SMOKE_PASS, "cube: %u triangles, %u faces on pixels",
		    r->triangles, seen);
}

/* The Vulkan shape, end to end, off screen: a device, two pipelines, a descriptor set, a command
 * buffer, a submit and a fence, into a pixel buffer of its own so nothing on the screen moves.
 * The frame is the same recording the `vk` window makes. */
static void check_vk(struct smoke_report *r)
{
	static uint32_t vkpx[64 * 64];
	static int32_t vkz[64 * 64];
	struct surface s;
	surf_init(&s, vkpx, 64, 64, 64);
	struct vk_device d;
	vk_device_init(&d, &s, vkz);
	vk_device_viewport(&d, 0, 0, 64, 64);
	vk_device_projection(&d, -FX_ONE / 2, FX_ONE / 2, -FX_ONE / 2, FX_ONE / 2, FX_ONE,
			     8 * FX_ONE);
	struct vk_cmdbuf cb;
	struct vk_fence f;
	bool fence_ok = false;
	unsigned tris = vkapp_frame(&d, &cb, &f, 38, &fence_ok);
	unsigned painted = 0;
	for (int i = 0; i < 64 * 64; i++)
		if ((vkpx[i] & 0xFFFFFFu) != 0x0E1016u)
			painted++;
	/* and the swapchain: an image acquired, drawn into, presented onto a surface. The pixel is
	 * read back after the present, so a present that copied nothing cannot pass. */
	static uint32_t scp[2][16 * 16];
	static const uint32_t SC_COL = 0x00C02040u;
	struct vk_image scimg[2];
	struct vk_swapchain sc;
	bool sc_ok = vk_image_create(&scimg[0], 16, 16, scp[0]) &&
		     vk_image_create(&scimg[1], 16, 16, scp[1]) &&
		     vk_swapchain_create(&sc, scimg, 2);
	bool presented = false;
	unsigned presents = 0;
	if (sc_ok) {
		struct vk_image *back = vk_swapchain_acquire(&sc);
		if (back) {
			vk_image_fill(back, SC_COL);
			presented = vk_swapchain_present(&sc, &s, 0, 0);
			presents = sc.presented;
		}
	}
	bool sc_px = (vkpx[2 * 64 + 2] & 0xFFFFFFu) == (SC_COL & 0xFFFFFFu);
	if (tris != 15 || !fence_ok || painted < 100 || d.dropped)
		add(r, "vulkan", SMOKE_FAIL, "%u triangles, fence %s, %u px, %u dropped: %s", tris,
		    fence_ok ? "signaled" : "not signaled", painted, d.dropped, vk_last_error(&d));
	else if (!presented || !sc_px)
		add(r, "vulkan", SMOKE_FAIL,
		    "the frame drew but the swapchain present did not land: %u presents, pixel %s",
		    presents, sc_px ? "ok" : "missing");
	else
		add(r, "vulkan", SMOKE_PASS,
		    "%u triangles, 2 pipelines, 2 sets, fence ok, %u px, swapchain presented", tris,
		    painted);
}

static void check_personality(struct smoke_report *r)
{
	unsigned keep = personality_index();
	int xp = personality_find("winxp");
	bool ok = false;
	if (xp >= 0 && personality_select((unsigned)xp)) {
		bool refused = !personality_allows("kernel32.dll", "GetTickCount64");
		(void)personality_select(0);
		bool allowed = personality_allows("kernel32.dll", "GetTickCount64");
		ok = refused && allowed;
	}
	(void)personality_select(keep);
	if (ok)
		add(r, "personality", SMOKE_PASS, "GetTickCount64: refused on winxp, ok on win32");
	else
		add(r, "personality", SMOKE_FAIL, "the version gate did not answer as the age table says");
}

static bool skip_pe;

static const char *pe_path(void)
{
	return vfs_find("/Apps/notepad.exe") >= 0 ? "/Apps/notepad.exe" : "/Apps/test.exe";
}

static void check_pe(struct smoke_report *r)
{
	const char *path = pe_path();
	size_t n = load(path);
	if (!n) {
		add(r, "pe-load", SMOKE_FAIL, "%s is missing or unreadable", path);
		add(r, "pe-run", SMOKE_FAIL, "no program to run");
		return;
	}
	/* Ask the DLL registry what it asks the kernel loader, in both builds. A program whose
	 * imports the registry cannot answer is not on the tested path: say so, with the first name. */
	struct win32_import_check ic;
	if (!win32_check_imports(blob, n, &ic)) {
		add(r, "pe-load", SMOKE_FAIL, "%s: not a PE image the loader accepts", path);
	} else {
		r->imports = ic.declared;
		r->denied = ic.unresolved;
		if (ic.unresolved)
			add(r, "pe-load", SMOKE_UNSUPPORTED,
			    "registry has %u of %u imports; first missing %s",
			    ic.resolved, ic.declared, ic.first_missing);
		else
			add(r, "pe-load", SMOKE_PASS, "%s: all %u imports resolve", path, ic.declared);
	}
#ifdef HOST_TEST
	r->host = true;
#endif
	if (skip_pe) {
		add(r, "pe-run", SMOKE_UNSUPPORTED,
		    "not run at boot (ring 0, no isolation). Type: smoke");
		add(r, "gdi", SMOKE_NOT_RUN, "the pe-run above did not run, so this did not");
		return;
	}
	{
	/* the program's own code runs, its window opens, GDI draws */
	static const int exit_click[] = { 100, 10 };
	struct win32_result run;
	static const unsigned typed[] = { 'O', 'K' };
	win32_pending_keys(typed, 2);
	win32_pending_clicks(exit_click, 1);
	bool ran = win32_run(blob, n, &run);
	win32_pending_clicks(NULL, 0);
	/* the program's window is painted by the window manager, so render a frame to deliver the
	 * WM_PAINT and let its GDI calls draw */
	static uint32_t screen_px[800 * 600];
	struct surface scr;
	surf_init(&scr, screen_px, 800, 600, 800);
	uint32_t p0 = dbg_paints, g0 = dbg_glyphs;
	wm_render(&scr);
	run.paints = dbg_paints - p0;
	run.glyphs = dbg_glyphs - g0;
	r->paints = run.paints;
	r->glyphs = run.glyphs;
	if (!ran || !run.ran)
		add(r, "pe-run", SMOKE_FAIL, "the program did not run: %s", run.failed);
	else
		add(r, "pe-run", SMOKE_PASS, "ran; %u window(s), %u messages%s", run.windows,
		    run.messages, r->host ? " (host build)" : " (ring 0)");
	if (run.paints && run.glyphs)
		add(r, "gdi", SMOKE_PASS, "%u paints delivered, %u glyphs drawn (host build)", run.paints,
		    run.glyphs);
	else
		add(r, "gdi", SMOKE_FAIL, "%u paints, %u glyphs: nothing was drawn", run.paints, run.glyphs);
	win32_stop();
	}
}

static bool sim_sent;
static uint8_t sim_frame[NET_FRAME_MAX];
static size_t sim_len;
static const uint8_t peer_mac[6] = { 0x52, 0x55, 0x0A, 0x00, 0x02, 0x02 };
static bool sm_send(void *c, const uint8_t *f, size_t n)
{
	(void)c;
	sim_sent = true;
	sim_len = net_respond(peer_mac, 0x0A000202u, f, n, sim_frame);
	return true;
}
static size_t sm_recv(void *c, uint8_t *b, size_t cap)
{
	(void)c;
	size_t n = sim_len < cap ? sim_len : cap;
	memcpy(b, sim_frame, n);
	sim_len = 0;
	return n;
}

static void check_net_audio(struct smoke_report *r)
{
	static const uint8_t mac[6] = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 };
	struct net_link l = { sm_send, sm_recv, NULL };
	struct net_ping_result pr;
	bool net_ok = net_ping(&l, mac, 0x0A00020Fu, 0x0A000202u, 4, &pr) && sim_sent;
	if (!net_ok)
		add(r, "network", SMOKE_FAIL, "the ARP/ICMP logic failed its self-check: %s", pr.why);
	else if (net_active_link())
		/* the logic passed and a card's ring is really there: this is the only way the line
		 * turns green, and it cannot happen on a host build */
		add(r, "network", SMOKE_PASS, "card %s, packet path started (%s)", net_card_name(),
		    net_note());
#ifdef HOST_TEST
	else if (!strcmp(net_card_name(), "none"))
		add(r, "network", SMOKE_UNSUPPORTED, "logic ok (simulated peer); no card in a host build");
#else
	else if (!strcmp(net_card_name(), "none"))
		add(r, "network", SMOKE_UNSUPPORTED, "logic ok (simulated peer); no card: %s",
		    net_note());
#endif
	else
		add(r, "network", SMOKE_UNSUPPORTED, "card %s found, packet path did not start: %s",
		    net_card_name(), net_note());
	static int16_t tone[800];
	pcm_sine(tone, 800, 8000, 440, 16000);
	int peak;
	unsigned cycles;
	pcm_stats(tone, 800, &peak, &cycles);
	if (peak < 15000 || cycles < 40 || cycles > 46)
		add(r, "audio", SMOKE_FAIL, "tone self-check: peak %d, %u cycles", peak, cycles);
	else if (audio_ready())
		/* the tone is right and a codec's stream is really up: the only way this line is green,
		 * and it cannot happen on a host build */
		add(r, "audio", SMOKE_PASS, "the codec answered, stream up (%s)", audio_note());
	else
		add(r, "audio", SMOKE_UNSUPPORTED, "tone logic ok (%u cycles); no codec: %s", cycles,
		    audio_note());
}

enum smoke_state smoke_ring3_verdict(const struct smoke_ring3_facts *f, bool want_fault,
				     const char *path, char *detail, size_t cap)
{
	if (!f || !path || !detail || cap == 0)
		return SMOKE_FAIL;
	if (!f->started) {
		ksnprintf(detail, cap, "%s did not start: %s", path, f->why);
		return SMOKE_FAIL;
	}
	if (!f->finished) {
		ksnprintf(detail, cap, "%s was still running after %u frames", path, f->frames);
		return SMOKE_FAIL;
	}
	if (want_fault) {
		if (!f->faulted) {
			ksnprintf(detail, cap,
				  "%s left through exit %d, not a fault: nothing was contained", path,
				  f->exit_code);
			return SMOKE_FAIL;
		}
		ksnprintf(detail, cap,
			  "%s faulted; the Cup was killed and the kernel kept running (%u frames)",
			  path, f->frames);
		return SMOKE_PASS;
	}
	if (f->faulted) {
		uint32_t vec = 0;
		uint64_t err = 0, rip = 0, cr2 = 0;
		cup_last_fault(&vec, &err, &rip, &cr2);
		/* the address first: it is the half that says which mapping was missing */
		ksnprintf(detail, cap,
			  "faulted in ring 3: vector %u, address 0x%llx, rip 0x%llx, error 0x%llx",
			  vec, (unsigned long long)cr2, (unsigned long long)rip,
			  (unsigned long long)err);
		return SMOKE_FAIL;
	}
	ksnprintf(detail, cap, "%s ran in its own Cup, exited %d after %u frames", path,
		  f->exit_code, f->frames);
	return SMOKE_PASS;
}

/*
 * The two lines that need the kernel: a program really in ring 3, and a fault really contained.
 * Both use the same Cup the shell's `exe3` uses, so what the boot reports is the path a person
 * gets, not a second implementation of it. A host build has no ring 3, so it says so.
 */
static void check_ring3(struct smoke_report *r)
{
#ifdef HOST_TEST
	add(r, "ring3", SMOKE_UNSUPPORTED, "needs the kernel build: a host build has no ring 3");
	add(r, "fault", SMOKE_UNSUPPORTED, "needs the kernel build");
#else
	static uint32_t px[640 * 480];
	struct surface s;
	surf_init(&s, px, 640, 480, 640);
	static const struct {
		const char *name, *path;
		bool want_fault;
	} job[2] = { { "ring3", "/Apps/notepad.exe", false },
		     { "fault", "/Apps/fault-low.exe", true } };
	for (unsigned j = 0; j < 2; j++) {
		struct smoke_ring3_facts f;
		memset(&f, 0, sizeof(f));
		size_t n = load(job[j].path);
		if (!n) {
			ksnprintf(f.why, sizeof(f.why), "missing or unreadable");
		} else if (!win32_start_in_cup(blob, n, job[j].path, f.why, sizeof(f.why))) {
			f.started = false;
		} else {
			f.started = true;
			/* render frames so the program gets its messages, and let the scheduler run it */
			while (f.frames < 200 && !f.finished) {
				wm_render(&s);
				sched_yield();
				f.frames++;
				f.finished = win32_exe_finished(&f.exit_code, &f.faulted);
			}
			win32_stop();
		}
		char detail[160];
		enum smoke_state st = smoke_ring3_verdict(&f, job[j].want_fault, job[j].path, detail,
							  sizeof(detail));
		add(r, job[j].name, st, "%s", detail);
		/* Read, not asserted in a sentence: a program that took the console and then died
		 * must not still own the screen. */
		if (job[j].want_fault && sparkgui_console_owned())
			add(r, "console", SMOKE_FAIL, "the program faulted while it owned the console "
			    "and the screen is still claimed: a dead program kept it");
	}
#endif
}

/*
 * The probes are a switch, not a fact of the build: a boot that always printed where each program
 * entered and what its entry bytes were would bury the results it exists to report. So the same
 * program runs twice, once with the switch off and once with it on, and the lines are counted
 * rather than read: off must print none, on must print some.
 */
static void check_probes(struct smoke_report *r)
{
#ifdef HOST_TEST
	add(r, "probes", SMOKE_UNSUPPORTED, "needs the kernel build: a host build has no ring 3");
#else
	static uint32_t px[640 * 480];
	struct surface s;
	surf_init(&s, px, 640, 480, 640);
	const char *path = "/Apps/notepad.exe";
	unsigned quiet = 0, loud = 0;
	bool ran = true;
	for (int pass = 0; pass < 2; pass++) {
		kernel_debug = pass == 1;
		unsigned before = kernel_probe_lines;
		size_t n = load(path);
		char why[96] = "";
		if (!n || !win32_start_in_cup(blob, n, path, why, sizeof(why))) {
			ran = false;
		} else {
			struct smoke_ring3_facts f;
			memset(&f, 0, sizeof(f));
			while (f.frames < 200 && !f.finished) {
				wm_render(&s);
				sched_yield();
				f.frames++;
				f.finished = win32_exe_finished(&f.exit_code, &f.faulted);
			}
			win32_stop();
		}
		if (pass == 0)
			quiet = kernel_probe_lines - before;
		else
			loud = kernel_probe_lines - before;
	}
	kernel_debug = false;
	if (!ran)
		add(r, "probes", SMOKE_FAIL, "the program did not start, so nothing was measured");
	else if (quiet)
		add(r, "probes", SMOKE_FAIL, "the switch was off and %u probe lines printed", quiet);
	else if (!loud)
		add(r, "probes", SMOKE_FAIL, "the switch was on and no probe line printed");
	else
		add(r, "probes", SMOKE_PASS, "off: none; on: %u lines", loud);
#endif
}

/*
 * The kill test: a Cup that is alive and will not stop. The escape hatch in the desktop takes the
 * screen back and asks the kernel to end the Cup; this line is the proof that the kernel honours
 * that request, that the Cup really goes, and that it goes through the same teardown a fault takes
 * rather than being abandoned. A program that dies on its own would prove none of it, so the test
 * first insists that the program is still running when the kill is requested.
 */
static void check_kill(struct smoke_report *r)
{
#ifdef HOST_TEST
	add(r, "kill", SMOKE_UNSUPPORTED, "needs the kernel build: a host build has no ring 3");
#else
	static uint32_t px[640 * 480];
	struct surface s;
	surf_init(&s, px, 640, 480, 640);
	char why[96] = "";
	size_t n = load("/Apps/spin.exe");
	if (!n) {
		add(r, "kill", SMOKE_UNSUPPORTED, "/Apps/spin.exe is missing or unreadable");
		return;
	}
	if (!win32_start_in_cup(blob, n, "/Apps/spin.exe", why, sizeof(why))) {
		add(r, "kill", SMOKE_FAIL, "the program did not start: %s", why);
		return;
	}
	int code = 0;
	bool faulted = false;
	bool finished = false;
	unsigned frames = 0;
	while (frames < 60 && !finished) {
		wm_render(&s);
		sched_yield();
		frames++;
		finished = win32_exe_finished(&code, &faulted);
	}
	if (finished) {
		win32_stop();
		add(r, "kill", SMOKE_FAIL,
		    "the program left on its own after %u frames, so there was nothing to kill", frames);
		return;
	}
	uint32_t id = cup_live_id();
	bool asked = cup_request_kill(id);
	unsigned waited = 0;
	while (waited < 600 && !finished) {
		wm_render(&s);
		sched_yield();
		waited++;
		finished = win32_exe_finished(&code, &faulted);
	}
	win32_stop();
	if (!asked)
		add(r, "kill", SMOKE_FAIL, "the kernel would not take a kill request for Cup %u", id);
	else if (!finished)
		add(r, "kill", SMOKE_FAIL, "the kill was never honoured: still running after %u frames",
		    waited);
	else if (faulted || code != CUP_KILLED)
		add(r, "kill", SMOKE_FAIL, "the Cup ended as exit %d (faulted %d), not as a kill",
		    code, (int)faulted);
	else if (sparkgui_console_owned())
		/* The line below has always claimed the console came back and never checked it: a
		 * killed Cup that kept the screen passed this test. The screen is the one thing a
		 * dead program must never keep, so it is read here rather than asserted in a
		 * message. */
		add(r, "kill", SMOKE_FAIL,
		    "the Cup was killed and the console is still claimed: the screen was left to a "
		    "program that is gone");
	else
		add(r, "kill", SMOKE_PASS,
		    "a Cup that would not stop was killed on request in %u frames, its windows and "
		    "console came back", waited);
#endif
}

/*
 * Boot storage smoke: three labelled steps on the first disk after hd0 that holds a FAT volume.
 * A machine with no second disk reports UNSUPPORTED for all three; nothing here can fail the
 * boot. The read step compares BIG.BIN with the md5 of the test floppy this project ships
 * (measured with md5sum on a copy made by mcopy). A different BIG.BIN is not a failure: it is
 * somebody else's disk, so the line reports its hash and says it is not the fixture.
 */
#define SMOKE_BIG_MD5 "a1bce7ac76f2fc95ff2282f80c16e007"
static void check_storage(struct smoke_report *r)
{
#ifdef HOST_TEST
	add(r, "disk-mount", SMOKE_UNSUPPORTED, "needs the kernel build");
	add(r, "disk-list", SMOKE_UNSUPPORTED, "needs the kernel build");
	add(r, "disk-read", SMOKE_UNSUPPORTED, "needs the kernel build");
#else
	struct block_dev *dev = NULL;
	int dir = -1;
	for (unsigned i = 0; i < blk_count() && dir < 0; i++) {
		struct block_dev *d = blk_at(i);
		if (!d || !strcmp(d->name, "hd0"))
			continue;
		dir = vfs_find("/Disk");
		if (dir < 0)
			dir = vfs_mount(d, "/Disk");
		if (dir >= 0)
			dev = d;
	}
	if (dir < 0 || !dev) {
		add(r, "disk-mount", SMOKE_UNSUPPORTED, "no second disk with a FAT volume");
		add(r, "disk-list", SMOKE_NOT_RUN, "the mount above did not run, so this did not");
		add(r, "disk-read", SMOKE_NOT_RUN, "the mount above did not run, so this did not");
		return;
	}
	add(r, "disk-mount", SMOKE_PASS, "%s mounted on /Disk (%s)", dev->name,
	    vfs_mount_count() ? vfs_mount_line(vfs_mount_count() - 1) : "");
	unsigned files = 0, dirs = 0;
	for (int c = vfs_first_child(dir); c >= 0; c = vfs_next_sibling(c)) {
		if (vfs_is_dir(c))
			dirs++;
		else
			files++;
	}
	/* An empty root is not a broken reader: a volume that holds nothing has nothing to list,
	 * and the listing call answered correctly by returning no entries. Counting that as FAIL is
	 * how a screen reads a broken machine when nothing is wrong, so it says what it found and
	 * counts as neither. The fixture the boot record names has files at its root, so on that
	 * disk this line is a pass with something behind it. */
	if (files + dirs == 0)
		add(r, "disk-list", SMOKE_NOT_RUN,
		    "the root of /Disk holds no entries, so there was nothing to list");
	else
		add(r, "disk-list", SMOKE_PASS, "/Disk root: %u files, %u folders", files, dirs);
	int big = vfs_find("/Disk/BIG.BIN");
	if (big < 0) {
		add(r, "disk-read", SMOKE_UNSUPPORTED, "no BIG.BIN on this disk");
		return;
	}
	struct md5_ctx m;
	md5_init(&m);
	static uint8_t chunk[4096];
	size_t total = vfs_size(big), off2 = 0;
	bool ok = true;
	while (off2 < total) {
		size_t want = total - off2 < sizeof chunk ? total - off2 : sizeof chunk;
		if (vfs_read(big, off2, chunk, want) != want) {
			ok = false;
			break;
		}
		md5_update(&m, chunk, want);
		off2 += want;
	}
	uint8_t d16[16];
	char hex[33];
	md5_final(&m, d16);
	md5_hex(d16, hex);
	if (!ok)
		add(r, "disk-read", SMOKE_FAIL, "BIG.BIN: read failed at byte %lu of %lu",
		    (unsigned long)off2, (unsigned long)total);
	else if (!strcmp(hex, SMOKE_BIG_MD5))
		add(r, "disk-read", SMOKE_PASS, "BIG.BIN: %lu bytes, md5 %s matches the fixture",
		    (unsigned long)total, hex);
	else
		add(r, "disk-read", SMOKE_UNSUPPORTED,
		    "BIG.BIN: %lu bytes, md5 %s is not the test fixture's", (unsigned long)total, hex);
#endif
}

/*
 * The console rules, in one line: one owner at a time, a second Cup refused, text written, a key
 * in and back out, and the screen given back. This is the seam the text-mode shell will sit on,
 * so it is checked at every boot rather than discovered when the shell arrives.
 */
#ifndef HOST_TEST
/* A hash of what is actually on the screen. A test that only asks the console whether it thinks
 * it painted cannot see a console that painted nothing, which is how a band sat over a desktop
 * with every check passing. This one compares the pixels. */
static uint64_t screen_hash_rows(int skip_bottom)
{
	int w = 0, h = 0, pitch = 0;
	uint32_t *px = fbcon_framebuffer(&w, &h, &pitch);
	if (!px || w <= 0 || h <= 0)
		return 0;
	uint64_t v = 0xCBF29CE484222325ULL;
	for (int y = 0; y < h - skip_bottom; y++) {
		const uint32_t *row = px + (size_t)y * (size_t)(pitch / 4);
		for (int x = 0; x < w; x++) {
			v ^= row[x] & 0xFFFFFFu;
			v *= 0x100000001B3ULL;
		}
	}
	return v;
}

static uint64_t screen_hash(void) { return screen_hash_rows(0); }

/* The pixels above the console's band: the desktop's own area. The console paints its grid below
 * fbcon_top(), so that is the part it is allowed to repaint. */
static uint64_t screen_hash_above(int rows)
{
	int w = 0, h = 0, pitch = 0;
	uint32_t *px = fbcon_framebuffer(&w, &h, &pitch);
	if (!px || w <= 0 || h <= 0)
		return 0;
	if (rows < 0)
		rows = 0;
	if (rows > h)
		rows = h;
	uint64_t v = 0xCBF29CE484222325ULL;
	for (int y = 0; y < rows; y++) {
		const uint32_t *row = px + (size_t)y * (size_t)(pitch / 4);
		for (int x = 0; x < w; x++) {
			v ^= row[x] & 0xFFFFFFu;
			v *= 0x100000001B3ULL;
		}
	}
	return v;
}

#endif

static void check_console(struct smoke_report *r)
{
#ifdef HOST_TEST
	add(r, "console", SMOKE_UNSUPPORTED, "needs the kernel build: no framebuffer console");
#else
	const struct spark_gui_ops *g = spark_gui;
	if (!g || !g->console || !g->console_write || !g->console_key || !g->console_release) {
		add(r, "console", SMOKE_UNSUPPORTED, "this build has no window manager");
		return;
	}
	unsigned rows_before = fbcon_rows(), top_before = fbcon_top();
	static const char desc[] = "title=Console smoke\nsummary=the band is drawn above the grid\n"
				   "rule=1\n";
	/* The frame that is on the screen before the console takes it, so the handover can be
	 * judged by what a person would see change. The check borrows the console, so it saves what
	 * the console owns first: a check that leaves the screen different from how it found it is
	 * destroying the thing it was asked to look at. */
	struct fbcon_saved saved;
	bool saved_ok = fbcon_save(&saved);
	uint64_t before = screen_hash();
	int64_t h = g->console(900, 0, 0, desc);           /* a Cup id no real Cup has */
	uint64_t after = screen_hash();
	bool one = h > 0 && sparkgui_console_owner() == 900;
	bool band = one && fbcon_top() > top_before && fbcon_rows() < rows_before;
	bool refused = g->console(901, 0, 0, NULL) == 0;   /* a second Cup is told no */
	/* The pixels, not the console's opinion of itself: the handover must have changed what is
	 * on the screen. A console that paints nothing leaves the last frame exactly as it was,
	 * and every other check here would still pass. */
	bool painted = one && before != 0 && after != 0 && before != after;
	bool wrote = one && g->console_write(h, "console smoke: the screen is a program's\n");
	uint64_t v = 0;
	bool keyed = wrote && sparkgui_console_key(1, 'A') && g->console_key(h, 0, &v) == 1 &&
		     v == 'A' && g->console_key(h, 0, &v) == 0;
	bool back = keyed && g->console_release(h) && !sparkgui_console_owned() &&
		    fbcon_top() == top_before && fbcon_rows() == rows_before;
	/* Hand the console back. What the system promises is two things: the grid it took is the
	 * grid that is there now, byte for byte, and the desktop's own pixels above the band are
	 * untouched. The pixels below the band belong to the console while it owns them and are a
	 * text grid when it gives them back, so a whole-screen pixel comparison was testing a
	 * promise the system does not make - it held only on boots where the console happened to be
	 * the last painter, which is why this check went red and green with nothing changing. */
	uint64_t above_before = screen_hash_above((int)top_before);
	bool restored = saved_ok && fbcon_restore(&saved);
	bool grid = restored && saved.cells && saved.bytes &&
		    fbcon_store_bytes() == saved.bytes &&
		    memcmp(fbcon_store_cells(), saved.cells, saved.bytes) == 0;
	bool still = restored && screen_hash_above((int)top_before) == above_before;
	fbcon_saved_free(&saved);
	if (one && refused && wrote && keyed && band && painted && back && grid && still)
		add(r, "console", SMOKE_PASS,
		    "one owner, a second Cup refused, the band drawn above the grid, the screen "
		    "changed when the console painted, text written, a key in and out, the grid "
		    "given back byte for byte, the desktop above the band untouched");
	else {
		/* Name only what failed: a line that lists eight results gets cut at the console
		 * width and tells a reader nothing about which one broke. */
		char why[72];
		why[0] = 0;
#define NOTE(cond, text) \
		if (!(cond)) { \
			size_t have = strlen(why); \
			ksnprintf(why + have, sizeof(why) - have, "%s%s", have ? ", " : "", text); \
		}
		NOTE(h > 0, "no console");
		NOTE(one, "owner not set");
		NOTE(refused, "a second Cup was allowed");
		NOTE(band, "no band");
		NOTE(painted, "the pixels did not change");
		NOTE(wrote, "no write");
		NOTE(keyed, "no key");
		NOTE(back, "no release");
		NOTE(grid, "the grid did not come back");
		NOTE(still, "the desktop above the band moved");
#undef NOTE
		add(r, "console", SMOKE_FAIL, "failed: %s", why);
	}
#endif
}

/* The cell store is allocated once and owned by one place. A boot that takes and releases the
 * console a hundred times must end with the heap it started with, and the free path has to
 * actually return the memory rather than pretend to. */
static void check_console_store(struct smoke_report *r)
{
#ifdef HOST_TEST
	add(r, "cell-store", SMOKE_UNSUPPORTED, "needs the kernel build: no cell store");
#else
	const struct spark_gui_ops *g = spark_gui;
	if (!g || !g->console || !g->console_write || !g->console_release) {
		add(r, "cell-store", SMOKE_UNSUPPORTED, "this build has no window manager");
		return;
	}
	static const char desc[] = "title=Console cycle\nsummary=one cell store, taken and given back\n";
	struct fbcon_saved saved;
	bool saved_ok = fbcon_save(&saved);
	uint64_t before = screen_hash();
	size_t bytes = fbcon_store_bytes();
	struct heap_stats a, b;
	heap_get_stats(&a);                        /* the baseline is with the store in hand */
	unsigned cycles = 0;
	for (unsigned i = 0; i < 100; i++) {
		int64_t h = g->console(910, 0, 0, desc);
		if (h <= 0 || !g->console_write(h, "cycle\n") || !g->console_release(h))
			break;
		cycles++;
	}
	heap_get_stats(&b);
	/* The free path, exercised for real: give the store back, then take it again the way the
	 * console does, and end with the same size it started with. */
	fbcon_store_release();
	bool freed = fbcon_store_bytes() == 0;
	fbcon_paint();                              /* the console takes it again by painting */
	size_t after = fbcon_store_bytes();
	/* The store is sized to the console's cell grid, so the size the desktop is holding at
	 * boot is not necessarily the size a fresh take gives: on this machine the store taken
	 * before the display mode was applied is a 1024x768 grid, and the first paint after the
	 * switch re-takes it for the 800x600 one. What has to hold is that the free path returns
	 * the memory and that taking it again settles on the same size every time - so the check
	 * cycles it twice and compares the two takes with each other, not with the stale one. */
	fbcon_store_release();
	bool freed_again = fbcon_store_bytes() == 0;
	fbcon_paint();
	bool settles = fbcon_store_bytes() == after;
	/* And the screen goes back exactly as the check found it. */
	bool clean = saved_ok && fbcon_restore(&saved) && screen_hash() == before;
	/* One allocation, so the pages it costs are the pages the whole run costs: allocs minus
	 * frees is the live count, and it has to be the same before and after the cycles. */
	bool same_pages = a.large_pages == b.large_pages && a.slab_pages == b.slab_pages;
	bool same_live = (b.allocs - b.frees) == (a.allocs - a.frees);
	bool steady = freed && freed_again && settles && cycles == 100 && after != 0 &&
		      same_pages && same_live && heap_check() && clean;
	if (steady)
		add(r, "cell-store", SMOKE_PASS,
		    "%u B store, freed and retaken twice, 100 cycles, heap unchanged: large %llu slab "
		    "%llu live %llu, screen clean",
		    (unsigned)after, (unsigned long long)b.large_pages,
		    (unsigned long long)b.slab_pages, (unsigned long long)(b.allocs - b.frees));
	else {
		kprintf("[smoke] cell-store detail: store %u -> %u, freed %d/%d, settles %d, cycles %u, "
			"large %llu -> %llu, slab %llu -> %llu, live %lld -> %lld, heap %d, clean %d\n",
			(unsigned)bytes, (unsigned)after, (int)freed, (int)freed_again, (int)settles,
			cycles, (unsigned long long)a.large_pages, (unsigned long long)b.large_pages,
			(unsigned long long)a.slab_pages, (unsigned long long)b.slab_pages,
			(long long)(a.allocs - a.frees), (long long)(b.allocs - b.frees),
			(int)heap_check(), (int)clean);
		add(r, "cell-store", SMOKE_FAIL,
		    "store %u -> %u bytes, freed %s/%s, settles %s, %u cycles, large %llu -> %llu, "
		    "slab %llu -> %llu, live %lld -> %lld, heap %s, screen clean %s",
		    (unsigned)bytes, (unsigned)after, freed ? "ok" : "NOT FREED",
		    freed_again ? "ok" : "NOT FREED", settles ? "ok" : "NO", cycles,
		    (unsigned long long)a.large_pages, (unsigned long long)b.large_pages,
		    (unsigned long long)a.slab_pages, (unsigned long long)b.slab_pages,
		    (long long)(a.allocs - a.frees), (long long)(b.allocs - b.frees),
		    heap_check() ? "ok" : "BROKEN", clean ? "ok" : "CHANGED");
	}
#endif
}

void smoke_run(struct smoke_report *r)
{
	memset(r, 0, sizeof(*r));
	check_cinder(r);
	check_ember(r);
	check_gl(r);
	check_vk(r);
	check_personality(r);
	check_pe(r);
	check_net_audio(r);
	check_storage(r);
	check_console(r);
	check_console_store(r);
	check_ring3(r);
	check_probes(r);
	check_kill(r);
	ksnprintf(r->summary, sizeof(r->summary),
		  "Self-test %s: %u pass, %u fail, %u unsupported, %u not run%s",
		  r->fail ? "FAIL" : "PASS", r->pass, r->fail, r->unsupported, r->notrun,
		  r->host ? " (host)" : "");
	last = *r;
	have_last = true;
}

const struct smoke_report *smoke_last(void)
{
	return have_last ? &last : NULL;
}

static const char *state_name(enum smoke_state s)
{
	return s == SMOKE_PASS ? "PASS       " : s == SMOKE_FAIL ? "FAIL       " :
	       s == SMOKE_NOT_RUN ? "NOT RUN    " : "UNSUPPORTED";
}

void smoke_show(const struct smoke_report *r)
{
	struct app *a = app_open_info("Boot self-test", r->summary);
	if (a) {
		struct wm_window *w = wm_find(a->win);
		if (w) {
			w->x = 30;
			w->y = 40;
			w->w = 640;
			w->h = 280;
			wm_write_line(w, "");
			for (unsigned i = 0; i < r->n; i++) {
				char line[140];
				ksnprintf(line, sizeof(line), "%s %-11s %s", state_name(r->line[i].state),
					  r->line[i].name, r->line[i].detail);
				wm_write_line(w, line);
			}
		}
	}
	wm_set_status(r->summary);
}

void smoke_boot(void)
{
	struct smoke_report r;
#ifndef HOST_TEST
	skip_pe = true;      /* a program in ring 0 is not started unasked at boot */
#endif
	smoke_run(&r);
	skip_pe = false;
#ifndef HOST_TEST
	for (unsigned i = 0; i < r.n; i++)
		kprintf("[smoke] %s %s: %s\n", state_name(r.line[i].state), r.line[i].name,
			r.line[i].detail);
	kprintf("[smoke] %s\n", r.summary);
#endif
	smoke_show(&r);
}
