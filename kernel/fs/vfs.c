/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "vfs.h"
#include "fat.h"
#include "../block/block.h"
#include "../mm/heap.h"
#include "../mm/pmm.h"
#ifdef HOST_TEST
#include "../core/memmap.h"
#endif

static struct vfs_node nodes[VFS_MAX_NODES];
static int used;

/* Why the last write, create or remove was refused, in words a shell can print. Empty when the
 * last call did what it was asked. A refusal that only returns -1 leaves the caller to invent a
 * reason, and an invented reason is worse than none. */
static const char *vfs_err;

const char *vfs_error(void)
{
	return vfs_err ? vfs_err : "";
}

static void fail(const char *why)
{
	vfs_err = why;
}

/* The directory cluster a node's entry lives in, for a node on a volume. The root of a FAT12/16
 * volume is 0 and the root of a FAT32 volume is its first cluster, which is what a mount point
 * stores in fat_first. 0xFFFFFFFF means "not on a volume". */
#define NO_CLUSTER 0xFFFFFFFFu
static uint32_t dir_of(int i)
{
	int p = (i >= 0 && i < used) ? nodes[i].parent : -1;
	if (p < 0 || !nodes[p].used || !nodes[p].fat)
		return NO_CLUSTER;
	return nodes[p].fat_first;
}

static void drop_children(int i)
{
	for (int k = 1; k < used; k++)
		if (nodes[k].used && nodes[k].parent == i)
			nodes[k].used = false;
}

#ifdef HOST_TEST
/*
 * A host test has no boot, so the store's memory is a fixed arena and the page allocator is
 * pointed at it. It is the same allocator and the same code path the kernel uses; only where
 * the pages come from differs.
 */
#define HOST_STORE_BYTES (16 * 1024 * 1024)
static uint8_t host_store_arena[HOST_STORE_BYTES] __attribute__((aligned(4096)));
static void host_store_memory(void)
{
	static bool done;
	if (done || pmm_ready())
		return;
	done = true;
	static struct memmap mm;
	struct mm_raw raw[] = { { 0x100000ull, HOST_STORE_BYTES, MEM_USABLE } };
	if (!memmap_build(&mm, raw, 1))
		return;
	if (!pmm_init(&mm, (uintptr_t)host_store_arena - 0x100000ull))
		return;
	heap_init();
}
#else
static void host_store_memory(void) { }
#endif

/* The kernel address of an extent: the kernel identity maps RAM, so this is the frame itself. */
static uint8_t *ext_ptr(uint32_t frame)
{
	return (uint8_t *)pmm_p2v((uint64_t)frame << 12);
}

const char *vfs_kind_name(enum vfs_kind k)
{
	switch (k) {
	case VFS_DIR: return "dir";
	case VFS_FILE: return "file";
	case VFS_MODULE: return "module";
	}
	return "?";
}

int vfs_root(void)
{
	return 0;
}

int vfs_count(void)
{
	return used;
}

const struct vfs_node *vfs_node(int i)
{
	if (i < 0 || i >= used || !nodes[i].used)
		return NULL;
	return &nodes[i];
}

int vfs_parent(int i)
{
	if (i < 0 || i >= used)
		return -1;
	return nodes[i].parent;
}

const char *vfs_name(int i)
{
	if (i < 0 || i >= used)
		return "";
	return nodes[i].name;
}

bool vfs_is_dir(int i)
{
	return i >= 0 && i < used && nodes[i].kind == VFS_DIR;
}

size_t vfs_size(int i)
{
	if (i < 0 || i >= used)
		return 0;
	return nodes[i].size;
}

static bool name_ok(const char *name)
{
	size_t n = 0;
	if (!name || !name[0])
		return false;
	while (name[n]) {
		if (n >= VFS_NAME_MAX)
			return false;
		if (name[n] == '/' || (unsigned char)name[n] < 0x20)
			return false;
		n++;
	}
	return true;
}

