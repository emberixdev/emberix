/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "vfs.h"
#include "sysgen.h"
#include "../core/dll.h"

extern const uint8_t builtin_img_icons_icx[];
extern const uint8_t builtin_testexe[];
extern const size_t builtin_testexe_size;
/* the notepad program is linked into the kernel and the full host tests; a build without it just
 * does not get the file */
extern const uint8_t builtin_testnotepad[] __attribute__((weak));
extern const size_t builtin_testnotepad_size __attribute__((weak));
extern const uint8_t builtin_testglcube[] __attribute__((weak));
extern const size_t builtin_testglcube_size __attribute__((weak));
extern const uint8_t builtin_testspin[] __attribute__((weak));
extern const uint8_t builtin_testonespark[] __attribute__((weak));
extern const size_t builtin_testonespark_size __attribute__((weak));
extern const uint8_t builtin_testreg[] __attribute__((weak));
extern const uint8_t builtin_testregedit[] __attribute__((weak));
extern const size_t builtin_testregedit_size __attribute__((weak));
extern const size_t builtin_testreg_size __attribute__((weak));
extern const uint8_t builtin_testconshell[] __attribute__((weak));
extern const size_t builtin_testconshell_size __attribute__((weak));
extern const size_t builtin_testspin_size __attribute__((weak));
extern const uint8_t builtin_testfaultlow[] __attribute__((weak));
extern const size_t builtin_testfaultlow_size __attribute__((weak));
extern const uint8_t builtin_testfaultkernel[] __attribute__((weak));
extern const size_t builtin_testfaultkernel_size __attribute__((weak));
extern const size_t builtin_img_icons_icx_size;

#define SYSGEN_MAX_LISTS 4
#define SYSGEN_BUF 2048

bool sysgen_dirs(void)
{
	return vfs_ensure_dir("/Home") >= 0 && vfs_ensure_dir("/Apps") >= 0 &&
	       vfs_ensure_dir("/System") >= 0 && vfs_ensure_dir("/System/Libraries") >= 0 &&
	       vfs_ensure_dir("/System/Drivers") >= 0 && vfs_ensure_dir("/Media") >= 0;
}

/* The driver files. Each one is a real file in /System/Drivers, written here so a fresh boot
 * has a working set, and editable afterwards: the shell's "driver install" replaces one and
 * "display mode 800x600" rewrites the display driver's mode= line. */
struct sysgen_inf {
	const char *name;
	const char *text;
};

static const struct sysgen_inf driver_files[] = {
	{ "display-bochs.inf",
	  "; QEMU's standard VGA adapter and the bochs-display card.\n"
	  "; Both answer the Bochs VBE extensions at 0x1CE/0x1CF, which is how this driver\n"
	  "; changes the resolution. The mode= line below is the resolution the image asks\n"
	  "; for at boot, and it is fixed when the image is built.\n"
	  "[driver]\n"
	  "name=display-bochs\n"
	  "module=display_bochs\n"
	  "vendor=0x1234\n"
	  "device=0x1111\n"
	  "order=10\n"
	  "mode=800x600\n" },
	{ "display-generic.inf",
	  "; Any other display adapter: the firmware's mode is kept exactly as it is.\n"
	  "[driver]\n"
	  "name=display-generic\n"
	  "module=display_generic\n"
	  "class=0x0300\n"
	  "order=100\n" },
	{ "net-e1000.inf",
	  "; Intel 82540EM, the card QEMU calls e1000.\n"
	  "[driver]\n"
	  "name=net-e1000\n"
	  "module=net_e1000\n"
	  "vendor=0x8086\n"
	  "device=0x100e\n"
	  "order=10\n" },
	{ "net-rtl8139.inf",
	  "; Realtek 8139C, the other card QEMU emulates by default.\n"
	  "[driver]\n"
	  "name=net-rtl8139\n"
	  "module=net_rtl8139\n"
	  "vendor=0x10ec\n"
	  "device=0x8139\n"
	  "order=10\n" },
	{ "audio-ac97.inf",
	  "; Intel AC'97 audio.\n"
	  "[driver]\n"
	  "name=audio-ac97\n"
	  "module=audio_ac97\n"
	  "vendor=0x8086\n"
	  "device=0x2415\n"
	  "order=10\n" },
	{ "audio-hda.inf",
	  "; Intel high definition audio. The T460's codec is a different device id and needs its\n"
	  "; own file once a driver exists for it; this one is the controller QEMU emulates.\n"
	  "[driver]\n"
	  "name=audio-hda\n"
	  "module=audio_hda\n"
	  "vendor=0x8086\n"
	  "device=0x2668\n"
	  "order=10\n" },
};

