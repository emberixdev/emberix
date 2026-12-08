/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "shell.h"
#include "../drivers/drvmgr.h"
#include "../core/win32.h"
#include "apps.h"
#include "glapp.h"
#include "vkapp.h"
#include "smoke.h"
#include "../fs/vfs.h"
#include "../core/ntver.h"
#include "../core/personality.h"
#include "../core/dll.h"
#include "../core/reg.h"
#include "../core/pe.h"
#include "theme.h"
#include "desktop.h"
#include "startmenu.h"
#include "icons.h"
#include "../mm/heap.h"
#include "../drivers/netstack.h"
#include "../drivers/netif.h"
#include "../drivers/ata.h"
#include "../block/part.h"
#include "../block/block.h"
#include "../drivers/netwget.h"
#include "../drivers/pcm.h"
#include "../time/etime.h"
#include "../time/eclock.h"
#ifdef HOST_TEST
#include <stdio.h>
#endif

#define SHELL_INPUT_MAX 120
#define SHELL_HISTORY 8

static int shell_win;
static char input[SHELL_INPUT_MAX + 1];
static unsigned input_len;
static char history[SHELL_HISTORY][SHELL_INPUT_MAX + 1];
static unsigned history_count;
static char cwd[96] = "/Home";
static int hist_back = -1;      /* -1: editing a fresh line; 0: the newest entry, 1: the one before */

/* One table for three jobs: what 'help' prints, what Tab completes, and what 'help <command>'
 * explains. A command that is not in here is not a command. */
/* The loader's probes: off by default, turned on with `debug on`. Defined here because the command
 * that sets it lives here, and this file is in every build that has a console. */
bool kernel_debug;

struct shell_cmd {
	const char *name;
	const char *args;
	const char *summary;
};

static const struct shell_cmd commands[] = {
	{ "help", "[command]", "this list, or one command in detail" },
	{ "ver", "", "Emberix and the NT version it reports" },
	{ "ntver", "[name]", "show or set the reported NT version (11, 10, 8.1, 7, xp)" },
	{ "smoke", "", "run the self-test again: Cinder, Ember, GL, personality, PE, network, audio" },
	{ "wget", "<url> [file]", "download over HTTP to the disk, and print the md5 of what landed" },
	{ "ping", "<ip>", "ARP + ICMP echo (host: simulated peer; on the machine: reports unsupported)" },
	{ "beep", "[hz]", "render a tone (playing it is unsupported: no stream path yet)" },
	{ "gl", "[pause]", "open the software rasteriser: a turning, depth-tested cube" },
	{ "vk", "[pause]", "open the Vulkan shape: pipelines, a descriptor set, a command buffer, a fence" },
	{ "net", "[irq on|off]", "the network card, and the receive vector switch (off by default)" },
	{ "debug", "[on|off]", "the loader's ring-3 probes: where a program entered, the bytes at its entry" },
	{ "disk", "", "the ATA disks found, and the first sector of each" },
	{ "mount", "[disk folder]", "put a FAT volume on a folder; 'mount' alone lists them" },
	{ "personality", "[name]", "which Windows this system is: win32 (default), win32-7, winxp" },
	{ "ls", "[path]", "list a folder" },
	{ "cd", "<path>", "change folder" },
	{ "pwd", "", "print the current folder" },
	{ "cat", "<file>", "print a text file" },
	{ "more", "<file>", "print a text file with a scroll hint (PageUp and PageDown read it)" },
	{ "write", "<file> <text>", "write text to a file, creating it if needed" },
	{ "mkdir", "<path>", "make a folder, and any folders above it" },
	{ "rm", "<path>", "delete a file, or a folder that is empty" },
	{ "open", "<path>", "open a folder, text, image, program or library" },
	{ "files", "[path]", "open the file manager" },
	{ "settings", "", "open the settings window" },
	{ "mines", "", "Minesweeper: arrows or wasd move, space uncovers, f flags, r restarts" },
	{ "snake", "", "Snake: arrows or wasd turn, r restarts" },
	{ "lights", "", "Lights Out: arrows or wasd move, space toggles, r restarts" },
	{ "dlls", "", "the system libraries and their export counts" },
	{ "resolve", "<dll> <function>", "where one imported call goes" },
	{ "pe", "<file>", "read a PE image and describe it" },
	{ "peimports", "[dll!function]", "the imports the Win32 personality binds, and what each does" },
	{ "exe3", "[file]", "run a windowed PE in its own Cup (ring 3): a fault kills the program, not the kernel" },
	{ "exe", "[file]", "run a windowed PE .exe in ring 0 (default /Programs/test.exe)" },
	{ "win", "", "list the windows" },
	{ "focus", "<n>", "focus a window by its number" },
	{ "close", "<n>", "close a window by its number" },
	{ "theme", "[name]", "show or switch the theme; `theme` alone lists them" },
	{ "taskbar", "[dock <edge>|lock <on|off>|height <px>|menu]",
	  "the bar: where it is docked, how thick it is, whether it is locked, and its own menu" },
	{ "reg", "[set <path>\\<name>=<value>|get <key>|del <key>|save <file>|load <file>|init]",
	  "the settings store: a value set here is a value the system reads" },
	{ "max", "[n]", "maximize a window, or restore it; no number means the focused one" },
	{ "glass", "[on|off]", "the Aero frame: the wallpaper blurred behind each window" },
	{ "anim", "[on|off]", "window open and close animations" },
	{ "icons", "", "the shared icon file and how many icons it gave" },
	{ "mem", "", "heap use: pages, allocations, failures" },
	{ "mouse", "[speed <1-10>] [mode ps2|abs]", "the pointer's speed and which pointer is used" },
	{ "pci", "", "every device on the PCI bus, by address and id" },
	{ "drivers", "", "the driver files, the devices they claimed, and what each driver found" },
	{ "driver", "install <file> | remove <name> | list", "install or remove a driver file" },
	{ "display", "[mode <WxH>]", "the display driver and its mode" },
	{ "tray", "[add|drop|list]", "the notification area: put an icon in, take it out" },
	{ "date", "", "the clock, as the machine reads it" },
	{ "history", "", "the commands you have run this session" },
	{ "which", "<command>", "whether a word is a command, and what it does" },
	{ "msgbox", "<text>", "raise a dialog" },
	{ "echo", "<text>", "print a line" },
	{ "set", "[name value]", "the shell's variables, or set one: set NAME value" },
	{ "unset", "<name>", "forget a variable" },
	{ "alias", "[name=command]", "the shell's aliases, or make one: alias ll=ls" },
	{ "unalias", "<name>", "forget an alias" },
	{ "source", "<file>", "run a script file, one line at a time" },
	{ "wc", "[file]", "count lines, words and bytes, from a pipe or a file" },
	{ "grep", "<text> [file]", "the lines that contain text, from a pipe or a file" },
	{ "cls", "", "clear this window" },
};

#define NCOMMANDS (sizeof(commands) / sizeof(commands[0]))

static void usage_one(const struct shell_cmd *c);
static bool same_ignoring_case(const char *a, const char *b);

/* True when `name` starts with `prefix` (the freestanding libc has no strncmp). */
static bool starts_with(const char *name, const char *prefix, size_t n)
{
	for (size_t i = 0; i < n; i++)
		if (name[i] != prefix[i])
			return false;
	return true;
}

/* The command named exactly, or NULL. */
static const struct shell_cmd *cmd_find(const char *name)
{
	for (unsigned i = 0; i < NCOMMANDS; i++)
		if (!strcmp(commands[i].name, name))
			return &commands[i];
	return NULL;
}

/* The only command whose name starts with `prefix`, or NULL when there is none or several. */
static const struct shell_cmd *cmd_unique_prefix(const char *prefix)
{
	const struct shell_cmd *only = NULL;
	size_t n = strlen(prefix);
	if (n == 0)
		return NULL;
	for (unsigned i = 0; i < NCOMMANDS; i++) {
		if (!starts_with(commands[i].name, prefix, n))
			continue;
		if (only)
			return NULL;
		only = &commands[i];
	}
	return only;
}

static const char *dock_name(int dock)
{
	switch (dock) {
	case WM_TASKBAR_TOP: return "top";
	case WM_TASKBAR_LEFT: return "left";
	case WM_TASKBAR_RIGHT: return "right";
	default: return "bottom";
	}
}

static int parse_uint(const char *s)
{
	int v = 0;
	while (*s >= '0' && *s <= '9') {
		v = v * 10 + (*s - '0');
		if (v > 100000)
			break;
		s++;
	}
	return v;
}

static struct wm_window *win(void)
{
	return wm_find(shell_win);
}

#define SHELL_CAPTURE 8192
/* One capture buffer per nesting level. A script line runs through the same pipeline code as a
 * typed line; with a single buffer the inner call emits its output and leaves it behind, and the
 * outer call emits it a second time. Each level now owns its buffer, so the outer one is empty. */
#define SHELL_CAP_DEPTH 5
static char capbuf[SHELL_CAP_DEPTH][SHELL_CAPTURE];
static char *capture = capbuf[0];
static char *prev_cap = capbuf[1];
static size_t capture_len;
static bool capturing;
static int exec_depth;

static void out(const char *text)
{
	if (capturing) {
		size_t n = strlen(text);
		if (capture_len + n + 2 < SHELL_CAPTURE) {
			memcpy(capture + capture_len, text, n);
			capture_len += n;
			capture[capture_len++] = 10;
			capture[capture_len] = 0;
		}
		return;
	}
	struct wm_window *w = win();
	if (w)
		wm_write_line(w, text);
}

static void outf(const char *fmt, ...)
{
	char buf[160];
	va_list ap;
	va_start(ap, fmt);
	(void)kvsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	out(buf);
}

static void problem(const char *text)
{
	out(text);
	if (!capturing)
		(void)app_dialog("Error", text);
}

int shell_window(void)
{
	return shell_win;
}

struct app *shell_app(void)
{
	return apps_find_window(shell_win);
}

static void prompt(void)
{
	struct wm_window *w = win();
	if (!w)
		return;
	wm_begin_line(w);
	wm_write(w, "hearth> ", 8);
	/* what the user types is drawn in the accent colour, so an echo is never mistaken for
	 * something the shell printed */
	wm_set_line_kind(w, WM_LINE_INPUT);
}

/* Replace what is on the input line with `text`, erasing what was there first. */
static void set_input_line(struct wm_window *w, const char *text)
{
	while (input_len > 0) {
		wm_backspace(w);
		input_len--;
	}
	input[0] = '\0';
	for (size_t i = 0; text[i] && input_len < SHELL_INPUT_MAX; i++) {
		input[input_len++] = text[i];
		wm_putc(w, text[i]);
	}
	input[input_len] = '\0';
}

/* Up (-1) and Down (+1) walk the history. Past the newest entry the line goes back to empty. */
static void history_step(struct wm_window *w, int dir)
{
	if (history_count == 0)
		return;
	int back = hist_back < 0 ? 0 : hist_back;
	if (dir < 0) {
		if (back + 1 >= (int)history_count)
			return;                 /* already at the oldest line kept */
		back++;
	} else {
		if (back <= 0) {
			hist_back = -1;
			set_input_line(w, "");
			return;
		}
		back--;
	}
	hist_back = back;
	unsigned idx = (unsigned)((int)history_count - 1 - back) % SHELL_HISTORY;
	set_input_line(w, history[idx]);
}

/* Tab: complete a command name. With nothing typed it switches windows, which is what it did
 * before there was anything to complete. Several matches are listed and the line is kept. */
