/* SPDX-License-Identifier: Apache-2.0 */
/*
 * A DNS resolver's codec: encode an A query, parse a reply. RFC 1035. Name compression on
 * parse is followed, with the two rules that make it safe - a pointer has to point backwards
 * and the hops are counted - so a malicious or broken reply cannot spin the kernel.
 */
#ifndef DRIVERS_NETDNS_H
#define DRIVERS_NETDNS_H
#include <emberix/types.h>

#define DNS_NAME_MAX 255
#define DNS_MSG_MAX  512      /* a UDP reply we accept, as RFC 1035 requires */

/* Encode a query for name's A record. Returns the message length, 0 when the name is not a
 * valid dotted name or the buffer is too small. */
size_t dns_build_query(uint8_t *out, size_t cap, uint16_t id, const char *name);
/* The first A record in a reply to our id. False with a reason in *why when it is not an
 * answer we can use. */
bool dns_parse_reply(const uint8_t *msg, size_t len, uint16_t id, uint32_t *ip, const char **why);

#endif
