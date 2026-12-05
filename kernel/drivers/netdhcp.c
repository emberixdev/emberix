/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "netdhcp.h"

#define DHCP_DISCOVER 1
#define DHCP_OFFER    2
#define DHCP_REQUEST  3
#define DHCP_ACK      5
#define DHCP_NAK      6

static void put16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v >> 8);
	p[1] = (uint8_t)v;
}

static void put32(uint8_t *p, uint32_t v)
{
	put16(p, (uint16_t)(v >> 16));
	put16(p + 2, (uint16_t)v);
}

static uint16_t get16(const uint8_t *p)
{
	return (uint16_t)((p[0] << 8) | p[1]);
}

static uint32_t get32(const uint8_t *p)
{
	return ((uint32_t)get16(p) << 16) | get16(p + 2);
}

void dhcp_reset(struct dhcp_client *c, uint32_t xid)
{
	if (!c)
		return;
	memset(c, 0, sizeof(*c));
	c->state = DHCP_INIT;
	c->xid = xid;
}

size_t dhcp_build(struct dhcp_client *c, uint8_t *out, size_t cap, const uint8_t mac[6],
		  bool request, uint32_t now)
{
	if (!c || !out || !mac || cap < DHCP_MSG_MIN)
		return 0;
	memset(out, 0, DHCP_MSG_MIN);
	out[0] = 1;                              /* BOOTREQUEST */
	out[1] = 1;                              /* Ethernet */
	out[2] = 6;                              /* hardware address length */
	out[3] = 0;
	put32(out + 4, c->xid);
	put16(out + 8, 0);
	put16(out + 10, 0x8000);                 /* broadcast: we have no address yet */
	memcpy(out + 28, mac, 6);
	out[236] = 0x63;
	out[237] = 0x82;
	out[238] = 0x53;
	out[239] = 0x63;
	size_t o = DHCP_MSG_MIN;
	out[o++] = 53;                           /* message type */
	out[o++] = 1;
	out[o++] = (uint8_t)(request ? DHCP_REQUEST : DHCP_DISCOVER);
	out[o++] = 55;                           /* what we would like back */
	out[o++] = 3;
	out[o++] = 1;                            /* subnet mask */
	out[o++] = 3;                            /* router */
	out[o++] = 6;                            /* domain name servers */
	if (request && c->offered_ip) {
		out[o++] = 50;                   /* requested address */
		out[o++] = 4;
		put32(out + o, c->offered_ip);
		o += 4;
		out[o++] = 54;                   /* the server we took the offer from */
		out[o++] = 4;
		put32(out + o, c->offered_server);
		o += 4;
	}
	out[o++] = 255;
	c->sent_at = now;
	c->tries++;
	if (request) {
		c->state = DHCP_REQUESTING;
		c->requests++;
	} else {
		c->state = DHCP_SELECTING;
		c->discovers++;
	}
	return o;
}

bool dhcp_input(struct dhcp_client *c, const uint8_t *msg, size_t len, uint32_t now)
{
	if (!c || !msg)
		return false;
	if (len < DHCP_MSG_MIN || msg[0] != 2 || msg[236] != 0x63 || msg[237] != 0x82 ||
	    msg[238] != 0x53 || msg[239] != 0x63) {
		c->malformed++;
		return false;
	}
	if (get32(msg + 4) != c->xid) {
		c->ignored++;                    /* somebody else's transaction */
		return false;
	}
	unsigned type = 0;
	uint32_t mask = 0, router = 0, dns = 0, server = 0, lease = 0;
	for (size_t i = DHCP_MSG_MIN; i < len;) {
		uint8_t opt = msg[i++];
		if (opt == 255)
			break;
		if (opt == 0)
			continue;                /* padding */
		if (i >= len) {
			c->malformed++;
			return false;
		}
		uint8_t olen = msg[i++];
		if ((size_t)olen > len - i) {
			c->malformed++;          /* an option that runs past the datagram */
			return false;
		}
		const uint8_t *v = msg + i;
		switch (opt) {
		case 53:
			if (olen >= 1)
				type = v[0];
			break;
		case 1:
			if (olen >= 4)
				mask = get32(v);
			break;
		case 3:
			if (olen >= 4)
				router = get32(v);
			break;
		case 6:
			if (olen >= 4)
				dns = get32(v);
			break;
		case 51:
			if (olen >= 4)
				lease = get32(v);
			break;
		case 54:
			if (olen >= 4)
				server = get32(v);
			break;
		default:
			break;
		}
		i += olen;
	}
	if (type == DHCP_OFFER) {
		c->offers++;
		c->offered_ip = get32(msg + 16); /* yiaddr */
		c->offered_server = server;
		c->state = DHCP_REQUESTING;
		return true;
	}
	if (type == DHCP_ACK) {
		c->acks++;
		c->lease.valid = true;
		c->lease.ip = get32(msg + 16) ? get32(msg + 16) : c->offered_ip;
		c->lease.mask = mask;
		c->lease.router = router;
		c->lease.dns = dns;
		c->lease.server = server ? server : c->offered_server;
		c->lease.lease_ms = lease ? lease * 1000u : 0;
		c->lease.renew_at = now + (c->lease.lease_ms ? c->lease.lease_ms / 2 : 0);
		c->state = DHCP_BOUND;
		c->tries = 0;
		return true;
	}
	if (type == DHCP_NAK) {
		c->naks++;
		c->lease.valid = false;
		c->state = DHCP_INIT;
		c->tries = 0;
		return true;
	}
	c->ignored++;
	return false;
}

bool dhcp_renew_due(const struct dhcp_client *c, uint32_t now)
{
	if (!c || c->state != DHCP_BOUND || !c->lease.valid || !c->lease.renew_at)
		return false;
	return (int32_t)(now - c->lease.renew_at) >= 0;
}