static void complete(struct wm_window *w)
{
	if (input_len == 0) {
		wm_focus_next();
		return;
	}
	const struct shell_cmd *only = cmd_unique_prefix(input);
	if (only) {
		set_input_line(w, only->name);
		if (input_len < SHELL_INPUT_MAX) {
			input[input_len++] = ' ';
			input[input_len] = '\0';
			wm_putc(w, ' ');
		}
		return;
	}
	unsigned shown = 0;
	size_t n = strlen(input);
	for (unsigned i = 0; i < NCOMMANDS; i++) {
		if (!starts_with(commands[i].name, input, n))
			continue;
		outf("  %s", commands[i].name);
		shown++;
	}
	if (!shown)
		outf("Tab: no command starts with '%s'.", input);
	else
		outf("%u commands start with '%s'.", shown, input);
	prompt();
	for (unsigned i = 0; i < input_len; i++)
		wm_putc(w, input[i]);
}

void shell_start(void)
{
	/* One shell. A second window would share this file's input buffer, working directory and
	 * history - two windows typing into each other - and every "New shell" in the menus would
	 * leave another one behind. Asking for a shell brings the shell forward instead. */
	if (shell_win) {
		struct wm_window *open = wm_find(shell_win);
		if (open) {
			int id = open->id;
			wm_raise(id);
			return;
		}
	}
	struct app *a = apps_open(APP_SHELL);
	if (!a)
		return;
	struct wm_window *w = wm_open("Hearth Shell", 16, WM_TOP_BAR + 10, 620, 320, 0, false);
	if (!w)
		return;
	a->win = w->id;
	shell_win = w->id;
	wm_write_line(w, "Hearth shell, Emberix " EMBERIX_VERSION ". 'help' lists the commands.");
	wm_write_line(w, "Tab moves the focus. Try: ls, files, settings, theme, dlls.");
	prompt();
}

void shell_key(char c)
{
	if (input_len >= SHELL_INPUT_MAX)
		return;
	struct wm_window *w = win();
	if (!w)
		return;
	input[input_len++] = c;
	input[input_len] = '\0';
	wm_scroll_end(w);        /* typing always goes back to the newest line */
	wm_putc(w, c);
}

void shell_special(enum gui_key k)
{
	struct wm_window *w = win();
	if (!w)
		return;
	if (k == GUI_KEY_BACKSPACE) {
		if (input_len > 0) {
			input_len--;
			input[input_len] = '\0';
			wm_backspace(w);
		}
		return;
	}
	if (k == GUI_KEY_ENTER) {
		wm_end_line(w);
		input[input_len] = '\0';
		if (input_len > 0) {
			/* keep the last few lines for a future history key */
			unsigned slot = history_count % SHELL_HISTORY;
			size_t i = 0;
			while (input[i] && i < SHELL_INPUT_MAX) {
				history[slot][i] = input[i];
				i++;
			}
			history[slot][i] = '\0';
			history_count++;
			shell_exec(input);
#ifndef HOST_TEST
			/* a .exe started earlier reports how it ended, on the next line typed */
			int code = 0;
			bool faulted = false;
			if (win32_exe_finished(&code, &faulted))
				out(faulted ? "exe: it faulted, the serial log names the fault"
					    : "exe: it exited");
			(void)code;
#endif
		}
		input_len = 0;
		input[0] = '\0';
		prompt();
		return;
	}
	if (k == GUI_KEY_TAB) {
		complete(w);
		return;
	}
	if (k == GUI_KEY_PAGEUP || k == GUI_KEY_PAGEDOWN) {
		unsigned rows = wm_visible_rows(w);
		int step = rows > 2 ? (int)rows - 1 : 1;
		wm_scroll(w, k == GUI_KEY_PAGEUP ? -step : step);
		return;
	}
	if (k == GUI_KEY_UP) {
		history_step(w, -1);
		return;
	}
	if (k == GUI_KEY_DOWN) {
		history_step(w, +1);
		return;
	}
}

/* Ctrl with a letter: Ctrl+C throws the line away, Ctrl+L clears the window. */
void shell_ctrl(char c)
{
	struct wm_window *w = win();
	if (!w)
		return;
	if (c == 'c' || c == 'C') {
		set_input_line(w, "");
		hist_back = -1;
		return;
	}
	if (c == 'l' || c == 'L') {
		wm_clear(w);
		prompt();
		return;
	}
}

/* ---------- path handling: a relative path is relative to the shell's folder ---------- */
static int resolve_path(const char *arg, char *out, size_t cap)
{
	if (arg[0] == '/') {
		size_t i = 0;
		while (arg[i] && i + 1 < cap) {
			out[i] = arg[i];
			i++;
		}
		out[i] = '\0';
		return vfs_find(out);
	}
	size_t n = 0;
	while (cwd[n] && n + 1 < cap) {
		out[n] = cwd[n];
		n++;
	}
	if (n && out[n - 1] != '/')
		out[n++] = '/';
	size_t i = 0;
	while (arg[i] && n + 1 < cap)
		out[n++] = arg[i++];
	out[n] = '\0';
	return vfs_find(out);
}

static void cmd_ls(const char *arg)
{
	char path[96];
	int dir;
	if (!arg || !arg[0]) {
		dir = vfs_find(cwd);
	} else {
		dir = resolve_path(arg, path, sizeof(path));
	}
	if (dir < 0) {
		problem("ls: no such folder.");
		return;
	}
	if (!vfs_is_dir(dir)) {
		const struct vfs_node *n = vfs_node(dir);
		outf("%-20s %lu bytes", n->name, (unsigned long)n->size);
		return;
	}
	char full[96];
	vfs_path(dir, full, sizeof(full));
	outf("%s:", full);
	unsigned count = 0;
	for (int c = vfs_first_child(dir); c >= 0; c = vfs_next_sibling(c)) {
		const struct vfs_node *n = vfs_node(c);
		if (n->kind == VFS_DIR)
			outf("  %-22s <dir>", n->name);
		else
			outf("  %-22s %lu", n->name, (unsigned long)n->size);
		count++;
	}
	if (!count)
		out("  (empty)");
}

static void cmd_cat(const char *arg)
{
	char path[96];
	int node = arg && arg[0] ? resolve_path(arg, path, sizeof(path)) : -1;
	if (node < 0) {
		problem("cat: no such file.");
		return;
	}
	if (vfs_is_dir(node)) {
		problem("cat: that is a folder.");
		return;
	}
	size_t size = vfs_size(node);
	char buf[81];
	for (size_t off = 0; off < size; off += 80) {
		size_t got = vfs_read(node, off, buf, 80);
		buf[got] = '\0';
		out(buf);
	}
	if (size == 0)
		out("(empty file)");
}

static void cmd_open(const char *arg)
{
	char path[96];
	int node = arg && arg[0] ? resolve_path(arg, path, sizeof(path)) : -1;
	if (node < 0) {
		problem("open: no such file or folder.");
		return;
	}
	if (app_open_path(node))
		outf("opened %s", path);
	else
		problem("open: nothing here can open that.");
}

static void cmd_dlls(void)
{
	struct dll_registry *reg = dll_global();
	if (!reg) {
		problem("dlls: the registry is not loaded in this build.");
		return;
	}
	outf("System libraries (%u), each one a Cinder module, none of them a file on disk:",
	     reg->count);
	for (unsigned i = 0; i < reg->count; i++)
		outf("  %-14s %3u exports", reg->mod[i].name, dll_export_count(&reg->mod[i]));
}

static void cmd_resolve(const char *mod, const char *name)
{
	struct dll_registry *reg = dll_global();
	if (!reg || !mod || !name) {
		problem("resolve: use 'resolve kernel32.dll CreateFileW'.");
		return;
	}
	struct apimap_result r;
	struct dll_module *m = NULL;
	enum dll_status st = dll_resolve(reg, mod, strlen(mod), name, strlen(name), &r, &m);
	if (st == DLL_E_NOT_FOUND || st == DLL_E_PROC_NOT_FOUND) {
		outf("%s!%s:", mod, name);
		outf("  %s, error %u", dll_status_name(st), (unsigned)dll_status_error(st));
		/* say why, when the reason is the personality rather than a missing export */
		char canon[DLL_NAME_MAX];
		if (dll_canon(mod, strlen(mod), canon, sizeof(canon))) {
			const char *since = personality_introduced(canon, name);
			if (since && !personality_allows(canon, name))
				outf("  older Windows: %s arrived in %s",
				     name, since);
		}
		return;
	}
	if (r.action == APIMAP_ROUTE)
		outf("%s!%s -> Spark %s", mod, name, r.spark->name);
	else if (r.action == APIMAP_SYNTH)
		outf("%s!%s -> answered inside the cup by '%s'", mod, name, r.detail);
	else
		outf("%s!%s -> denied (%s)", mod, name, r.detail);
}

static void cmd_pe(const char *arg)
{
	char path[96];
	int node = arg && arg[0] ? resolve_path(arg, path, sizeof(path)) : -1;
	if (node < 0) {
		problem("pe: no such file.");
		return;
	}
	static uint8_t bytes[8192];
	size_t size = vfs_size(node);
	if (size == 0 || size > sizeof(bytes)) {
		problem("pe: that file does not fit this build's reader buffer.");
		return;
	}
	size_t got = vfs_read(node, 0, bytes, size);
	struct pe_image img;
	enum pe_err e = pe_parse(&img, bytes, got);
	if (e != PE_OK) {
		outf("%s: %s", path, pe_err_str(e));
		return;
	}
	outf("%s: %s, %u sections, %u exports", path, img.dll ? "a DLL" : "an executable",
	     img.section_count, pe_export_count(&img));
	outf("  image base %#llx, entry %#x, image %#x",
	     (unsigned long long)img.image_base, img.entry_rva, img.image_size);
	for (unsigned i = 0; i < img.section_count; i++) {
		const struct pe_section *s = &img.sec[i];
		outf("  %-8s rva %#06x size %#06x raw %#06x %s%s%s", s->name, s->rva, s->vsize,
		     s->raw_size, (s->chars & PE_SCN_MEM_EXECUTE) ? "x" : "-",
		     (s->chars & PE_SCN_MEM_WRITE) ? "w" : "-",
		     (s->chars & PE_SCN_MEM_READ) ? "r" : "-");
	}
}

/* peimports [dll!function]: every import the Win32 personality binds, and what each one does.
 * With an argument it answers for that one import, including the ones it refuses - the same
 * table the loader uses, so this cannot drift from what a program is actually given. */
#ifdef HOST_TEST
static void cmd_peimports(const char *arg)
{
	if (arg && arg[0]) {
		char dll[32], name[48];
		size_t i = 0, j = 0;
		while (arg[i] && arg[i] != '!' && i + 1 < sizeof(dll)) {
			dll[i] = arg[i];
			i++;
		}
		dll[i] = '\0';
		if (arg[i] != '!') {
			problem("peimports: name it as dll!Function, e.g. peimports user32.dll!CreateWindowExW");
			return;
		}
		i++;
		while (arg[i] && j + 1 < sizeof(name))
			name[j++] = arg[i++];
		name[j] = '\0';
		const char *note = win32_import_note(dll, name);
		if (note)
			outf("%s!%s: %s", dll, name, note);
		else
			outf("%s!%s: not bound. A program that imports it is refused before its code runs, and the log names the import.",
			     dll, name);
		return;
	}
	unsigned n = win32_binding_count();
	outf("The Win32 personality binds %u imports:", n);
	for (unsigned i = 0; i < n; i++)
		outf("  %-13s %-22s %s", win32_binding_dll(i), win32_binding_name(i),
		     win32_binding_note(i));
	outf("Those, and no others: an import outside this table is denied by name before any of the program's code runs.");
}
#endif

