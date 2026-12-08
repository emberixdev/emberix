/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The FAT reader, against volumes it did not make.
 *
 * The three images under tests/images are made here by `mkfs.fat` and populated by `mcopy`: a
 * 1.44 MB FAT12 floppy, a 16 MB FAT16 volume and a 64 MB FAT32 volume. Each holds a long name, a
 * subdirectory two levels down, and BIG.BIN whose cluster chain jumps on the 12 and 16 volumes
 * because a file was written, deleted, and a bigger one filled the hole.
 *
 * The hashes are FNV-1a taken from the host files by a separate program, so a reader that quietly
 * returns the wrong clusters cannot agree with itself and pass.
 */
#include <stdio.h>
#include <string.h>
#include "harness.h"
#include "../kernel/fs/fat.h"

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
	return false;				/* read-only, like the real device */
}

static struct block_dev fd = { .name = "fd0", .sectors = 2880, .writable = false,
			       .read = mem_read, .write = mem_write };

static uint8_t file[400 * 1024];

static uint32_t fnv(const void *p, size_t n)
{
	const uint8_t *b = p;
	uint32_t h = 0x811c9dc5u;
	for (size_t i = 0; i < n; i++) {
		h ^= b[i];
		h *= 0x01000193u;
	}
	return h;
}

static bool open_volume(const char *path, unsigned sectors)
{
	img = fopen(path, "rb");
	if (!img)
		return false;
	fd.sectors = sectors;
	return true;
}

static void close_volume(void)
{
	if (img)
		fclose(img);
	img = NULL;
}

static int chain_jumps(struct fat_fs *fs, uint32_t first, unsigned *len)
{
	unsigned n = 0, j = 0, guard = fs->clusters + 2;
	uint32_t c = first, prev = 0;
	while (c >= 2 && guard--) {
		if (prev && c != prev + 1)
			j++;
		prev = c;
		n++;
		c = fat_chain_next(fs, c);
	}
	if (len)
		*len = n;
	return (int)j;
}

/* The same checks on every volume: names, sizes, bytes, the subdirectory, and a name that is not
 * there. wants_jump says whether this volume's BIG.BIN was made fragmented. */
static void check_volume(const char *path, unsigned sectors, unsigned bits, unsigned spc,
			 bool wants_jump)
{
	struct fat_fs fs;
	struct fat_dirent list[FAT_MAX_LIST], e;

	printf("  %s\n", path);
	CHECK(open_volume(path, sectors));
	blk_reset();
	CHECK(blk_register(&fd));
	CHECK(fat_probe(&fd, &fs));
	CHECK(fs.bits == bits);
	CHECK(fs.bps == 512);
	CHECK(fs.spc == spc);
	CHECK(fs.total_sectors == sectors);
	CHECK(fs.clusters > 1);

	/* the long name, found case-insensitively, and its bytes */
	CHECK(fat_find(&fs, 0, "emberix read me (long name).TXT", &e) == 1);
	CHECK(!e.dir && e.size == 126);
	CHECK(fat_read_file(&fs, &e, file, sizeof file) == 126);
	CHECK(fnv(file, 126) == 0xf9d162adu);

	/* a file whose chain jumps on the smaller volumes */
	CHECK(fat_find(&fs, 0, "BIG.BIN", &e) == 1);
	CHECK(e.size == 307200);
	unsigned len = 0;
	int jumps = chain_jumps(&fs, e.first, &len);
	CHECK(len == (unsigned)(307200 / (512 * spc)));
	if (wants_jump)
		CHECK(jumps >= 1);
	CHECK(fat_read_file(&fs, &e, file, sizeof file) == 307200);
	CHECK(fnv(file, 307200) == 0x2fac5dc5u);

	CHECK(fat_find(&fs, 0, "FILLA.BIN", &e) == 1);
	CHECK(e.size == 184320);
	CHECK(fat_read_file(&fs, &e, file, sizeof file) == 184320);
	CHECK(fnv(file, 184320) == 0xc4cbfdc5u);

	/* two levels of subdirectory */
	CHECK(fat_find(&fs, 0, "SUB", &e) == 1);
	CHECK(e.dir);
	uint32_t sub = e.first;
	CHECK(sub >= 2);
	int n = fat_list(&fs, sub, list, FAT_MAX_LIST);
	CHECK(n == 1);
	CHECK(!strcmp(list[0].name, "DEEP") && list[0].dir);
	CHECK(fat_find(&fs, sub, "DEEP", &e) == 1 && e.dir);
	uint32_t deep = e.first;
	CHECK(fat_find(&fs, deep, "deep.txt", &e) == 1);
	CHECK(!e.dir && e.size == 22);
	CHECK(fat_read_file(&fs, &e, file, sizeof file) == 22);
	CHECK(fnv(file, 22) == 0x3c6e3c31u);

	/* names that are not there, and a directory asked for as a file */
	CHECK(fat_find(&fs, 0, "NOSUCH.TXT", &e) == 0);
	CHECK(fat_find(&fs, 0, "", &e) == 0);
	CHECK(fat_find(&fs, 0, "SUB", &e) == 1);
	CHECK(fat_read_file(&fs, &e, file, sizeof file) == -1);
	/* a buffer shorter than the file reads that much and no more */
	CHECK(fat_find(&fs, 0, "BIG.BIN", &e) == 1);
	CHECK(fat_read_file(&fs, &e, file, 1000) == 1000);

	close_volume();
}

