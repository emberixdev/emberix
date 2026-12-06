/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The Spark dispatch: the place where a number from a Cup becomes work.
 *
 * Two selectors arrive here from syscall_entry:
 *
 *   rax = Spark call number            the app asked Emberix directly
 *   rax = bit 63 set, rdi = name       the app asked in a foreign vocabulary ("CreateFileW")
 *
 * The second form is the interesting one: the name is looked up in the Cup's API map, which
 * answers Deny, Route or Synthesize exactly as the manifesto describes, and a Route becomes
 * one Spark call with a number already resolved at compile time. Nothing is interpreted at
 * run time, and an unknown name is a denial rather than a guess.
 *
 * Every call checks the Cup's capability bitmap first, so a Shape cannot grant what the Cup
 * was not given.
 */
#include <kernel.h>
#include <emberix/spark.h>
#include "../route/route.h"
#include "../route/apimap.h"
#include "../time/eclock.h"
#include "../time/etime.h"
#include "cup.h"
#include "ntver.h"
#include "sched.h"
#include <emberix/spark_gui.h>

#define API_SELECTOR_BIT   (1ULL << 63)
/* A generated import thunk asks for a stand-in by name: rax = bit 62 | length, rdi = name. */
#define SYNTH_SELECTOR_BIT (1ULL << 62)
#define WRITE_MAX 256

/* The GUI fills this in at start-up (sparkgui_install). It lives here, in the consumer, so a
 * build with no window manager simply leaves it NULL and every gui.* call says UNSUPPORTED. */
const struct spark_gui_ops *spark_gui;

struct spark_ret {
	int64_t v0;
	uint64_t v1;
};

static struct spark_ret ret(int64_t v0, uint64_t v1)
{
	struct spark_ret r = { v0, v1 };
	return r;
}

static struct spark_ret do_sys_write(struct cup *c, uint64_t ptr, uint64_t len)
{
	char buf[WRITE_MAX];
	if (len == 0 || len > sizeof(buf))
		return ret(SPARK_E_TOO_LARGE, 0);
	if (!cup_copy_in(c, buf, ptr, len))
		return ret(SPARK_E_PROHIBITED, 0);
	for (size_t i = 0; i < len; i++)
		console_putc(buf[i]);
	return ret((int64_t)len, 0);
}

static struct spark_ret do_route_decide(struct cup *c, uint64_t path_ptr, uint64_t path_len,
					uint64_t access, uint64_t out_ptr)
{
	char raw[PATH_MAX_LEN + 1], np[PATH_MAX_LEN + 1], tgt[PATH_MAX_LEN + 8];
	if (path_len == 0 || path_len > PATH_MAX_LEN)
		return ret(SPARK_E_INVALID, 0);
	if (!cup_copy_in(c, raw, path_ptr, path_len))
		return ret(SPARK_E_PROHIBITED, 0);
	raw[path_len] = '\0';
	size_t n = 0;
	bool backslash = false;
	for (size_t i = 0; i < path_len; i++)
		if (raw[i] == '\\')
			backslash = true;          /* a path written with backslashes is a Windows-style path */
	if (path_normalize(raw, path_len, backslash, np, sizeof(np), &n) != PATH_OK)
		return ret(SPARK_E_INVALID, 0);
	if (!c->routes)
		return ret(SPARK_E_PROHIBITED, 0);
	struct route_result r;
	if (!route_lookup(c->routes, np, n, (unsigned)access, &r, tgt, sizeof(tgt)))
		return ret(SPARK_E_PROHIBITED, 0);
	if (r.target_len && out_ptr && !cup_copy_out(c, out_ptr, tgt, r.target_len))
		return ret(SPARK_E_PROHIBITED, 0);
	return ret((int64_t)r.action, r.target_len);
}

/* There is no filesystem yet. The Shape's answer is real; the open itself is not, and the
 * call says so with UNSUPPORTED instead of pretending to succeed. */
static struct spark_ret do_file_open(struct cup *c, uint64_t path_ptr, uint64_t path_len)
{
	struct spark_ret d = do_route_decide(c, path_ptr, path_len, ACCESS_READ, 0);
	if (d.v0 < 0)
		return d;
	if (d.v0 == ROUTE_DENY)
		return ret(SPARK_E_PROHIBITED, 0);
	return ret(SPARK_E_UNSUPPORTED, 0);
}

/* Stand-ins that exist only inside the cup: values the personality answers with, so no
 * process, no registry and no window manager has to exist for a program to ask about itself. */