static void cmd_windows(void)
{
	outf("%u window%s:", wm_count(), wm_count() == 1 ? "" : "s");
	for (unsigned i = 0; i < wm_count(); i++) {
		struct wm_window *w = wm_at(i);
		if (w->overlay)
			continue;              /* a menu the shell owns is not a window the user opened */
		outf("  %2d %-24s %ux%u at %d,%d%s", w->id, w->title, (unsigned)w->w,
		     (unsigned)w->h, w->x, w->y, w == wm_focused() ? "  <- focused" : "");
	}
}

/* The largest program file the shell will read: 16 MiB, which is past every Win32 program this
 * system has been asked to run and small enough to fail with a message rather than a panic. */
#define EXE_FILE_MAX (16u * 1024u * 1024u)

/* One program image at a time: the personality reads its bytes while the program runs, so the
 * buffer is kept until the next load, and then released. */
static uint8_t *g_prog_img;

/* A windowed PE .exe: the personality loads it and reports it. It does not run it yet, and
 * the report says why rather than pretending. */
static void cmd_exe(const char *path, bool ring3)
{
	char p[96];
	int node = resolve_path(path, p, sizeof(p));
	if (node < 0) {
		problem("exe: no such file");
		return;
	}
	size_t size = vfs_size(node);
	/* Sized for the file, not a fixed buffer. The 64 KiB static buffer that used to live here
	 * was the cap that stopped anything real from loading: Firefox's own EXE is 7.6 MB. One
	 * program image is held at a time, because the personality keeps a pointer to it for the
	 * life of the window, so the previous one is released before the next is read. */
	if (size == 0) {
		problem("exe: not a program");
		return;
	}
	if (size > EXE_FILE_MAX) {
		outf("exe: %s is %u bytes; this loader takes up to %u", p, (unsigned)size,
		     (unsigned)EXE_FILE_MAX);
		return;
	}
	if (g_prog_img) {
		kfree(g_prog_img);
		g_prog_img = NULL;
	}
	uint8_t *blob = kmalloc(size);
	if (!blob) {
		problem("exe: no room in the heap for that file");
		return;
	}
	if (vfs_read(node, 0, blob, size) != size) {
		kfree(blob);
		problem("exe: cannot read it");
		return;
	}
	g_prog_img = blob;
	struct win32_result r;
	if (!win32_load(blob, size, &r)) {
		outf("exe: %s", r.failed);
		return;
	}
	outf("exe: %s", p);
	outf("  loaded at %#llx, entry %#llx", (unsigned long long)r.base,
	     (unsigned long long)r.entry);
	outf("  %u imports resolved to thunks, %u denied, %u relocations", r.imports, r.denied,
	     r.relocations);
	if (ring3) {
#ifndef HOST_TEST
		char why[64];
		if (!win32_start_in_cup(blob, size, why, sizeof(why))) {
			outf("  ring 3 start failed: %s", why);
			return;
		}
		out("  running in its own Cup (ring 3): a fault kills the program, not the kernel");
		out("  GetMessage ends the loop when its queue is dry, so this is a batch run:");
		out("  the window keeps the last frame the program drew");
#else
		out("  ring 3 needs the kernel build");
#endif
		return;
	}
	/* The same run the test bed makes, in ring 0 (not isolated): the program's own code, every
	 * import bound to the personality. It returns when the program's queue is dry; its window
	 * stays and repaints from the program's code. */
	struct win32_result rr;
	if (!win32_run(blob, size, &rr)) {
		outf("  run failed: %s", rr.failed);
		return;
	}
	outf("  ran in ring 0 (no isolation): %u window(s), %u messages%s", rr.windows, rr.messages,
	     rr.queue_ended ? ", message queue ran dry" : "");
	if (rr.exit_code)
		outf("  exit code %d", rr.exit_code);
}

static void cmd_pwd(void)
{
	out(cwd);
}

/* Split a path into its folder and its last name, for a file that does not exist yet. */
static bool split_path(const char *arg, char *dir, size_t dircap, char *name, size_t namecap)
{
	char full[96];
	resolve_path(arg, full, sizeof(full));
	int slash = -1;
	for (int i = 0; full[i]; i++)
		if (full[i] == '/')
			slash = i;
	if (slash < 0 || full[slash + 1] == '\0')
		return false;
	size_t i = 0;
	for (; i < (size_t)slash && i + 1 < dircap; i++)
		dir[i] = full[i];
	dir[i] = '\0';
	if (i == 0) {
		dir[0] = '/';
		dir[1] = '\0';
	}
	size_t j = 0;
	for (const char *q = full + slash + 1; *q && j + 1 < namecap; q++)
		name[j++] = *q;
	name[j] = '\0';
	return true;
}

static void cmd_write(const char *path_arg, const char *text)
{
	if (!path_arg || !path_arg[0]) {
		problem("write: which file? usage: write <file> <text>");
		return;
	}
	char path[96];
	char typed[48];
	bool created = false;
	int node = resolve_path(path_arg, path, sizeof(path));

	typed[0] = '\0';
	if (node < 0) {
		char dir[96], name[48];
		if (!split_path(path_arg, dir, sizeof(dir), name, sizeof(name))) {
			problem("write: that is not a file path.");
			return;
		}
		int d = vfs_find(dir);
		if (d < 0 || !vfs_is_dir(d)) {
			outf("write: no such folder: %s", dir);
			return;
		}
		{
			size_t k = 0;
			while (name[k] && k + 1 < sizeof typed) {
				typed[k] = name[k];
				k++;
			}
			typed[k] = '\0';
		}
		node = vfs_create(d, name);
		if (node < 0) {
			outf("write: %s was not made: %s", path, vfs_error());
			return;
		}
		created = true;
	}
	if (vfs_is_dir(node)) {
		outf("write: %s is a folder, not a file", path);
		return;
	}
	if (!vfs_set_contents(node, text, strlen(text))) {
		outf("write: %s did not take the text: %s", path, vfs_error());
		return;
	}
	/* The name it made, not the name that was typed. A volume with no long names stores
	 * "my notes.txt" as MY_NOTES.TXT, and a shell that says "wrote my notes.txt" would be telling
	 * the user about a file that is not there under that name. */
	{
		char shown[96];
		if (!vfs_path(node, shown, sizeof shown))
			shown[0] = '\0';
		if (created && !same_ignoring_case(vfs_name(node), typed))
			outf("wrote %u bytes to %s; this volume stores 8.3 names, so the file it made is %s",
			     (unsigned)strlen(text), path, shown);
		else
			outf("wrote %u bytes to %s", (unsigned)strlen(text), shown[0] ? shown : path);
	}
}

/* Two names that differ only in case are the same name on a volume, so the 8.3 note is for the
 * names that really changed, not for the case the volume chose to store. */
static bool same_ignoring_case(const char *a, const char *b)
{
	for (;; a++, b++) {
		char x = *a, y = *b;
		if (x >= 'a' && x <= 'z')
			x = (char)(x - 'a' + 'A');
		if (y >= 'a' && y <= 'z')
			y = (char)(y - 'a' + 'A');
		if (x != y)
			return false;
		if (!x)
			return true;
	}
}

static void cmd_rm(const char *path_arg)
{
	if (!path_arg || !path_arg[0]) {
		problem("rm: which file or folder? usage: rm <path>");
		return;
	}
	char full[96];
	int node = resolve_path(path_arg, full, sizeof(full));
	if (node < 0) {
		outf("rm: %s: no such file or folder", path_arg);
		return;
	}
	if (node == 0) {
		problem("rm: the root folder does not go.");
		return;
	}
	if (!vfs_remove(node)) {
		/* the reason, as the store gave it: a folder with something in it, a volume that would
		 * not give the entry back, a name that is not there any more */
		outf("rm: %s was not removed: %s", full, vfs_error());
		return;
	}
	outf("removed %s", full);
}

/* The settings store, from the shell: set a value, read it back, list the lot, and put it in a
 * file or take it from one. A key is `path\name` and a set is `path\name=value` in one word, the
 * way the shell's own `set` writes NAME=value: a line splits into three words here, and a key and
 * its value belong together anyway. A value set here is applied at once, so a key something reads
 * is a change on the screen and not only a row in a table. */
static bool split_key(char *key, char **path, char **name)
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

static void cmd_reg(unsigned argc, char (*arg)[96])
{
	char msg[160];
	if (argc < 2) {
		if (!reg_count()) {
			out("The store is empty.");
			return;
		}
		outf("%u values in the store:", reg_count());
		for (unsigned i = 0; i < reg_count(); i++) {
			if (reg_value_type(i) == REG_DWORD)
				outf("  %s\\%s = %u", reg_value_path(i), reg_value_name(i),
				     reg_value_dword(i));
			else
				outf("  %s\\%s = \"%s\"", reg_value_path(i), reg_value_name(i),
				     reg_value_string(i));
		}
		return;
	}
	const char *sub = arg[1];
	if (!strcmp(sub, "init")) {
		/* The explicit act: a hive onto a data volume that has none. Nothing in the boot
		 * path calls this, and a volume with no hive is refused there on purpose. */
		char path[64];
		if (wm_registry_init_volume(path, sizeof path))
			outf("reg: a hive is on the volume at %s", path);
		else {
			ksnprintf(msg, sizeof(msg), "reg: no volume was initialised: %s", path);
			problem(msg);
		}
		return;
	}
	if (!strcmp(sub, "set") && argc >= 3) {
		char *eq = NULL;
		for (char *p = arg[2]; *p; p++)
			if (*p == '=')
				eq = p;
		if (!eq) {
			problem("reg: set wants <path>\\<name>=<value>, "
				"for example Software\\Emberix\\Taskbar\\Dock=2.");
			return;
		}
		*eq = '\0';
		const char *value = eq + 1;
		char *path = NULL, *name = NULL;
		if (!split_key(arg[2], &path, &name)) {
			problem("reg: a key is a path and a name, like "
				"Software\\Emberix\\Taskbar\\Dock.");
			return;
		}
		/* digits are a number, anything else is words: the store keeps the difference so a
		 * reader never has to guess what a value is */
		bool num = value[0] != '\0';
		for (const char *p = value; *p; p++)
			if (*p < '0' || *p > '9')
				num = false;
		bool stored = num ? reg_set_dword(path, name, parse_uint(value))
				  : reg_set_string(path, name, value);
		if (!stored) {
			ksnprintf(msg, sizeof(msg), "reg: %s", reg_error());
			problem(msg);
			return;
		}
		wm_apply_registry();
		outf("set %s\\%s = %s", path, name, value);
		return;
	}
	if ((!strcmp(sub, "get") || !strcmp(sub, "del")) && argc >= 3) {
		char *path = NULL, *name = NULL;
		if (!split_key(arg[2], &path, &name)) {
			problem("reg: a key is a path and a name, like "
				"Software\\Emberix\\Taskbar\\Dock.");
			return;
		}
		if (!strcmp(sub, "del")) {
			if (!reg_delete(path, name)) {
				ksnprintf(msg, sizeof(msg), "reg: %s", reg_error());
				problem(msg);
				return;
			}
			wm_apply_registry();
			outf("removed %s\\%s", path, name);
			return;
		}
		unsigned v = 0;
		char s[REG_STRING_MAX];
		if (reg_get_dword(path, name, &v))
			outf("%s\\%s = %u", path, name, v);
		else if (reg_get_string(path, name, s, sizeof(s)))
			outf("%s\\%s = \"%s\"", path, name, s);
		else {
			ksnprintf(msg, sizeof(msg), "reg: %s", reg_error());
			problem(msg);
		}
		return;
	}
	if (!strcmp(sub, "save") && argc >= 3) {
		if (!reg_save(arg[2])) {
			ksnprintf(msg, sizeof(msg), "reg: %s", reg_error());
			problem(msg);
			return;
		}
		outf("saved %u values to %s", reg_count(), arg[2]);
		return;
	}
	if (!strcmp(sub, "load") && argc >= 3) {
		if (!reg_load(arg[2])) {
			ksnprintf(msg, sizeof(msg), "reg: %s", reg_error());
			problem(msg);
			return;
		}
		wm_apply_registry();
		outf("loaded %u values from %s", reg_count(), arg[2]);
		return;
	}
	problem("reg: say 'reg', 'reg set <path>\\<name>=<value>', 'reg get <key>', "
		"'reg del <key>', 'reg save <file>' or 'reg load <file>'.");
}

