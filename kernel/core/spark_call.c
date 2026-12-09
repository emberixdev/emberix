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
#include "../mm/vmm.h"
#include "../arch/x86_64/cpu.h"
#include <emberix/spark.h>
#include "../route/route.h"
#include "../route/apimap.h"
#include "../time/eclock.h"
#include "../time/etime.h"
#include "cup.h"
#include "ntver.h"
#include "reg.h"
#include "spark_file.h"
#include "sched.h"
#include <emberix/spark_gui.h>
#include "../arch/x86_64/cpu.h"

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

/* A path, copied in from the Cup into kernel memory: the tree is never handed a pointer the Cup
 * could still be holding a way to change. */
static bool file_path_in(struct cup *c, char *path, uint64_t ptr, uint64_t len)
{
	if (len == 0 || len >= SPARK_FILE_PATH_MAX || !cup_copy_in(c, path, ptr, len))
		return false;
	path[len] = '\0';
	return true;
}

/* The file calls run on the tree (spark_file.c). The Shape still answers first, on the path, with
 * the access the open asks for: a write open is not a read open with a different number. */
static struct spark_ret do_file_open(struct cup *c, uint64_t path_ptr, uint64_t path_len,
				     uint64_t mode)
{
	char path[SPARK_FILE_PATH_MAX];
	if (!file_path_in(c, path, path_ptr, path_len))
		return ret(SPARK_E_INVALID, 0);
	struct spark_ret d = do_route_decide(c, path_ptr, path_len,
					     (mode & SPARK_OPEN_WRITE) ? ACCESS_WRITE : ACCESS_READ, 0);
	if (d.v0 < 0)
		return d;
	if (d.v0 == ROUTE_DENY)
		return ret(SPARK_E_PROHIBITED, 0);
	return ret(spark_file_open(c->id, path, (unsigned)mode), 0);
}

/* A read or a write moves the bytes through a kernel buffer a block at a time, so a program cannot
 * hand the tree a pointer it does not own, and a call that wants a megabyte does not need a
 * megabyte of kernel stack. */
static struct spark_ret do_file_read(struct cup *c, int h, uint64_t buf, uint64_t want,
				     uint64_t got_ptr)
{
	uint8_t tmp[256];
	uint64_t done = 0;
	while (done < want) {
		size_t n = (size_t)(want - done);
		if (n > sizeof tmp)
			n = sizeof tmp;
		int64_t got = spark_file_read(c->id, h, tmp, n);
		if (got < 0)
			return ret(got, 0);
		if (got == 0)
			break;
		if (!cup_copy_out(c, buf + done, tmp, (size_t)got))
			return ret(SPARK_E_PROHIBITED, 0);
		done += (uint64_t)got;
		if ((size_t)got < n)
			break;
	}
	if (got_ptr && !cup_copy_out(c, got_ptr, &done, sizeof done))
		return ret(SPARK_E_PROHIBITED, 0);
	return ret((int64_t)done, 0);
}

static struct spark_ret do_file_write(struct cup *c, int h, uint64_t buf, uint64_t len,
				      uint64_t done_ptr)
{
	uint8_t tmp[256];
	uint64_t done = 0;
	while (done < len) {
		size_t n = (size_t)(len - done);
		if (n > sizeof tmp)
			n = sizeof tmp;
		if (!cup_copy_in(c, tmp, buf + done, n))
			return ret(SPARK_E_PROHIBITED, 0);
		int64_t put = spark_file_write(c->id, h, tmp, n);
		if (put < 0)
			return ret(put, 0);
		done += (uint64_t)put;
		if ((size_t)put < n)
			break;             /* the volume is full: the count says how much landed */
	}
	if (done_ptr && !cup_copy_out(c, done_ptr, &done, sizeof done))
		return ret(SPARK_E_PROHIBITED, 0);
	return ret((int64_t)done, 0);
}