/* ---- writing: the same volumes, copied into memory and written to ----
 *
 * A copy is what makes this a test of the writer rather than of the image: the volume under test
 * is a real mkfs.fat volume, the device underneath it is writable, and the image the test leaves
 * behind is checked by fsck.fat and mtype outside this program, so a writer that agrees only with
 * its own reader fails.
 */
static uint8_t *rwbuf;
static uint64_t rwbytes;

static bool rw_read(struct block_dev *d, uint64_t lba, unsigned count, void *dst)
{
	(void)d;
	if (lba * BLK_SECTOR + (uint64_t)count * BLK_SECTOR > rwbytes)
		return false;
	memcpy(dst, rwbuf + lba * BLK_SECTOR, (size_t)count * BLK_SECTOR);
	return true;
}

static bool rw_write(struct block_dev *d, uint64_t lba, unsigned count, const void *src)
{
	(void)d;
	if (lba * BLK_SECTOR + (uint64_t)count * BLK_SECTOR > rwbytes)
		return false;
	memcpy(rwbuf + lba * BLK_SECTOR, src, (size_t)count * BLK_SECTOR);
	return true;
}

static struct block_dev rw = { .name = "hd0", .writable = true, .read = rw_read, .write = rw_write };

static uint8_t big[5000], back[5000];

static void check_write(const char *path, unsigned sectors, const char *dump)
{
	struct fat_fs fs;
	struct fat_dirent e, e2;
	size_t bytes = (size_t)sectors * BLK_SECTOR;
	FILE *f;

	rwbytes = bytes;
	rwbuf = malloc(bytes);
	if (!rwbuf) {
		CHECK(0 && "no memory for the volume");
		return;
	}
	f = fopen(path, "rb");
	CHECK(f != NULL);
	if (!f) {
		free(rwbuf);
		rwbuf = NULL;
		return;
	}
	CHECK(fread(rwbuf, 1, bytes, f) == bytes);
	fclose(f);
	rw.sectors = sectors;
	blk_reset();
	CHECK(blk_register(&rw));
	CHECK(fat_probe(&rw, &fs));

	for (unsigned i = 0; i < sizeof big; i++)
		big[i] = (uint8_t)(i * 7 + 3);

	/* a file bigger than one cluster, read back through a fresh probe */
	CHECK(fat_write_file(&fs, 0, "EMBX.TXT", big, sizeof big));
	CHECK(fat_probe(&rw, &fs));
	CHECK(fat_find(&fs, 0, "EMBX.TXT", &e) == 1);
	CHECK(!e.dir && e.size == sizeof big);
	CHECK(fat_read_file(&fs, &e, back, sizeof back) == (int)sizeof big);
	CHECK(memcmp(big, back, sizeof big) == 0);

	/* shorter over it, then longer than the first: the chain is freed and rebuilt each time */
	CHECK(fat_write_file(&fs, 0, "EMBX.TXT", big, 100));
	CHECK(fat_probe(&rw, &fs));
	CHECK(fat_find(&fs, 0, "EMBX.TXT", &e) == 1 && e.size == 100);
	CHECK(fat_read_file(&fs, &e, back, sizeof back) == 100);
	CHECK(memcmp(big, back, 100) == 0);
	CHECK(fat_write_file(&fs, 0, "EMBX.TXT", big, 4000));
	CHECK(fat_probe(&rw, &fs));
	CHECK(fat_find(&fs, 0, "EMBX.TXT", &e) == 1 && e.size == 4000);
	CHECK(fat_read_file(&fs, &e, back, sizeof back) == 4000);
	CHECK(memcmp(big, back, 4000) == 0);

	/* a directory, a file inside it, and the refusal to remove a directory that holds one. The
	 * names are ours rather than SUB: the images already hold a SUB two levels down, and a test
	 * that reuses a name in the volume it is writing to is testing the volume, not the writer. */
	CHECK(fat_mkdir(&fs, 0, "EMBXDIR"));
	CHECK(fat_probe(&rw, &fs));
	CHECK(fat_find(&fs, 0, "EMBXDIR", &e) == 1 && e.dir);
	CHECK(fat_write_file(&fs, e.first, "EMBX.IN", "hello", 5));
	CHECK(fat_probe(&rw, &fs));
	CHECK(fat_find(&fs, 0, "EMBXDIR", &e) == 1 && e.dir);
	CHECK(fat_find(&fs, e.first, "EMBX.IN", &e2) == 1 && e2.size == 5);
	CHECK(fat_read_file(&fs, &e2, back, 8) == 5 && memcmp(back, "hello", 5) == 0);
	CHECK(!fat_unlink(&fs, 0, "EMBXDIR"));
	CHECK(fat_unlink(&fs, e.first, "EMBX.IN"));
	CHECK(fat_probe(&rw, &fs));
	CHECK(fat_find(&fs, 0, "EMBXDIR", &e) == 1 && fat_find(&fs, e.first, "EMBX.IN", &e2) == 0);
	CHECK(fat_unlink(&fs, 0, "EMBXDIR"));
	CHECK(fat_probe(&rw, &fs));
	CHECK(fat_find(&fs, 0, "EMBXDIR", &e) == 0);

	/* names that are not there, and a name already taken by a directory */
	CHECK(!fat_unlink(&fs, 0, "NOPE.TXT"));
	CHECK(fat_mkdir(&fs, 0, "EMBXD2"));
	CHECK(!fat_write_file(&fs, 0, "EMBXD2", "x", 1));

	/* a read-only device is refused before anything is allocated */
	{
		struct fat_fs ro = fs;
		ro.dev = &fd;
		CHECK(!fat_write_file(&ro, 0, "NOPE.TXT", "x", 1));
		CHECK(!fat_unlink(&ro, 0, "EMBX.TXT"));
	}

	/* the image the test leaves for the outside checkers */
	f = fopen(dump, "wb");
	CHECK(f != NULL);
	if (f) {
		CHECK(fwrite(rwbuf, 1, bytes, f) == bytes);
		fclose(f);
	}
	free(rwbuf);
	rwbuf = NULL;
}