static void cmd_mkdir(const char *path_arg)
{
	if (!path_arg || !path_arg[0]) {
		problem("mkdir: which folder? usage: mkdir <path>");
		return;
	}
	char full[96];
	if (path_arg[0] == '/') {
		size_t i = 0;
		while (path_arg[i] && i + 1 < sizeof(full)) {
			full[i] = path_arg[i];
			i++;
		}
		full[i] = '\0';
	} else {
		resolve_path(path_arg, full, sizeof(full));
	}
	int made = vfs_mkdirs(full);
	if (made < 0) {
		outf("mkdir: %s was not made: %s", full, vfs_error());
		return;
	}
	{
		char shown[96];
		if (!vfs_path(made, shown, sizeof shown))
			shown[0] = '\0';
		if (shown[0] && !same_ignoring_case(shown, full))
			outf("made %s; this volume stores 8.3 names, so the folder it made is %s", full,
			     shown);
		else
			outf("made %s", shown[0] ? shown : full);
	}
}

/* more: the pager without the paging. The window scrolls now (PageUp and PageDown), so the
 * useful part of a pager is the heading that says how much there is and how to read it. */
static void cmd_more(const char *path_arg)
{
	if (!path_arg || !path_arg[0]) {
		problem("more: which file? usage: more <file>");
		return;
	}
	char path[96];
	int node = resolve_path(path_arg, path, sizeof(path));
	if (node < 0) {
		outf("more: no such file: %s", path);
		return;
	}
	if (vfs_is_dir(node)) {
		outf("more: %s is a folder, not a file", path);
		return;
	}
	static char buf[768];
	size_t n = vfs_read(node, 0, buf, sizeof(buf) - 1);
	buf[n] = '\0';
	outf("-- %s, %u bytes -- (PageUp and PageDown scroll, Ctrl+L clears)", path,
	     (unsigned)vfs_size(node));
	char line[100];
	size_t len = 0;
	for (size_t i = 0; i <= n; i++) {
		if (i == n || buf[i] == '\n' || buf[i] == '\r') {
			line[len] = '\0';
			out(line);
			len = 0;
			if (i < n && buf[i] == '\r' && i + 1 < n && buf[i + 1] == '\n')
				i++;
			continue;
		}
		if (len + 1 < sizeof(line))
			line[len++] = buf[i];
	}
	if (n == sizeof(buf) - 1)
		out("-- the file is longer than one page of this reader; cat shows all of it --");
}

/* mouse: show the pointer's speed, or set it. 1 is slow and steady, 10 crosses the screen in
 * one flick; the setting also scales fast moves further than slow ones. */
static void cmd_mouse(const char *sub, const char *value)
{
#ifdef HOST_TEST
	(void)sub;
	(void)value;
	out("mouse: a host test build has no pointer.");
#else
	if (!sub || !sub[0]) {
		outf("Pointer speed: %u of 10 (mouse speed <1-10>)", desktop_mouse_speed_get());
		outf("Pointer mode: %s (mouse mode ps2|abs, or Ctrl+Alt+M)",
		     desktop_pointer_absolute() ? "absolute (vmmouse)" : "PS/2 relative");
		return;
	}
	if (!strcmp(sub, "mode")) {
		if (!value || !value[0]) {
			outf("Pointer mode: %s",
			     desktop_pointer_absolute() ? "absolute (vmmouse)" : "PS/2 relative");
			return;
		}
		bool want;
		if (!strcmp(value, "abs"))
			want = true;
		else if (!strcmp(value, "ps2"))
			want = false;
		else {
			problem("mouse mode: ps2 or abs.");
			return;
		}
		if (!desktop_pointer_mode(want)) {
			problem(want ? "mouse mode: this machine offers no absolute pointer"
				     : "mouse mode: the switch was refused");
			return;
		}
		outf("Pointer mode is now %s", want ? "absolute (vmmouse)" : "PS/2 relative");
		return;
	}
	if (strcmp(sub, "speed")) {
		problem("mouse: unknown setting. Try 'mouse speed <1-10>' or 'mouse mode ps2|abs'.");
		return;
	}
	if (!value || !value[0]) {
		outf("Pointer speed: %u of 10", desktop_mouse_speed_get());
		return;
	}
	unsigned n = (unsigned)parse_uint(value);
	if (n < 1 || n > 10) {
		problem("mouse speed: the setting is 1 to 10.");
		return;
	}
	desktop_mouse_speed(n);
	outf("Pointer speed is now %u of 10", n);
#endif
}

/* ---------- network and sound: the tested halves, and what is not wired ---------- */

#ifdef HOST_TEST
/* On the host there is no card, so `ping` talks to a simulated peer (10.0.2.2) through the same
 * link interface a driver would fill in. The output says so. */
struct sim_link {
	uint8_t frame[NET_FRAME_MAX];
	size_t len;
};
static const uint8_t sim_mac[6] = { 0x52, 0x55, 0x0A, 0x00, 0x02, 0x02 };
static bool sim_send(void *c, const uint8_t *f, size_t n)
{
	struct sim_link *s = c;
	s->len = net_respond(sim_mac, 0x0A000202u, f, n, s->frame);
	return true;
}
static size_t sim_recv(void *c, uint8_t *buf, size_t cap)
{
	struct sim_link *s = c;
	size_t n = s->len < cap ? s->len : cap;
	memcpy(buf, s->frame, n);
	s->len = 0;
	return n;
}
#endif

static bool parse_ip(const char *t, uint32_t *ip)
{
	uint32_t v = 0;
	unsigned parts = 0, cur = 0, digits = 0;
	for (const char *p = t;; p++) {
		if (*p >= '0' && *p <= '9') {
			cur = cur * 10 + (unsigned)(*p - '0');
			digits++;
			if (cur > 255 || digits > 3)
				return false;
		} else if (*p == '.' || *p == '\0') {
			if (!digits)
				return false;
			v = (v << 8) | cur;
			parts++;
			cur = digits = 0;
			if (*p == '\0')
				break;
		} else {
			return false;
		}
	}
	if (parts != 4)
		return false;
	*ip = v;
	return true;
}

/* The card and its interrupt line. The vector is off by default: `net irq on` is the only way it
 * is ever unmasked, so a boot that works today keeps working. */
/* `disk`: what the ATA probe found, and the first sector of each. The first bytes of sector 0
 * are the cheapest check that a real disk is being read at all, and the 0x55 0xAA at offset 510
 * says whether a partition table is there. */
static void cmd_disk(const char *arg)
{
	(void)arg;
	unsigned n = ata_found();
	if (n == 0) {
		out("disk: no ATA disk answered on either bus, and nothing is mounted.");
		out("      In QEMU: -drive file=disk.img,format=raw,if=ide");
		return;
	}
	outf("disk: %u disk%s found", n, n == 1 ? "" : "s");
	static const char hex[] = "0123456789abcdef";
	for (unsigned i = 0; i < n; i++) {
		const struct ata_disk *d = ata_disk(i);
		if (!d || !d->present)
			continue;
		outf("  hd%u  %s  %lu sectors, %lu MiB%s", i, d->model[0] ? d->model : "(no model)",
		     (unsigned long)d->sectors, (unsigned long)(d->sectors / 2048),
		     d->slave ? ", slave" : "");
		char name[8] = { 'h', 'd', (char)('0' + (char)i), 0, 0, 0, 0, 0 };
		struct block_dev *b = blk_find(name);
		uint8_t sec[512];
		if (!b) {
			out("        not registered as a block device");
			continue;
		}
		if (!blk_read(b, 0, 1, sec)) {
			out("        sector 0 did not read");
			continue;
		}
		char line[3 * 16 + 1];
		for (unsigned k = 0; k < 16; k++) {
			line[k * 3] = hex[sec[k] >> 4];
			line[k * 3 + 1] = hex[sec[k] & 15];
			line[k * 3 + 2] = k == 15 ? 0 : ' ';
		}
		outf("        sector 0: %s", line);
		if (sec[510] != 0x55 || sec[511] != 0xAA) {
			out("        no 55 aa at the end: not a partition table");
			continue;
		}
		struct part_table pt;
		if (!part_read(b, &pt)) {
			out("        the partition table did not read");
			continue;
		}
		if (pt.gpt) {
			out("        a GPT disk (protective entry): its partitions are not read yet");
			continue;
		}
		if (!pt.valid) {
			out("        it ends 55 aa but holds no usable partition");
			continue;
		}
		outf("        %u partition%s:", pt.count, pt.count == 1 ? "" : "s");
		for (unsigned k = 0; k < PART_MAX; k++) {
			if (!pt.p[k].used)
				continue;
			outf("          %sp%u  type %02x %s  starts at %lu, %lu sectors, %lu MiB", name,
			     k + 1, pt.p[k].type, part_type_name(pt.p[k].type),
			     (unsigned long)pt.p[k].start, (unsigned long)pt.p[k].sectors,
			     (unsigned long)(pt.p[k].sectors / 2048));
		}
	}
}

/* `mount`: put a FAT volume on a folder. Read-only, on purpose: this shows what is on the disk,
 * and nothing in this system writes to it yet. */
static void cmd_mount(const char *dev, const char *path)
{
	if (!dev || !dev[0]) {
		unsigned n = vfs_mount_count();
		if (!n) {
			out("mount: nothing mounted yet. 'disk' lists the disks; then 'mount hd1 /Disk'.");
			return;
		}
		for (unsigned i = 0; i < n; i++)
			outf("  %s", vfs_mount_line(i));
		return;
	}
	if (!path || path[0] != '/') {
		problem("mount: give a folder to mount on, like 'mount hd1 /Disk'.");
		return;
	}
	struct block_dev *b = blk_find(dev);
	if (!b) {
		problem("mount: no such disk. 'disk' lists them.");
		return;
	}
	int node = vfs_mount(b, path);
	if (node < 0) {
		problem("mount: that disk holds no FAT volume this system reads.");
		return;
	}
	outf("mounted %s on %s", dev, path);
	if (b->writable)
		out("  'ls' it to see what is on it; it can be written, and what is written stays on the disk.");
	else
		out("  'ls' it to see what is on it. It is read-only.");
}

static void cmd_net(const char *what, const char *value)
{
	if (!what) {
		outf("net: %s", net_note());
		outf("  receive vector: %s", net_irq_note());
		return;
	}
	if (strcmp(what, "irq")) {
		problem("net: try 'net' or 'net irq on|off'.");
		return;
	}
	if (!value) {
		outf("net irq: %s", net_irq_note());
		return;
	}
	bool on;
	if (!strcmp(value, "on"))
		on = true;
	else if (!strcmp(value, "off"))
		on = false;
	else {
		problem("net irq: say on or off.");
		return;
	}
	if (!net_irq_switch(net_irq_line(), on)) {
		char line[128];
		ksnprintf(line, sizeof(line), "net irq: %s", net_irq_note());
		problem(line);
	} else {
		outf("net irq: %s", net_irq_note());
	}
}

