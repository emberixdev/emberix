/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The file calls, on the tree.
 *
 * Every verb here is a thin, checked call into `vfs_*`: the tree is the one place that knows what a
 * file is, and a second path to the volume is how two answers to the same question start. The
 * capability is checked once, by the dispatcher, before any of this runs (the calls table names
 * SPARK_CAP_FILE for every one of them), and the handle is checked here, because a capability is
 * not a key to another Cup's file.
 *
 * There is no write-back cache under the tree: a write goes to the volume when the call returns.
 * `file.sync` therefore has nothing to flush and says so instead of pretending to work.
 */
#include <kernel.h>
#include <emberix/spark.h>
#include "../fs/vfs.h"
#include "spark_file.h"

struct open_file {
	bool used;
	uint64_t owner;   /* the Cup that opened it */
	int node;
	size_t off;
	unsigned mode;
};

static struct open_file files[SPARK_FILE_MAX];

static struct open_file *slot_of(uint64_t owner, int handle)
{
	if (handle < 1 || handle > SPARK_FILE_MAX)
		return NULL;
	struct open_file *f = &files[handle - 1];
	if (!f->used || f->owner != owner)
		return NULL;
	return f;
}

/* The folder a path is in, and the name in it. A path with no folder in it, or that ends in one,
 * is not a file path: the tree is not asked to invent the missing part. */
static bool split_path(const char *path, char *dir, size_t dircap, const char **name)
{
	const char *slash = NULL;
	for (const char *p = path; *p; p++)
		if (*p == '/')
			slash = p;
	if (!slash || slash == path || !slash[1])
		return false;
	size_t dlen = (size_t)(slash - path);
	if (dlen >= dircap)
		return false;
	memcpy(dir, path, dlen);
	dir[dlen] = '\0';
	*name = slash + 1;
	return true;
}

int spark_file_open(uint64_t owner, const char *path, unsigned mode)
{
	if (!path || !path[0] || mode == 0 || mode > SPARK_OPEN_RDWR)
		return -SPARK_E_INVALID;
	int node = vfs_find(path);
	if (node < 0) {
		if (!(mode & SPARK_OPEN_WRITE))
			return -SPARK_E_NOT_FOUND;
		char dir[SPARK_FILE_PATH_MAX];
		const char *name = NULL;
		if (!split_path(path, dir, sizeof dir, &name))
			return -SPARK_E_INVALID;
		int parent = vfs_find(dir);
		if (parent < 0)
			return -SPARK_E_NOT_FOUND;
		node = vfs_create(parent, name);
		if (node < 0)
			return -SPARK_E_NO_SPACE;
	}
	if (vfs_is_dir(node))
		return -SPARK_E_INVALID;   /* a folder is not a file with no bytes in it */
	int slot = -1;
	for (int i = 0; i < SPARK_FILE_MAX; i++)
		if (!files[i].used) {
			slot = i;
			break;
		}
	if (slot < 0)
		return -SPARK_E_NO_SPACE;
	struct open_file *f = &files[slot];
	f->used = true;
	f->owner = owner;
	f->node = node;
	f->mode = mode;
	f->off = (mode == SPARK_OPEN_WRITE) ? vfs_size(node) : 0;
	return slot + 1;
}

int spark_file_close(uint64_t owner, int handle)
{
	struct open_file *f = slot_of(owner, handle);
	if (!f)
		return -SPARK_E_BAD_HANDLE;
	f->used = false;
	f->owner = 0;
	f->node = -1;
	f->off = 0;
	return 0;
}

