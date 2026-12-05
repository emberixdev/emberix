/* SPDX-License-Identifier: Apache-2.0 */
/* Emberix: common freestanding types and helpers. */
#ifndef EMBERIX_TYPES_H
#define EMBERIX_TYPES_H

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

_Static_assert(sizeof(void *) == 8, "Emberix is 64-bit only");
_Static_assert(sizeof(long) == 8 && sizeof(size_t) == sizeof(long), "LP64 required");

#define KIB 1024ULL
#define MIB (1024ULL * KIB)
#define GIB (1024ULL * MIB)
#define PAGE_SIZE 4096ULL

#define ALIGN_UP(x, a)   (((x) + ((a) - 1ULL)) & ~((a) - 1ULL))
#define ALIGN_DOWN(x, a) ((x) & ~((a) - 1ULL))
#define ARRAY_SIZE(a)    (sizeof(a) / sizeof((a)[0]))

#define __packed    __attribute__((packed))
#define __aligned(n) __attribute__((aligned(n)))
#define __noreturn  __attribute__((noreturn))
#define __printf(f, a) __attribute__((format(printf, f, a)))
#define likely(x)   __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)

#endif
