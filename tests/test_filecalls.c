/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The file calls, on a real FAT volume.
 *
 * Every verb goes through the tree onto the 1.44 MB floppy the host made, so a write that says it
 * wrote is a directory entry and clusters on the volume, and a read that says it read is the bytes
 * that are there. The handle rules are checked too: a handle is the Cup's that opened it, a closed
 * handle is gone, and the table says so instead of handing out a slot it does not have.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "harness.h"
#include "../kernel/fs/vfs.h"
#include "../kernel/fs/fat.h"
#include "../kernel/block/block.h"
#include "../kernel/core/spark_file.h"
#include <emberix/spark.h>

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
static struct block_dev dev = { .name = "hd9", .sectors = 2880, .writable = true,
				.read = ram_read, .write = ram_write };

#define CUP 7u
#define OTHER 8u

int main(void)
{
	static uint8_t image[2880 * 512];
	FILE *f = fopen("tests/images/fat12-floppy.img", "rb");
	CHECK(f != NULL);
	if (!f)
		TEST_DONE();
	CHECK(fread(image, 1, sizeof image, f) == sizeof image);
	fclose(f);
	ramimg = malloc(sizeof image);
	memcpy(ramimg, image, sizeof image);

	CHECK(vfs_init(NULL, 0));
	blk_reset();
	CHECK(blk_register(&dev));
	int disk = vfs_mount(&dev, "/Disk");
	CHECK(disk > 0);

	/* ---- make ---- */
	CHECK(spark_file_make("/Disk/NEW.TXT") == 0);
	int node = vfs_find("/Disk/NEW.TXT");
	CHECK(node > 0);
	CHECK(vfs_size(node) == 0);
	CHECK(spark_file_make("/Disk/NEW.TXT") == 0);          /* already a file: nothing to do */
	CHECK(spark_file_make("/Disk") == -SPARK_E_INVALID);    /* a folder is not a file */
	CHECK(spark_file_make("/Disk/NOWHERE/X.TXT") == -SPARK_E_NOT_FOUND);
	CHECK(spark_file_make("NEW.TXT") == -SPARK_E_INVALID);  /* no folder in the path */
	CHECK(vfs_find("/Disk/NOWHERE") < 0);

	/* ---- open ---- */
	CHECK(spark_file_open(CUP, "/Disk/NOSUCH.TXT", SPARK_OPEN_READ) == -SPARK_E_NOT_FOUND);
	CHECK(vfs_find("/Disk/NOSUCH.TXT") < 0);                /* a refused open creates nothing */
	CHECK(spark_file_open(CUP, "/Disk/NEW.TXT", 0) == -SPARK_E_INVALID);
	CHECK(spark_file_open(CUP, "/Disk/NEW.TXT", 9) == -SPARK_E_INVALID);
	CHECK(spark_file_open(CUP, NULL, SPARK_OPEN_READ) == -SPARK_E_INVALID);
	CHECK(spark_file_open(CUP, "/Disk", SPARK_OPEN_READ) == -SPARK_E_INVALID);

	/* a write handle starts at the end, which is where appending happens */
	int w = spark_file_open(CUP, "/Disk/NEW.TXT", SPARK_OPEN_WRITE);
	CHECK(w == 1);
	CHECK(spark_file_open_count(CUP) == 1);
	CHECK(spark_file_size(CUP, w) == 0);
	CHECK(spark_file_write(CUP, w, "hello", 5) == 5);
	CHECK(spark_file_size(CUP, w) == 5);
	CHECK(vfs_size(node) == 5);
	CHECK(spark_file_sync(CUP, w) == 0);
	/* a write handle is not a read handle */
	{
		char b[8] = { 0 };
		CHECK(spark_file_read(CUP, w, b, sizeof b) == -SPARK_E_INVALID);
	}
	/* another Cup's handle is not found, not borrowed */
	{
		char b[8] = { 0 };
		CHECK(spark_file_read(OTHER, w, b, sizeof b) == -SPARK_E_BAD_HANDLE);
		CHECK(spark_file_size(OTHER, w) == -SPARK_E_BAD_HANDLE);
		CHECK(spark_file_seek(OTHER, w, 0, 0) == -SPARK_E_BAD_HANDLE);
		CHECK(spark_file_close(OTHER, w) == -SPARK_E_BAD_HANDLE);
		CHECK(spark_file_sync(OTHER, w) == -SPARK_E_BAD_HANDLE);
		CHECK(spark_file_open_count(OTHER) == 0);
	}
	CHECK(spark_file_close(CUP, w) == 0);
	CHECK(spark_file_close(CUP, w) == -SPARK_E_BAD_HANDLE);
	CHECK(spark_file_read(CUP, w, (char[4]){ 0 }, 4) == -SPARK_E_BAD_HANDLE);

	/* ---- read it back, and seek ---- */
	int r = spark_file_open(CUP, "/Disk/NEW.TXT", SPARK_OPEN_READ);
	CHECK(r == 1);                                          /* the slot came back */
	{
		char b[16] = { 0 };
		CHECK(spark_file_read(CUP, r, b, sizeof b) == 5);   /* clamped at the end, not a fault */
		CHECK_STR(b, "hello");
		CHECK(spark_file_read(CUP, r, b, sizeof b) == 0);   /* the end of the file is not a fault */
		CHECK(spark_file_seek(CUP, r, 0, 0) == 0);
		CHECK(spark_file_read(CUP, r, b, 2) == 2);
		CHECK(b[0] == 'h' && b[1] == 'e');
		CHECK(spark_file_seek(CUP, r, -1, 1) == 1);
		CHECK(spark_file_read(CUP, r, b, 1) == 1);
		CHECK(b[0] == 'e');
		CHECK(spark_file_seek(CUP, r, 0, 2) == 5);
		CHECK(spark_file_read(CUP, r, b, 1) == 0);
		CHECK(spark_file_seek(CUP, r, -5, 2) == 0);
		CHECK(spark_file_seek(CUP, r, -1, 0) == -SPARK_E_INVALID);
		CHECK(spark_file_seek(CUP, r, 0, 9) == -SPARK_E_INVALID);
	}

	/* ---- append, and the file grows on the volume ---- */
	CHECK(spark_file_close(CUP, r) == 0);
	w = spark_file_open(CUP, "/Disk/NEW.TXT", SPARK_OPEN_RDWR);
	CHECK(w == 1);
	CHECK(spark_file_seek(CUP, w, 0, 2) == 5);
	CHECK(spark_file_write(CUP, w, "!", 1) == 1);
	CHECK(vfs_size(node) == 6);
	{
		char b[8] = { 0 };
		CHECK(spark_file_seek(CUP, w, 0, 0) == 0);
		CHECK(spark_file_read(CUP, w, b, sizeof b) == 6);
		CHECK_STR(b, "hello!");
	}

	/* ---- remove ---- */
	CHECK(spark_file_remove("/Disk/NEW.TXT") == -SPARK_E_INVALID);  /* a handle is open on it */
	CHECK(spark_file_close(CUP, w) == 0);
	CHECK(spark_file_remove("/Disk/NEW.TXT") == 0);
	CHECK(vfs_find("/Disk/NEW.TXT") < 0);
	CHECK(spark_file_remove("/Disk/NEW.TXT") == -SPARK_E_NOT_FOUND);
	CHECK(spark_file_stat("/Disk/NEW.TXT") == -SPARK_E_NOT_FOUND);

	/* ---- the table ---- */
	CHECK(spark_file_open(CUP, "/Disk/NOSUCH.TXT", SPARK_OPEN_RDWR) == 1);
	CHECK(spark_file_stat("/Disk/NOSUCH.TXT") == 0);
	CHECK(spark_file_open(CUP, "/Disk", SPARK_OPEN_READ) == -SPARK_E_INVALID);
	for (int i = 0; i < SPARK_FILE_MAX - 1; i++)
		CHECK(spark_file_open(CUP, "/Disk/NOSUCH.TXT", SPARK_OPEN_READ) > 0);
	CHECK(spark_file_open_count(CUP) == SPARK_FILE_MAX);
	CHECK(spark_file_open(CUP, "/Disk/NOSUCH.TXT", SPARK_OPEN_READ) == -SPARK_E_NO_SPACE);
	CHECK(spark_file_close(CUP, 1) == 0);
	CHECK(spark_file_close(CUP, 99) == -SPARK_E_BAD_HANDLE);
	CHECK(spark_file_close(CUP, 0) == -SPARK_E_BAD_HANDLE);
	CHECK(spark_file_open(CUP, "/Disk/NOSUCH.TXT", SPARK_OPEN_READ) == 1);
	TEST_DONE();
}
