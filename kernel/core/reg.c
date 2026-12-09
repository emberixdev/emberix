/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "reg.h"
#include "../fs/vfs.h"

struct reg_value {
	char path[REG_PATH_MAX];
	char name[REG_NAME_MAX];
	enum reg_type type;
	unsigned dword;
	char string[REG_STRING_MAX];
};

static struct reg_value values[REG_MAX_VALUES];
static unsigned used;
static char err[160];

/* The kernel's own string library is memcpy, memset, memcmp, strlen, strnlen and strcmp, and
 * nothing else: a copy and a search are written here rather than pulled in from a libc that is
 * not there. */
static void copy_str(char *dst, const char *src)
{
	while ((*dst++ = *src++) != '\0')
		;
}

static char *find_char(const char *s, char c)
{
	for (; *s; s++)
		if (*s == c)
			return (char *)s;
	return NULL;
}

static char *find_last(const char *s, char c)
{
	const char *at = NULL;
	for (; *s; s++)
		if (*s == c)
			at = s;
	return (char *)at;
}

static void fail(const char *what, const char *with)
{
	if (with && with[0])
		ksnprintf(err, sizeof(err), "%s%s", what, with);
	else
		ksnprintf(err, sizeof(err), "%s", what);
}

static void ok(void)
{
	err[0] = '\0';
}

const char *reg_error(void)
{
	return err;
}

void reg_reset(void)
{
	used = 0;
	ok();
}

unsigned reg_count(void)
{
	return used;
}

const char *reg_value_path(unsigned i)
{
	return i < used ? values[i].path : NULL;
}

const char *reg_value_name(unsigned i)
{
	return i < used ? values[i].name : NULL;
}

enum reg_type reg_value_type(unsigned i)
{
	return i < used ? values[i].type : REG_DWORD;
}

unsigned reg_value_dword(unsigned i)
{
	return i < used ? values[i].dword : 0;
}

const char *reg_value_string(unsigned i)
{
	return i < used ? values[i].string : NULL;
}

/* A key is a path and a name, and the file's separator may not be in either: the store would
 * otherwise write a line that reads back as something else. */
static bool usable_key(const char *path, const char *name)
{
	if (!path || !path[0]) {
		fail("a value needs a path, and the path is empty", "");
		return false;
	}
	if (!name || !name[0]) {
		fail("a value needs a name, and the name is empty", "");
		return false;
	}
	if (strlen(path) >= REG_PATH_MAX) {
		fail("the path is longer than 95 characters", "");
		return false;
	}
	if (strlen(name) >= REG_NAME_MAX) {
		fail("the name is longer than 47 characters", "");
		return false;
	}
	for (const char *p = path; *p; p++)
		if (*p == '|' || *p == '\n') {
			fail("a path cannot hold '|' or a newline: the store's file uses them", "");
			return false;
		}
	for (const char *p = name; *p; p++)
		if (*p == '|' || *p == '\n') {
			fail("a name cannot hold '|' or a newline: the store's file uses them", "");
			return false;
		}
	return true;
}

static struct reg_value *find(const char *path, const char *name)
{
	for (unsigned i = 0; i < used; i++)
		if (!strcmp(values[i].path, path) && !strcmp(values[i].name, name))
			return &values[i];
	return NULL;
}

/* The row for a key: the one that is there, or a new one at the end. NULL when the store is full
 * and the key is new. */
static struct reg_value *row_for(const char *path, const char *name)
{
	struct reg_value *v = find(path, name);
	if (v)
		return v;
	if (used >= REG_MAX_VALUES) {
		ksnprintf(err, sizeof(err), "the store is full: %u values is all it holds",
			  (unsigned)REG_MAX_VALUES);
		return NULL;
	}
	v = &values[used++];
	copy_str(v->path, path);
	copy_str(v->name, name);
	v->type = REG_DWORD;
	v->dword = 0;
	v->string[0] = '\0';
	return v;
}

bool reg_set_dword(const char *path, const char *name, unsigned value)
{
	if (!usable_key(path, name))
		return false;
	struct reg_value *v = row_for(path, name);
	if (!v)
		return false;
	v->type = REG_DWORD;
	v->dword = value;
	v->string[0] = '\0';
	ok();
	return true;
}

bool reg_set_string(const char *path, const char *name, const char *value)
{
	if (!value)
		value = "";
	if (!usable_key(path, name))
		return false;
	if (strlen(value) >= REG_STRING_MAX) {
		ksnprintf(err, sizeof(err), "the value is longer than %u characters",
			  (unsigned)(REG_STRING_MAX - 1));
		return false;
	}
	for (const char *p = value; *p; p++)
		if (*p == '\n') {
			fail("a value cannot hold a newline: the store's file uses it", "");
			return false;
		}
	struct reg_value *v = row_for(path, name);
	if (!v)
		return false;
	v->type = REG_STRING;
	v->dword = 0;
	copy_str(v->string, value);
	ok();
	return true;
}