int main(void)
{
	struct fat_fs fs;

	/* ---- the FAT12 floppy, checked field by field ---- */
	CHECK(open_volume("tests/images/fat12-floppy.img", 2880));
	blk_reset();
	CHECK(blk_register(&fd));
	CHECK(fat_probe(&fd, &fs));
	CHECK(fs.bits == 12);
	CHECK(fs.nfats == 1);
	CHECK(fs.root_ents == 224);
	CHECK(fs.fat_lba == 1);
	CHECK(fs.root_lba == 10);
	CHECK(fs.data_lba == 24);
	CHECK(fs.clusters == 2856);
	close_volume();

	/* ---- not a FAT volume, and a sector size this driver refuses ---- */
	{
		static uint8_t zero[BLK_SECTOR];
		FILE *f = fopen("tests/images/notfat.bin", "wb");
		if (f) {
			fwrite(zero, 1, sizeof zero, f);
			fclose(f);
		}
		CHECK(open_volume("tests/images/notfat.bin", 1));
		blk_reset();
		CHECK(blk_register(&fd));
		CHECK(!fat_probe(&fd, &fs));
		close_volume();
		remove("tests/images/notfat.bin");
	}

	/* ---- the same checks on all three volumes ---- */
	check_volume("tests/images/fat12-floppy.img", 2880, 12, 1, true);
	check_volume("tests/images/fat16-16mb.img", 32768, 16, 4, true);
	check_volume("tests/images/fat32-64mb.img", 131072, 32, 1, false);

	/* ---- writing: a fixed root (FAT12) and a cluster root (FAT32) ---- */
	check_write("tests/images/fat12-floppy.img", 2880, "/tmp/fat12-written.img");
	/* The same sequence on a volume with TWO FATs, which is what mkfs makes of a floppy and what
	 * the boot's own volume is: the fixture above has one, so a writer that updates one copy and a
	 * reader that consults the other cannot be seen there at all. */
	{
		struct fat_fs two;
		CHECK(open_volume("tests/images/fat12-2fat.img", 2880));
		blk_reset();
		CHECK(blk_register(&fd));
		CHECK(fat_probe(&fd, &two));
		CHECK(two.nfats == 2);
		close_volume();
	}
	check_write("tests/images/fat12-2fat.img", 2880, "/tmp/fat12-2fat-written.img");
	check_write("tests/images/fat32-64mb.img", 131072, "/tmp/fat32-written.img");

	/* ---- the name the volume will actually store ---- */
	{
		char out[16];

		CHECK(fat_sfn_name("HELLO.TXT", out, sizeof out) && !strcmp(out, "HELLO.TXT"));
		CHECK(fat_sfn_name("note.txt", out, sizeof out) && !strcmp(out, "NOTE.TXT"));
		CHECK(fat_sfn_name("noext", out, sizeof out) && !strcmp(out, "NOEXT"));
		/* cut in front of the dot, and the extension survives the cut */
		CHECK(!fat_sfn_name("averylongname.txt", out, sizeof out) && !strcmp(out, "AVERYLON.TXT"));
		CHECK(!fat_sfn_name("my notes.txt", out, sizeof out) && !strcmp(out, "MY_NOTES.TXT"));
		CHECK(!fat_sfn_name("a.b.c", out, sizeof out) && !strcmp(out, "A_B.C"));
	}

	TEST_DONE();
}
