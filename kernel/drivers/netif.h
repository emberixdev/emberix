/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The interface that ties the layers together: one link, one address from DHCP, an ARP cache, a
 * resolver and one TCP connection at a time. Everything it does is driven from `netif_poll`, so
 * the shell can run it in a loop with a deadline and a simulated server can drive it on the host.
 */
#ifndef DRIVERS_NETIF_H
#define DRIVERS_NETIF_H
#include <emberix/types.h>
#include "netstack.h"
#include "netip.h"
#include "netdhcp.h"
#include "nettcp.h"
#include "nethttp.h"
#include "netdns.h"

struct netif {
	const struct net_link *link;
	/* the real clock, in milliseconds, when the caller has one; NULL means "count polls" */
	uint32_t (*clock)(void);
	uint8_t mac[6];
	uint32_t ip, mask, router, dns;
	bool have_ip;
	struct net_arp_cache arp;
	struct dhcp_client dhcp;
	struct tcp_conn tcp;
	uint32_t id;                  /* the IP identification counter */
	uint32_t now;
	unsigned rx_frames, rx_dropped, tx_frames, tx_failed;
	char last_error[64];
	/* the resolver's one outstanding question, answered from the UDP path in netif_poll */
	uint16_t dns_id;
	bool dns_pending, dns_ok;
	uint32_t dns_answer;
	const char *dns_why;
	struct http_resp http;        /* the last response, kept for the log when it fails */
};

void netif_init(struct netif *n, const struct net_link *l, const uint8_t mac[6]);
/* Take everything the card has, and answer what needs answering. Call this in a loop. */
void netif_poll(struct netif *n);
/* Ask for a lease and wait for it. False with last_error set when the deadline passes. */
bool netif_dhcp(struct netif *n, uint32_t deadline_ms);
/* Resolve an A record through the lease's DNS server. */
bool netif_resolve(struct netif *n, const char *name, uint32_t deadline_ms, uint32_t *ip);
/* Connect, GET path from host at ip, and hand the body to sink as it arrives. */
bool netif_get(struct netif *n, uint32_t ip, const char *host, const char *path, http_sink sink,
	       void *ctx, uint32_t deadline_ms, size_t *body_bytes);
/* How many polls the caller must make per millisecond of waiting: the tick the stack assumes. */
uint32_t netif_now(struct netif *n);

#endif