bool reg_get_dword(const char *path, const char *name, unsigned *out)
{
	if (!path || !name || !path[0] || !name[0]) {
		fail("a value needs a path and a name", "");
		return false;
	}
	struct reg_value *v = find(path, name);
	if (!v) {
		ksnprintf(err, sizeof(err), "no value at %s\\%s", path, name);
		return false;
	}
	if (v->type != REG_DWORD) {
		ksnprintf(err, sizeof(err), "%s\\%s holds words, not a number", path, name);
		return false;
	}
	if (out)
		*out = v->dword;
	ok();
	return true;
}

bool reg_get_string(const char *path, const char *name, char *out, size_t cap)
{
	if (!path || !name || !path[0] || !name[0]) {
		fail("a value needs a path and a name", "");
		return false;
	}
	struct reg_value *v = find(path, name);
	if (!v) {
		ksnprintf(err, sizeof(err), "no value at %s\\%s", path, name);
		return false;
	}
	if (v->type != REG_STRING) {
		ksnprintf(err, sizeof(err), "%s\\%s holds a number, not words", path, name);
		return false;
	}
	if (out && cap) {
		size_t n = strlen(v->string);
		if (n >= cap)
			n = cap - 1;
		memcpy(out, v->string, n);
		out[n] = '\0';
	}
	ok();
	return true;
}

bool reg_delete(const char *path, const char *name)
{
	if (!path || !name || !path[0] || !name[0]) {
		fail("a value needs a path and a name", "");
		return false;
	}
	struct reg_value *v = find(path, name);
	if (!v) {
		ksnprintf(err, sizeof(err), "no value at %s\\%s", path, name);
		return false;
	}
	unsigned at = (unsigned)(v - values);
	for (unsigned i = at; i + 1 < used; i++)
		values[i] = values[i + 1];
	used--;
	ok();
	return true;
}

/* ---------- the store's file ---------- */

/* Split a line into its four fields, in place: the separators become NULs. False when the line
 * does not have exactly the shape a value has. */
static bool split_line(char *line, char *field[4])
{
	int n = 0;
	field[n++] = line;
	for (char *p = line; *p; p++) {
		if (*p != '|')
			continue;
		if (n == 4)
			return false;
		*p = '\0';
		field[n++] = p + 1;
	}
	return n == 4;
}

static bool parse_uint(const char *s, unsigned *out)
{
	if (!s || !s[0])
		return false;
	unsigned v = 0;
	for (const char *p = s; *p; p++) {
		if (*p < '0' || *p > '9')
			return false;
		if (v > 429496729u)
			return false;
		v = v * 10u + (unsigned)(*p - '0');
	}
	*out = v;
	return true;
}

bool reg_load(const char *file_path)
{
	ok();
	if (!file_path || !file_path[0]) {
		fail("which file? a store needs a path", "");
		return false;
	}
	int node = vfs_find(file_path);
	if (node < 0) {
		ksnprintf(err, sizeof(err), "no store file at %s", file_path);
		return false;
	}
	size_t size = vfs_size(node);
	if (size > REG_FILE_MAX) {
		ksnprintf(err, sizeof(err), "the store file is larger than %u bytes",
			  (unsigned)REG_FILE_MAX);
		return false;
	}
	static char buf[REG_FILE_MAX + 1];
	size_t got = vfs_read(node, 0, buf, size);
	buf[got] = '\0';

	unsigned line = 0;
	char *p = buf;
	while (p && *p) {
		char *end = find_char(p, '\n');
		if (end)
			*end = '\0';
		line++;
		if (p[0]) {
			char *f[4];
			if (!split_line(p, f)) {
				ksnprintf(err, sizeof(err), "line %u of %s is not a value", line,
					  file_path);
				return false;
			}
			bool stored;
			if (f[2][0] == 'd' && f[2][1] == '\0') {
				unsigned v = 0;
				if (!parse_uint(f[3], &v)) {
					ksnprintf(err, sizeof(err), "line %u of %s has a number that is not "
						  "a number", line, file_path);
					return false;
				}
				stored = reg_set_dword(f[0], f[1], v);
			} else if (f[2][0] == 's' && f[2][1] == '\0') {
				stored = reg_set_string(f[0], f[1], f[3]);
			} else {
				ksnprintf(err, sizeof(err), "line %u of %s is not a number or words",
					  line, file_path);
				return false;
			}
			if (!stored)
				return false;
		}
		p = end ? end + 1 : NULL;
	}
	ok();
	return true;
}

/*
 * The store's name changed, and a disk that already carries the old name must not lose what is in
 * it: the old file is read once and written under the new name. The old file is left where it is -
 * a stale file is a smaller problem than a lost one, and a build from before the rename still
 * reads it.
 */