int64_t spark_file_read(uint64_t owner, int handle, void *dst, size_t want)
{
	struct open_file *f = slot_of(owner, handle);
	if (!f)
		return -SPARK_E_BAD_HANDLE;
	if (!(f->mode & SPARK_OPEN_READ))
		return -SPARK_E_INVALID;
	size_t size = vfs_size(f->node);
	if (f->off >= size)
		return 0;                  /* the end of the file is not a fault */
	size_t n = want < size - f->off ? want : size - f->off;
	size_t got = vfs_read(f->node, f->off, dst, n);
	if (got == 0 && n > 0)
		return -SPARK_E_NOT_FOUND; /* the tree refused a read it could not do */
	f->off += got;
	return (int64_t)got;
}

int64_t spark_file_write(uint64_t owner, int handle, const void *src, size_t len)
{
	struct open_file *f = slot_of(owner, handle);
	if (!f)
		return -SPARK_E_BAD_HANDLE;
	if (!(f->mode & SPARK_OPEN_WRITE))
		return -SPARK_E_INVALID;
	size_t got = vfs_write(f->node, f->off, src, len);
	if (got == 0 && len > 0)
		return -SPARK_E_NO_SPACE;
	f->off += got;
	return (int64_t)got;
}

int64_t spark_file_seek(uint64_t owner, int handle, int64_t off, unsigned whence)
{
	struct open_file *f = slot_of(owner, handle);
	if (!f)
		return -SPARK_E_BAD_HANDLE;
	int64_t base;
	switch (whence) {
	case 0: base = 0; break;
	case 1: base = (int64_t)f->off; break;
	case 2: base = (int64_t)vfs_size(f->node); break;
	default: return -SPARK_E_INVALID;
	}
	int64_t want = base + off;
	if (want < 0)
		return -SPARK_E_INVALID;
	f->off = (size_t)want;             /* past the end is allowed: the next write lands there */
	return want;
}

int64_t spark_file_size(uint64_t owner, int handle)
{
	struct open_file *f = slot_of(owner, handle);
	if (!f)
		return -SPARK_E_BAD_HANDLE;
	return (int64_t)vfs_size(f->node);
}

int64_t spark_file_stat(const char *path)
{
	if (!path || !path[0])
		return -SPARK_E_INVALID;
	int node = vfs_find(path);
	if (node < 0)
		return -SPARK_E_NOT_FOUND;
	return (int64_t)vfs_size(node);
}

int spark_file_make(const char *path)
{
	if (!path || !path[0])
		return -SPARK_E_INVALID;
	int node = vfs_find(path);
	if (node >= 0)
		return vfs_is_dir(node) ? -SPARK_E_INVALID : 0;   /* already a file: nothing to do */
	char dir[SPARK_FILE_PATH_MAX];
	const char *name = NULL;
	if (!split_path(path, dir, sizeof dir, &name))
		return -SPARK_E_INVALID;
	int parent = vfs_find(dir);
	if (parent < 0)
		return -SPARK_E_NOT_FOUND;
	if (vfs_create(parent, name) < 0)
		return -SPARK_E_NO_SPACE;
	return 0;
}

int spark_file_remove(const char *path)
{
	if (!path || !path[0])
		return -SPARK_E_INVALID;
	int node = vfs_find(path);
	if (node < 0)
		return -SPARK_E_NOT_FOUND;
	/* A handle that is open on it keeps working: the tree holds the node, and closing the handle
	 * is what lets it go. Saying so is better than a removal that leaves a readable ghost. */
	for (int i = 0; i < SPARK_FILE_MAX; i++)
		if (files[i].used && files[i].node == node)
			return -SPARK_E_INVALID;
	if (!vfs_remove(node))
		return -SPARK_E_INVALID;   /* a folder with contents stays */
	return 0;
}

int spark_file_sync(uint64_t owner, int handle)
{
	if (!slot_of(owner, handle))
		return -SPARK_E_BAD_HANDLE;
	return 0;                          /* nothing is buffered: the write already landed */
}

unsigned spark_file_open_count(uint64_t owner)
{
	unsigned n = 0;
	for (int i = 0; i < SPARK_FILE_MAX; i++)
		if (files[i].used && files[i].owner == owner)
			n++;
	return n;
}