/* ---- the console, as a Windows program sees it ---- */
/*
 * A program that owns the screen asks for it the Windows way: AllocConsole, then WriteConsoleW
 * and ReadConsoleInputW, then FreeConsole. Those are not the shape of the console's own Spark
 * calls - Win32 hands text over as UTF-16 and wants a count written back, and it reads
 * INPUT_RECORDs - so each name gets a provider here that does the conversion in the kernel. The
 * program sees the Windows contract; the console stays one thing with one owner.
 */
#define CON_UNITS 128                     /* UTF-16 units copied out of the Cup at a time */
#define CON_BYTES 512                     /* their worst-case UTF-8, plus the NUL */
#define INPUT_RECORD_SIZE 20              /* KEY_EVENT record on x64: 4 + 16 */

/* The GUI's console owner, or 0. Weak: a host build of this file has no window manager. */
extern unsigned sparkgui_console_owner(void) __attribute__((weak));
/* The window manager's half of a setting: it reads the same store and puts the bar where the
 * store says. Weak for the same reason - a build with no window manager has nothing to apply. */
extern void wm_apply_registry(void) __attribute__((weak));
/* And its other half: the store in memory is not the store on the disk. A value a program
 * writes is a value the next boot has to find, so the write goes out to the hive the same way
 * the shell's own writes do. Weak for the same reason. */
extern void wm_save_registry(void) __attribute__((weak));

static bool prov_is(const char *name, size_t len, const char *want, size_t want_len)
{
	return len == want_len && memcmp(name, want, len) == 0;
}

/* UTF-16LE to UTF-8. An unpaired surrogate becomes '?': a program that hands over broken text
 * gets a replacement character, not a kernel fault. */
static size_t u16_to_utf8(const uint16_t *w, size_t n, char *out)
{
	size_t o = 0;
	for (size_t i = 0; i < n; i++) {
		uint32_t cp = w[i];
		if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < n &&
		    w[i + 1] >= 0xDC00 && w[i + 1] <= 0xDFFF) {
			cp = 0x10000u + ((cp - 0xD800u) << 10) + (w[i + 1] - 0xDC00u);
			i++;
		} else if (cp >= 0xD800 && cp <= 0xDFFF) {
			cp = '?';
		}
		if (cp < 0x80) {
			out[o++] = (char)cp;
		} else if (cp < 0x800) {
			out[o++] = (char)(0xC0 | (cp >> 6));
			out[o++] = (char)(0x80 | (cp & 0x3F));
		} else if (cp < 0x10000) {
			out[o++] = (char)(0xE0 | (cp >> 12));
			out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
			out[o++] = (char)(0x80 | (cp & 0x3F));
		} else {
			out[o++] = (char)(0xF0 | (cp >> 18));
			out[o++] = (char)(0x80 | ((cp >> 12) & 0x3F));
			out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
			out[o++] = (char)(0x80 | (cp & 0x3F));
		}
	}
	out[o] = '\0';
	return o;
}

/* The virtual-key code for an ordinary character, the way a console program expects one:
 * letters are their uppercase code, digits and space are themselves, anything else has none. */
static uint16_t vk_for_char(char ch)
{
	if (ch >= 'a' && ch <= 'z')
		return (uint16_t)(ch - 'a' + 'A');
	if (ch >= 'A' && ch <= 'Z')
		return (uint16_t)ch;
	if (ch >= '0' && ch <= '9')
		return (uint16_t)ch;
	if (ch == ' ')
		return 0x20;
	return 0;
}

