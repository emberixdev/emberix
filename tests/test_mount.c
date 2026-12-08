/* SPDX-License-Identifier: Apache-2.0 */
/*
 * A real FAT volume, mounted into the system tree.
 *
 * The image is the 1.44 MB FAT12 floppy the host made with mkfs.fat and mcopy. What is checked
 * here is the wiring: that `mount` puts the volume on a path, that the tree's own calls
 * (vfs_first_child, vfs_child, vfs_size, vfs_read) reach the disk, that a subdirectory is a
 * directory in the tree too, and that the bytes a caller reads are the bytes on the volume.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "harness.h"
#include "../kernel/fs/vfs.h"
#include "../kernel/fs/fat.h"
#include "../kernel/block/block.h"

static FILE *img;

static bool mem_read(struct block_dev *d, uint64_t lba, unsigned count, void *dst)
{
	(void)d;
	if (fseek(img, (long)(lba * BLK_SECTOR), SEEK_SET) != 0)
		return false;
	return fread(dst, BLK_SECTOR, count, img) == count;
}

static bool mem_write(struct block_dev *d, uint64_t lba, unsigned count, const void *src)
{
	(void)d;
	(void)lba;
	(void)count;
	(void)src;
	return false;
}

static struct block_dev hd = { .name = "hd1", .sectors = 2880, .writable = false,
			       .read = mem_read, .write = mem_write };
static struct block_dev blank = { .name = "hd2", .sectors = 2880, .writable = false,
				  .read = mem_read, .write = mem_write };

/* A volume in memory, so a test can write to one without touching tests/images. */
static uint8_t *ramimg;

static bool ram_read(struct block_dev *d, uint64_t lba, unsigned count, void *dst)
{
	(void)d;
	memcpy(dst, ramimg + lba * BLK_SECTOR, (size_t)count * BLK_SECTOR);
	return true;
}

static bool ram_write(struct block_dev *d, uint64_t lba, unsigned count, const void *src)
{
	(void)d;
	memcpy(ramimg + lba * BLK_SECTOR, src, (size_t)count * BLK_SECTOR);
	return true;
}

static struct block_dev rwdev = { .name = "hd3", .sectors = 2880, .writable = true,
				  .read = ram_read, .write = ram_write };

/* Read a whole file the way a caller would: a slice at a time, by offset. */
static uint32_t hash_via_tree(int node)
{
	static uint8_t buf[4096];
	uint32_t h = 0x811c9dc5u;
	size_t size = vfs_size(node);
	for (size_t off = 0; off < size; off += sizeof buf) {
		size_t want = size - off < sizeof buf ? size - off : sizeof buf;
		size_t got = vfs_read(node, off, buf, want);
		if (got != want)
			return 0;
		for (size_t i = 0; i < got; i++) {
			h ^= buf[i];
			h *= 0x01000193u;
		}
	}
	return h;
}

