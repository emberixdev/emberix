/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "netwget.h"
#include "../fs/vfs.h"
#include "../lib/md5.h"

static void err_set(char *err, size_t cap, const char *why)
{
	if (!err || cap == 0)
		return;
	size_t i = 0;
	while (why[i] && i + 1 < cap) {
		err[i] = why[i];
		i++;
	}
	err[i] = '\0';
}

static size_t slen(const char *s)
{
	size_t n = 0;
	while (s[n])
		n++;
	return n;
}

bool wget_parse_url(const char *url, char *host, size_t hcap, char *path, size_t pcap, char *err,
		    size_t errcap)
{
	if (!url || !host || !path) {
		err_set(err, errcap, "no URL");
		return false;
	}
	const char *p = url;
	if (!(p[0] == 'h' && p[1] == 't' && p[2] == 't' && p[3] == 'p' && p[4] == ':')) {
		if (p[0] == 'h' && p[1] == 't' && p[2] == 't' && p[3] == 'p' && p[4] == 's')
			err_set(err, errcap, "https needs TLS, which this stack does not have");
		else
			err_set(err, errcap, "only http:// URLs are supported");
		return false;
	}
	p += 5;
	if (p[0] != '/' || p[1] != '/') {
		err_set(err, errcap, "the URL has no // after http:");
		return false;
	}
	p += 2;
	size_t hl = 0;
	while (*p && *p != '/' && *p != ':' && *p != '?') {
		if (hl + 1 >= hcap) {
			err_set(err, errcap, "the host name is too long");
			return false;
		}
		host[hl++] = *p++;
	}
	host[hl] = '\0';
	if (hl == 0) {
		err_set(err, errcap, "the URL has no host");
		return false;
	}
	if (*p == ':') {
		p++;
		unsigned port = 0;
		bool any = false;
		while (*p >= '0' && *p <= '9') {
			port = port * 10 + (unsigned)(*p++ - '0');
			any = true;
		}
		if (!any || port != 80) {
			err_set(err, errcap, "only port 80 is supported");
			return false;
		}
	}
	size_t pl = 0;
	path[pl++] = '/';
	if (*p == '/')
		p++;
	while (*p && pl + 1 < pcap)
		path[pl++] = *p++;
	path[pl] = '\0';
	return true;
}

/* "10.0.2.100" into host order, four parts, each 0..255, nothing else. */
static bool parse_ipv4_literal(const char *s, uint32_t *out)
{
	uint32_t v = 0;
	for (unsigned part = 0; part < 4; part++) {
		unsigned n = 0, digits = 0;
		while (*s >= '0' && *s <= '9' && digits < 3) {
			n = n * 10 + (unsigned)(*s++ - '0');
			digits++;
		}
		if (!digits || n > 255)
			return false;
		v = (v << 8) | n;
		if (part < 3) {
			if (*s != '.')
				return false;
			s++;
		}
	}
	if (*s)
		return false;
	*out = v;
	return true;
}

/* The sink: the body goes to the file as it arrives, and a short write stops the transfer. */
struct wget_out {
	int node;
	size_t bytes;
	bool failed;
};

static bool wget_sink(void *ctx, const uint8_t *d, size_t n)
{
	struct wget_out *o = ctx;
	if (!o || o->node < 0)
		return false;
	size_t w = vfs_write(o->node, o->bytes, d, n);
	if (w != n) {
		o->failed = true;         /* the disk is full: say so instead of pretending */
		return false;
	}
	o->bytes += n;
	return true;
}

/* Split save_path into its directory and its name. */
static bool split_path(const char *save, char *dir, size_t dcap, char *name, size_t ncap)
{
	size_t n = slen(save);
	size_t slash = 0;
	bool any = false;
	for (size_t i = 0; i < n; i++)
		if (save[i] == '/') {
			slash = i;
			any = true;
		}
	size_t dl = any ? slash : 0;
	if (dl == 0) {
		dir[0] = '/';
		dir[1] = '\0';
	} else {
		if (dl + 1 > dcap)
			return false;
		memcpy(dir, save, dl);
		dir[dl] = '\0';
	}
	size_t nl = n - (any ? slash + 1 : 0);
	if (nl == 0 || nl + 1 > ncap)
		return false;
	memcpy(name, save + (any ? slash + 1 : 0), nl);
	name[nl] = '\0';
	return true;
}

bool wget_to_file(struct netif *n, const char *url, const char *save_path, char md5hex[33],
		  size_t *bytes, char *err, size_t errcap, uint32_t timeout_ms)
{
	char host[64], path[256], dir[128], name[64];
	if (!n || !url || !save_path) {
		err_set(err, errcap, "no URL or no file name");
		return false;
	}
	if (!wget_parse_url(url, host, sizeof host, path, sizeof path, err, errcap))
		return false;
	if (!split_path(save_path, dir, sizeof dir, name, sizeof name)) {
		err_set(err, errcap, "that is not a file name I can write");
		return false;
	}
	if (!n->have_ip) {
		if (!netif_dhcp(n, n->now + timeout_ms)) {
			err_set(err, errcap, n->last_error);
			return false;
		}
	}
	/* A host written as four numbers is an address, not a name: no resolver is asked, and a
	 * machine with no DNS at all can still fetch from a literal. */
	uint32_t ip = 0;
	if (!parse_ipv4_literal(host, &ip) &&
	    !netif_resolve(n, host, n->now + timeout_ms, &ip)) {
		err_set(err, errcap, n->last_error);
		return false;
	}
	int dn = vfs_ensure_dir(dir);
	if (dn < 0) {
		err_set(err, errcap, "the directory could not be created");
		return false;
	}
	int node = vfs_create(dn, name);
	if (node < 0) {
		err_set(err, errcap, "the file could not be created");
		return false;
	}
	struct wget_out out = { node, 0, false };
	size_t got = 0;
	if (!netif_get(n, ip, host, path, wget_sink, &out, n->now + timeout_ms, &got)) {
		err_set(err, errcap, n->last_error[0] ? n->last_error : "the transfer did not finish");
		if (bytes)
			*bytes = out.bytes;
		/* A file that stopped short is removed rather than left behind: on a real disk a
		 * truncated download that looks complete is worse than a clean failure. */
		vfs_remove(node);
		return false;
	}
	/* the digest of what is on the disk, not of what came off the wire */
	size_t size = vfs_size(node);
	struct md5_ctx mc;
	md5_init(&mc);
	uint8_t chunk[512];
	size_t off = 0;
	while (off < size) {
		size_t r = vfs_read(node, off, chunk, sizeof chunk);
		if (r == 0)
			break;
		md5_update(&mc, chunk, r);
		off += r;
	}
	uint8_t digest[16];
	md5_final(&mc, digest);
	if (md5hex)
		md5_hex(digest, md5hex);
	if (bytes)
		*bytes = size;
	return true;
}