bool reg_migrate_file(const char *old_path, const char *new_path)
{
	ok();
	if (!old_path || !old_path[0] || !new_path || !new_path[0]) {
		fail("which file? a store needs a path", "");
		return false;
	}
	if (vfs_find(new_path) >= 0) {
		ksnprintf(err, sizeof(err), "%s is already there", new_path);
		return false;
	}
	int old_node = vfs_find(old_path);
	if (old_node < 0) {
		ksnprintf(err, sizeof(err), "no store file at %s", old_path);
		return false;
	}
	size_t size = vfs_size(old_node);
	if (size > REG_FILE_MAX) {
		ksnprintf(err, sizeof(err), "the store file is larger than %u bytes",
			  (unsigned)REG_FILE_MAX);
		return false;
	}
	static char buf[REG_FILE_MAX];
	size_t got = vfs_read(old_node, 0, buf, size);
	if (got != size) {
		ksnprintf(err, sizeof(err), "%s could not be read", old_path);
		return false;
	}
	char dir[REG_PATH_MAX + 16];
	const char *slash = find_last(new_path, '/');
	if (!slash || slash == new_path || !slash[1]) {
		ksnprintf(err, sizeof(err), "%s is not a file path", new_path);
		return false;
	}
	size_t dlen = (size_t)(slash - new_path);
	if (dlen >= sizeof(dir)) {
		ksnprintf(err, sizeof(err), "the path is longer than %u characters",
			  (unsigned)(sizeof(dir) - 1));
		return false;
	}
	memcpy(dir, new_path, dlen);
	dir[dlen] = '\0';
	int parent = vfs_find(dir);
	if (parent < 0) {
		ksnprintf(err, sizeof(err), "no folder %s", dir);
		return false;
	}
	int node = vfs_create(parent, slash + 1);
	if (node < 0) {
		ksnprintf(err, sizeof(err), "the store file was refused: %s", vfs_error());
		return false;
	}
	if (!vfs_set_contents(node, buf, got)) {
		ksnprintf(err, sizeof(err), "the store did not fit in %s: %s", new_path,
			  vfs_error());
		return false;
	}
	ok();
	return true;
}

/* The cost of a save, measured on the host rather than guessed: this writes the whole store as
 * one text file, so every save is a whole-file rewrite however little changed. A store of three
 * values is a 110-byte file and one save is 5 sector writes of 512 bytes each - 2560 bytes onto
 * the volume to change one value - and 6 the first time, when the file is created. The sector
 * count is flat while the file fits one cluster and grows with the store after that. That is why
 * a program's write saves once, on commit, and not once per keystroke: see the reg GUI and
 * do_setting_set in spark_call.c. Measured with a temporary host bench over the writable FAT12
 * floppy (tests/images/fat12-floppy.img), counting block-layer write calls; the number is the
 * tree's, not a stopwatch's, and it is here so nobody has to measure it again to find out. */
bool reg_save(const char *file_path)
{
	ok();
	if (!file_path || !file_path[0]) {
		fail("which file? a store needs a path", "");
		return false;
	}
	static char buf[REG_FILE_MAX + 1];
	size_t len = 0;
	for (unsigned i = 0; i < used; i++) {
		int n;
		if (values[i].type == REG_DWORD)
			n = ksnprintf(buf + len, sizeof(buf) - len, "%s|%s|d|%u\n", values[i].path,
				      values[i].name, values[i].dword);
		else
			n = ksnprintf(buf + len, sizeof(buf) - len, "%s|%s|s|%s\n", values[i].path,
				      values[i].name, values[i].string);
		if (n < 0 || (size_t)n >= sizeof(buf) - len) {
			ksnprintf(err, sizeof(err), "the store is larger than %u bytes",
				  (unsigned)REG_FILE_MAX);
			return false;
		}
		len += (size_t)n;
	}

	int node = vfs_find(file_path);
	if (node < 0) {
		/* a new file, in a folder that is there: the store does not make the folder, because
		 * a file in the wrong place is better refused than invented */
		char dir[REG_PATH_MAX + 16];
		const char *slash = find_last(file_path, '/');
		if (!slash || slash == file_path || !slash[1]) {
			ksnprintf(err, sizeof(err), "%s is not a file path", file_path);
			return false;
		}
		size_t dlen = (size_t)(slash - file_path);
		if (dlen >= sizeof(dir)) {
			ksnprintf(err, sizeof(err), "the path is longer than %u characters",
				  (unsigned)(sizeof(dir) - 1));
			return false;
		}
		memcpy(dir, file_path, dlen);
		dir[dlen] = '\0';
		int parent = vfs_find(dir);
		if (parent < 0) {
			ksnprintf(err, sizeof(err), "no folder %s", dir);
			return false;
		}
		node = vfs_create(parent, slash + 1);
		if (node < 0) {
			ksnprintf(err, sizeof(err), "the store file was refused: %s", vfs_error());
			return false;
		}
	}
	if (!vfs_set_contents(node, buf, len)) {
		ksnprintf(err, sizeof(err), "the store did not fit in %s: %s", file_path,
			  vfs_error());
		return false;
	}
	ok();
	return true;
}
