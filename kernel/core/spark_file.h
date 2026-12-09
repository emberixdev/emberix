/* SPDX-License-Identifier: Apache-2.0 */
#ifndef KERNEL_CORE_SPARK_FILE_H
#define KERNEL_CORE_SPARK_FILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* How a file is opened. A read handle starts at the beginning; a write handle starts at the end,
 * which is where a program that appends expects to be. */
#define SPARK_OPEN_READ     1u
#define SPARK_OPEN_WRITE    2u
#define SPARK_OPEN_RDWR 3u

#define SPARK_FILE_MAX      8
#define SPARK_FILE_PATH_MAX 128

/* The file calls, on the tree. Each verb answers 0 or a positive number on success and a negative
 * SPARK_E_* code on refusal, so the dispatcher passes the answer through unchanged. A handle
 * belongs to the Cup that opened it: another Cup's handle is not found, not borrowed. */
int spark_file_open(uint64_t owner, const char *path, unsigned mode);
int spark_file_close(uint64_t owner, int handle);
int64_t spark_file_read(uint64_t owner, int handle, void *dst, size_t want);
int64_t spark_file_write(uint64_t owner, int handle, const void *src, size_t len);
int64_t spark_file_seek(uint64_t owner, int handle, int64_t off, unsigned whence);
int64_t spark_file_size(uint64_t owner, int handle);
int64_t spark_file_stat(const char *path);
int spark_file_make(const char *path);
int spark_file_remove(const char *path);
int spark_file_sync(uint64_t owner, int handle);
/* How many handles this Cup holds, for the boot's own report. */
unsigned spark_file_open_count(uint64_t owner);

#endif