static void cmd_ping(const char *target)
{
	uint32_t ip;
	if (!target[0] || !parse_ip(target, &ip)) {
		problem("ping: give an IPv4 address, like ping 10.0.2.2");
		return;
	}
#ifdef HOST_TEST
	static struct sim_link sl;
	static const uint8_t mymac[6] = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 };
	struct net_link l = { sim_send, sim_recv, &sl };
	struct net_ping_result r;
	if (net_ping(&l, mymac, 0x0A00020Fu, ip, 4, &r))
		outf("ping %s: reply after %u polls (SIMULATED peer: this is a host build, no card)", target,
		     r.polls);
	else
		outf("ping %s: %s (simulated peer, host build)", target, r.why);
#else
	const struct net_link *l = net_active_link();
	if (!l) {
		/* say exactly what the driver found, and nothing more */
		outf("ping %s: no link. %s", target, net_note());
		return;
	}
	struct net_ping_result r;
	static const uint8_t mymac[6] = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 };
	if (net_ping(l, mymac, net_my_ip(), ip, 2000, &r))
		outf("ping %s: reply after %u polls", target, r.polls);
	else
		outf("ping %s: %s", target, r.why);
#endif
}


#ifndef HOST_TEST
static uint32_t shell_ms(void)
{
	return (uint32_t)(eclock_monotonic_ns() / 1000000u);
}
#endif

/* wget <url> [file]: the body goes straight to the disk, and the digest is taken from the disk. */
static void cmd_wget(const char *url, const char *save)
{
	char path[96];
	if (!url[0]) {
		problem("wget: give a URL, like wget http://example.com/file.bin");
		return;
	}
	if (save[0]) {
		if (save[0] != '/') {
			/* relative names land in the user's folder */
			size_t n = 0;
			const char *pre = "/Home/";
			while (pre[n]) {
				path[n] = pre[n];
				n++;
			}
			for (size_t i = 0; save[i] && n + 1 < sizeof path; i++)
				path[n++] = save[i];
			path[n] = '\0';
		} else {
			size_t n = 0;
			while (save[n] && n + 1 < sizeof path) {
				path[n] = save[n];
				n++;
			}
			path[n] = '\0';
		}
	} else {
		/* no name given: the last part of the URL's path, in /Home */
		const char *last = NULL;
		for (const char *p = url; *p; p++)
			if (*p == '/' && p[1] && p[1] != '/')
				last = p + 1;
		size_t n = 0;
		const char *pre = "/Home/";
		while (pre[n]) {
			path[n] = pre[n];
			n++;
		}
		if (last && last[0]) {
			for (size_t i = 0; last[i] && last[i] != '?' && n + 1 < sizeof path; i++)
				path[n++] = last[i];
		} else {
			const char *idx = "index.html";
			for (size_t i = 0; idx[i] && n + 1 < sizeof path; i++)
				path[n++] = idx[i];
		}
		path[n] = '\0';
	}
#ifdef HOST_TEST
	out("wget: this is the host build, so there is no card to download through.");
	out("  the stack itself is proved by tests/test_netstack (DHCP, DNS, TCP, HTTP, md5, wget)");
#else
	const struct net_link *l = net_active_link();
	if (!l) {
		outf("wget %s: no link. %s", url, net_note());
		return;
	}
	static struct netif nif;
	static bool made;
	if (!made) {
		static const uint8_t mymac[6] = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 };
		netif_init(&nif, l, mymac);
		nif.clock = shell_ms;
		made = true;
	}
	char hex[33], err[96];
	size_t bytes = 0;
	err[0] = '\0';
	outf("wget %s -> %s", url, path);
	if (wget_to_file(&nif, url, path, hex, &bytes, err, sizeof err, 8000)) {
		outf("  %u bytes on the disk, md5 %s", (unsigned)bytes, hex);
		outf("  %u frames out, %u in", (unsigned)nif.tx_frames, (unsigned)nif.rx_frames);
	} else {
		problem(err[0] ? err : "the transfer did not finish");
	}
#endif
}

static void cmd_beep(const char *arg)
{
	unsigned hz = 440;
	if (arg[0]) {
		hz = 0;
		for (const char *p = arg; *p; p++) {
			if (*p < '0' || *p > '9' || hz > 20000) {
				problem("beep: give a frequency in Hz, like beep 440");
				return;
			}
			hz = hz * 10 + (unsigned)(*p - '0');
		}
	}
	if (hz < 20 || hz > 20000) {
		problem("beep: the frequency must be between 20 and 20000 Hz");
		return;
	}
	static int16_t buf[2205];
	pcm_sine(buf, 2205, 44100, hz, 16000);
	int peak;
	unsigned rz;
	pcm_stats(buf, 2205, &peak, &rz);
	outf("beep: rendered 50 ms of %u Hz (peak %d, %u cycles counted).", hz, peak, rz);
	if (audio_play(buf, 2205))
		outf("  played it: %s", audio_note());
	else
		outf("  not played: %s", audio_note());
}

/* ---------- the driver layer ---------- */

static void cmd_pci(void)
{
	const struct drvmgr *m = drvmgr_state();
	if (!m->started) {
		problem("pci: no host bridge answered on 0:0.0, so there is no bus to list.");
		return;
	}
	outf("PCI: %u device%s%s", m->bus.count, m->bus.count == 1 ? "" : "s",
	     m->bus.truncated ? " (the table is full)" : "");
	for (unsigned i = 0; i < m->bus.count; i++) {
		const struct pci_device *d = &m->bus.dev[i];
		outf("  %02x:%02x.%u  %04x:%04x  %-18s  irq %u  bar0 %#x", d->bus, d->slot, d->func,
		     d->vendor, d->device, pci_class_name(d->class_code, d->subclass),
		     d->irq, (unsigned)d->bar[0]);
	}
}

static void cmd_drivers(void)
{
	const struct drvmgr *m = drvmgr_state();
	if (!m->started)
		out("No PCI bus was found: no device is bound.");
	outf("Driver files: %u read from %s, %u driver%s, %u line%s refused", m->files, DRVMGR_DIR,
	     m->infs.count, m->infs.count == 1 ? "" : "s", m->infs.errors,
	     m->infs.errors == 1 ? "" : "s");
	for (unsigned i = 0; i < m->infs.count; i++) {
		const struct inf_driver *d = &m->infs.drv[i];
		outf("  %-18s %-16s %04x:%04x class %04x order %u  [%s]", d->name, d->module,
		     (unsigned)d->vendor, (unsigned)d->device, (unsigned)d->class_code,
		     d->order, d->source);
	}
	for (unsigned i = 0; i < m->infs.errors && i < INF_MAX_ERRORS; i++)
		outf("  refused: %s", m->infs.error[i]);
	outf("Bound: %u device%s", m->binds, m->binds == 1 ? "" : "s");
	for (unsigned i = 0; i < m->binds; i++) {
		const struct drv_bind *b = &m->bind[i];
		outf("  %s -> %s (%s): %s", b->device, b->driver, b->module, b->note);
	}
	if (m->unbound)
		outf("  %u device%s of a class we drive had no driver file", m->unbound,
		     m->unbound == 1 ? "" : "s");
	if (m->disp.kind != DISPLAY_NONE)
		outf("Display: %s, %dx%d, %u bpp%s", m->disp.name, m->disp.cur.width,
		     m->disp.cur.height, m->disp.cur.bpp,
		     m->disp.can_set_mode ? ", can set modes" : ", the firmware's mode");
	if (m->net.kind != NET_NONE)
		outf("Network: %s, %s", m->net.name, m->net.note);
	if (m->audio.kind != AUDIO_NONE)
		outf("Audio: %s, %s", m->audio.name, m->audio.note);
	out("Modules this kernel carries (an INF's module= must name one):");
	char line[96];
	line[0] = '\0';
	for (unsigned i = 0; i < drvmgr_module_count(); i++) {
		size_t used = strlen(line);
		ksnprintf(line + used, sizeof(line) - used, "%s%s", used ? ", " : "  ",
			  drvmgr_module_name(i));
	}
	out(line);
	out("A driver file cannot add code: loading a binary driver is not implemented.");
}

static void cmd_driver(const char *sub, const char *value)
{
	const char *why = "";
	if (!sub || !sub[0] || !strcmp(sub, "list")) {
		cmd_drivers();
		return;
	}
	if (!strcmp(sub, "install")) {
		if (!value || !value[0]) {
			problem("driver install <file>: which file?");
			return;
		}
		char path[96];
		int node = resolve_path(value, path, sizeof(path));
		if (node < 0) {
			problem("driver install: no such file.");
			return;
		}
		size_t size = vfs_size(node);
		static char text[DRVMGR_TEXT_MAX];
		if (size == 0 || size >= sizeof(text)) {
			problem("driver install: the file is empty or too large for a driver file.");
			return;
		}
		if (vfs_read(node, 0, text, size) != size) {
			problem("driver install: the file could not be read.");
			return;
		}
		const char *name = path;
		for (const char *p = path; *p; p++)
			if (*p == '/')
				name = p + 1;
		if (drvmgr_install(name, text, size, &why))
			outf("Driver installed as %s/%s: %s", DRVMGR_DIR, name, why);
		else
			problem(why[0] ? why : "driver install: refused");
		return;
	}
	if (!strcmp(sub, "remove")) {
		if (!value || !value[0]) {
			problem("driver remove <name>: which driver? 'drivers' lists them.");
			return;
		}
		if (drvmgr_remove(value, &why))
			outf("Driver %s: %s. The device is unbound until a file claims it again.",
			     value, why);
		else
			problem(why[0] ? why : "driver remove: refused");
		return;
	}
	problem("driver: install <file>, remove <name>, or list.");
}

/* The notification area, from the shell, so the tray can be shown growing and shrinking: `tray add`
 * registers an icon through the same call a program uses, `tray drop` removes the newest one, and
 * `tray list` says what the tray holds and how wide it is. */
static int tray_demo_id;

static void cmd_tray(const char *sub)
{
	if (!sub || !sub[0] || !strcmp(sub, "list")) {
		outf("Tray: %u icon(s), %d px wide, handles:", wm_tray_count(), wm_tray_width());
		if (tray_demo_id)
			outf("  %d  the shell's demo icon", tray_demo_id);
		return;
	}
	if (!strcmp(sub, "add")) {
		if (tray_demo_id) {
			problem("tray: the demo icon is already in the tray; 'tray drop' takes it out.");
			return;
		}
		int id = wm_tray_add(NULL, "the shell's demo icon");
		if (!id) {
			problem("tray: full; nothing was added.");
			return;
		}
		tray_demo_id = id;
		outf("Tray: added handle %d; the tray is now %u icon(s), %d px wide", id,
		     wm_tray_count(), wm_tray_width());
		return;
	}
	if (!strcmp(sub, "drop")) {
		if (!tray_demo_id) {
			problem("tray: the demo icon is not in the tray; 'tray add' puts it in.");
			return;
		}
		int id = tray_demo_id;
		if (!wm_tray_remove(id)) {
			problem("tray: the icon was not there when it was removed.");
			return;
		}
		tray_demo_id = 0;
		outf("Tray: removed handle %d; the tray is now %u icon(s), %d px wide", id,
		     wm_tray_count(), wm_tray_width());
		return;
	}
	problem("tray: try 'tray', 'tray add' or 'tray drop'.");
}

