/* SPDX-License-Identifier: Apache-2.0 */
/*
 * wget: a URL in, a file on the disk out. The body is written to the file system as it arrives,
 * so a download never sits in a buffer, and the digest is taken from what ended up on the disk
 * rather than from what came off the wire - the point is to prove the file.
 */
#ifndef DRIVERS_NETWGET_H
#define DRIVERS_NETWGET_H
#include <emberix/types.h>
#include "netif.h"

/* "http://host[:port]/path" into its parts. https, a port other than 80, and anything else are
 * refused with the reason. */
bool wget_parse_url(const char *url, char *host, size_t hcap, char *path, size_t pcap,
		    char *err, size_t errcap);
/* Download url into save_path, then read it back, digest it, and report. False with err set
 * when it did not work; *bytes is what reached the disk. */
bool wget_to_file(struct netif *n, const char *url, const char *save_path, char md5hex[33],
		  size_t *bytes, char *err, size_t errcap, uint32_t timeout_ms);

#endif