/* A special key, as enum kbd_special (kernel/gui/kbd.h) and as a Windows virtual key. */
static uint16_t vk_for_special(uint32_t k)
{
	switch (k) {
	case 1: return 0x0D;              /* KBD_ENTER */
	case 2: return 0x08;              /* KBD_BACKSPACE */
	case 3: return 0x09;              /* KBD_TAB */
	case 4: return 0x1B;              /* KBD_ESC */
	case 5: return 0x20;              /* KBD_SPACE */
	case 6: return 0x26;              /* KBD_UP */
	case 7: return 0x28;              /* KBD_DOWN */
	case 8: return 0x25;              /* KBD_LEFT */
	case 9: return 0x27;              /* KBD_RIGHT */
	case 10: return 0x24;             /* KBD_HOME */
	case 11: return 0x23;             /* KBD_END */
	case 12: return 0x2E;             /* KBD_DELETE */
	case 13: return 0x21;             /* KBD_PAGEUP */
	case 14: return 0x22;             /* KBD_PAGEDOWN */
	case 15: return 0x5B;             /* KBD_SUPER: the left Windows key */
	case 16: return 0x70;             /* KBD_F1 */
	case 17: return 0x71;
	case 18: return 0x72;
	case 19: return 0x73;
	case 20: return 0x74;
	case 21: return 0x75;
	case 22: return 0x76;
	case 23: return 0x77;
	case 24: return 0x78;
	case 25: return 0x79;             /* KBD_F10 */
	case 26: return 0x7A;
	case 27: return 0x7B;             /* KBD_F12 */
	default: return 0;
	}
}

/* The character a special key also carries, as a console key event does. */
static uint16_t char_for_special(uint32_t k)
{
	switch (k) {
	case 1: return 0x0D;              /* Enter */
	case 2: return 0x08;              /* Backspace */
	case 3: return 0x09;              /* Tab */
	case 4: return 0x1B;              /* Esc */
	case 5: return 0x20;              /* Space */
	default: return 0;
	}
}

/* AllocConsole: the console's one handle, or 0 when another Cup already owns the screen. */
static struct spark_ret do_con_alloc(struct cup *c)
{
	if (!spark_gui || !spark_gui->console)
		return ret(SPARK_E_UNSUPPORTED, 0);
	return ret(spark_gui->console(c->id, 0, 0, NULL) > 0 ? 1 : 0, 0);
}

/* GetStdHandle(kind): the console has one handle for in and out, and it is 1. */
static struct spark_ret do_con_handle(struct cup *c)
{
	if (!spark_gui || !spark_gui->console)
		return ret(SPARK_E_UNSUPPORTED, 0);
	if (!sparkgui_console_owner || sparkgui_console_owner() != c->id)
		return ret(0, 0);            /* no console, or not this Cup's: the handle is NULL */
	return ret(1, 0);
}

/* WriteConsoleW(handle, text, chars, &written, reserved). The text is UTF-16 in the Cup; it
 * goes out as bytes, in pieces, because the console takes a bounded string per call. */
static struct spark_ret do_con_write(struct cup *c, uint64_t h, uint64_t buf, uint64_t chars,
				     uint64_t written_ptr)
{
	uint16_t w[CON_UNITS];
	char out[CON_BYTES];
	uint64_t done = 0;
	uint32_t wrote = 0;
	if (!spark_gui || !spark_gui->console_write)
		return ret(SPARK_E_UNSUPPORTED, 0);
	if (h != 1 || chars == 0 || chars > (1ULL << 20))
		return ret(SPARK_E_INVALID, 0);
	if (sparkgui_console_owner && sparkgui_console_owner() != c->id)
		return ret(SPARK_E_PROHIBITED, 0);    /* someone else's screen is not this Cup's to write on */
	while (done < chars) {
		size_t n = (chars - done) < CON_UNITS ? (size_t)(chars - done) : CON_UNITS;
		if (!cup_copy_in(c, w, buf + done * 2, n * 2))
			return ret(SPARK_E_PROHIBITED, 0);
		u16_to_utf8(w, n, out);
		if (!spark_gui->console_write(1, out))
			break;
		done += n;
	}
	wrote = (uint32_t)done;
	if (written_ptr && !cup_copy_out(c, written_ptr, &wrote, sizeof(wrote)))
		return ret(SPARK_E_PROHIBITED, 0);
	return ret(done == chars ? 1 : 0, 0);
}

/* ReadConsoleInputW(handle, records, count, &read): one key event per call, and TRUE with zero
 * records when there is nothing waiting - which is what a console in a desktop does. */
