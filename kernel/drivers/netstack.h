/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The packet half of networking: Ethernet II, ARP and IPv4 ICMP echo, as pure functions over byte
 * buffers, and a ping built on a two-function link. Built from RFC 826, 791 and 792.
 *
 * Status, said plainly: this layer is host-tested against a simulated peer. On a machine with an
 * e1000 the driver hands over a real link (`e1000_link` in e1000.c) and `ping` uses it; with no
 * card the shell falls back to the simulated peer and says which one it used. Nothing here has
 * been run against a real card.
 */
#ifndef DRIVERS_NETSTACK_H
#define DRIVERS_NETSTACK_H
#include <emberix/types.h>

#define NET_FRAME_MAX 1514

struct net_link {
	/* send one whole Ethernet frame; false when the card refused it */
	bool (*send)(void *ctx, const uint8_t *frame, size_t len);
	/* take the next received frame into buf, returning its length, 0 when none is waiting */
	size_t (*recv)(void *ctx, uint8_t *buf, size_t cap);
	void *ctx;
};

enum net_kind_pkt { NP_NONE = 0, NP_ARP_REQUEST, NP_ARP_REPLY, NP_ECHO_REQUEST, NP_ECHO_REPLY };

struct net_pkt {
	enum net_kind_pkt kind;
	uint8_t src_mac[6], dst_mac[6];
	uint32_t src_ip, dst_ip;     /* host order: 10.0.2.2 is 0x0A000202 */
	uint16_t id, seq;            /* echo */
	size_t payload_len;
	const uint8_t *payload;      /* points into the frame */
};

uint16_t net_checksum(const void *data, size_t len);
size_t net_build_arp(uint8_t *out, bool reply, const uint8_t smac[6], uint32_t sip,
		     const uint8_t tmac[6], uint32_t tip);
size_t net_build_echo(uint8_t *out, bool reply, const uint8_t smac[6], const uint8_t dmac[6],
		      uint32_t sip, uint32_t dip, uint16_t id, uint16_t seq, const uint8_t *payload,
		      size_t plen);
/* Parse and validate (lengths, IPv4 header checksum, ICMP checksum). False on anything damaged. */
bool net_parse(const uint8_t *frame, size_t len, struct net_pkt *p);
/* The answer a host at (mac, ip) gives to a frame: an ARP reply for its address, an echo reply
 * for an echo request to it. Returns the reply's length, 0 when it would not answer. */
size_t net_respond(const uint8_t mac[6], uint32_t ip, const uint8_t *frame, size_t len,
		   uint8_t *out);

struct net_ping_result {
	bool ok;
	bool arp_ok;
	unsigned polls;          /* receive polls spent, as the round trip's cost */
	char why[64];            /* what stopped it, when !ok */
};
/* ARP for dst (unless it is given), then one echo request; waits up to `max_polls` polls for each
 * answer and ignores frames that are not the answer (wrong id/seq/address, damaged). */
bool net_ping(const struct net_link *l, const uint8_t mymac[6], uint32_t myip, uint32_t dst,
	      unsigned max_polls, struct net_ping_result *r);

#endif
