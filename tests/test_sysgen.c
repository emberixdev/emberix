/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The files the kernel generates into the system tree.
 *
 * This is the check behind "the file manager lists the system libraries as files": the tree is
 * built here exactly as the kernel builds it, and the files are then read back. If this passes
 * on the host and the boot log prints a non-zero file count and a non-zero listing, the folder
 * lists its files at boot too.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "../kernel/fs/vfs.h"
#include "../kernel/fs/sysgen.h"
#include "../kernel/core/dll.h"
#include "../kernel/drivers/inf.h"
#include "../kernel/gui/icons.h"
#include "harness.h"

extern const uint8_t builtin_img_icons_icx[];
extern const size_t builtin_img_icons_icx_size;

static const char readme[] = "Emberix system tree\n";

static unsigned children(int dir)
{
	unsigned n = 0;
	for (int c = dir >= 0 ? vfs_first_child(dir) : -1; c >= 0; c = vfs_next_sibling(c))
		n++;
	return n;
}

int main(void)
{
	CHECK(vfs_init(NULL, 0));
	CHECK(dll_global_init() != NULL);

	/* the folders the generated files need */
	CHECK(sysgen_dirs());
	int libs = vfs_find("/System/Libraries");
	CHECK(libs > 0);
	CHECK(vfs_is_dir(libs));

	/* one file per system library, plus the readme, the notes file, the icon pack, the two
	 * .exe files in /Apps, and the six driver files */
	unsigned files = sysgen_files(readme);
	CHECK(files == 14);
	CHECK(children(libs) == 2);                 /* kernel32.dll, user32.dll */

	/* the readme is there and says something */
	int rm = vfs_find("/System/readme.txt");
	CHECK(rm > 0);
	CHECK(vfs_size(rm) == strlen(readme));

	/* a library's export list names its exports and where each call goes */
	int k32 = vfs_find("/System/Libraries/kernel32.dll");
	CHECK(k32 > 0);
	CHECK(vfs_size(k32) > 200);
	static char buf[4096];
	size_t got = vfs_read(k32, 0, buf, sizeof(buf) - 1);
	buf[got] = '\0';
	CHECK(strstr(buf, "kernel32.dll") != NULL);
	CHECK(strstr(buf, "exports") != NULL);
	CHECK(strstr(buf, "CreateFileW") != NULL);
	CHECK(strstr(buf, "route") != NULL || strstr(buf, "synthesize") != NULL ||
	      strstr(buf, "deny") != NULL);

	/* the .exe the ring-3 path runs is a real PE image in the tree, not a description of one */
	int tex = vfs_find("/Apps/test.exe");
	CHECK(tex > 0);
	CHECK(vfs_size(tex) > 512);
	{
		unsigned char hdr[2] = { 0, 0 };
		CHECK(vfs_read(tex, 0, hdr, 2) == 2);
		CHECK(hdr[0] == 'M' && hdr[1] == 'Z');
	}

	/* reg.exe is in the tree too, and it is a PE image as well: the shell runs it in ring 3 */
	{
		int rgx = vfs_find("/Apps/reg.exe");
		CHECK(rgx > 0);
		CHECK(vfs_size(rgx) > 512);
		unsigned char hdr[2] = { 0, 0 };
		CHECK(vfs_read(rgx, 0, hdr, 2) == 2);
		CHECK(hdr[0] == 'M' && hdr[1] == 'Z');
	}

	/* the notes file exists, is empty, and the editor can write it */
	int notes = vfs_find("/Home/notes.txt");
	CHECK(notes > 0);
	CHECK(vfs_size(notes) == 0);
	CHECK(vfs_set_contents(notes, "hello", 5));
	CHECK(vfs_size(notes) == 5);

	/* running it again rewrites the files instead of making a second copy of each */
	int before = vfs_count();
	/* The notes file is only created once, so a second pass writes thirteen files, not fourteen.
	 * It was twelve until regedit.exe joined the system tree; the count is here to catch a pass
	 * that writes something twice, so it moves when a program is added, and the name of the newest
	 * one is spelled out so the next change knows what moved it. */
	CHECK(sysgen_files(readme) == 13);
	CHECK(vfs_count() == before);
	CHECK(children(libs) == 2);
	/* and the notes file it must not clobber keeps what was written to it */
	CHECK(vfs_size(notes) == 5);

	/* the driver files: one per driver, in /System/Drivers, and each one parses as an INF */
	int drivers = vfs_find("/System/Drivers");
	CHECK(drivers > 0);
	CHECK(children(drivers) == 6);
	{
		int inf = vfs_find("/System/Drivers/display-bochs.inf");
		CHECK(inf > 0);
		static char text[1024];
		size_t n = vfs_read(inf, 0, text, sizeof(text) - 1);
		CHECK(n > 40);
		text[n] = '\0';
		struct inf_set set;
		memset(&set, 0, sizeof(set));
		CHECK(inf_parse(&set, text, n, "display-bochs.inf") == 1);
		CHECK(strcmp(set.drv[0].name, "display-bochs") == 0);
		CHECK(strcmp(set.drv[0].module, "display_bochs") == 0);
		CHECK(set.drv[0].vendor == 0x1234 && set.drv[0].device == 0x1111);
		/* the generic display file claims the class, which is what keeps a non-QEMU
		 * machine's screen working */
		int gen = vfs_find("/System/Drivers/display-generic.inf");
		CHECK(gen > 0);
		n = vfs_read(gen, 0, text, sizeof(text) - 1);
		text[n] = '\0';
		memset(&set, 0, sizeof(set));
		CHECK(inf_parse(&set, text, n, "display-generic.inf") == 1);
		CHECK(set.drv[0].class_code == 0x0300);
		CHECK(set.drv[0].vendor == 0xFFFF && set.drv[0].device == 0xFFFF);
	}

	/* the shared icon file is a real file in /System, and it is the pack itself */
	int icx = vfs_find("/System/icons.icx");
	CHECK(icx > 0);
	CHECK(vfs_size(icx) == builtin_img_icons_icx_size);
	{
		static uint8_t head[8];
		CHECK(vfs_read(icx, 0, head, sizeof(head)) == sizeof(head));
		CHECK(head[0] == 'E' && head[1] == 'I' && head[2] == 'C' && head[3] == 'X');
		CHECK(head[4] == 1 && head[5] == 0);
		/* one blob per icon in the set, at both sizes: the enum's icons, then the 24 px set */
		CHECK((unsigned)(head[6] | (head[7] << 8)) == (unsigned)ICON_PACK_ENTRIES);
	}

	/* the count in the folder is the registry's count: no library is left without a file */
	CHECK((unsigned)children(libs) == dll_builtin_count);

	TEST_DONE();
}