static struct spark_ret do_con_read(struct cup *c, uint64_t h, uint64_t rec_ptr, uint64_t count,
				    uint64_t read_ptr)
{
	uint64_t value = 0;
	uint32_t n = 0;
	if (!spark_gui || !spark_gui->console_key)
		return ret(SPARK_E_UNSUPPORTED, 0);
	if (h != 1 || count == 0 || count > 1024)
		return ret(SPARK_E_INVALID, 0);
	if (sparkgui_console_owner && sparkgui_console_owner() != c->id)
		return ret(SPARK_E_PROHIBITED, 0);
	int64_t kind = spark_gui->console_key(1, 0, &value);
	if (kind < 0)
		return ret(SPARK_E_BAD_HANDLE, 0);
	if (kind == 1 || kind == 2) {
		uint8_t rec[INPUT_RECORD_SIZE];
		uint16_t vk = 0, ch = 0;
		for (size_t i = 0; i < sizeof(rec); i++)
			rec[i] = 0;
		if (kind == 1) {
			ch = (uint16_t)(value & 0xFF);
			vk = vk_for_char((char)ch);
		} else {
			vk = vk_for_special((uint32_t)value);
			ch = char_for_special((uint32_t)value);
		}
		rec[0] = 1;                       /* EventType = KEY_EVENT */
		rec[4] = 1;                       /* bKeyDown = TRUE */
		rec[8] = 1;                       /* wRepeatCount = 1 */
		rec[10] = (uint8_t)(vk & 0xFF);
		rec[11] = (uint8_t)(vk >> 8);
		rec[14] = (uint8_t)(ch & 0xFF);
		rec[15] = (uint8_t)(ch >> 8);
		if (!cup_copy_out(c, rec_ptr, rec, sizeof(rec)))
			return ret(SPARK_E_PROHIBITED, 0);
		n = 1;
	}
	if (read_ptr && !cup_copy_out(c, read_ptr, &n, sizeof(n)))
		return ret(SPARK_E_PROHIBITED, 0);
	return ret(1, 0);
}

/* FreeConsole: the whole screen goes back, band and all. */
static struct spark_ret do_con_free(void)
{
	if (!spark_gui || !spark_gui->console_release)
		return ret(SPARK_E_UNSUPPORTED, 0);
	return ret(spark_gui->console_release(1) ? 1 : 0, 0);
}

/* ---- the settings store, for a program ---- */
/*
 * setting.get, setting.set and setting.list are the store's three verbs, and they are what a
 * program edits the hive with. A key is one string, "path\name", because that is how the store
 * names a value everywhere else and a program that has both halves in a buffer does not need a
 * pointer and a length for each. The row a read fills in is the same shape for both get and
 * list, so a program prints either one with the same code.
 */
#define SETTING_KEY_MAX (REG_PATH_MAX + REG_NAME_MAX + 2)

struct spark_setting_row {
	uint64_t type;                     /* 0 no such value, REG_DWORD, or REG_STRING */
	char key[160];                     /* "path\name", as the store spells it */
	char value[REG_STRING_MAX];        /* the value as text, number or words */
};

/* A NUL-terminated string out of the Cup, refused rather than run off the end when it does not
 * end inside the cap. Copied a byte at a time, because that is the only length the kernel can
 * trust until it has found the NUL. */
static bool cup_text(const struct cup *c, char *out, size_t cap, uint64_t ptr)
{
	if (!ptr || cap == 0)
		return false;
	for (size_t i = 0; i < cap; i++) {
		char ch;
		if (!cup_copy_in(c, &ch, ptr + i, 1))
			return false;
		out[i] = ch;
		if (!ch)
			return true;
	}
	return false;
}

/* "path\name" -> the path and the name the store keeps them as. False when either half is
 * empty, which is the store's own rule for a key. */
static bool setting_split(char *key, char **path, char **name)
{
	char *slash = NULL;
	for (char *p = key; *p; p++)
		if (*p == '\\')
			slash = p;
	if (!slash || slash == key || !slash[1])
		return false;
	*slash = '\0';
	*path = key;
	*name = slash + 1;
	return true;
}