static int new_node(int parent, const char *name, enum vfs_kind kind)
{
	if (used >= VFS_MAX_NODES || !name_ok(name))
		return -1;
	struct vfs_node *n = &nodes[used];
	memset(n, 0, sizeof(*n));
	n->used = true;
	n->parent = parent;
	n->kind = kind;
	size_t k = 0;
	while (name[k] && k < VFS_NAME_MAX) {
		n->name[k] = name[k];
		k++;
	}
	n->name[k] = '\0';
	return used++;
}

/* Make sure the extent table has room for n entries. Changes nothing on failure. */
static bool ext_table_room(struct vfs_node *n, size_t need)
{
	if (need <= n->ext_cap)
		return true;
	size_t cap = n->ext_cap ? n->ext_cap : VFS_EXT_INLINE;
	while (cap < need)
		cap *= 2;
	if (cap > VFS_MAX_EXT)
		cap = VFS_MAX_EXT;
	uint32_t *t = kmalloc(cap * sizeof *t);
	if (!t)
		return false;
	if (n->ext_n)
		memcpy(t, n->ext, n->ext_n * sizeof *t);
	if (n->ext != n->ext_inline)
		kfree(n->ext);
	n->ext = t;
	n->ext_cap = cap;
	return true;
}

/*
 * Make the file big enough for `bytes`. Frames are taken one at a time and given back if one of
 * them cannot be had, so a file that does not fit leaves the store exactly as it was: no short
 * file, no half-grown table, nothing for a caller to clean up.
 */
static bool ext_reserve(struct vfs_node *n, size_t bytes)
{
	if (!n->owned)
		return false;
	size_t need = (bytes + VFS_EXT_SIZE - 1) / VFS_EXT_SIZE;
	if (need > VFS_MAX_EXT)
		return false;
	if (need <= n->ext_n)
		return true;
	if (!ext_table_room(n, need))
		return false;
	size_t k = n->ext_n;
	for (; k < need; k++) {
		uint64_t f = pmm_alloc_zero(VFS_EXT_ORDER);
		if (!f)
			break;
		n->ext[k] = (uint32_t)(f >> 12);
	}
	if (k < need) {
		for (size_t j = n->ext_n; j < k; j++)
			pmm_free((uint64_t)n->ext[j] << 12, VFS_EXT_ORDER);
		return false;
	}
	n->ext_n = need;
	return true;
}

static void ext_release(struct vfs_node *n)
{
	if (pmm_ready())
		for (size_t k = 0; k < n->ext_n; k++)
			pmm_free((uint64_t)n->ext[k] << 12, VFS_EXT_ORDER);
	if (n->ext && n->ext != n->ext_inline)
		kfree(n->ext);
	n->ext = NULL;
	n->ext_n = 0;
	n->ext_cap = 0;
}

int vfs_find(const char *path)
{
	if (!path || path[0] != '/')
		return -1;
	if (path[1] == '\0')
		return 0;
	int cur = 0;
	const char *p = path + 1;
	while (*p) {
		const char *end = p;
		while (*end && *end != '/')
			end++;
		size_t len = (size_t)(end - p);
		if (len == 0 || len > VFS_NAME_MAX)
			return -1;
		/* One rule for one name: a path component is resolved by the same call `ls` and the
		 * shell's own lookups use, so a volume's folder is case-insensitive here too. */
		char name[VFS_NAME_MAX + 1];
		memcpy(name, p, len);
		name[len] = '\0';
		int found = vfs_child(cur, name);
		if (found < 0)
			return -1;
		cur = found;
		p = *end ? end + 1 : end;
	}
	return cur;
}

