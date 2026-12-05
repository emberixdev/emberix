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

	/* a write beyond the capacity is truncated, not overrun */
	char big[VFS_OWNED_CAP + 100];
	memset(big, 'z', sizeof(big));
	CHECK(vfs_write(made, 0, big, sizeof(big)) == VFS_OWNED_CAP);
	CHECK(vfs_size(made) == VFS_OWNED_CAP);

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

	TEST_DONE();
}