static unsigned write_driver_files(void)
{
	int dir = vfs_find("/System/Drivers");
	if (dir < 0)
		return 0;
	unsigned written = 0;
	for (unsigned i = 0; i < sizeof(driver_files) / sizeof(driver_files[0]); i++) {
		const struct sysgen_inf *d = &driver_files[i];
		int f = vfs_child(dir, d->name);
		if (f < 0)
			f = vfs_create(dir, d->name);
		if (f < 0)
			continue;
		size_t len = strlen(d->text);
		if (vfs_set_contents(f, d->text, len))
			written++;
	}
	return written;
}

unsigned sysgen_files(const char *readme_text)
{
	unsigned written = 0;
	int system = vfs_find("/System");
	int home = vfs_find("/Home");
	int libs = vfs_find("/System/Libraries");
	if (system < 0 || home < 0 || libs < 0)
		return 0;

	if (readme_text) {
		int readme = vfs_child(system, "readme.txt");
		if (readme < 0)
			readme = vfs_create(system, "readme.txt");
		size_t len = strlen(readme_text);
		if (readme >= 0 && vfs_set_contents(readme, readme_text, len))
			written++;
	}
	if (vfs_child(home, "notes.txt") < 0 && vfs_create(home, "notes.txt") >= 0)
		written++;

	/* the shared icon file: the same pack the kernel carries, written out as a system file so
	 * the icon set can be replaced without rebuilding the kernel */
	int icf = vfs_child(system, "icons.icx");
	if (icf < 0)
		icf = vfs_create(system, "icons.icx");
	if (icf >= 0 && vfs_set_contents(icf, builtin_img_icons_icx, builtin_img_icons_icx_size))
		written++;

	/* The .exe the Win32 path runs. It is the same image the host testbed runs, written into
	 * the tree so "exe /Apps/test.exe" is the ring-3 path from a shell line to a program. */
	int apps = vfs_find("/Apps");
	int tex = apps >= 0 ? vfs_child(apps, "test.exe") : -1;
	if (tex < 0 && apps >= 0)
		tex = vfs_create(apps, "test.exe");
	if (tex >= 0 && vfs_set_contents(tex, builtin_testexe, builtin_testexe_size))
		written++;

	int npd = (apps >= 0 && builtin_testnotepad) ? vfs_child(apps, "notepad.exe") : -1;
	if (npd < 0 && apps >= 0 && builtin_testnotepad)
		npd = vfs_create(apps, "notepad.exe");
	if (npd >= 0 && vfs_set_contents(npd, builtin_testnotepad, builtin_testnotepad_size))
		written++;

	/* the OpenGL program: a PE that imports opengl32.dll and draws a turning cube */
	if (apps >= 0 && builtin_testglcube) {
		int gl = vfs_child(apps, "glcube.exe");
		if (gl < 0)
			gl = vfs_create(apps, "glcube.exe");
		if (gl >= 0 && vfs_set_contents(gl, builtin_testglcube, builtin_testglcube_size))
			written++;
	}

	/* a program that never stops: the kill test's subject */
	if (apps >= 0 && builtin_testspin) {
		int sp = vfs_child(apps, "spin.exe");
		if (sp < 0)
			sp = vfs_create(apps, "spin.exe");
		if (sp >= 0 && vfs_set_contents(sp, builtin_testspin, builtin_testspin_size))
			written++;
	}

	/* the one-instruction probe: does a Spark call from ring 3 arrive while the desktop runs */
	if (apps >= 0 && builtin_testonespark) {
		int op = vfs_child(apps, "onespark.exe");
		if (op < 0)
			op = vfs_create(apps, "onespark.exe");
		if (op >= 0 && vfs_set_contents(op, builtin_testonespark, builtin_testonespark_size))
			written++;
	}

	/* reg.exe: the settings store as a program of its own. The shell hands it the line it was
	 * typed on and the program parses it, so a key, /v, /d and a value with a space in it all
	 * survive the trip. */
	if (apps >= 0 && builtin_testreg) {
		int rg = vfs_child(apps, "reg.exe");
		if (rg < 0)
			rg = vfs_create(apps, "reg.exe");
		if (rg >= 0 && vfs_set_contents(rg, builtin_testreg, builtin_testreg_size))
			written++;
	}

	/* regedit.exe: the same store in a window. The tree is on the left and the values of the
	 * selected key on the right, and a value typed there is written with the same setting.set. */
	if (apps >= 0 && builtin_testregedit) {
		int re = vfs_child(apps, "regedit.exe");
		if (re < 0)
			re = vfs_create(apps, "regedit.exe");
		if (re >= 0 && vfs_set_contents(re, builtin_testregedit, builtin_testregedit_size))
			written++;
	}

	/* the console shell: the program the machine boots into, and the first program whose screen
	 * is the whole screen rather than a window */
	if (apps >= 0 && builtin_testconshell) {
		int sh = vfs_child(apps, "shell.exe");
		if (sh < 0)
			sh = vfs_create(apps, "shell.exe");
		if (sh >= 0 && vfs_set_contents(sh, builtin_testconshell, builtin_testconshell_size))
			written++;
	}

	/* two programs that misbehave on purpose, for `exe3` (ring 3 contains them) */
	if (apps >= 0 && builtin_testfaultlow) {
		int f = vfs_child(apps, "fault-low.exe");
		if (f < 0)
			f = vfs_create(apps, "fault-low.exe");
		if (f >= 0 && vfs_set_contents(f, builtin_testfaultlow, builtin_testfaultlow_size))
			written++;
	}
	if (apps >= 0 && builtin_testfaultkernel) {
		int f = vfs_child(apps, "fault-kernel.exe");
		if (f < 0)
			f = vfs_create(apps, "fault-kernel.exe");
		if (f >= 0 && vfs_set_contents(f, builtin_testfaultkernel, builtin_testfaultkernel_size))
			written++;
	}

	written += write_driver_files();

	/* one file per system library: what it exports, and where each call goes */
	struct dll_registry *reg = dll_global();
	if (!reg)
		return written;
	unsigned lists = 0;
	static char buf[SYSGEN_BUF];
	for (unsigned i = 0; i < reg->count && lists < SYSGEN_MAX_LISTS; i++) {
		struct dll_module *m = &reg->mod[i];
		/* The file carries the library's own name, kernel32.dll, so the tree reads like
		 * the system it is: it holds that module's export list, not a PE image, and its
		 * first line says so. */
		char name[VFS_NAME_MAX + 1];
		size_t nl = 0;
		while (m->name[nl] && nl + 1 < sizeof(name)) {
			name[nl] = m->name[nl];
			nl++;
		}
		name[nl] = '\0';
		int f = vfs_child(libs, name);
		if (f < 0)
			f = vfs_create(libs, name);
		if (f < 0)
			continue;
		size_t len = (size_t)ksnprintf(buf, sizeof(buf),
					       "%s, %u exports (a text listing, not a PE image)\n\n",
					       m->name, dll_export_count(m));
		for (uint32_t k = 0; k <= m->api.mask && len + 48 < sizeof(buf); k++) {
			const struct flxm_entry *e = &m->api.tab[k];
			if (!e->name_len)
				continue;
			char ename[FLXM_NAME_MAX + 1];
			size_t el = e->name_len < FLXM_NAME_MAX ? e->name_len : FLXM_NAME_MAX;
			memcpy(ename, m->api.str + e->name_off, el);
			ename[el] = '\0';
			len += (size_t)ksnprintf(buf + len, sizeof(buf) - len, "  %-24s %s\n", ename,
						 apimap_action_name((enum apimap_action)e->action));
		}
		if (vfs_set_contents(f, buf, len)) {
			written++;
			lists++;
		}
	}
	return written;
}