int vfs_mkdir(const char *path)
{
	if (!path || path[0] != '/')
		return -1;
	int cur = 0;
	const char *p = path;
	while (*p == '/')
		p++;
	while (*p) {
		const char *end = p;
		while (*end && *end != '/')
			end++;
		size_t len = (size_t)(end - p);
		if (len == 0 || len > VFS_NAME_MAX)
			return -1;
		char name[VFS_NAME_MAX + 1];
		memcpy(name, p, len);
		name[len] = '\0';
		int child = vfs_child(cur, name);
		if (child < 0 && nodes[cur].fat) {
			struct fat_fs *fs = (struct fat_fs *)nodes[cur].fat;
			struct fat_dirent e;
			char stored[16];

			if (fat_find(fs, nodes[cur].fat_first, name, &e) == 1) {
				fail("something of that name is already there");
				return -1;
			}
			fat_sfn_name(name, stored, sizeof stored);
			if (!fat_mkdir(fs, nodes[cur].fat_first, stored)) {
				fail(fat_error()[0] ? fat_error() : "the volume would not make the folder");
				return -1;
			}
			child = new_node(cur, stored, VFS_DIR);
			if (child < 0) {
				fat_unlink(fs, nodes[cur].fat_first, stored);
				fail("the file table is full");
				return -1;
			}
			nodes[child].fat = fs;
			if (fat_find(fs, nodes[cur].fat_first, stored, &e) == 1)
				nodes[child].fat_first = e.first;
			nodes[child].fat_dir_loaded = false;
		}
		if (child < 0) {
			child = new_node(cur, name, VFS_DIR);
			if (child < 0)
				return -1;
		} else if (nodes[child].kind != VFS_DIR) {
			return -1;
		}
		cur = child;
		p = *end ? end + 1 : end;
	}
	return cur;
}

int vfs_mkdirs(const char *path)
{
	return vfs_mkdir(path);
}

int vfs_create(int dir, const char *name)
{
	if (!vfs_is_dir(dir) || !name_ok(name))
		return -1;
	if (vfs_child(dir, name) >= 0) {
		fail("something of that name is already there");
		return -1;
	}
	if (nodes[dir].fat) {
		/* The folder is a real directory on a volume, so the file is made there first: a node
		 * in memory with no entry behind it would show up in `ls` and be gone after a reboot. */
		struct fat_fs *fs = (struct fat_fs *)nodes[dir].fat;
		struct fat_dirent e;
		char stored[16];
		int n;

		if (fat_find(fs, nodes[dir].fat_first, name, &e) == 1) {
			fail("something of that name is already there");
			return -1;
		}
		fat_sfn_name(name, stored, sizeof stored);
		if (!fat_write_file(fs, nodes[dir].fat_first, stored, NULL, 0)) {
			fail(fat_error()[0] ? fat_error() : "the volume would not make the file");
			return -1;
		}
		n = new_node(dir, stored, VFS_FILE);
		if (n < 0) {
			fat_unlink(fs, nodes[dir].fat_first, stored);
			fail("the file table is full");
			return -1;
		}
		nodes[n].fat = fs;
		nodes[n].fat_first = 0;
		nodes[n].size = 0;
		return n;
	}
	unsigned owned = 0;
	for (int i = 1; i < used; i++)
		if (nodes[i].used && nodes[i].owned)
			owned++;
	if (owned >= VFS_OWNED_MAX)
		return -1;
	int n = new_node(dir, name, VFS_FILE);
	if (n < 0)
		return -1;
	nodes[n].owned = true;
	nodes[n].ext = nodes[n].ext_inline;
	nodes[n].ext_cap = VFS_EXT_INLINE;
	nodes[n].ext_n = 0;
	nodes[n].size = 0;
	return n;
}

static void fat_load_children(int dir);

/* A volume has no case: NOTE.TXT and note.txt are one file, so a lookup in a folder that is on a
 * volume is case-insensitive too. Everything that resolves a path goes through here, which is the
 * point - a lookup that is lenient while `ls` and the rest are not would be two rules for one
 * name. */
static bool same_name(const char *a, const char *b, bool fold)
{
	for (;; a++, b++) {
		char x = *a, y = *b;
		if (fold) {
			if (x >= 'a' && x <= 'z')
				x = (char)(x - 'a' + 'A');
			if (y >= 'a' && y <= 'z')
				y = (char)(y - 'a' + 'A');
		}
		if (x != y)
			return false;
		if (!x)
			return true;
	}
}

int vfs_child(int dir, const char *name)
{
	if (dir < 0 || !name)
		return -1;
	fat_load_children(dir);
	bool fold = nodes[dir].used && nodes[dir].fat != NULL;
	for (int i = 1; i < used; i++) {
		if (!nodes[i].used || nodes[i].parent != dir)
			continue;
		if (same_name(nodes[i].name, name, fold))
			return i;
	}
	return -1;
}

