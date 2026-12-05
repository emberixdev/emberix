/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The addressing half of the stack: an ARP cache with a pending queue, IPv4 header build and
 * parse, and UDP. Same style as netstack.h - pure functions over byte buffers, no allocation,
 * no clock of their own: the caller passes `now` in milliseconds so every ageing rule is
 * testable on the host without waiting for a timer.
 *
 * Built from RFC 826 (ARP), RFC 791 (IPv4) and RFC 768 (UDP).
 */
#ifndef DRIVERS_NETIP_H
#define DRIVERS_NETIP_H
#include <emberix/types.h>
#include "netstack.h"

#define NET_ARP_SLOTS    16
#define NET_ARP_PENDING  4
#define NET_ARP_TTL_MS   60000u   /* an entry is stale after a minute and re-requested */
#define NET_IP_TTL       64

struct net_arp_entry {
	bool used;
	uint32_t ip;
	uint8_t mac[6];
	uint32_t stamp;           /* when it was learned */
};

struct net_arp_held {
	bool used;
	uint32_t ip;              /* the address whose answer this frame is waiting for */
	uint32_t stamp;
	size_t len;
	uint8_t frame[NET_FRAME_MAX];
};

struct net_arp_cache {
	struct net_arp_entry slot[NET_ARP_SLOTS];
	struct net_arp_held held[NET_ARP_PENDING];
	unsigned learned, expired, queued, released, refused;
};

void net_arp_reset(struct net_arp_cache *c);
/* The MAC for ip when it is known and younger than the TTL; false otherwise. */
bool net_arp_lookup(struct net_arp_cache *c, uint32_t ip, uint8_t mac[6], uint32_t now);
/* Record (or refresh) an answer. An entry for an address that moved is overwritten. */
void net_arp_learn(struct net_arp_cache *c, uint32_t ip, const uint8_t mac[6], uint32_t now);
/* Drop entries older than the TTL. Returns how many went. */
unsigned net_arp_age(struct net_arp_cache *c, uint32_t now);
/* Hold a frame until ip answers. False when the queue is full, which the caller reports. */
bool net_arp_hold(struct net_arp_cache *c, uint32_t ip, const uint8_t *frame, size_t len,
		  uint32_t now);
/* Copy out the oldest frame held for ip and forget it. 0 when there is none. */
size_t net_arp_take(struct net_arp_cache *c, uint32_t ip, uint8_t *out, size_t cap, uint32_t now);
/* Forget everything held for ip (an answer came, or the request gave up). */
void net_arp_drop(struct net_arp_cache *c, uint32_t ip);

struct net_ip_pkt {
	uint8_t src_mac[6], dst_mac[6];
	uint32_t src_ip, dst_ip;
	uint8_t proto, ttl;
	uint16_t id;
	bool more_fragments;      /* this is a fragment: the stack does not reassemble, it reports */
	size_t payload_len;
	const uint8_t *payload;   /* points into the frame */
};

/* One Ethernet frame carrying one IPv4 datagram. plen is capped so the frame fits NET_FRAME_MAX. */
size_t net_build_ip(uint8_t *out, const uint8_t dmac[6], const uint8_t smac[6], uint8_t proto,
		    uint32_t sip, uint32_t dip, uint8_t ttl, uint16_t id, const uint8_t *payload,
		    size_t plen);
/* False on anything damaged: short, wrong version, options, bad header checksum, or a length
 * that runs past the frame. A fragment parses, with more_fragments set. */
bool net_parse_ip(const uint8_t *frame, size_t len, struct net_ip_pkt *p);

struct net_udp_pkt {
	struct net_ip_pkt ip;
	uint16_t sport, dport;
	size_t payload_len;
	const uint8_t *payload;
};

/* A UDP datagram in one Ethernet frame. A zero checksum on send means "not computed", which
 * IPv4 allows; on receive a zero checksum is accepted and anything else is verified. */
size_t net_build_udp(uint8_t *out, const uint8_t dmac[6], const uint8_t smac[6], uint32_t sip,
		     uint32_t dip, uint16_t sport, uint16_t dport, const uint8_t *payload,
		     size_t plen, uint16_t id);
bool net_parse_udp(const uint8_t *frame, size_t len, struct net_udp_pkt *p);

#endif
