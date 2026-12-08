/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The settings store: named values under a path, the two types a setting needs, and one text file
 * to keep them in. It is deliberately not a database and not one window's private config file:
 * anything in the system that has a setting asks this, so the bar, the theme and whatever comes
 * next all read their settings the same way, and adding a setting is one key rather than a new
 * mechanism.
 */
#ifndef KERNEL_CORE_REG_H
#define KERNEL_CORE_REG_H

#include <stdbool.h>
#include <stddef.h>

enum reg_type {
	REG_DWORD = 1,          /* an unsigned number, the shape of a flag or a size */
	REG_STRING = 2          /* words, up to REG_STRING_MAX - 1 bytes */
};

#define REG_PATH_MAX   96
#define REG_NAME_MAX   48
#define REG_STRING_MAX 64
#define REG_MAX_VALUES 64
#define REG_FILE_MAX   8192

/* Set a value, replacing the one that was there, whatever its type. False when the path or the
 * name is not a usable key or the store is full; reg_error() says which. */
bool reg_set_dword(const char *path, const char *name, unsigned value);
bool reg_set_string(const char *path, const char *name, const char *value);

/* Read a value. False when it is not there or is the other type, so a caller never reads a
 * number out of words or the reverse. */
bool reg_get_dword(const char *path, const char *name, unsigned *out);
bool reg_get_string(const char *path, const char *name, char *out, size_t cap);

/* Remove a value. False when it was not there. */
bool reg_delete(const char *path, const char *name);

/* Walking the store, for a listing: index 0 to reg_count() - 1. */
unsigned reg_count(void);
const char *reg_value_path(unsigned i);
const char *reg_value_name(unsigned i);
enum reg_type reg_value_type(unsigned i);
unsigned reg_value_dword(unsigned i);
const char *reg_value_string(unsigned i);

/* Empty the store. The boot does this before it loads the file, so a second boot of the same
 * kernel does not inherit the first one's values. */
void reg_reset(void);

/* The store as a text file, one value per line: `path|name|d|123` or `path|name|s|words`. The
 * separators are the file's, not the keys': a path or a name holding one is refused when it is
 * set, so a line always splits into four fields. */
bool reg_load(const char *file_path);
bool reg_save(const char *file_path);
/* the store under a new name, from a file that already holds it; the old file is kept */
bool reg_migrate_file(const char *old_path, const char *new_path);

/* Why the last call was refused, in one sentence a shell can print; empty when it did what it
 * was asked. */
const char *reg_error(void);

#endif