/* One row, filled from the store's index. False when the index is past the end. */
static bool setting_row(unsigned i, struct spark_setting_row *row)
{
	if (i >= reg_count())
		return false;
	memset(row, 0, sizeof(*row));
	row->type = (uint64_t)reg_value_type(i);
	ksnprintf(row->key, sizeof(row->key), "%s\\%s", reg_value_path(i), reg_value_name(i));
	if (reg_value_type(i) == REG_DWORD)
		ksnprintf(row->value, sizeof(row->value), "%u", reg_value_dword(i));
	else
		ksnprintf(row->value, sizeof(row->value), "%s", reg_value_string(i));
	return true;
}

/* setting.get(key, row): the row for one key. v0 = OK or the error, v1 = the type. */
static struct spark_ret do_setting_get(struct cup *c, uint64_t key_ptr, uint64_t row_ptr)
{
	char key[SETTING_KEY_MAX];
	struct spark_setting_row row;
	if (!cup_text(c, key, sizeof(key), key_ptr) || row_ptr == 0)
		return ret(SPARK_E_INVALID, 0);
	char *path = NULL, *name = NULL;
	if (!setting_split(key, &path, &name))
		return ret(SPARK_E_INVALID, 0);
	memset(&row, 0, sizeof(row));
	unsigned v = 0;
	if (reg_get_dword(path, name, &v)) {
		row.type = REG_DWORD;
		ksnprintf(row.value, sizeof(row.value), "%u", v);
	} else if (!reg_get_string(path, name, row.value, sizeof(row.value))) {
		return ret(SPARK_E_NOT_FOUND, 0);
	} else {
		row.type = REG_STRING;
	}
	ksnprintf(row.key, sizeof(row.key), "%s\\%s", path, name);
	if (!cup_copy_out(c, row_ptr, &row, sizeof(row)))
		return ret(SPARK_E_PROHIBITED, 0);
	return ret(SPARK_E_OK, row.type);
}

/* setting.set(key, value, type): write a value, or remove the name when there is no value and
 * no type. v0 = OK or the error. */
static struct spark_ret do_setting_set(struct cup *c, uint64_t key_ptr, uint64_t value_ptr,
				       uint64_t type)
{
	char key[SETTING_KEY_MAX];
	if (!cup_text(c, key, sizeof(key), key_ptr))
		return ret(SPARK_E_INVALID, 0);
	char *path = NULL, *name = NULL;
	if (!setting_split(key, &path, &name))
		return ret(SPARK_E_INVALID, 0);
	/* A store with nothing to write removes the name: that is what reg delete is, and the
	 * store's own delete is the only thing that can do it. */
	if (value_ptr == 0 || type == 0) {
		if (!reg_delete(path, name))
			return ret(SPARK_E_NOT_FOUND, 0);
		if (wm_apply_registry)
			wm_apply_registry();
		if (wm_save_registry)
			wm_save_registry();
		return ret(SPARK_E_OK, 0);
	}
	char value[REG_STRING_MAX];
	if (!cup_text(c, value, sizeof(value), value_ptr))
		return ret(SPARK_E_TOO_LARGE, 0);
	if (type == REG_DWORD) {
		unsigned v = 0;
		for (const char *p = value; *p; p++) {
			if (*p < '0' || *p > '9')
				return ret(SPARK_E_INVALID, 0);
			v = v * 10u + (unsigned)(*p - '0');
		}
		if (!reg_set_dword(path, name, v))
			return ret(SPARK_E_NO_SPACE, 0);
	} else if (type == REG_STRING) {
		if (!reg_set_string(path, name, value))
			return ret(SPARK_E_TOO_LARGE, 0);
	} else {
		return ret(SPARK_E_INVALID, 0);
	}
	/* A value written is a value in force, and a value in force is a value on the disk: the bar
	 * and the theme read the same store, so a program's write reaches the screen the way the
	 * shell's own write did, and the hive the way the shell's own write did too. A store that is
	 * only in memory is a store the next boot has never heard of. */
	if (wm_apply_registry)
		wm_apply_registry();
	if (wm_save_registry)
		wm_save_registry();
	return ret(SPARK_E_OK, 0);
}