int main(void)
{
	CHECK(vfs_init(NULL, 0));
	blk_reset();
	CHECK(blk_register(&hd));

	img = fopen("tests/images/fat12-floppy.img", "rb");
	CHECK(img != NULL);

	/* ---- nothing mounted yet ---- */
	CHECK(vfs_mount_count() == 0);

	/* ---- mount it ---- */
	int disk = vfs_mount(&hd, "/Disk");
	CHECK(disk > 0);
	CHECK(vfs_is_dir(disk));
	CHECK(vfs_find("/Disk") == disk);
	CHECK(vfs_mount_count() == 1);
	CHECK(strstr(vfs_mount_line(0), "hd1 on /Disk") != NULL);
	CHECK(strstr(vfs_mount_line(0), "FAT12") != NULL);

	/* ---- the directory the tree shows is the directory on the disk ---- */
	int longname = vfs_child(disk, "Emberix Read Me (long name).txt");
	int sub = vfs_child(disk, "SUB");
	int big = vfs_child(disk, "BIG.BIN");
	CHECK(longname > 0);
	CHECK(sub > 0 && vfs_is_dir(sub));
	CHECK(big > 0 && !vfs_is_dir(big));
	CHECK(vfs_child(disk, "NOSUCH.TXT") < 0);

	unsigned children = 0;
	for (int c = vfs_first_child(disk); c >= 0; c = vfs_next_sibling(c))
		children++;
	CHECK(children == 5);
	/* looking again must not duplicate what is already there */
	for (int c = vfs_first_child(disk); c >= 0; c = vfs_next_sibling(c))
		children++;
	CHECK(children == 10);

	/* ---- sizes and bytes, through the tree's own read ---- */
	CHECK(vfs_size(longname) == 126);
	CHECK(hash_via_tree(longname) == 0xf9d162adu);
	CHECK(vfs_size(big) == 307200);
	CHECK(hash_via_tree(big) == 0x2fac5dc5u);

	/* a read in the middle of the file, past the point where its chain jumps */
	{
		static uint8_t mid[512];
		CHECK(vfs_read(big, 190000, mid, sizeof mid) == sizeof mid);
		uint32_t h = 0x811c9dc5u;
		for (unsigned i = 0; i < sizeof mid; i++) {
			h ^= mid[i];
			h *= 0x01000193u;
		}
		CHECK(h != 0);
	}

	/* ---- two levels down ---- */
	int deep = vfs_child(sub, "DEEP");
	CHECK(deep > 0 && vfs_is_dir(deep));
	int file = vfs_child(deep, "deep.txt");
	CHECK(file > 0 && !vfs_is_dir(file));
	CHECK(vfs_size(file) == 22);
	CHECK(hash_via_tree(file) == 0x3c6e3c31u);

	/* ---- writing through the tree lands on the volume ----
	 *
	 * The tree is what the shell calls, so a file made here has to be a directory entry on the
	 * disk and not a node in memory: every check below reads the volume back with the FAT
	 * reader, and the image is left on disk for fsck.fat to judge.
	 */
	{
		static uint8_t *ram;
		size_t bytes = 2880 * BLK_SECTOR;
		struct fat_fs vfs2;
		struct fat_dirent e;
		static uint8_t got[64];

		ram = malloc(bytes);
		ramimg = ram;
		FILE *f = fopen("tests/images/fat12-floppy.img", "rb");
		CHECK(f != NULL && ram != NULL);
		if (f && ram) {
			CHECK(fread(ram, 1, bytes, f) == bytes);
			fclose(f);
			rwdev.sectors = 2880;
			CHECK(blk_register(&rwdev));
			int vol = vfs_mount(&rwdev, "/Vol");
			CHECK(vol > 0);
			CHECK(vfs_mount_count() == 2);

			/* a name the volume can hold lands as typed */
			int n1 = vfs_create(vol, "HELLO.TXT");
			CHECK(n1 > 0);
			CHECK(vfs_set_contents(n1, "hello", 5));
			CHECK(vfs_size(n1) == 5);
			CHECK(!strcmp(vfs_name(n1), "HELLO.TXT"));

			/* a name it cannot hold is stored 8.3, and the tree says which name it made */
			int n2 = vfs_create(vol, "my notes.txt");
			CHECK(n2 > 0);
			CHECK(!strcmp(vfs_name(n2), "MY_NOTES.TXT"));
			CHECK(vfs_set_contents(n2, "notes", 5));

			/* a name that has to be shortened: the entry the create makes and the entry the
			 * write finds have to be the same entry */
			{
				int n5 = vfs_create(vol, "averylongname.txt");
				CHECK(n5 > 0);
				CHECK(!strcmp(vfs_name(n5), "AVERYLON.TXT"));
				CHECK(vfs_set_contents(n5, "hi", 2));
				CHECK(vfs_size(n5) == 2);
			}

			/* the volume has no case, so a name typed in another case finds the same file */
			CHECK(vfs_child(vol, "hello.txt") > 0);
			CHECK(vfs_child(vol, "HELLO.TXT") > 0);
			CHECK(vfs_child(vol, "hello.txt") == vfs_child(vol, "HELLO.TXT"));
			CHECK(vfs_find("/Vol/hello.txt") == vfs_find("/Vol/HELLO.TXT"));

			/* a folder, and a file inside it */
			int d = vfs_mkdir("/Vol/DIR1");
			CHECK(d > 0 && vfs_is_dir(d));
			int n3 = vfs_create(d, "IN.TXT");
			CHECK(n3 > 0);
			CHECK(vfs_set_contents(n3, "in", 2));

			/* the volume itself has them, read by the FAT reader and not by the tree */
			CHECK(fat_probe(&rwdev, &vfs2));
			CHECK(fat_find(&vfs2, 0, "HELLO.TXT", &e) == 1 && e.size == 5);
			CHECK(fat_read_file(&vfs2, &e, got, sizeof got) == 5);
			CHECK(memcmp(got, "hello", 5) == 0);
			CHECK(fat_find(&vfs2, 0, "MY_NOTES.TXT", &e) == 1 && e.size == 5);
			CHECK(fat_find(&vfs2, 0, "DIR1", &e) == 1 && e.dir);
			CHECK(fat_find(&vfs2, e.first, "IN.TXT", &e) == 1 && e.size == 2);

			/* writing to a folder name is refused, and the folder is still there afterwards -
			 * the failure path must never take a folder away */
			{
				int d2 = vfs_mkdir("/Vol/DIR2");
				CHECK(d2 > 0);
				CHECK(!vfs_set_contents(d2, "x", 1));
				CHECK(strstr(vfs_error(), "folder, not a file") != NULL);
				CHECK(vfs_find("/Vol/DIR2") == d2);
				CHECK(fat_probe(&rwdev, &vfs2));
				CHECK(fat_find(&vfs2, 0, "DIR2", &e) == 1 && e.dir);
				CHECK(vfs_remove(d2));
				CHECK(fat_probe(&rwdev, &vfs2));
				CHECK(fat_find(&vfs2, 0, "DIR2", &e) == 0);
			}

			/* a name already there is refused, and the reason is a sentence */
			CHECK(vfs_create(vol, "HELLO.TXT") < 0);
			CHECK(strstr(vfs_error(), "already there") != NULL);
			/* a folder with a file in it does not go, and the reason is the reason */
			CHECK(!vfs_remove(d));
			CHECK(strstr(vfs_error(), "still has something in it") != NULL);
			CHECK(vfs_find("/Vol/DIR1") == d);
			/* empty it and it goes */
			CHECK(vfs_remove(vfs_child(d, "IN.TXT")));
			CHECK(vfs_remove(d));
			CHECK(fat_probe(&rwdev, &vfs2));
			CHECK(fat_find(&vfs2, 0, "DIR1", &e) == 0);

			/* a write that does not fit fails, says so, and leaves the other file alone */
			{
				size_t big = 1400u * 1024u;
				uint8_t *blob = malloc(big);
				int n4 = vfs_create(vol, "FILL.TXT");
				CHECK(n4 > 0);
				CHECK(blob != NULL);
				if (blob) {
					memset(blob, 'x', big);
					CHECK(!vfs_set_contents(n4, blob, big));
					CHECK(strstr(vfs_error(), "no free cluster") != NULL);
					free(blob);
				}
				/* the file that could not be written is gone, in the tree and on the volume */
				CHECK(vfs_find("/Vol/FILL.TXT") < 0);
				CHECK(fat_probe(&rwdev, &vfs2));
				CHECK(fat_find(&vfs2, 0, "FILL.TXT", &e) == 0);
				CHECK(vfs_find("/Vol/HELLO.TXT") > 0);
				CHECK(vfs_size(vfs_find("/Vol/HELLO.TXT")) == 5);
			}

			/* the image the outside checker reads */
			f = fopen("/tmp/mount-written.img", "wb");
			CHECK(f != NULL);
			if (f) {
				CHECK(fwrite(ram, 1, bytes, f) == bytes);
				fclose(f);
			}
			free(ram);
		}
	}

	/* ---- a disk that is not FAT is refused, not mounted ---- */
	{
		static uint8_t zero[512 * 4];
		FILE *f = fopen("tests/images/notfat-mount.bin", "wb");
		CHECK(f != NULL);
		if (f) {
			fwrite(zero, 1, sizeof zero, f);
			fclose(f);
		}
		FILE *keep = img;
		img = fopen("tests/images/notfat-mount.bin", "rb");
		CHECK(img != NULL);
		unsigned before = vfs_mount_count();
		CHECK(vfs_mount(&blank, "/Blank") < 0);
		CHECK(vfs_mount_count() == before);
		if (img)
			fclose(img);
		img = keep;
		remove("tests/images/notfat-mount.bin");
	}

	/* a mount with no folder is refused too */
	{
		unsigned before = vfs_mount_count();
		CHECK(vfs_mount(&hd, "") < 0);
		CHECK(vfs_mount_count() == before);
	}

	if (img)
		fclose(img);
	TEST_DONE();
}
