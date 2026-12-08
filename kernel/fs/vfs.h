/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The system tree: what the desktop, the file manager and the shell can browse today.
 *
 * There is no disk driver yet, so this is not a filesystem: it is the tree the running system
 * actually has, built at boot and held in memory. Its files are either bytes compiled into the
 * image (the test program, the images, the readme) or text the kernel generates (a system
 * DLL's export list), and a few of them are writable, which is what the text editor saves to.
 *
 * Being small and in memory is the point: it is honest about what exists, it cannot fail at
 * boot, and when a real filesystem arrives it implements the same calls.
 */
#ifndef FS_VFS_H
#define FS_VFS_H

#include <emberix/types.h>

struct block_dev;

#define VFS_MAX_NODES  96
#define VFS_NAME_MAX   40
#define VFS_OWNED_MAX  20          /* writable files at once */

/*
 * A writable file is a list of extents, each one 64 KiB frame from the page allocator, covering
 * the file in order. It used to be a single 10 KiB slot in a static pool, which capped every
 * file this system could write - including every download - at 10 KiB. 480 extents is 30 MiB,
 * past any program or installer this system has been asked to hold, and the table itself stays
 * inside one heap slab (480 * 4 bytes = 1920, and the largest slab is 2016).
 */
#define VFS_EXT_SIZE   65536u
#define VFS_EXT_ORDER  4           /* 2^4 pages = 64 KiB */
#define VFS_MAX_EXT    480u
#define VFS_EXT_INLINE 4u          /* extents kept in the node before a table is allocated */

enum vfs_kind { VFS_DIR = 0, VFS_FILE = 1, VFS_MODULE = 2 };

struct vfs_node {
	bool used;
	bool owned;             /* the bytes live in the writable pool */
	int parent;             /* -1 for the root */
	enum vfs_kind kind;
	char name[VFS_NAME_MAX + 1];
	const uint8_t *data;    /* read-only bytes, or NULL */
	size_t size;
	/* an owned file: the frames that hold its bytes, in order */
	uint32_t ext_inline[VFS_EXT_INLINE];
	uint32_t *ext;          /* frame numbers, 64 KiB each */
	size_t ext_cap;         /* entries ext has room for */
	size_t ext_n;           /* entries in use */
	/* A node on a mounted FAT volume, or the mount point itself. NULL on the in-memory tree. */
	void *fat;              /* struct fat_fs * */
	uint32_t fat_first;     /* the entry's first cluster */
	bool fat_dir_loaded;    /* this directory's children have been read off the volume */
};

/* A file compiled into the image, placed at a path when the tree is built. */
struct vfs_embed {
	const char *path;
	const uint8_t *data;
	size_t size;
};

bool vfs_init(const struct vfs_embed *embeds, unsigned count);
int vfs_root(void);
int vfs_count(void);
const struct vfs_node *vfs_node(int i);
int vfs_find(const char *path);
int vfs_parent(int i);
const char *vfs_name(int i);
bool vfs_is_dir(int i);
size_t vfs_size(int i);
size_t vfs_read(int i, size_t off, void *dst, size_t len);
size_t vfs_write(int i, size_t off, const void *src, size_t len);
int vfs_create(int dir, const char *name);

/* Why the last create, write or remove was refused, in words a caller can print; empty when the
 * last call did what it was asked. */
const char *vfs_error(void);
/* A child by name, or -1. */
int vfs_child(int dir, const char *name);
/* A directory that always exists, created on demand. */
int vfs_ensure_dir(const char *path);
int vfs_mkdir(const char *path);
int vfs_mkdirs(const char *path);
int vfs_first_child(int dir);
int vfs_next_sibling(int node);
bool vfs_path(int i, char *out, size_t cap);
/* Unlinks a file, or an empty directory. The bytes of an owned file stay in the pool (there is
 * no reclamation yet); the node is free for a later create. */
bool vfs_remove(int i);
/* Replace a whole file's contents (the editor's save). False when it does not fit. */
bool vfs_set_contents(int i, const void *src, size_t len);
const char *vfs_kind_name(enum vfs_kind k);

/* Mount the FAT volume on a device at a directory path, creating the directory. Returns the
 * node, or -1 when the device holds no FAT volume this system reads. */
int vfs_mount(struct block_dev *dev, const char *path);
unsigned vfs_mount_count(void);
/* "hd1 on /Disk, FAT12 ..." for the shell's `mount` with no arguments. */
const char *vfs_mount_line(unsigned i);

#endif