static struct spark_ret do_synthesize(struct cup *c, const char *name, size_t len)
{
	if (len == 9 && !memcmp(name, "cup-clock", 9))          /* GetTickCount64: ms since boot */
		return ret(0, eclock_monotonic_ns() / 1000000ULL);
	if (len == 7 && !memcmp(name, "cup-env", 7))            /* an empty environment for now */
		return ret(SPARK_E_NOT_FOUND, 0);
	if (len == 6 && !memcmp(name, "cup-id", 6))             /* GetCurrentProcessId */
		return ret(c ? (int64_t)c->id : 0, 0);
	if (len == 9 && !memcmp(name, "cup-image", 9))          /* GetModuleHandleW(NULL) */
		return ret(c ? (int64_t)c->entry : 0, 0);
	if (len == 14 && !memcmp(name, "cup-last-error", 14))   /* GetLastError */
		return ret(0, 0);
	if (len == 11 && !memcmp(name, "cup-console", 11))      /* GetConsoleMode */
		return ret(1, 0);
	if (len == 19 && !memcmp(name, "personality-metrics", 19))
		return ret(0, 0);
	if (len == 14 && !memcmp(name, "personality-dc", 14))
		return ret(0, 0);
	if (len == 19 && !memcmp(name, "personality-message", 19))  /* MessageBoxW: IDOK */
		return ret(1, 0);
	if (len == 10 && !memcmp(name, "nt-version", 10))       /* GetVersionEx: the packed form */
		return ret((int64_t)ntv_packed(), 0);
	if (len == 8 && !memcmp(name, "nt-major", 8))
		return ret((int64_t)ntv_current()->major, 0);
	if (len == 8 && !memcmp(name, "nt-minor", 8))
		return ret((int64_t)ntv_current()->minor, 0);
	if (len == 8 && !memcmp(name, "nt-build", 8))
		return ret((int64_t)ntv_current()->build, 0);
	return ret(SPARK_E_UNSUPPORTED, 0);
}

struct spark_ret spark_dispatch(struct cup *c, unsigned id, uint64_t a0, uint64_t a1, uint64_t a2,
				uint64_t a3, uint64_t a4)
{
	const struct spark_call *call = spark_call_by_id(id);
	if (!call || !c)
		return ret(SPARK_E_INVALID, 0);
	if (!cup_has_cap(c, call->cap)) {
		c->denied++;
		return ret(SPARK_E_PROHIBITED, 0);
	}
	switch (id) {
	case SPARK_SYS_WRITE:
		return do_sys_write(c, a0, a1);
	case SPARK_CUP_SELF:
		return ret((int64_t)c->id, 0);
	case SPARK_CUP_EXIT:
		cup_exit((int64_t)a0);
		break;
	case SPARK_TIME_NOW: {
		struct etime t;
		if (!eclock_now(&t))
			return ret(SPARK_E_UNSUPPORTED, 0);
		return ret(t.sec, t.nsec);
	}
	case SPARK_TIME_MONO:
		return ret(0, eclock_monotonic_ns());
	case SPARK_ROUTE_DECIDE:
		return do_route_decide(c, a0, a1, a2, a3);
	case SPARK_FILE_OPEN:
		return do_file_open(c, a0, a1);
	case SPARK_GUI_WINDOW: {
		char title[64];
		if (!spark_gui)
			return ret(SPARK_E_UNSUPPORTED, 0);
		if (a1 == 0 || a1 > sizeof(title) - 1 || !cup_copy_in(c, title, a0, a1))
			return ret(SPARK_E_INVALID, 0);
		title[a1] = '\0';
		int64_t win = spark_gui->open(c->id, title, (int64_t)a2, (int64_t)a3);
		if (win <= 0)
			return ret(SPARK_E_NO_MEMORY, 0);
		return ret(win, 0);
	}
	case SPARK_GUI_CLOSE:
		if (!spark_gui)
			return ret(SPARK_E_UNSUPPORTED, 0);
		return ret(spark_gui->close((int64_t)a0) ? SPARK_E_OK : SPARK_E_BAD_HANDLE, 0);
	case SPARK_GUI_CLEAR:
		if (!spark_gui)
			return ret(SPARK_E_UNSUPPORTED, 0);
		return ret(spark_gui->clear((int64_t)a0) ? SPARK_E_OK : SPARK_E_BAD_HANDLE, 0);
	case SPARK_GUI_RECT:
		if (!spark_gui)
			return ret(SPARK_E_UNSUPPORTED, 0);
		return ret(spark_gui->rect((int64_t)a0, (int64_t)a1, (int64_t)a2, (int64_t)a3,
					   (int64_t)a4) ? SPARK_E_OK : SPARK_E_BAD_HANDLE, 0);
	case SPARK_GUI_COLOUR:
		if (!spark_gui)
			return ret(SPARK_E_UNSUPPORTED, 0);
		return ret(spark_gui->colour((int64_t)a0, (uint32_t)a1) ? SPARK_E_OK
									: SPARK_E_BAD_HANDLE, 0);
	case SPARK_GUI_TEXT: {
		char text[48];
		if (!spark_gui)
			return ret(SPARK_E_UNSUPPORTED, 0);
		if (a4 == 0 || a4 > sizeof(text) - 1 || !cup_copy_in(c, text, a3, a4))
			return ret(SPARK_E_INVALID, 0);
		text[a4] = '\0';
		return ret(spark_gui->text((int64_t)a0, (int64_t)a1, (int64_t)a2, text)
				   ? SPARK_E_OK : SPARK_E_BAD_HANDLE, 0);
	}
	case SPARK_GUI_EVENT: {
		uint64_t value = 0;
		if (!spark_gui)
			return ret(SPARK_E_UNSUPPORTED, 0);
		int64_t kind = spark_gui->event((int64_t)a0, (int64_t)a1, &value);
		if (kind < 0)
			return ret(SPARK_E_BAD_HANDLE, 0);
		return ret(kind, value);
	}
	case SPARK_GUI_CONSOLE: {
		if (!spark_gui || !spark_gui->console)
			return ret(SPARK_E_UNSUPPORTED, 0);
		int64_t h = spark_gui->console(c->id, (int64_t)a0, (int64_t)a1);
		/* another Cup has it: that is policy, not a failure to allocate */
		return h > 0 ? ret(h, 0) : ret(SPARK_E_PROHIBITED, 0);
	}
	case SPARK_CON_WRITE: {
		char text[256];
		if (!spark_gui || !spark_gui->console_write)
			return ret(SPARK_E_UNSUPPORTED, 0);
		if (a2 == 0 || a2 > sizeof(text) - 1 || !cup_copy_in(c, text, a1, a2))
			return ret(SPARK_E_INVALID, 0);
		text[a2] = '\0';
		return ret(spark_gui->console_write((int64_t)a0, text) ? (int64_t)a2
								       : SPARK_E_BAD_HANDLE, 0);
	}
	case SPARK_CON_KEY: {
		uint64_t value = 0;
		if (!spark_gui || !spark_gui->console_key)
			return ret(SPARK_E_UNSUPPORTED, 0);
		int64_t kind = spark_gui->console_key((int64_t)a0, (int64_t)a1, &value);
		if (kind < 0)
			return ret(SPARK_E_BAD_HANDLE, 0);
		return ret(kind, value);
	}
	case SPARK_CON_RELEASE:
		if (!spark_gui || !spark_gui->console_release)
			return ret(SPARK_E_UNSUPPORTED, 0);
		return ret(spark_gui->console_release((int64_t)a0) ? SPARK_E_OK
								  : SPARK_E_BAD_HANDLE, 0);
	case SPARK_SYS_INFO:
		switch (a0) {
		case 0: return ret(0, eclock_monotonic_ns() / 1000000ULL);
		case 1: return ret((int64_t)SPARK_CALL_COUNT, 0);
		case 2: return ret((int64_t)c->id, 0);
		default: return ret(SPARK_E_INVALID, 0);
		}
	default:
		/* In the table, but not implemented in this build: say so plainly. */
		return ret(SPARK_E_UNSUPPORTED, 0);
	}
	return ret(SPARK_E_INVALID, 0);
}

