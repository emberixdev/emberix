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
#include <string.h>
#include "harness.h"
#include "../kernel/fs/vfs.h"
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
		CHECK(vfs_mount(&blank, "/Blank") < 0);
		CHECK(vfs_mount_count() == 1);
		if (img)
			fclose(img);
		img = keep;
		remove("tests/images/notfat-mount.bin");
	}

	/* a mount with no folder is refused too */
	CHECK(vfs_mount(&hd, "") < 0);
	CHECK(vfs_mount_count() == 1);

	if (img)
		fclose(img);
	TEST_DONE();
}
