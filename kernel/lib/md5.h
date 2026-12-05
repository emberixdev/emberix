/* SPDX-License-Identifier: Apache-2.0 */
/* MD5, for a download to prove its own bytes. See md5.c for what it is and is not. */
#ifndef LIB_MD5_H
#define LIB_MD5_H
#include <emberix/types.h>

struct md5_ctx {
	uint32_t h[4];
	uint64_t bytes;
	uint8_t buf[64];
	size_t fill;
};

void md5_init(struct md5_ctx *c);
void md5_update(struct md5_ctx *c, const void *data, size_t len);
void md5_final(struct md5_ctx *c, uint8_t out[16]);
void md5_hex(const uint8_t d[16], char out[33]);

#endif