/* A directory on a mounted volume is filled in the first time someone looks inside it. */
static void fat_load_children(int dir)
{
	if (dir < 0 || dir >= used)
		return;
	struct vfs_node *d = &nodes[dir];
	if (!d->used || !d->fat || d->kind != VFS_DIR || d->fat_dir_loaded)
		return;
	d->fat_dir_loaded = true;
	struct fat_fs *fs = d->fat;
	struct fat_dirent list[FAT_MAX_LIST];
	int n = fat_list(fs, (uint32_t)d->fat_first, list, FAT_MAX_LIST);
	if (n <= 0)
		return;
	for (int i = 0; i < n; i++) {
		int c = new_node(dir, list[i].name, list[i].dir ? VFS_DIR : VFS_FILE);
		if (c < 0)
			return;			/* the node table is full: what fits is what shows */
		nodes[c].fat = fs;
		nodes[c].fat_first = list[i].first;
		nodes[c].size = list[i].dir ? 0 : list[i].size;
		nodes[c].fat_dir_loaded = false;
	}
}

int vfs_first_child(int dir)
{
	fat_load_children(dir);
	for (int i = 1; i < used; i++)
		if (nodes[i].used && nodes[i].parent == dir)
			return i;
	return -1;
}

int vfs_next_sibling(int node)
{
	if (node < 0 || node >= used)
		return -1;
	for (int i = node + 1; i < used; i++) {
		if (!nodes[i].used)
			continue;
		if (nodes[i].parent == nodes[node].parent)
			return i;
	}
	return -1;
}

size_t vfs_read(int i, size_t off, void *dst, size_t len)
{
	if (i < 0 || i >= used || !dst || nodes[i].kind == VFS_DIR)
		return 0;
	const struct vfs_node *n = &nodes[i];
	if (off >= n->size)
		return 0;
	size_t left = n->size - off;
	if (len > left)
		len = left;
	if (n->fat)
		return (size_t)fat_read_at((struct fat_fs *)n->fat, n->fat_first,
					      (uint32_t)n->size, (uint32_t)off, dst, (unsigned)len);
	uint8_t *d = dst;
	if (!n->owned) {
		/* bytes compiled into the image: there is nothing to walk */
		if (!n->data)
			return 0;
		memcpy(d, n->data + off, len);
		return len;
	}
	size_t done = 0;
	while (done < len) {
		size_t pos = off + done;
		size_t k = pos / VFS_EXT_SIZE;
		size_t within = pos % VFS_EXT_SIZE;
		size_t chunk = VFS_EXT_SIZE - within;
		if (chunk > len - done)
			chunk = len - done;
		if (k >= n->ext_n)
			break;
		memcpy(d + done, ext_ptr(n->ext[k]) + within, chunk);
		done += chunk;
	}
	return done;
}

