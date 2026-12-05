/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "vfs.h"

static struct vfs_node nodes[VFS_MAX_NODES];
static uint8_t pool[VFS_OWNED_MAX][VFS_OWNED_CAP];
static bool pool_used[VFS_OWNED_MAX];
static int used;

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

static uint8_t *pool_alloc(size_t cap, size_t *got)
{
	for (unsigned i = 0; i < VFS_OWNED_MAX; i++) {
		if (pool_used[i])
			continue;
		pool_used[i] = true;
		if (got)
			*got = cap > VFS_OWNED_CAP ? VFS_OWNED_CAP : cap;
		return pool[i];
	}
	return NULL;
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
		int found = -1;
		for (int i = 1; i < used; i++) {
			if (nodes[i].parent != cur)
				continue;
			size_t k = 0;
			while (k < len && nodes[i].name[k] == p[k])
				k++;
			if (k == len && nodes[i].name[k] == '\0') {
				found = i;
				break;
			}
		}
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
	if (vfs_child(dir, name) >= 0)
		return -1;
	int n = new_node(dir, name, VFS_FILE);
	if (n < 0)
		return -1;
	size_t cap = 0;
	uint8_t *buf = pool_alloc(VFS_OWNED_CAP, &cap);
	if (!buf) {
		nodes[n].used = false;
		used--;
		return -1;
	}
	nodes[n].owned = true;
	nodes[n].buf = buf;
	nodes[n].cap = cap;
	nodes[n].size = 0;
	return n;
}

int vfs_child(int dir, const char *name)
{
	if (dir < 0 || !name)
		return -1;
	for (int i = 1; i < used; i++) {
		if (!nodes[i].used || nodes[i].parent != dir)
			continue;
		size_t k = 0;
		while (nodes[i].name[k] && nodes[i].name[k] == name[k])
			k++;
		if (nodes[i].name[k] == '\0' && name[k] == '\0')
			return i;
	}
	return -1;
}

int vfs_first_child(int dir)
{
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
	const uint8_t *src = n->owned ? n->buf : n->data;
	if (!src || off >= n->size)
		return 0;
	size_t n_left = n->size - off;
	if (len > n_left)
		len = n_left;
	memcpy(dst, src + off, len);
	return len;
}

size_t vfs_write(int i, size_t off, const void *src, size_t len)
{
	if (i < 0 || i >= used || !src)
		return 0;
	struct vfs_node *n = &nodes[i];
	if (!n->owned || off > n->cap)
		return 0;
	if (len > n->cap - off)
		len = n->cap - off;
	memcpy(n->buf + off, src, len);
	if (off + len > n->size)
		n->size = off + len;
	return len;
}

bool vfs_remove(int i)
{
	if (i <= 0 || i >= used || !nodes[i].used)
		return false;
	if (nodes[i].kind == VFS_DIR) {
		for (int k = 1; k < used; k++)
			if (nodes[k].used && nodes[k].parent == i)
				return false;      /* a directory with children stays */
	}
	nodes[i].used = false;
	nodes[i].size = 0;
	return true;
}

bool vfs_set_contents(int i, const void *src, size_t len)
{
	if (i < 0 || i >= used)
		return false;
	struct vfs_node *n = &nodes[i];
	if (!n->owned || len > n->cap)
		return false;
	if (len)
		memcpy(n->buf, src, len);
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
	memset(nodes, 0, sizeof(nodes));
	memset(pool_used, 0, sizeof(pool_used));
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
