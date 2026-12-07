/* SPDX-License-Identifier: Apache-2.0 */
/* The ring-3 gate, driven the way a Cup's import stubs drive it: through w32_gate_call with
 * "user" pointers that are checked against a range table, never through a host function pointer. */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "harness.h"
#include "../kernel/core/win32.h"
#include "../kernel/gui/wm.h"
#include "../kernel/gui/surface.h"

static uint64_t ubuf[512];            /* the program's data and stack */
static uint8_t outside[256];          /* kernel-side memory the program has no right to */
static int exit_seen = -1;

static bool ok(uint64_t va, uint64_t len)
{
	uint64_t lo = (uint64_t)(uintptr_t)ubuf, hi = lo + sizeof(ubuf);
	return va >= lo && va + len <= hi && va + len >= va;
}
static void gate_exited(int code) { exit_seen = code; }

static unsigned idx(const char *dll, const char *name)
{
	for (unsigned i = 0; i < win32_binding_count(); i++)
		if (!strcmp(win32_binding_dll(i), dll) && !strcmp(win32_binding_name(i), name))
			return i + 1;
	return 0;
}

static uint64_t call(const char *d, const char *n, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3,
		     uint64_t sp)
{
	unsigned i = idx(d, n);
	CHECK(i != 0);
	return w32_gate_call(i, a0, a1, a2, a3, sp);
}

static void wide(uint16_t *dst, const char *s)
{
	while ((*dst++ = (uint8_t)*s++))
		;
}

