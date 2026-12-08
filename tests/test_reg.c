/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The settings store: typed values under a path, the refusals that keep a key a key, and the text
 * file it is kept in.
 */
#include <stdio.h>
#include <string.h>
#include "../kernel/core/reg.h"
#include "../kernel/fs/vfs.h"
#include "harness.h"

#define K "Software\\Emberix\\Taskbar"

int main(void)
{
	static const uint8_t seed[] = "seed\n";
	struct vfs_embed embeds[] = {
		{ "/Home/seed.txt", seed, sizeof(seed) - 1 },
	};
	CHECK(vfs_init(embeds, 1));

	reg_reset();
	CHECK(reg_count() == 0);
	CHECK_STR(reg_error(), "");

	/* a number and words, under one path */
	CHECK(reg_set_dword(K, "Dock", 2));
	CHECK(reg_set_string(K, "Name", "the bar"));
	CHECK(reg_count() == 2);
	unsigned v = 99;
	CHECK(reg_get_dword(K, "Dock", &v));
	CHECK(v == 2);
	char s[REG_STRING_MAX];
	CHECK(reg_get_string(K, "Name", s, sizeof(s)));
	CHECK_STR(s, "the bar");

	/* setting the same key again replaces the value and does not add a row */
	CHECK(reg_set_dword(K, "Dock", 3));
	CHECK(reg_count() == 2);
	CHECK(reg_get_dword(K, "Dock", &v));
	CHECK(v == 3);

	/* a value is one type: reading it as the other is refused with the reason */
	CHECK(!reg_get_dword(K, "Name", &v));
	CHECK_STR(reg_error(), K "\\Name holds words, not a number");
	CHECK(!reg_get_string(K, "Dock", s, sizeof(s)));
	CHECK_STR(reg_error(), K "\\Dock holds a number, not words");
	CHECK(!reg_get_dword(K, "Nope", &v));
	CHECK_STR(reg_error(), "no value at " K "\\Nope");

	/* the keys a key may not have: the file's separator is the file's */
	CHECK(!reg_set_dword("", "Dock", 1));
	CHECK_STR(reg_error(), "a value needs a path, and the path is empty");
	CHECK(!reg_set_dword(K, "", 1));
	CHECK_STR(reg_error(), "a value needs a name, and the name is empty");
	CHECK(!reg_set_dword("Soft|ware", "Dock", 1));
	CHECK_STR(reg_error(), "a path cannot hold '|' or a newline: the store's file uses them");
	CHECK(!reg_set_string(K, "Na|me", "x"));
	CHECK_STR(reg_error(), "a name cannot hold '|' or a newline: the store's file uses them");
	char longname[REG_NAME_MAX + 8];
	memset(longname, 'x', sizeof(longname) - 1);
	longname[sizeof(longname) - 1] = '\0';
	CHECK(!reg_set_dword(K, longname, 1));
	CHECK_STR(reg_error(), "the name is longer than 47 characters");
	char longvalue[REG_STRING_MAX + 8];
	memset(longvalue, 'y', sizeof(longvalue) - 1);
	longvalue[sizeof(longvalue) - 1] = '\0';
	CHECK(!reg_set_string(K, "Long", longvalue));
	CHECK_STR(reg_error(), "the value is longer than 63 characters");
	/* none of those refusals added a row */
	CHECK(reg_count() == 2);

	/* walking the store gives the rows in the order they were made */
	CHECK(reg_count() == 2);
	CHECK_STR(reg_value_path(0), K);
	CHECK_STR(reg_value_name(0), "Dock");
	CHECK(reg_value_type(0) == REG_DWORD);
	CHECK(reg_value_dword(0) == 3);
	CHECK_STR(reg_value_name(1), "Name");
	CHECK(reg_value_type(1) == REG_STRING);
	CHECK_STR(reg_value_string(1), "the bar");
	CHECK(reg_value_path(2) == NULL);
	CHECK(reg_value_name(2) == NULL);

	/* removing one closes the gap */
	CHECK(reg_delete(K, "Name"));
	CHECK(reg_count() == 1);
	CHECK_STR(reg_value_name(0), "Dock");
	CHECK(!reg_delete(K, "Name"));
	CHECK_STR(reg_error(), "no value at " K "\\Name");

	/* the file: what the store writes is what it reads back */
	CHECK(reg_set_string(K, "Name", "the bar"));
	CHECK(reg_save("/Home/store.txt"));
	int node = vfs_find("/Home/store.txt");
	CHECK(node >= 0);
	char text[192];
	size_t n = vfs_read(node, 0, text, sizeof(text) - 1);
	text[n] = '\0';
	CHECK_STR(text, K "|Dock|d|3\n" K "|Name|s|the bar\n");

	reg_reset();
	CHECK(reg_count() == 0);
	CHECK(reg_load("/Home/store.txt"));
	CHECK(reg_count() == 2);
	CHECK(reg_get_dword(K, "Dock", &v));
	CHECK(v == 3);
	CHECK(reg_get_string(K, "Name", s, sizeof(s)));
	CHECK_STR(s, "the bar");

	/* a store file that is not there, and a folder that is not there */
	CHECK(!reg_load("/Home/none.txt"));
	CHECK_STR(reg_error(), "no store file at /Home/none.txt");
	CHECK(!reg_save("/Nope/store.txt"));
	CHECK_STR(reg_error(), "no folder /Nope");
	CHECK(!reg_load(NULL));
	CHECK_STR(reg_error(), "which file? a store needs a path");
	CHECK(!reg_save(""));
	CHECK_STR(reg_error(), "which file? a store needs a path");

	/* a line that is not a value is refused by its number, not skipped in silence */
	int home = vfs_find("/Home");
	CHECK(home >= 0);
	int bad = vfs_create(home, "bad.txt");
	CHECK(bad >= 0);
	static const char badtext[] = "Software|Dock|d|1\nnot a value\n";
	CHECK(vfs_set_contents(bad, badtext, sizeof(badtext) - 1));
	reg_reset();
	CHECK(!reg_load("/Home/bad.txt"));
	CHECK_STR(reg_error(), "line 2 of /Home/bad.txt is not a value");

	/* the store under a new name: the old file is read once, copied, and kept where it is */
	int oldf = vfs_create(home, "registry.txt");
	CHECK(oldf >= 0);
	static const char oldtext[] = K "|Dock|d|2\n" K "|Locked|d|1\n";
	CHECK(vfs_set_contents(oldf, oldtext, sizeof(oldtext) - 1));
	CHECK(reg_migrate_file("/Home/registry.txt", "/Home/SOFTWARE"));
	int newf = vfs_find("/Home/SOFTWARE");
	CHECK(newf >= 0);
	size_t moved = vfs_read(newf, 0, text, sizeof(text) - 1);
	text[moved] = '\0';
	CHECK_STR(text, oldtext);
	CHECK(vfs_find("/Home/registry.txt") >= 0);        /* the old file is still there */
	reg_reset();
	CHECK(reg_load("/Home/SOFTWARE"));
	CHECK(reg_get_dword(K, "Dock", &v));
	CHECK(v == 2);
	/* twice is not two copies: the new name is already there */
	CHECK(!reg_migrate_file("/Home/registry.txt", "/Home/SOFTWARE"));
	CHECK_STR(reg_error(), "/Home/SOFTWARE is already there");
	/* nothing to migrate, and the reason is the old name, not the new one */
	CHECK(!reg_migrate_file("/Home/none.txt", "/Home/OTHER"));
	CHECK_STR(reg_error(), "no store file at /Home/none.txt");
	CHECK(!reg_migrate_file(NULL, "/Home/OTHER"));
	CHECK_STR(reg_error(), "which file? a store needs a path");
	reg_reset();

	/* the store is finite, and says so rather than dropping the last value quietly */
	reg_reset();
	char name[24];
	for (unsigned i = 0; i < REG_MAX_VALUES; i++) {
		snprintf(name, sizeof(name), "v%u", i);
		CHECK(reg_set_dword(K, name, i));
	}
	CHECK(reg_count() == REG_MAX_VALUES);
	CHECK(!reg_set_dword(K, "one-too-many", 1));
	CHECK_STR(reg_error(), "the store is full: 64 values is all it holds");
	CHECK(reg_count() == REG_MAX_VALUES);
	/* an existing key still takes a new value when the store is full */
	CHECK(reg_set_dword(K, "v0", 100));
	CHECK(reg_get_dword(K, "v0", &v));
	CHECK(v == 100);

	reg_reset();
	CHECK(reg_count() == 0);
	TEST_DONE();
}
