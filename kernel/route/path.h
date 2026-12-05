/* SPDX-License-Identifier: Apache-2.0 */
#ifndef ROUTE_PATH_H
#define ROUTE_PATH_H
#include <emberix/types.h>

#define PATH_MAX_LEN   512
#define PATH_MAX_DEPTH 32

enum path_err {
	PATH_OK = 0,
	PATH_EMPTY_ARG,        /* NULL pointer */
	PATH_TOO_LONG,
	PATH_TOO_DEEP,
	PATH_ESCAPES_ROOT,     /* ".." climbed above the root */
	PATH_BAD_CHAR,         /* control character or NUL inside the path */
	PATH_BUF_TOO_SMALL,
};

const char *path_err_str(enum path_err e);

/*
 * Canonical form used by every route decision:
 *   - separators are '/', and also '\' when backslash is true (Windows-style Shapes)
 *   - repeated separators collapse, "." disappears, ".." pops (never above the root)
 *   - no leading or trailing separator: "/Home/Sam/" and "home\sam" differ only in case
 *   - case is PRESERVED (the filesystem is case-insensitive but case-preserving);
 *     comparisons fold ASCII case, and only ASCII (non-ASCII bytes pass through unchanged).
 * The root normalizes to the empty string. Output is always NUL-terminated.
 */
enum path_err path_normalize(const char *in, size_t inlen, bool backslash, char *out, size_t outsz,
			     size_t *outlen);

static inline char path_fold(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

#endif