/* setting.list(index, row): the row at that index. v0 = OK or NOT_FOUND past the end. */
static struct spark_ret do_setting_list(struct cup *c, uint64_t index, uint64_t row_ptr)
{
	struct spark_setting_row row;
	if (row_ptr == 0)
		return ret(SPARK_E_INVALID, 0);
	if (!setting_row((unsigned)index, &row))
		return ret(SPARK_E_NOT_FOUND, 0);
	if (!cup_copy_out(c, row_ptr, &row, sizeof(row)))
		return ret(SPARK_E_PROHIBITED, 0);
	return ret(SPARK_E_OK, row.type);
}

/* Stand-ins that exist only inside the cup: values the personality answers with, so no
 * process, no registry and no window manager has to exist for a program to ask about itself. */
static struct spark_ret do_synthesize(struct cup *c, const char *name, size_t len, uint64_t a1,
				      uint64_t a2, uint64_t a3, uint64_t a4)
{
	if (prov_is(name, len, "cup-console-alloc", sizeof("cup-console-alloc") - 1))
		return do_con_alloc(c);
	if (prov_is(name, len, "cup-console-handle", sizeof("cup-console-handle") - 1))
		return do_con_handle(c);
	if (prov_is(name, len, "cup-console-write", sizeof("cup-console-write") - 1))
		return do_con_write(c, a1, a2, a3, a4);
	if (prov_is(name, len, "cup-console-read", sizeof("cup-console-read") - 1))
		return do_con_read(c, a1, a2, a3, a4);
	if (prov_is(name, len, "cup-console-free", sizeof("cup-console-free") - 1))
		return do_con_free();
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
	case SPARK_TIME_SLEEP: {
		/* (milliseconds, nanoseconds): a program that waits gives the CPU up */
		uint64_t ns = a0 * 1000000ULL + a1;
		sched_sleep_ns(ns);
		return ret(SPARK_E_OK, 0);
	}
	case SPARK_TIME_MONO:
		return ret(0, eclock_monotonic_ns());
	case SPARK_SETTING_GET:
		return do_setting_get(c, a0, a1);
	case SPARK_SETTING_SET:
		return do_setting_set(c, a0, a1, a2);
	case SPARK_SETTING_LIST:
		return do_setting_list(c, a0, a1);
	case SPARK_ROUTE_DECIDE:
		return do_route_decide(c, a0, a1, a2, a3);
	case SPARK_FILE_OPEN:
		return do_file_open(c, a0, a1, a2);
	case SPARK_FILE_CLOSE:
		return ret(spark_file_close(c->id, (int)a0), 0);
	case SPARK_FILE_READ:
		return do_file_read(c, (int)a0, a1, a2, a3);
	case SPARK_FILE_WRITE:
		return do_file_write(c, (int)a0, a1, a2, a3);
	case SPARK_FILE_SEEK:
		return ret(spark_file_seek(c->id, (int)a0, (int64_t)a1, (unsigned)a2), 0);
	case SPARK_FILE_STAT: {
		char path[SPARK_FILE_PATH_MAX];
		if (!file_path_in(c, path, a0, a1))
			return ret(SPARK_E_INVALID, 0);
		return ret(spark_file_stat(path), 0);
	}
	case SPARK_FILE_MAKE: {
		char path[SPARK_FILE_PATH_MAX];
		if (!file_path_in(c, path, a0, a1))
			return ret(SPARK_E_INVALID, 0);
		return ret(spark_file_make(path), 0);
	}
	case SPARK_FILE_REMOVE: {
		char path[SPARK_FILE_PATH_MAX];
		if (!file_path_in(c, path, a0, a1))
			return ret(SPARK_E_INVALID, 0);
		return ret(spark_file_remove(path), 0);
	}
	case SPARK_FILE_SYNC:
		return ret(spark_file_sync(c->id, (int)a0), 0);
	case SPARK_FILE_LIST:
	case SPARK_FILE_RENAME:
		/* The table gives file.list three arguments (path, length, and one more) and
		 * file.rename three (two paths and nothing to say how long the second one is). A name
		 * cannot be written back into a buffer whose size the kernel was never told, and a
		 * second path cannot be read without its length. Both need their shape decided before
		 * they are written, so they answer UNSUPPORTED and are counted, rather than guessing a
		 * contract a program would then depend on. */
		return ret(SPARK_E_UNSUPPORTED, 0);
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
		char header[384];
		if (!spark_gui || !spark_gui->console)
			return ret(SPARK_E_UNSUPPORTED, 0);
		header[0] = '\0';
		if (a3) {
			if (a3 > sizeof(header) - 1 || !cup_copy_in(c, header, a2, a3))
				return ret(SPARK_E_INVALID, 0);
			header[a3] = '\0';
		}
		int64_t h = spark_gui->console(c->id, (int64_t)a0, (int64_t)a1,
					       a3 ? header : NULL);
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
/* The gate's entry page: which binding a call came from, taken from the RIP the syscall was made
 * at rather than from the selector the program put in a register. */
extern bool w32_gate_from_rip(struct cup *c, uint64_t rip, unsigned *sel) __attribute__((weak));
/* The user's RIP at the syscall instruction, saved by the entry stub before anything else. */
extern uint64_t g_syscall_rip;

/* The body of a Spark call. It runs on the kernel's own address space, always: the wrapper below
 * switches before it is entered. Everything it needs from the program arrives as numbers in
 * registers or is read through cup_copy_in, which translates through that Cup's tables. */
static struct spark_ret dispatch_body(uint64_t sel, uint64_t a0, uint64_t a1, uint64_t a2,
				      uint64_t a3, uint64_t a4)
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
		return do_synthesize(c, prov, len, a1, a2, a3, a4);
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
			return do_synthesize(c, r.detail, r.detail_len, a1, a2, a3, a4);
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
		/* A Win32 import stub. Only a Cup the Win32 gate started may use one, and the number
		 * the gate acts on comes from the entry the syscall was made at - not from %rax,
		 * which the program owns. A hand-made call from anywhere else is refused, and the
		 * refusal is counted, so a regression shows up as a number in the boot log rather
		 * than as silence. */
		if (!w32_gate_call || !w32_gate_from_rip || !win32_gate_active ||
		    !win32_gate_active())
			return ret(SPARK_E_PROHIBITED, 0);
		unsigned gsel = 0;
		if (!w32_gate_from_rip(c, g_syscall_rip, &gsel))
			return ret(SPARK_E_PROHIBITED, 0);
		return ret((int64_t)w32_gate_call(gsel, a0, a1, a2, a3, a4), 0);
	}
	return spark_dispatch(c, (unsigned)sel, a0, a1, a2, a3, a4);
}