size_t vfs_write(int i, size_t off, const void *src, size_t len)
{
	if (i < 0 || i >= used || !src)
		return 0;
	if (nodes[i].kind == VFS_DIR) {
		fail("that is a folder, not a file");
		return 0;
	}
	struct vfs_node *n = &nodes[i];
	if (n->fat) {
		/* A volume has no partial write: the file is written whole, so read what is there,
		 * patch it, and give the volume the result. */
		struct fat_fs *fs = (struct fat_fs *)n->fat;
		uint32_t dir = dir_of(i);
		size_t total = off + len > n->size ? off + len : n->size;
		uint8_t *buf;
		bool ok;

		if (dir == NO_CLUSTER) {
			fail("that file has no folder on the volume");
			return 0;
		}
		buf = kmalloc(total ? total : 1);
		if (!buf) {
			fail("no memory to build the file");
			return 0;
		}
		if (n->size && vfs_read(i, 0, buf, n->size) != n->size) {
			kfree(buf);
			fail("the file could not be read back before it was changed");
			return 0;
		}
		memcpy(buf + off, src, len);
		ok = fat_write_file(fs, dir, n->name, buf, (unsigned)total);
		kfree(buf);
		if (!ok) {
			fail(fat_error()[0] ? fat_error() : "the volume would not take the file");
			return 0;
		}
		{
			struct fat_dirent e;
			n->size = total;
			if (fat_find(fs, dir, n->name, &e) == 1) {
				n->fat_first = e.first;
				n->size = e.size;
			}
		}
		return len;
	}
	if (!n->owned || len == 0)
		return 0;
	if (off + len < off)              /* the range wraps: refuse rather than write elsewhere */
		return 0;
	if (!ext_reserve(n, off + len))
		return 0;                 /* no room: the file is untouched */
	const uint8_t *s = src;
	size_t done = 0;
	while (done < len) {
		size_t pos = off + done;
		size_t k = pos / VFS_EXT_SIZE;
		size_t within = pos % VFS_EXT_SIZE;
		size_t chunk = VFS_EXT_SIZE - within;
		if (chunk > len - done)
			chunk = len - done;
		memcpy(ext_ptr(n->ext[k]) + within, s + done, chunk);
		done += chunk;
	}
	if (off + len > n->size)
		n->size = off + len;
	return len;
}

bool vfs_remove(int i)
{
	if (i <= 0 || i >= used || !nodes[i].used)
		return false;
	if (nodes[i].fat) {
		struct fat_fs *fs = (struct fat_fs *)nodes[i].fat;
		uint32_t dir = dir_of(i);

		if (dir == NO_CLUSTER) {
			fail("that file has no folder on the volume");
			return false;
		}
		if (!fat_unlink(fs, dir, nodes[i].name)) {
			fail(fat_error()[0] ? fat_error() : "the volume would not give it back");
			return false;
		}
		drop_children(i);
		nodes[i].used = false;
		nodes[i].size = 0;
		nodes[i].fat = NULL;
		return true;
	}
	if (nodes[i].kind == VFS_DIR) {
		for (int k = 1; k < used; k++)
			if (nodes[k].used && nodes[k].parent == i)
				return false;      /* a directory with children stays */
	}
	ext_release(&nodes[i]);
	nodes[i].owned = false;
	nodes[i].used = false;
	nodes[i].size = 0;
	return true;
}

bool vfs_set_contents(int i, const void *src, size_t len)
{
	if (i < 0 || i >= used)
		return false;
	struct vfs_node *n = &nodes[i];
	if (n->kind == VFS_DIR) {
		/* A folder is not a file with no bytes in it. Writing to one used to reach the cleanup
		 * below and delete it, which is the worst thing a refusal can do. */
		fail("that is a folder, not a file");
		return false;
	}
	if (n->fat) {
		/* Replace the file on the volume: a whole-file write, so the old contents do not
		 * survive past the new ones. A refused write leaves a file that had contents as it was,
		 * and takes back a file that never had any - an empty file that looks written is the
		 * same fault as a stub that says it worked. */
		size_t had = n->size;
		n->size = 0;
		if (vfs_write(i, 0, src, len) != len) {
			if (had == 0 && n->kind == VFS_FILE) {
				struct fat_fs *fs = (struct fat_fs *)n->fat;
				uint32_t dir = dir_of(i);
				if (dir != NO_CLUSTER)
					fat_unlink(fs, dir, n->name);
				drop_children(i);
				nodes[i].used = false;
			} else {
				n->size = had;
			}
			return false;
		}
		return true;
	}
	if (!n->owned)
		return false;
	if (len && !ext_reserve(n, len))
		return false;              /* the file keeps what it had */
	n->size = 0;
	if (len && vfs_write(i, 0, src, len) != len)
		return false;
	n->size = len;
	return true;
}