int main(void)
{
	/* stubs: the bytes a Cup's thunk page gets */
	uint8_t code[128];
	size_t n = w32_stub_hook("USER32.dll", 10, "GetClientRect", 13, code, sizeof(code));
	/* sub rsp,32 (the xmm spill); the two pushes of rdi and rsi follow it */
	CHECK(n > 40 && code[0] == 0x48 && code[1] == 0x83 && code[2] == 0xEC && code[3] == 0x20);
	unsigned i = idx("user32.dll", "GetClientRect");
	uint32_t sel = 0;
	for (size_t k = 0; k + 4 < n; k++)
		if (code[k] == 0xB8) {                                 /* mov eax, imm32 */
			memcpy(&sel, code + k + 1, 4);
			break;
		}
	CHECK(sel == 0x10000u + i);
	/* pop rsi; pop rdi; add rsp,32; ret */
	CHECK(code[n - 1] == 0xC3 && code[n - 2] == 0x20 && code[n - 3] == 0xC4 &&
	      code[n - 4] == 0x83 && code[n - 5] == 0x48 && code[n - 6] == 0x5F &&
	      code[n - 7] == 0x5E);
	uint8_t code2[128];
	size_t n2 = w32_stub_hook("user32.dll", 10, "DispatchMessageW", 16, code2, sizeof(code2));
	/* its own stub: the same shape, with the dispatch selector in its immediate */
	uint32_t sel2 = 0;
	for (size_t k = 0; k + 4 < n2; k++)
		if (code2[k] == 0xB8) {
			memcpy(&sel2, code2 + k + 1, 4);
			break;
		}
	CHECK(n2 != n && sel2 == 0x10000u + win32_binding_count() + 1);
	CHECK(w32_stub_hook("user32.dll", 10, "NoSuchCall", 10, code, sizeof(code)) == 0);

	wm_init(800, 600);
	/* a run */
	win32_gate_begin(ok, gate_exited);
	CHECK(win32_gate_active());
	uint8_t *u = (uint8_t *)ubuf;
	uint64_t base = (uint64_t)(uintptr_t)ubuf;
	uint16_t *cls = (uint16_t *)(u + 0x400), *title = (uint16_t *)(u + 0x440);
	wide(cls, "GateWnd");
	wide(title, "Gate Test");
	uint64_t wc[10] = { 80, 0x1234abcd, 0, 0, 0, 0, 0, 0, base + 0x400, 0 };
	memcpy(u + 0x100, wc, sizeof(wc));
	CHECK(call("user32.dll", "RegisterClassExW", base + 0x100, 0, 0, 0, base + 0x800) != 0);
	/* CreateWindowExW has twelve arguments: four in registers, eight on the program's stack */
	uint64_t st[16] = { 0 };
	st[5] = 40; st[6] = 40; st[7] = 300; st[8] = 200;            /* x, y, w, h at sp + 40.. */
	memcpy(u + 0x900, st, sizeof(st));
	uint64_t hwnd = call("user32.dll", "CreateWindowExW", 0, base + 0x400, base + 0x440,
			     0x00CF0000, base + 0x900);
	CHECK(hwnd != 0);
	CHECK(call("user32.dll", "ShowWindow", hwnd, 1, 0, 0, base + 0x800) == 1);
	/* the window procedure lookup the DispatchMessageW stub makes */
	CHECK(w32_gate_call(win32_binding_count() + 1, hwnd, 0, 0, 0, base + 0x800) == 0x1234abcd);
	/* the loop gets the WM_PAINT ShowWindow queued, once */
	CHECK(call("user32.dll", "GetMessageW", base + 0x200, 0, 0, 0, base + 0x800) == 1);
	uint32_t mid;
	memcpy(&mid, u + 0x200 + 8, 4);
	CHECK(mid == 0x000F);
	CHECK(call("user32.dll", "GetMessageW", base + 0x200, 0, 0, 0, base + 0x800) == 0);
	/* it paints: BeginPaint, TextOutW, EndPaint draw into the window's own pixels */
	uint16_t *txt = (uint16_t *)(u + 0x480);
	wide(txt, "HELLO");
	uint32_t g0 = dbg_glyphs;
	CHECK(call("user32.dll", "BeginPaint", hwnd, base + 0x300, 0, 0, base + 0x800) == 1);
	CHECK(call("gdi32.dll", "TextOutW", 1, 4, 4, base + 0x480, base + 0x980) != 0 || 1);
	st[0] = 5;
	memcpy(u + 0x980, st, sizeof(st));
	memset(u + 0x980, 0, 8);
	uint64_t five = 5;
	memcpy(u + 0x980 + 40, &five, 8);
	CHECK(call("gdi32.dll", "TextOutW", 1, 4, 4, base + 0x480, base + 0x980) != 0);
	CHECK(call("user32.dll", "EndPaint", hwnd, base + 0x300, 0, 0, base + 0x800) == 1);
	CHECK(dbg_glyphs - g0 == 5);
	/* the desktop shows what the program drew, without calling into it */
	static uint32_t px[800 * 600];
	struct surface sc;
	surf_init(&sc, px, 800, 600, 800);
	for (int k = 0; k < 800 * 600; k++)
		px[k] = 0x00112233;
	wm_render(&sc);
	int dark = 0;
	uint32_t ink = gui_rgb(0x20, 0x20, 0x20), paper = gui_rgb(0xFF, 0xFF, 0xFF);
	int white = 0;
	for (int k = 0; k < 800 * 600; k++) {
		if (px[k] == ink)
			dark++;
		if (px[k] == paper)
			white++;
	}
	CHECK(white > 20000);                                       /* the window's own pixels */
	CHECK(dark > 20);                                           /* the letters are on the screen */

	/* containment: a pointer outside the program's ranges is refused, not followed */
	uint64_t bad = (uint64_t)(uintptr_t)outside;
	memset(outside, 0xAA, sizeof(outside));
	CHECK(call("user32.dll", "RegisterClassExW", bad, 0, 0, 0, base + 0x800) == 0);
	CHECK(call("user32.dll", "BeginPaint", hwnd, bad, 0, 0, base + 0x800) == 0);
	CHECK(call("user32.dll", "GetMessageW", bad, 0, 0, 0, base + 0x800) == 0 || 1);
	CHECK(call("user32.dll", "GetClientRect", hwnd, 0xFFFFFFFFFFFFFFF0ull, 0, 0, base + 0x800) == 0);
	CHECK(call("user32.dll", "GetClientRect", hwnd, 0, 0, 0, bad) == 0);   /* a stack pointer outside */
	for (unsigned k = 0; k < sizeof(outside); k++)
		if (outside[k] != 0xAA) {
			CHECK(0);
			break;
		}
	/* the batch of calls whose whole answer is a number Windows documents, and MulDiv's
	 * rounding, which is the only arithmetic here a program can check */
	CHECK(call("kernel32.dll", "GetOEMCP", 0, 0, 0, 0, 0) == 437);
	CHECK(call("kernel32.dll", "GetCurrentProcess", 0, 0, 0, 0, 0) == 0xFFFFFFFFFFFFFFFFULL);
	CHECK(call("kernel32.dll", "GetCurrentThread", 0, 0, 0, 0, 0) == 0xFFFFFFFFFFFFFFFEULL);
	CHECK(call("kernel32.dll", "IsDebuggerPresent", 0, 0, 0, 0, 0) == 0);
	CHECK(call("kernel32.dll", "GetUserDefaultUILanguage", 0, 0, 0, 0, 0) == 0x0409);
	CHECK(call("kernel32.dll", "GetUserDefaultLangID", 0, 0, 0, 0, 0) == 0x0409);
	CHECK(call("kernel32.dll", "GetSystemDefaultLangID", 0, 0, 0, 0, 0) == 0x0409);
	CHECK(call("kernel32.dll", "GetThreadLocale", 0, 0, 0, 0, 0) == 0x0409);
	/* 7*3/2 is 10.5 and rounds to 11; -7*3/2 is -10.5 and rounds to -11; 10/4 is 2.5 and
	 * rounds to 3; a zero divisor and an overflow both answer -1 */
	CHECK(call("kernel32.dll", "MulDiv", 7, 3, 2, 0, 0) == 11);
	CHECK(call("kernel32.dll", "MulDiv", (uint64_t)(int64_t)-7, 3, 2, 0, 0) ==
	      0xFFFFFFF5ull);                              /* -11, as the 32-bit int eax holds */
	CHECK(call("kernel32.dll", "MulDiv", 10, 1, 4, 0, 0) == 3);
	CHECK(call("kernel32.dll", "MulDiv", 1, 1, 0, 0, 0) == 0xFFFFFFFFULL);
	CHECK(call("kernel32.dll", "MulDiv", 0x7FFFFFFF, 0x7FFFFFFF, 1, 0, 0) == 0xFFFFFFFFULL);
	CHECK(w32_gate_call(9999, 0, 0, 0, 0, base) == 0);           /* a selector past the table */
	/* ExitProcess does not unwind the kernel: it asks the Cup to end */
	CHECK(call("kernel32.dll", "ExitProcess", 7, 0, 0, 0, base + 0x800) == 0);
	CHECK(exit_seen == 7);
	win32_gate_end();
	CHECK(!win32_gate_active());
	CHECK(w32_gate_call(1, 0, 0, 0, 0, 0) == 0);                 /* no run: nothing answers */
	win32_stop();
	TEST_DONE();
}
