/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "nethttp.h"

static size_t slen(const char *s)
{
	size_t n = 0;
	while (s[n])
		n++;
	return n;
}

static char lower(char c)
{
	return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

/* Case-insensitive search for `needle` inside the header block. */
static bool hdr_has(const char *h, size_t n, const char *needle)
{
	size_t m = slen(needle);
	if (m == 0 || m > n)
		return false;
	for (size_t i = 0; i + m <= n; i++) {
		size_t j = 0;
		while (j < m && lower(h[i + j]) == lower(needle[j]))
			j++;
		if (j == m)
			return true;
	}
	return false;
}

void http_reset(struct http_resp *r)
{
	if (!r)
		return;
	memset(r, 0, sizeof(*r));
	r->state = HTTP_HEADERS;
	r->content_length = -1;
	r->why[0] = '\0';
}

size_t http_build_get(uint8_t *out, size_t cap, const char *host, const char *path)
{
	if (!out || !host || !path)
		return 0;
	size_t o = 0;
	const char *parts[3] = { "GET ", 0, " HTTP/1.0\r\nHost: " };
	o += slen(parts[0]);
	if (o > cap)
		return 0;
	memcpy(out, parts[0], slen(parts[0]));
	size_t pl = slen(path);
	if (o + pl + 128 > cap)
		return 0;
	memcpy(out + o, path, pl);
	o += pl;
	const char *mid = " HTTP/1.0\r\nHost: ";
	memcpy(out + o, mid, slen(mid));
	o += slen(mid);
	size_t hl = slen(host);
	if (o + hl + 64 > cap)
		return 0;
	memcpy(out + o, host, hl);
	o += hl;
	const char *tail = "\r\nUser-Agent: Emberix/0.5.25\r\nConnection: close\r\n\r\n";
	memcpy(out + o, tail, slen(tail));
	o += slen(tail);
	return o;
}

/* Read "Content-Length: N" out of the header block. -1 when there is none. */
static long hdr_length(const char *h, size_t n)
{
	for (size_t i = 0; i + 15 <= n; i++) {
		size_t j = 0;
		while (j < 15 && lower(h[i + j]) == "content-length:"[j])
			j++;
		if (j < 15)
			continue;
		size_t k = i + 15;
		while (k < n && (h[k] == ' ' || h[k] == '\t'))
			k++;
		long v = 0;
		bool any = false;
		while (k < n && h[k] >= '0' && h[k] <= '9') {
			v = v * 10 + (h[k] - '0');
			any = true;
			if (v > 64L * 1024 * 1024)
				return -1;
			k++;
		}
		return any ? v : -1;
	}
	return -1;
}

static bool finish_headers(struct http_resp *r)
{
	/* "HTTP/1.x NNN ..." */
	if (r->hdr_len < 12 || r->hdr[0] != 'H' || r->hdr[1] != 'T' || r->hdr[2] != 'T' ||
	    r->hdr[3] != 'P' || r->hdr[8] != ' ') {
		r->state = HTTP_ERROR;
		memcpy(r->why, "not an HTTP response", 20);
		return false;
	}
	int status = (r->hdr[9] - '0') * 100 + (r->hdr[10] - '0') * 10 + (r->hdr[11] - '0');
	r->status = status;
	if (hdr_has(r->hdr, r->hdr_len, "transfer-encoding: chunked")) {
		r->state = HTTP_ERROR;
		memcpy(r->why, "chunked responses are not supported", 35);
		return false;
	}
	if (hdr_has(r->hdr, r->hdr_len, "content-encoding: gzip")) {
		r->state = HTTP_ERROR;
		memcpy(r->why, "compressed bodies are not supported", 35);
		return false;
	}
	r->content_length = hdr_length(r->hdr, r->hdr_len);
	r->to_close = r->content_length < 0;
	if (status != 200) {
		r->state = HTTP_ERROR;
		r->why[0] = 'H';
		memcpy(r->why, "the server answered with an error status", 40);
		return false;
	}
	r->state = HTTP_BODY;
	if (r->content_length == 0)
		r->state = HTTP_DONE;
	return true;
}

bool http_feed(struct http_resp *r, const uint8_t *buf, size_t len, http_sink sink, void *ctx)
{
	if (!r || !buf)
		return false;
	if (r->state == HTTP_ERROR)
		return false;
	size_t o = 0;
	if (r->state == HTTP_HEADERS) {
		while (o < len) {
			if (r->hdr_len + 1 > HTTP_HDR_MAX) {
				r->state = HTTP_ERROR;
				memcpy(r->why, "the response header is too large", 32);
				return false;
			}
			r->hdr[r->hdr_len++] = (char)buf[o++];
			size_t n = r->hdr_len;
			if (n >= 4 && r->hdr[n - 4] == '\r' && r->hdr[n - 3] == '\n' &&
			    r->hdr[n - 2] == '\r' && r->hdr[n - 1] == '\n') {
				if (!finish_headers(r))
					return false;
				break;
			}
		}
		if (r->state == HTTP_HEADERS)
			return true;            /* the header is not complete yet */
	}
	if (r->state != HTTP_BODY)
		return r->state != HTTP_ERROR;
	size_t n = len - o;
	if (r->content_length >= 0) {
		long left = r->content_length - (long)r->body_bytes;
		if (left <= 0) {
			r->state = HTTP_DONE;
			return true;
		}
		if ((long)n > left)
			n = (size_t)left;      /* stop at the length the server promised */
	}
	if (n && sink && !sink(ctx, buf + o, n)) {
		r->state = HTTP_ERROR;
		memcpy(r->why, "the body could not be written", 29);
		return false;
	}
	r->body_bytes += n;
	if (r->content_length >= 0 && (long)r->body_bytes >= r->content_length)
		r->state = HTTP_DONE;
	return true;
}

bool http_closed(struct http_resp *r)
{
	if (!r)
		return false;
	if (r->state == HTTP_BODY && r->content_length < 0) {
		r->state = HTTP_DONE;          /* read to close: that is the body */
		return true;
	}
	if (r->state == HTTP_HEADERS) {
		r->state = HTTP_ERROR;
		memcpy(r->why, "the connection closed before the header", 39);
		return false;
	}
	return r->state == HTTP_DONE;
}

bool http_complete(const struct http_resp *r)
{
	return r && r->state == HTTP_DONE;
}