/* The Win32 gate (core/win32.c). Weak, so a build without the personality links without it. */
extern uint64_t w32_gate_call(unsigned sel, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3,
			      uint64_t sp) __attribute__((weak));
extern bool win32_gate_active(void) __attribute__((weak));

struct spark_ret syscall_dispatch(uint64_t sel, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3,
				  uint64_t a4)
{
	struct cup *c = cup_current();
	if (!c)
		return ret(SPARK_E_INVALID, 0);
	c->calls++;

	if (sel & SYNTH_SELECTOR_BIT) {
		/* an import thunk asking for a named stand-in */
		char prov[40];
		size_t len = (size_t)(sel & 0x3F);
		if (len == 0 || len > sizeof(prov) - 1 || a0 == 0 || !cup_copy_in(c, prov, a0, len))
			return ret(SPARK_E_PROHIBITED, 0);
		prov[len] = '\0';
		c->synthesized++;
		return do_synthesize(c, prov, len);
	}
	if (sel & API_SELECTOR_BIT) {
		char name[96];
		if (a1 == 0 || a1 > 95 || !cup_copy_in(c, name, a0, a1))
			return ret(SPARK_E_PROHIBITED, 0);
		struct apimap_result r;
		if (!c->api || !apimap_resolve(c->api, name, (size_t)a1, &r)) {
			c->denied++;
			return ret(SPARK_E_PROHIBITED, 0);
		}
		switch (r.action) {
		case APIMAP_DENY:
			c->denied++;
			return ret(SPARK_E_PROHIBITED, 0);
		case APIMAP_SYNTH:
			c->synthesized++;
			return do_synthesize(c, r.detail, r.detail_len);
		default: {
			if (!r.spark)
				return ret(SPARK_E_INVALID, 0);
			c->routed++;
			unsigned id = (unsigned)(r.spark - spark_calls) + 1;
			return spark_dispatch(c, id, a2, a3, a4, 0, 0);
		}
		}
	}
	if (sel >= 0x10000u && sel < 0x11000u) {
		/* a Win32 import stub: only a Cup the Win32 gate started may use it */
		if (!w32_gate_call || !win32_gate_active || !win32_gate_active())
			return ret(SPARK_E_PROHIBITED, 0);
		return ret((int64_t)w32_gate_call((unsigned)(sel - 0x10000u), a0, a1, a2, a3, a4), 0);
	}
	return spark_dispatch(c, (unsigned)sel, a0, a1, a2, a3, a4);
}
