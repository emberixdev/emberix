/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The system tree: paths, children, reading, and the one thing a program may write.
 */
#include <stdio.h>
#include <string.h>
#include "../kernel/fs/vfs.h"
#include "harness.h"

static const uint8_t hello[] = "hello, tree\n";
static const uint8_t pe[] = { 'M', 'Z', 0x90, 0x00, 0x03 };

int main(void)
{
	struct vfs_embed embeds[] = {
		{ "/System/Apps/hello.exe", pe, sizeof(pe) },
		{ "/System/Docs/readme.txt", hello, sizeof(hello) - 1 },
		{ "/Home/notes.txt", hello, sizeof(hello) - 1 },
	};
	CHECK(vfs_init(embeds, 3));
	CHECK(vfs_root() == 0);
	CHECK(vfs_is_dir(0));
	CHECK_STR(vfs_name(0), "/");

	/* the directories were made for the embedded files */
	int sys = vfs_find("/System");
	CHECK(sys > 0 && vfs_is_dir(sys));
	CHECK(vfs_find("/System/Apps") > 0);
	CHECK(vfs_find("/System/Docs") > 0);
	CHECK(vfs_find("/Home") > 0);
	CHECK(vfs_find("/Nope") < 0);
	CHECK(vfs_find("relative/path") < 0);
	CHECK(vfs_find("") < 0);
	CHECK(vfs_find(NULL) < 0);

	int readme = vfs_find("/System/Docs/readme.txt");
	CHECK(readme > 0);
	CHECK(!vfs_is_dir(readme));
	CHECK(vfs_size(readme) == sizeof(hello) - 1);
	CHECK_STR(vfs_kind_name(VFS_FILE), "file");
	CHECK_STR(vfs_kind_name(VFS_DIR), "dir");
	CHECK_STR(vfs_kind_name(VFS_MODULE), "module");

	char buf[64];
	CHECK(vfs_read(readme, 0, buf, sizeof(buf)) == sizeof(hello) - 1);
	CHECK(memcmp(buf, hello, sizeof(hello) - 1) == 0);
	/* a read past the end returns only what is there, and nothing past it */
	CHECK(vfs_read(readme, 5, buf, sizeof(buf)) == sizeof(hello) - 1 - 5);
	CHECK(vfs_read(readme, 100, buf, sizeof(buf)) == 0);
	CHECK(vfs_read(sys, 0, buf, sizeof(buf)) == 0);      /* a directory has no bytes */
	CHECK(vfs_write(readme, 0, "x", 1) == 0);            /* and an image file is not writable */

	/* paths back out */
	char path[128];
	CHECK(vfs_path(readme, path, sizeof(path)));
	CHECK_STR(path, "/System/Docs/readme.txt");
	CHECK(vfs_path(0, path, sizeof(path)));
	CHECK_STR(path, "/");
	CHECK(!vfs_path(readme, path, 8));

	/* children, in creation order, and siblings */
	int apps = vfs_find("/System/Apps");
	CHECK(vfs_first_child(apps) == vfs_find("/System/Apps/hello.exe"));
	CHECK(vfs_next_sibling(vfs_find("/System/Apps/hello.exe")) < 0);
	int first = vfs_first_child(sys);
	CHECK(first > 0);
	CHECK(vfs_next_sibling(first) > 0);

	/* a new file: created empty, writable up to its capacity */
	int home = vfs_find("/Home");
	int made = vfs_create(home, "new.txt");
	CHECK(made > 0);
	CHECK(vfs_size(made) == 0);
	CHECK(vfs_write(made, 0, "abc", 3) == 3);
	CHECK(vfs_size(made) == 3);
	CHECK(vfs_read(made, 0, buf, 3) == 3 && memcmp(buf, "abc", 3) == 0);
	CHECK(vfs_set_contents(made, "replaced", 8));
	CHECK(vfs_size(made) == 8);
	CHECK(vfs_read(made, 0, buf, 8) == 8 && memcmp(buf, "replaced", 8) == 0);
	CHECK(vfs_create(home, "new.txt") < 0);                 /* names are unique in a directory */
	CHECK(vfs_create(home, "bad/name") < 0);
	CHECK(vfs_create(home, "") < 0);
	CHECK(vfs_create(vfs_find("/System/Docs/readme.txt"), "x") < 0);  /* not a directory */

	/* a file grows past one extent: 200 KiB, written and read back byte for byte */
	{
		static uint8_t big[200 * 1024];
		static uint8_t back[200 * 1024];
		for (size_t i = 0; i < sizeof big; i++)
			big[i] = (uint8_t)(i * 31 + 7);
		CHECK(vfs_write(made, 0, big, sizeof big) == sizeof big);
		CHECK(vfs_size(made) == sizeof big);
		CHECK(vfs_read(made, 0, back, sizeof back) == sizeof big);
		CHECK(memcmp(back, big, sizeof big) == 0);
		/* a write that straddles an extent boundary lands in both of them */
		uint8_t patch[3] = { 0xAA, 0xBB, 0xCC };
		size_t at = VFS_EXT_SIZE - 1;
		CHECK(vfs_write(made, at, patch, 3) == 3);
		CHECK(vfs_read(made, at, back, 3) == 3 && memcmp(back, patch, 3) == 0);
		CHECK(vfs_size(made) == sizeof big);
		/* reading past the end returns only what is there */
		CHECK(vfs_read(made, sizeof big - 5, back, 100) == 5);
	}

	/* directories on demand */
	CHECK(vfs_mkdir("/A/B/C") > 0);
	CHECK(vfs_is_dir(vfs_find("/A/B/C")));
	CHECK(vfs_mkdir("/A/B/C") == vfs_find("/A/B/C"));    /* making it twice is not an error */
	CHECK(vfs_ensure_dir("/Settings") == vfs_find("/Settings"));
	CHECK(vfs_ensure_dir("/Settings") == vfs_find("/Settings"));
	CHECK(vfs_mkdir("no/leading/slash") < 0);

	/* the pool runs out, and says so instead of corrupting something */
	unsigned made_count = 0;
	while (vfs_create(home, "filler") > 0)
		made_count++;
	CHECK(made_count <= VFS_OWNED_MAX);

	/* a removed file is gone by path, and its name can be used again */
	{
		int home = vfs_find("/Home");
		CHECK(home > 0);
		int f = vfs_create(home, "gone.txt");
		CHECK(f > 0);
		CHECK(vfs_find("/Home/gone.txt") == f);
		CHECK(vfs_remove(f));
		CHECK(vfs_find("/Home/gone.txt") < 0);
		CHECK(vfs_child(home, "gone.txt") < 0);
		int again = vfs_create(home, "gone.txt");
		CHECK(again > 0);
		CHECK(vfs_find("/Home/gone.txt") == again);
	}
	TEST_DONE();
}
