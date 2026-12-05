/* SPDX-License-Identifier: Apache-2.0 */
/*
 * HTTP/1.0: build a GET, and parse a response as it arrives so the body goes straight to a sink
 * (the file system) instead of into a buffer. RFC 1945.
 *
 * What it does not do, said here rather than discovered later: no chunked transfer encoding
 * (HTTP/1.1), no gzip, no keep-alive, no redirects, no https. A response that asks for any of
 * them is refused with the reason, not half-read.
 */
#ifndef DRIVERS_NETHTTP_H
#define DRIVERS_NETHTTP_H
#include <emberix/types.h>

#define HTTP_HDR_MAX 1024

enum http_state { HTTP_HEADERS = 0, HTTP_BODY, HTTP_DONE, HTTP_ERROR };

typedef bool (*http_sink)(void *ctx, const uint8_t *data, size_t len);

struct http_resp {
	enum http_state state;
	int status;
	long content_length;      /* -1 when the response gave none: the body ends at close */
	size_t body_bytes;
	unsigned headers_seen;
	bool to_close;
	char hdr[HTTP_HDR_MAX];
	size_t hdr_len;
	char why[64];
};

void http_reset(struct http_resp *r);
/* "GET /path HTTP/1.0" with Host, a User-Agent and Connection: close. 0 when it will not fit. */
size_t http_build_get(uint8_t *out, size_t cap, const char *host, const char *path);
/* Feed received bytes. Body bytes go to sink in order, as they arrive. False when the response
 * is refused, with the reason in r->why. */
bool http_feed(struct http_resp *r, const uint8_t *buf, size_t len, http_sink sink, void *ctx);
/* The connection closed: with no content-length that ends the body, with one it is an error. */
bool http_closed(struct http_resp *r);
bool http_complete(const struct http_resp *r);

#endif