bool vfs_path(int i, char *out, size_t cap)
{
	if (i < 0 || i >= used || !out || cap < 2)
		return false;
	if (i == 0) {
		if (cap < 2)
			return false;
		out[0] = '/';
		out[1] = '\0';
		return true;
	}
	int chain[16];
	unsigned depth = 0;
	for (int n = i; n > 0 && depth < 16; n = nodes[n].parent)
		chain[depth++] = n;
	size_t len = 0;
	out[len++] = '/';
	for (unsigned k = depth; k > 0; k--) {
		const char *name = nodes[chain[k - 1]].name;
		size_t nl = 0;
		while (name[nl])
			nl++;
		if (len + nl + 2 > cap)
			return false;
		memcpy(out + len, name, nl);
		len += nl;
		if (k > 1)
			out[len++] = '/';
	}
	out[len] = '\0';
	return true;
}

static bool add_embed(const struct vfs_embed *e)
{
	int slash = -1;
	size_t len = 0;
	while (e->path[len]) {
		if (e->path[len] == '/')
			slash = (int)len;
		len++;
	}
	if (slash <= 0)
		return false;
	char dir[VFS_NAME_MAX * 4];
	if ((size_t)slash >= sizeof(dir))
		return false;
	memcpy(dir, e->path, (size_t)slash);
	dir[slash] = '\0';
	int d = vfs_mkdir(dir);
	if (d < 0)
		return false;
	int n = new_node(d, e->path + slash + 1, VFS_FILE);
	if (n < 0)
		return false;
	nodes[n].data = e->data;
	nodes[n].size = e->size;
	return true;
}

bool vfs_init(const struct vfs_embed *embeds, unsigned count)
{
	host_store_memory();
	memset(nodes, 0, sizeof(nodes));
	used = 0;
	/* the root is made by hand: its name is the one name a path cannot contain */
	nodes[0].used = true;
	nodes[0].parent = -1;
	nodes[0].kind = VFS_DIR;
	nodes[0].name[0] = '/';
	nodes[0].name[1] = '\0';
	used = 1;
	for (unsigned i = 0; i < count; i++)
		if (!add_embed(&embeds[i]))
			return false;
	return true;
}

/* A directory the tree always has, even when nothing was embedded in it. */
int vfs_ensure_dir(const char *path)
{
	int i = vfs_find(path);
	if (i >= 0)
		return vfs_is_dir(i) ? i : -1;
	return vfs_mkdir(path);
}

#define VFS_MOUNTS 4

static struct {
	struct fat_fs fs;
	char dev[8];
	char path[40];
} mounts[VFS_MOUNTS];
static unsigned nmounts;

int vfs_mount(struct block_dev *dev, const char *path)
{
	if (!dev || !path || path[0] != '/' || nmounts >= VFS_MOUNTS)
		return -1;
	if (!fat_probe(dev, &mounts[nmounts].fs))
		return -1;
	int dir = vfs_ensure_dir(path);
	if (dir < 0)
		return -1;
	struct vfs_node *n = &nodes[dir];
	n->fat = &mounts[nmounts].fs;
	n->fat_first = mounts[nmounts].fs.bits == 32 ? mounts[nmounts].fs.root_cluster : 0;
	n->fat_dir_loaded = false;
	unsigned k = 0;
	for (; dev->name[k] && k + 1 < sizeof mounts[0].dev; k++)
		mounts[nmounts].dev[k] = dev->name[k];
	mounts[nmounts].dev[k] = 0;
	for (k = 0; path[k] && k + 1 < sizeof mounts[0].path; k++)
		mounts[nmounts].path[k] = path[k];
	mounts[nmounts].path[k] = 0;
	nmounts++;
	return dir;
}

unsigned vfs_mount_count(void)
{
	return nmounts;
}

const char *vfs_mount_line(unsigned i)
{
	static char line[96];
	if (i >= nmounts)
		return "";
	char desc[48];
	fat_describe(&mounts[i].fs, desc, sizeof desc);
	unsigned n = 0;
	const char *a[4] = { mounts[i].dev, " on ", mounts[i].path, ", " };
	for (unsigned p = 0; p < 4; p++)
		for (unsigned k = 0; a[p][k] && n + 1 < sizeof line; k++)
			line[n++] = a[p][k];
	for (unsigned k = 0; desc[k] && n + 1 < sizeof line; k++)
		line[n++] = desc[k];
	line[n] = 0;
	return line;
}