/* One rule, in one place: a Spark call enters on the kernel's own tables and leaves on the Cup's.
 * A Cup's page tables are allowed to change - that is what they are for - so nothing the kernel
 * relies on may live only in them. The switch is asserted rather than assumed: if the kernel's
 * root is not the one active after it, the boot says so. */
struct spark_ret syscall_dispatch(uint64_t sel, uint64_t a0, uint64_t a1, uint64_t a2,
				  uint64_t a3, uint64_t a4)
{
	static bool checked;
	const struct vmm_space *kern = vmm_kernel_space();
	struct cup *c = cup_current();
	if (!kern || !c)
		return dispatch_body(sel, a0, a1, a2, a3, a4);

	vmm_activate(kern);
	if (!checked) {
		checked = true;
		uint64_t cr3 = read_cr3();
		if ((cr3 & ~0xFFFULL) != (kern->pml4 & ~0xFFFULL)) {
			console_set_color(COL_BAD, COL_BG);
			kprintf("Spark: a call is running on CR3 %#llx and not the kernel's %#llx\n",
				(unsigned long long)cr3, (unsigned long long)kern->pml4);
			console_set_color(COL_FG, COL_BG);
		} else {
			kprintf("Spark: a call runs on the kernel's own tables (CR3 %#llx), and the "
				"Cup's pointers are translated, not followed\n",
				(unsigned long long)cr3);
		}
	}
	struct spark_ret r = dispatch_body(sel, a0, a1, a2, a3, a4);
	vmm_activate(&c->space);
	return r;
}