static void cmd_display(const char *sub, const char *value)
{
	const struct drvmgr *m = drvmgr_state();
	if (!sub || !sub[0]) {
		if (m->disp.kind == DISPLAY_NONE) {
			problem("display: no display driver is bound (no framebuffer).");
			return;
		}
		outf("Display driver: %s%s", m->disp.name,
		     m->disp.can_set_mode ? " (can set modes)" : " (keeps the firmware's mode)");
		outf("  mode %dx%d, %u bpp, pitch %u, base %#x", m->disp.cur.width,
		     m->disp.cur.height, m->disp.cur.bpp, (unsigned)m->disp.cur.pitch,
		     (unsigned)m->disp.cur.base);
		outf("  the firmware's mode was %dx%d", m->fw.width, m->fw.height);
		if (m->disp.dispi_id)
			outf("  Bochs VBE extensions, id %#x", (unsigned)m->disp.dispi_id);
		out("The resolution is fixed at image build time: the display driver's file asks");
		out("for it at boot, and this tree lives in RAM, so a mode written here would be");
		out("gone by the next boot. It is not offered as a command that changes nothing.");
		return;
	}
	if (strcmp(sub, "mode")) {
		problem("display: try 'display'.");
		return;
	}
	(void)value;
	problem("display: the resolution is fixed at image build time; it cannot be changed here.");
}

static void cmd_icons(void)
{
	unsigned ok = icons_init();
	outf("Shared icon file: %u of %u icons decoded, from %s", ok, (unsigned)ICON_COUNT,
	     icons_source());
	outf("  %s", icons_note());
	out("  /System/icons.icx holds the pack: a directory of ids, then one PNG per icon.");
}

static void cmd_mem(void)
{
	struct heap_stats st;
	heap_get_stats(&st);
	outf("Heap: %llu slab pages, %llu large pages", (unsigned long long)st.slab_pages,
	     (unsigned long long)st.large_pages);
	outf("  %llu allocations, %llu frees, %llu failures", (unsigned long long)st.allocs,
	     (unsigned long long)st.frees, (unsigned long long)st.failures);
	out(heap_check() ? "  the heap checks out" : "  the heap does NOT check out");
}

static void cmd_date(void)
{
#ifdef HOST_TEST
	problem("date: a host test build has no CMOS clock to read.");
	return;
#else
	struct ember_date d;
	if (!rtc_read(&d)) {
		problem("date: the clock is not readable on this machine.");
		return;
	}
	char buf[40];
	ember_date_format(&d, buf, sizeof(buf));
	outf("%s (read from the CMOS clock, taken as UTC)", buf);
#endif
}

static void cmd_history(void)
{
	if (history_count == 0) {
		out("history: nothing yet.");
		return;
	}
	unsigned shown = history_count < SHELL_HISTORY ? history_count : SHELL_HISTORY;
	for (unsigned i = 0; i < shown; i++) {
		unsigned idx = (history_count - shown + i) % SHELL_HISTORY;
		outf("  %u  %s", i + 1, history[idx]);
	}
}

static void cmd_which(const char *name)
{
	if (!name || !name[0]) {
		problem("which: which command? usage: which <command>");
		return;
	}
	const struct shell_cmd *c = cmd_find(name);
	if (c) {
		usage_one(c);
		return;
	}
	const struct shell_cmd *only = cmd_unique_prefix(name);
	if (only) {
		outf("which: '%s' is not a command; did you mean '%s'?", name, only->name);
		return;
	}
	outf("which: '%s' is not a command. 'help' lists them.", name);
}

static void usage(void)
{
	out("Commands (Tab completes a name, Up and Down walk the history):");
	for (unsigned i = 0; i < NCOMMANDS; i++) {
		char line[120];
		int n = ksnprintf(line, sizeof(line), "  %s %s", commands[i].name, commands[i].args);
		if (n < 0)
			n = 0;
		if (n > 0 && line[n - 1] == ' ')
			n--;                    /* no arguments: no trailing space */
		line[n] = '\0';
		/* the summary follows on the same line, in the form help screens use */
		line[n++] = ' ';
		line[n++] = '-';
		line[n++] = ' ';
		const char *sum = commands[i].summary;
		while (*sum && n + 1 < (int)sizeof(line))
			line[n++] = *sum++;
		line[n] = '\0';
		out(line);
	}
	out("Paths may be relative to the current folder. Every error names its command.");
}

static void usage_one(const struct shell_cmd *c)
{
	outf("%s %s", c->name, c->args);
	outf("  %s", c->summary);
}

/* ---------- variables, aliases, pipes, redirection and scripts --------------------------------
 *
 * The shell grew a small language. It is honest about what it is: pipes carry text between the
 * shell's own commands (there are no processes to connect), redirection writes that text to a
 * file, variables expand before the line is parsed, an alias stands in for a command word, and a
 * script is a file of lines run in order. There is no control flow yet: no if, no while, no
 * substitutions other than $NAME and ${NAME}.
 */
#define SHELL_VARS 8
#define SHELL_ALIASES 8
#define SHELL_CAPTURE 8192

struct shell_var {
	bool used;
	char name[24];
	char value[64];
};

static struct shell_var svars[SHELL_VARS];
static struct shell_var saliases[SHELL_ALIASES];
static const char *pipe_in;
static int source_depth;

static void exec_one(const char *line);

static struct shell_var *var_find(struct shell_var *tab, unsigned n, const char *name)
{
	for (unsigned i = 0; i < n; i++)
		if (tab[i].used && !strcmp(tab[i].name, name))
			return &tab[i];
	return NULL;
}

static bool var_set(struct shell_var *tab, unsigned n, const char *name, const char *value)
{
	struct shell_var *v = var_find(tab, n, name);
	if (!v)
		for (unsigned i = 0; i < n; i++)
			if (!tab[i].used) {
				v = &tab[i];
				break;
			}
	if (!v)
		return false;
	v->used = true;
	size_t i = 0;
	while (name[i] && i + 1 < sizeof(v->name)) {
		v->name[i] = name[i];
		i++;
	}
	v->name[i] = 0;
	i = 0;
	while (value[i] && i + 1 < sizeof(v->value)) {
		v->value[i] = value[i];
		i++;
	}
	v->value[i] = 0;
	return true;
}

static bool name_char(char c, bool first)
{
	if (c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))
		return true;
	if (!first && c >= '0' && c <= '9')
		return true;
	return false;
}

/* $NAME and ${NAME} become their value; a name that is not set is left as written, so a line
 * with a dollar sign in it is not mangled. */
static void expand(const char *in, char *out, size_t cap)
{
	size_t o = 0;
	for (size_t i = 0; in[i] && o + 1 < cap;) {
		if (in[i] != '$') {
			out[o++] = in[i++];
			continue;
		}
		size_t j = i + 1;
		bool brace = false;
		if (in[j] == '{') {
			brace = true;
			j++;
		}
		char name[24];
		size_t n = 0;
		while (in[j] && name_char(in[j], n == 0) && n + 1 < sizeof(name))
			name[n++] = in[j++];
		name[n] = 0;
		if (brace) {
			if (in[j] != '}') {
				out[o++] = in[i++];
				continue;
			}
			j++;
		}
		struct shell_var *v = n ? var_find(svars, SHELL_VARS, name) : NULL;
		if (!v) {
			out[o++] = in[i++];
			continue;
		}
		for (size_t k = 0; v->value[k] && o + 1 < cap; k++)
			out[o++] = v->value[k];
		i = j;
	}
	out[o] = 0;
}

/* Run one stage of a pipeline: the alias on its command word, then the command itself with
 * `pipe_in` as its input. What it prints lands in `capture`. */
static void run_stage(const char *stage)
{
	char work[192];
	const char *p = stage;
	while (*p == ' ')
		p++;
	char word[24];
	size_t w = 0;
	while (p[w] && p[w] != ' ' && w + 1 < sizeof(word)) {
		word[w] = p[w];
		w++;
	}
	word[w] = 0;
	struct shell_var *a = var_find(saliases, SHELL_ALIASES, word);
	size_t k = 0;
	if (a) {
		for (size_t i = 0; a->value[i] && k + 1 < sizeof(work); i++)
			work[k++] = a->value[i];
		const char *tail = p + w;
		while (*tail == ' ')
			tail++;
		if (*tail && k + 1 < sizeof(work))
			work[k++] = ' ';
		for (; *tail && k + 1 < sizeof(work); tail++)
			work[k++] = *tail;
	} else {
		for (; *p && k + 1 < sizeof(work); p++)
			work[k++] = *p;
	}
	work[k] = 0;
	while (k > 0 && work[k - 1] == ' ')
		work[--k] = 0;   /* a stage keeps no trailing space: 'echo hi > f' writes 'hi' */
	capturing = true;
	capture_len = 0;
	capture[0] = 0;
	exec_one(work);
	capturing = false;
}

static bool text_has(const char *a, const char *b, const char *needle)
{
	size_t n = strlen(needle);
	if (!n)
		return true;
	for (const char *p = a; p + n <= b; p++) {
		size_t k = 0;
		while (k < n && p[k] == needle[k])
			k++;
		if (k == n)
			return true;
	}
	return false;
}

static void emit_capture(void)
{
	struct wm_window *w = win();
	if (!w)
		return;
	size_t i = 0;
	char line[200];
	while (capture[i]) {
		size_t k = 0;
		while (capture[i] && capture[i] != 10 && k + 1 < sizeof(line))
			line[k++] = capture[i++];
		line[k] = 0;
		if (capture[i] == 10)
			i++;
		wm_write_line(w, line);
	}
}

static void capture_to_file(const char *path_arg, bool append)
{
	char path[96];
	int node = resolve_path(path_arg, path, sizeof(path));
	if (node < 0) {
		char dir[96], name[48];
		if (!split_path(path_arg, dir, sizeof(dir), name, sizeof(name))) {
			problem("redirect: that is not a file path.");
			return;
		}
		int d = vfs_find(dir);
		if (d < 0 || !vfs_is_dir(d)) {
			outf("redirect: no such folder: %s", dir);
			return;
		}
		node = vfs_create(d, name);
		if (node < 0) {
			outf("redirect: could not create %s", path);
			return;
		}
	}
	if (append) {
		size_t at = vfs_size(node);
		if (vfs_write(node, at, capture, capture_len) != capture_len) {
			outf("redirect: %s did not take the text", path);
			return;
		}
	} else if (!vfs_set_contents(node, capture, capture_len)) {
		outf("redirect: %s did not take the text", path);
	}
}

/* The line the user typed, in the order a shell reads it: variables, then the assignment test,
 * then the pipeline, then the redirection. */
