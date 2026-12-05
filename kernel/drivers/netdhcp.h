/* SPDX-License-Identifier: Apache-2.0 */
/*
 * A DHCP client: DISCOVER, OFFER, REQUEST, ACK, with the lease kept and a renewal time at half
 * it. RFC 2131 and RFC 2132. The message codec and the state machine are pure functions over a
 * buffer so the whole exchange is testable on the host with canned packets; the caller owns the
 * socket and the clock.
 */
#ifndef DRIVERS_NETDHCP_H
#define DRIVERS_NETDHCP_H
#include <emberix/types.h>

#define DHCP_MSG_MIN     240
#define DHCP_MSG_MAX     548          /* BOOTP plus the options a client may send */

enum dhcp_state { DHCP_INIT = 0, DHCP_SELECTING, DHCP_REQUESTING, DHCP_BOUND };

struct dhcp_lease {
	bool valid;
	uint32_t ip, mask, router, dns;   /* host order; router and dns are the first offered */
	uint32_t lease_ms;
	uint32_t renew_at;                /* when the caller should start renewing */
	uint32_t server;
};

struct dhcp_client {
	enum dhcp_state state;
	uint32_t xid;
	uint32_t sent_at;
	unsigned tries;
	struct dhcp_lease lease;
	/* what the last OFFER held out, kept apart from the bound lease so the REQUEST can name it */
	uint32_t offered_ip, offered_server;
	unsigned discovers, offers, requests, acks, naks, ignored, malformed;
};

void dhcp_reset(struct dhcp_client *c, uint32_t xid);
/* The UDP payload of a DISCOVER (request == false) or a REQUEST for the offered address. The
 * caller sends it from 0.0.0.0:68 to 255.255.255.255:67 and records the time. */
size_t dhcp_build(struct dhcp_client *c, uint8_t *out, size_t cap, const uint8_t mac[6],
		  bool request, uint32_t now);
/* One datagram from the server. False when it is not ours or is damaged, with the counter that
 * says which. A NAK puts the client back to INIT. */
bool dhcp_input(struct dhcp_client *c, const uint8_t *msg, size_t len, uint32_t now);
/* True when the lease is due for renewal, so the caller can send a REQUEST from the bound
 * address. */
bool dhcp_renew_due(const struct dhcp_client *c, uint32_t now);

#endif
