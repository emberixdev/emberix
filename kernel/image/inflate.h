/* SPDX-License-Identifier: Apache-2.0 */
/*
 * DEFLATE (RFC 1951) and the zlib wrapper (RFC 1950), written here rather than borrowed.
 *
 * A PNG's pixel data is one zlib stream, so decoding a PNG needs this first. The decoder
 * handles stored, fixed-Huffman and dynamic-Huffman blocks, and it refuses anything it cannot
 * finish: a stream that runs out of bits, a distance that reaches before the start of the
 * output, or a table that is not a complete code. Refusing is the point: a half-decoded image
 * must not be drawn.
 */
#ifndef IMAGE_INFLATE_H
#define IMAGE_INFLATE_H

#include <emberix/types.h>

enum inflate_err {
	INFLATE_OK = 0,
	INFLATE_E_DATA,      /* the stream is malformed */
	INFLATE_E_NEED_MORE, /* the stream ended early */
	INFLATE_E_OVERFLOW,  /* the output does not fit the buffer */
	INFLATE_E_HEADER,    /* not a zlib stream this decoder accepts */
};
const char *inflate_err_str(enum inflate_err e);

/* Raw DEFLATE. Returns INFLATE_OK with *out_len set to the bytes written. */
enum inflate_err inflate_raw(const uint8_t *src, size_t n, uint8_t *dst, size_t cap,
                             size_t *out_len);
/* A zlib stream: 2-byte header, DEFLATE data, 4-byte Adler-32 (checked). */
enum inflate_err inflate_zlib(const uint8_t *src, size_t n, uint8_t *dst, size_t cap,
                              size_t *out_len);

uint32_t inflate_crc32(uint32_t seed, const uint8_t *p, size_t n);
uint32_t inflate_adler32(const uint8_t *p, size_t n);

#endif