void shell_exec(const char *line)
{
	char ex[512];
	expand(line, ex, sizeof(ex));
	const char *p = ex;
	while (*p == ' ')
		p++;
	if (!*p || *p == '#')
		return;
	size_t n = 0;
	while (p[n] && name_char(p[n], n == 0))
		n++;
	if (n > 0 && p[n] == '=') {
		char name[24];
		size_t i = 0;
		while (i < n && i + 1 < sizeof(name)) {
			name[i] = p[i];
			i++;
		}
		name[i] = 0;
		if (!var_set(svars, SHELL_VARS, name, p + n + 1))
			problem("set: the shell holds eight variables and they are all taken.");
		return;
	}
	/* a nested call gets its own buffer */
	if (exec_depth + 2 < SHELL_CAP_DEPTH) {
		exec_depth++;
		capture = capbuf[exec_depth];
		prev_cap = capbuf[(exec_depth + 1) % SHELL_CAP_DEPTH];
	}
	char stages[4][192];
	unsigned count = 0;
	const char *s = p;
	while (*s && count < 4) {
		size_t k = 0;
		while (*s && *s != '|' && k + 1 < sizeof(stages[0]))
			stages[count][k++] = *s++;
		while (k > 0 && stages[count][k - 1] == ' ')
			stages[count][--k] = 0;
		stages[count][k] = 0;
		if (*s == '|')
			s++;
		count++;
	}
	if (count == 0)
		return;
	/* a redirect on the last stage: > writes, >> appends */
	char target[96];
	target[0] = 0;
	bool append = false;
	{
		char *last = stages[count - 1];
		for (size_t i = 0; last[i]; i++)
			if (last[i] == '>') {
				bool two = last[i + 1] == '>';
				size_t k = 0;
				for (size_t j = i + (two ? 2 : 1); last[j] && k + 1 < sizeof(target); j++)
					if (last[j] != ' ')
						target[k++] = last[j];
				target[k] = 0;
				append = two;
				last[i] = 0;
				break;
			}
	}
	/* each stage's output is copied out before the next stage clears the capture buffer,
	 * so a pipe really carries the previous stage's text */
	for (unsigned i = 0; i < count; i++) {
		run_stage(stages[i]);
		size_t c = capture_len < SHELL_CAPTURE - 1 ? capture_len : SHELL_CAPTURE - 1;
		memcpy(prev_cap, capture, c);
		prev_cap[c] = 0;
		pipe_in = prev_cap;
	}
	if (target[0])
		capture_to_file(target, append);
	else
		emit_capture();
	pipe_in = NULL;
	if (exec_depth > 0) {
		exec_depth--;
		capture = capbuf[exec_depth];
		prev_cap = capbuf[(exec_depth + 1) % SHELL_CAP_DEPTH];
	}
}
static void exec_one(const char *line)
{
	char arg[3][96];
	unsigned argc = 0;
	memset(arg, 0, sizeof(arg));
	const char *p = line;
	while (*p && argc < 3) {
		while (*p == ' ')
			p++;
		if (!*p)
			break;
		size_t n = 0;
		while (*p && *p != ' ' && n + 1 < sizeof(arg[0]))
			arg[argc][n++] = *p++;
		arg[argc][n] = '\0';
		argc++;
	}
	if (argc == 0)
		return;
	const char *cmd = arg[0];
	/* everything after the command word, for echo and msgbox */
	const char *rest = line;
	while (*rest && *rest != ' ')
		rest++;
	while (*rest == ' ')
		rest++;

	if (!strcmp(cmd, "echo")) {
		out(rest);
	} else if (!strcmp(cmd, "set")) {
		if (!rest[0]) {
			unsigned shown = 0;
			for (unsigned i = 0; i < SHELL_VARS; i++)
				if (svars[i].used) {
					outf("%s=%s", svars[i].name, svars[i].value);
					shown++;
				}
			if (!shown)
				out("set: nothing set yet. NAME=value sets one.");
		} else {
			char name[24];
			unsigned k = 0;
			while (rest[k] && rest[k] != ' ' && k + 1 < sizeof(name)) {
				name[k] = rest[k];
				k++;
			}
			name[k] = 0;
			const char *v = rest + k;
			while (*v == ' ')
				v++;
			if (!var_set(svars, SHELL_VARS, name, v))
				problem("set: the shell holds eight variables and they are all taken.");
		}
	} else if (!strcmp(cmd, "unset")) {
		struct shell_var *v = arg[1][0] ? var_find(svars, SHELL_VARS, arg[1]) : NULL;
		if (v)
			v->used = false;
		else
			outf("unset: %s is not set", arg[1]);
	} else if (!strcmp(cmd, "alias")) {
		if (!rest[0]) {
			unsigned shown = 0;
			for (unsigned i = 0; i < SHELL_ALIASES; i++)
				if (saliases[i].used) {
					outf("%s=%s", saliases[i].name, saliases[i].value);
					shown++;
				}
			if (!shown)
				out("alias: none yet. alias name=command sets one.");
		} else {
			char name[24];
			unsigned k = 0;
			while (rest[k] && rest[k] != '=' && rest[k] != ' ' && k + 1 < sizeof(name)) {
				name[k] = rest[k];
				k++;
			}
			name[k] = 0;
			const char *v = rest + k;
			while (*v == ' ')
				v++;
			if (*v == '=')
				v++;
			while (*v == ' ')
				v++;
			if (!name[0] || !v[0])
				problem("alias: usage is alias name=command");
			else if (!var_set(saliases, SHELL_ALIASES, name, v))
				problem("alias: the shell holds eight aliases and they are all taken.");
		}
	} else if (!strcmp(cmd, "unalias")) {
		struct shell_var *v = arg[1][0] ? var_find(saliases, SHELL_ALIASES, arg[1]) : NULL;
		if (v)
			v->used = false;
		else
			outf("unalias: %s is not an alias", arg[1]);
	} else if (!strcmp(cmd, "source")) {
		char path[96];
		int node = arg[1][0] ? resolve_path(arg[1], path, sizeof(path)) : -1;
		if (node < 0) {
			problem("source: no such file.");
		} else if (source_depth >= 4) {
			problem("source: scripts are already four deep.");
		} else {
			source_depth++;
			size_t size = vfs_size(node);
			bool was = capturing;
			capturing = false;      /* a script writes to the window, line by line */
			/* one line at a time: read to a newline, a NUL or the end of the file, then run
			 * that line. Every line runs exactly once, and the last line runs whether or not
			 * the file ends with a newline. */
			size_t off = 0;
			while (off < size) {
				char sline[192];
				size_t k = 0;
				while (off < size && k + 1 < sizeof(sline)) {
					char c = 0;
					if (vfs_read(node, off, &c, 1) != 1) {
						off = size;
						break;
					}
					off++;
					if (c == 10 || c == 0)
						break;
					sline[k++] = c;
				}
				while (k > 0 && (sline[k - 1] == 13 || sline[k - 1] == ' '))
					k--;
				sline[k] = 0;
				if (k)
					shell_exec(sline);
			}
			capturing = was;
			source_depth--;
		}
	} else if (!strcmp(cmd, "wc")) {
		char buf[256];
		const char *text = pipe_in;
		if (!text) {
			char path[96];
			int node = arg[1][0] ? resolve_path(arg[1], path, sizeof(path)) : -1;
			if (node < 0) {
				problem("wc: nothing to count: pipe something in or name a file.");
				return;
			}
			size_t size = vfs_size(node);
			size_t got = size < sizeof(buf) - 1 ? size : sizeof(buf) - 1;
			if (vfs_read(node, 0, buf, got) != got)
				got = 0;
			buf[got] = 0;
			text = buf;
		}
		unsigned lines = 0, words = 0;
		size_t bytes = 0;
		bool inword = false;
		for (const char *q = text; *q; q++) {
			bytes++;
			if (*q == 10)
				lines++;
			if (*q == ' ' || *q == 10) {
				inword = false;
			} else if (!inword) {
				words++;
				inword = true;
			}
		}
		outf("%u lines, %u words, %u bytes", lines, words, (unsigned)bytes);
	} else if (!strcmp(cmd, "grep")) {
		char buf[512];
		const char *needle = arg[1];
		const char *text = pipe_in;
		if (!needle[0]) {
			problem("grep: which text should a line contain?");
			return;
		}
		if (!text) {
			char path[96];
			int node = arg[2][0] ? resolve_path(arg[2], path, sizeof(path)) : -1;
			if (node < 0) {
				problem("grep: nothing to search: pipe something in, or name a file after the text.");
				return;
			}
			size_t size = vfs_size(node);
			size_t got = size < sizeof(buf) - 1 ? size : sizeof(buf) - 1;
			if (vfs_read(node, 0, buf, got) != got)
				got = 0;
			buf[got] = 0;
			text = buf;
		}
		const char *q = text;
		char gline[200];
		while (*q) {
			const char *e = q;
			while (*e && *e != 10)
				e++;
			if (text_has(q, e, needle)) {
				size_t k = 0;
				for (const char *r = q; r < e && k + 1 < sizeof(gline); r++)
					gline[k++] = *r;
				gline[k] = 0;
				out(gline);
			}
			q = *e ? e + 1 : e;
		}
	} else if (!strcmp(cmd, "help")) {
		if (argc >= 2) {
			const struct shell_cmd *c = cmd_find(arg[1]);
			if (c)
				usage_one(c);
			else
				problem("help: no such command. 'help' lists them all.");
		} else {
			usage();
		}
	} else if (!strcmp(cmd, "ver")) {
		const struct nt_version *v = ntv_current();
		const struct personality *per = personality_current();
		outf("Emberix %s", EMBERIX_VERSION);
		outf("Personality %s: %s", per->name, per->label);
		outf("Reports itself as %s: NT %u.%u build %u", v->name, v->major, v->minor, v->build);
	} else if (!strcmp(cmd, "personality")) {
		if (argc < 2) {
			const struct personality *cur = personality_current();
			outf("Personality: %s - %s", cur->name, cur->label);
			for (unsigned i = 0; i < personality_count(); i++) {
				const struct personality *pp = &personality_all()[i];
				outf("  %-8s %-26s %s%s", pp->name, pp->label, pp->note,
				     i == personality_index() ? "  <- now" : "");
			}
			out("A personality sets the version the DLL layer answers for: a call that arrived");
			out("in a later Windows is refused by name, the way a real system refuses it.");
		} else if (personality_select_name(arg[1])) {
			const struct personality *pp = personality_current();
			const struct nt_version *v = ntv_current();
			outf("Now %s: reporting NT %u.%u build %u", pp->label, v->major, v->minor, v->build);
			outf("  %s", pp->note);
		} else {
			problem("personality: no such personality. Try win32, win32-7 or winxp.");
		}
	} else if (!strcmp(cmd, "ntver")) {
		if (argc < 2) {
			const struct nt_version *v = ntv_current();
			outf("Reporting NT %u.%u build %u (%s). Options:", v->major, v->minor, v->build,
			     v->name);
			for (unsigned i = 0; i < ntv_count(); i++)
				outf("  %s", ntv_all()[i].short_name);
		} else if (ntv_select_name(arg[1])) {
			const struct nt_version *v = ntv_current();
			outf("Now reporting %s: NT %u.%u build %u", v->name, v->major, v->minor,
			     v->build);
		} else {
			problem("ntver: no such version. Try 11, 11-23h2, 10, 8.1, 7 or xp.");
		}
	} else if (!strcmp(cmd, "ls") || !strcmp(cmd, "dir")) {
		cmd_ls(arg[1][0] ? arg[1] : NULL);
	} else if (!strcmp(cmd, "cd")) {
		char path[96];
		int node = arg[1][0] ? resolve_path(arg[1], path, sizeof(path)) : vfs_find("/");
		if (node < 0 || !vfs_is_dir(node)) {
			problem("cd: no such folder.");
		} else {
			vfs_path(node, cwd, sizeof(cwd));
			outf("now in %s", cwd);
		}
	} else if (!strcmp(cmd, "more")) {
		cmd_more(arg[1][0] ? arg[1] : NULL);
	} else if (!strcmp(cmd, "cat")) {
		cmd_cat(arg[1][0] ? arg[1] : NULL);
	} else if (!strcmp(cmd, "open")) {
		cmd_open(arg[1][0] ? arg[1] : NULL);
	} else if (!strcmp(cmd, "files")) {
		char path[96];
		int node = arg[1][0] ? resolve_path(arg[1], path, sizeof(path)) : vfs_find(cwd);
		if (app_open_files(node))
			out("file manager opened");
		else
			problem("files: no free window.");
	} else if (!strcmp(cmd, "settings")) {
		if (app_open_settings())
			out("settings opened");
		else
			problem("settings: no free window.");
	} else if (!strcmp(cmd, "mines") || !strcmp(cmd, "snake") || !strcmp(cmd, "lights")) {
		enum game_kind k = cmd[0] == 'm' ? GAME_MINES
				   : cmd[0] == 's' ? GAME_SNAKE : GAME_LIGHTS;
		if (app_open_game(k))
			outf("%s: arrows or wasd move, space acts, f flags, r restarts",
			     game_name(k));
		else
			problem("no free window for a game");
	} else if (!strcmp(cmd, "smoke")) {
		struct smoke_report sr;
		smoke_run(&sr);
		out(sr.summary);
		for (unsigned i = 0; i < sr.n; i++)
			outf("  %-11s %-11s %s", sr.line[i].state == SMOKE_PASS ? "PASS" :
			     sr.line[i].state == SMOKE_FAIL ? "FAIL" :
			     sr.line[i].state == SMOKE_NOT_RUN ? "NOT RUN" : "UNSUPPORTED",
			     sr.line[i].name, sr.line[i].detail);
		if (!capturing)
			smoke_show(&sr);
	} else if (!strcmp(cmd, "debug")) {
		const char *what = argc > 1 ? arg[1] : NULL;
		if (what && !strcmp(what, "on"))
			kernel_debug = true;
		else if (what && !strcmp(what, "off"))
			kernel_debug = false;
		else if (what && what[0]) {
			out("debug [on|off]: on shows the loader's probes, off hides them");
			return;
		}
		outf("Debug probes: %s", kernel_debug ? "on" : "off");
	} else if (!strcmp(cmd, "net")) {
		cmd_net(argc > 1 ? arg[1] : NULL, argc > 2 ? arg[2] : NULL);
	} else if (!strcmp(cmd, "disk")) {
		cmd_disk(argc > 1 ? arg[1] : NULL);
	} else if (!strcmp(cmd, "mount")) {
		cmd_mount(argc > 1 ? arg[1] : NULL, argc > 2 ? arg[2] : NULL);
	} else if (!strcmp(cmd, "wget")) {
		cmd_wget(arg[1], arg[2]);
	} else if (!strcmp(cmd, "ping")) {
		cmd_ping(arg[1]);
	} else if (!strcmp(cmd, "beep")) {
		cmd_beep(arg[1]);
	} else if (!strcmp(cmd, "gl")) {
		struct app *ga = app_open_gl();
		if (!ga) {
			problem("gl: no free window.");
		} else {
			if (arg[1][0] && !strcmp(arg[1], "pause"))
				ga->gl_paused = true;
			outf("gl: a cube, 12 triangles a frame, drawn by the software rasteriser");
			out("  space pauses, left/right turn it by hand");
		}
	} else if (!strcmp(cmd, "vk")) {
		struct app *va = app_open_vk();
		if (!va) {
			problem("vk: no free window.");
		} else {
			if (arg[1][0] && !strcmp(arg[1], "pause"))
				va->vk_paused = true;
			outf("vk: a cube through pipelines, a descriptor set and one command buffer a frame");
			out("  space pauses, left/right turn it by hand");
		}
	} else if (!strcmp(cmd, "exe")) {
		cmd_exe(arg[1][0] ? arg[1] : "/Programs/test.exe", false);
	} else if (!strcmp(cmd, "exe3")) {
		cmd_exe(arg[1][0] ? arg[1] : "/Apps/notepad.exe", true);
	} else if (!strcmp(cmd, "pci")) {
		cmd_pci();
	} else if (!strcmp(cmd, "drivers")) {
		cmd_drivers();
	} else if (!strcmp(cmd, "driver")) {
		cmd_driver(argc > 1 ? arg[1] : NULL, argc > 2 ? arg[2] : NULL);
	} else if (!strcmp(cmd, "tray")) {
		cmd_tray(argc > 1 ? arg[1] : NULL);
	} else if (!strcmp(cmd, "display")) {
		cmd_display(argc > 1 ? arg[1] : NULL, argc > 2 ? arg[2] : NULL);
	} else if (!strcmp(cmd, "dlls")) {
		cmd_dlls();
	} else if (!strcmp(cmd, "resolve")) {
		cmd_resolve(argc > 1 ? arg[1] : NULL, argc > 2 ? arg[2] : NULL);
	} else if (!strcmp(cmd, "pe")) {
		cmd_pe(arg[1][0] ? arg[1] : NULL);
	} else if (!strcmp(cmd, "peimports")) {
#ifdef HOST_TEST
		cmd_peimports(argc > 1 ? arg[1] : NULL);
#else
		out("peimports: the binding table is a host test-bed tool. In the kernel an import is");
		out("resolved through the api map - 'resolve <dll> <function>' answers for one.");
#endif
	} else if (!strcmp(cmd, "win")) {
		cmd_windows();
	} else if (!strcmp(cmd, "focus")) {
		int id = arg[1][0] ? parse_uint(arg[1]) : 0;
		if (id > 0 && wm_find(id)) {
			wm_raise(id);
			outf("focused window %d", id);
		} else {
			problem("focus: no such window.");
		}
	} else if (!strcmp(cmd, "close")) {
		int id = arg[1][0] ? parse_uint(arg[1]) : 0;
		if (id > 0 && wm_find(id)) {
			wm_close(id);
			apps_window_closed(id);
			outf("closed window %d", id);
		} else {
			problem("close: no such window.");
		}
	} else if (!strcmp(cmd, "theme")) {
		if (argc < 2) {
			outf("Theme: %s (%s)", theme_current()->name, theme_current()->note);
			outf("  options: %s", theme_names());
		} else if (theme_select_name(arg[1])) {
			outf("Theme is now %s", theme_current()->name);
		} else {
			outf("theme: no such theme. Try one of: %s", theme_names());
		}
	} else if (!strcmp(cmd, "taskbar")) {
		if (argc < 2) {
			outf("Taskbar: docked %s, %d px thick, %s",
			     dock_name(wm_taskbar_dock()), wm_taskbar_thickness(),
			     wm_taskbar_locked() ? "locked" : "unlocked");
		} else if (!strcmp(arg[1], "dock") && argc >= 3) {
			int d = -1;
			if (!strcmp(arg[2], "bottom")) d = WM_TASKBAR_BOTTOM;
			else if (!strcmp(arg[2], "top")) d = WM_TASKBAR_TOP;
			else if (!strcmp(arg[2], "left")) d = WM_TASKBAR_LEFT;
			else if (!strcmp(arg[2], "right")) d = WM_TASKBAR_RIGHT;
			if (d < 0) {
				problem("taskbar: dock wants bottom, top, left or right.");
			} else {
				wm_taskbar_set_dock(d);
				wm_save_registry();
				outf("Taskbar is docked %s", dock_name(d));
			}
		} else if (!strcmp(arg[1], "lock") && argc >= 3) {
			if (!strcmp(arg[2], "on") || !strcmp(arg[2], "off")) {
				wm_taskbar_set_locked(!strcmp(arg[2], "on"));
				wm_save_registry();
				outf("Taskbar is %s", wm_taskbar_locked() ? "locked" : "unlocked");
			} else {
				problem("taskbar: lock wants on or off.");
			}
		} else if (!strcmp(arg[1], "menu")) {
			/* The bar's menu, opened the way the right-click opens it, from the bar's own
			 * rect: the frame then shows the menu the pointer would get, in its place. */
			int bx = 0, by = 0, bw = 0, bh = 0;
			wm_taskbar_rect(&bx, &by, &bw, &bh);
			contextmenu_open_taskbar(bx + bw / 2, by + bh / 2);
			outf("Taskbar menu is open at the bar, %s", wm_taskbar_locked() ? "ticked" : "clear");
		} else if (!strcmp(arg[1], "height") && argc >= 3) {
			int was = wm_taskbar_thickness();
			wm_taskbar_set_thickness((int)parse_uint(arg[2]));
			wm_save_registry();
			if (wm_taskbar_thickness() == was)
				outf("Taskbar is %d px; the floor is one row of the target's bar and the "
				     "ceiling is half the screen", was);
			else
				outf("Taskbar is %d px thick", wm_taskbar_thickness());
		} else {
			problem("taskbar: say 'taskbar', 'taskbar dock <edge>', 'taskbar lock <on|off>', "
				"'taskbar height <px>' or 'taskbar menu'.");
		}
	} else if (!strcmp(cmd, "reg")) {
		cmd_reg(argc, arg);
	} else if (!strcmp(cmd, "max")) {
		int id = arg[1][0] ? parse_uint(arg[1]) : 0;
		struct wm_window *w = id > 0 ? wm_find(id) : win();
		if (w) {
			wm_toggle_maximize(w);
			outf("window %d is %s", w->id, w->maximized ? "maximized" : "restored");
		} else {
			problem("max: no such window.");
		}
	} else if (!strcmp(cmd, "glass")) {
		if (argc < 2) {
			outf("Glass frame: %s (%s)", wm_glass() ? "on" : "off",
			     wm_glass() ? "the frame is the wallpaper behind the window, blurred"
					: "the classic opaque frame");
		} else if (!strcmp(arg[1], "on") || !strcmp(arg[1], "off")) {
			wm_set_glass(!strcmp(arg[1], "on"));
			outf("Glass frame is now %s", wm_glass() ? "on" : "off");
		} else {
			problem("glass: say 'glass on' or 'glass off'.");
		}
	} else if (!strcmp(cmd, "anim")) {
		if (argc < 2) {
			outf("Animations: %s", wm_animations() ? "on" : "off");
		} else if (!strcmp(arg[1], "on") || !strcmp(arg[1], "off")) {
			wm_set_animations(!strcmp(arg[1], "on"));
			outf("Animations are now %s", wm_animations() ? "on" : "off");
		} else {
			problem("anim: say 'anim on' or 'anim off'.");
		}
	} else if (!strcmp(cmd, "msgbox")) {
		(void)app_dialog("Message", rest[0] ? rest : "(empty)");
	} else if (!strcmp(cmd, "cls")) {
		struct wm_window *w = win();
		if (w)
			wm_clear(w);
	} else if (!strcmp(cmd, "pwd")) {
		cmd_pwd();
	} else if (!strcmp(cmd, "write")) {
		/* the path, then everything after it: the text may have spaces in it */
		char text[96];
		const char *q = rest;
		while (*q && *q != ' ')
			q++;
		while (*q == ' ')
			q++;
		size_t i = 0;
		while (q[i] && i + 1 < sizeof(text)) {
			text[i] = q[i];
			i++;
		}
		text[i] = '\0';
		cmd_write(arg[1][0] ? arg[1] : NULL, text);
	} else if (!strcmp(cmd, "rm") || !strcmp(cmd, "del")) {
		cmd_rm(arg[1][0] ? arg[1] : NULL);
	} else if (!strcmp(cmd, "mkdir")) {
		cmd_mkdir(arg[1][0] ? arg[1] : NULL);
	} else if (!strcmp(cmd, "icons")) {
		cmd_icons();
	} else if (!strcmp(cmd, "mouse")) {
		cmd_mouse(arg[1][0] ? arg[1] : NULL, argc > 2 ? arg[2] : NULL);
	} else if (!strcmp(cmd, "mem")) {
		cmd_mem();
	} else if (!strcmp(cmd, "date")) {
		cmd_date();
	} else if (!strcmp(cmd, "history")) {
		cmd_history();
	} else if (!strcmp(cmd, "which")) {
		cmd_which(arg[1][0] ? arg[1] : NULL);
	} else {
		const struct shell_cmd *only = cmd_unique_prefix(cmd);
		if (only)
			outf("no such command: %s. Did you mean '%s'?", cmd, only->name);
		else
			outf("no such command: %s", cmd);
		out("  'help' lists the commands, 'help <command>' explains one.");
	}
}
