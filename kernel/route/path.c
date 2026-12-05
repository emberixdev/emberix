/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "path.h"

const char *path_err_str(enum path_err e)
{
	switch (e) {
	case PATH_OK: return "ok";
	case PATH_EMPTY_ARG: return "no path was given";
	case PATH_TOO_LONG: return "path is longer than 512 bytes";
	case PATH_TOO_DEEP: return "path has more than 32 levels";
	case PATH_ESCAPES_ROOT: return "path uses '..' to climb above the root";
	case PATH_BAD_CHAR: return "path contains a control character";
	case PATH_BUF_TOO_SMALL: return "output buffer is too small";
	}
	return "unknown path error";
}

enum path_err path_normalize(const char *in, size_t inlen, bool backslash, char *out, size_t outsz,
			     size_t *outlen)
{
	if (!in || !out || outsz == 0)
		return PATH_EMPTY_ARG;
	if (inlen > PATH_MAX_LEN)
		return PATH_TOO_LONG;
	/* Components are written in place into out; starts[] remembers where each begins for "..". */
	uint16_t starts[PATH_MAX_DEPTH + 1];
	size_t depth = 0, len = 0, i = 0;

	while (i <= inlen) {
		size_t s = i;
		while (i < inlen && in[i] != '/' && !(backslash && in[i] == '\\')) {
			unsigned char ch = (unsigned char)in[i];
			if (ch < 0x20 || ch == 0x7F)
				return PATH_BAD_CHAR;
			i++;
		}
		size_t clen = i - s;
		i++;                                       /* skip the separator (or run past the end) */
		if (clen == 0 || (clen == 1 && in[s] == '.'))
			continue;
		if (clen == 2 && in[s] == '.' && in[s + 1] == '.') {
			if (depth == 0)
				return PATH_ESCAPES_ROOT;
			len = starts[--depth];
			if (len > 0)
				len--;                         /* drop the separator before the popped part */
			continue;
		}
		if (depth >= PATH_MAX_DEPTH)
			return PATH_TOO_DEEP;
		size_t need = len + (depth ? 1 : 0) + clen;
		if (need >= outsz)
			return PATH_BUF_TOO_SMALL;
		if (depth)
			out[len++] = '/';
		starts[depth++] = (uint16_t)len;
		memcpy(out + len, in + s, clen);
		len += clen;
	}
	out[len] = 0;
	if (outlen)
		*outlen = len;
	return PATH_OK;
}
