/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "netip.h"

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

void net_arp_reset(struct net_arp_cache *c)
{
	if (!c)
		return;
	memset(c, 0, sizeof(*c));
}

bool net_arp_lookup(struct net_arp_cache *c, uint32_t ip, uint8_t mac[6], uint32_t now)
{
	if (!c)
		return false;
	for (unsigned i = 0; i < NET_ARP_SLOTS; i++) {
		struct net_arp_entry *e = &c->slot[i];
		if (!e->used || e->ip != ip)
			continue;
		if (now - e->stamp >= NET_ARP_TTL_MS) {
			e->used = false;         /* stale: the caller will ask again */
			c->expired++;
			return false;
		}
		if (mac)
			memcpy(mac, e->mac, 6);
		return true;
	}
	return false;
}

void net_arp_learn(struct net_arp_cache *c, uint32_t ip, const uint8_t mac[6], uint32_t now)
{
	if (!c || !mac)
		return;
	struct net_arp_entry *free_slot = 0;
	struct net_arp_entry *oldest = &c->slot[0];
	for (unsigned i = 0; i < NET_ARP_SLOTS; i++) {
		struct net_arp_entry *e = &c->slot[i];
		if (e->used && e->ip == ip) {
			memcpy(e->mac, mac, 6);
			e->stamp = now;
			return;
		}
		if (!e->used && !free_slot)
			free_slot = e;
		if (e->used && (now - e->stamp) > (now - oldest->stamp))
			oldest = e;
	}
	if (!free_slot)
		free_slot = oldest;              /* full: the oldest entry makes way */
	free_slot->used = true;
	free_slot->ip = ip;
	memcpy(free_slot->mac, mac, 6);
	free_slot->stamp = now;
	c->learned++;
}

unsigned net_arp_age(struct net_arp_cache *c, uint32_t now)
{
	unsigned gone = 0;
	if (!c)
		return 0;
	for (unsigned i = 0; i < NET_ARP_SLOTS; i++) {
		struct net_arp_entry *e = &c->slot[i];
		if (e->used && (now - e->stamp) >= NET_ARP_TTL_MS) {
			e->used = false;
			gone++;
		}
	}
	c->expired += gone;
	return gone;
}

bool net_arp_hold(struct net_arp_cache *c, uint32_t ip, const uint8_t *frame, size_t len,
		  uint32_t now)
{
	if (!c || !frame || len == 0 || len > NET_FRAME_MAX)
		return false;
	for (unsigned i = 0; i < NET_ARP_PENDING; i++) {
		struct net_arp_held *h = &c->held[i];
		if (h->used)
			continue;
		h->used = true;
		h->ip = ip;
		h->stamp = now;
		h->len = len;
		memcpy(h->frame, frame, len);
		c->queued++;
		return true;
	}
	c->refused++;
	return false;
}

size_t net_arp_take(struct net_arp_cache *c, uint32_t ip, uint8_t *out, size_t cap, uint32_t now)
{
	(void)now;
	if (!c || !out)
		return 0;
	for (unsigned i = 0; i < NET_ARP_PENDING; i++) {
		struct net_arp_held *h = &c->held[i];
		if (!h->used || h->ip != ip)
			continue;
		if (h->len > cap) {
			h->used = false;         /* cannot hand it over: drop it, and say so */
			c->refused++;
			return 0;
		}
		size_t n = h->len;
		memcpy(out, h->frame, n);
		h->used = false;
		c->released++;
		return n;
	}
	return 0;
}

void net_arp_drop(struct net_arp_cache *c, uint32_t ip)
{
	if (!c)
		return;
	for (unsigned i = 0; i < NET_ARP_PENDING; i++)
		if (c->held[i].used && c->held[i].ip == ip)
			c->held[i].used = false;
}

size_t net_build_ip(uint8_t *out, const uint8_t dmac[6], const uint8_t smac[6], uint8_t proto,
		    uint32_t sip, uint32_t dip, uint8_t ttl, uint16_t id, const uint8_t *payload,
		    size_t plen)
{
	size_t room = NET_FRAME_MAX - 14 - 20;
	if (plen > room)
		plen = room;
	memcpy(out, dmac, 6);
	memcpy(out + 6, smac, 6);
	put16(out + 12, 0x0800);
	uint8_t *ip = out + 14;
	ip[0] = 0x45;
	ip[1] = 0;
	put16(ip + 2, (uint16_t)(20 + plen));
	put16(ip + 4, id);
	put16(ip + 6, 0);                        /* flags and fragment offset: whole datagram */
	ip[8] = ttl ? ttl : NET_IP_TTL;
	ip[9] = proto;
	put16(ip + 10, 0);
	put32(ip + 12, sip);
	put32(ip + 16, dip);
	put16(ip + 10, net_checksum(ip, 20));
	if (plen)
		memcpy(ip + 20, payload, plen);
	return 14 + 20 + plen;
}

bool net_parse_ip(const uint8_t *f, size_t len, struct net_ip_pkt *p)
{
	if (!f || !p || len < 14 + 20)
		return false;
	memset(p, 0, sizeof(*p));
	if (get16(f + 12) != 0x0800)
		return false;
	const uint8_t *ip = f + 14;
	if ((ip[0] >> 4) != 4)
		return false;
	if ((ip[0] & 15) != 5)                   /* options: not supported, and not guessed at */
		return false;
	uint16_t total = get16(ip + 2);
	if (total < 20 || (size_t)total + 14 > len)
		return false;
	if (net_checksum(ip, 20) != 0)
		return false;
	uint16_t ff = get16(ip + 6);
	memcpy(p->dst_mac, f, 6);
	memcpy(p->src_mac, f + 6, 6);
	p->id = get16(ip + 4);
	p->more_fragments = (ff & 0x3FFF) != 0;
	p->ttl = ip[8];
	p->proto = ip[9];
	p->src_ip = get32(ip + 12);
	p->dst_ip = get32(ip + 16);
	p->payload = ip + 20;
	p->payload_len = (size_t)total - 20;
	return true;
}

/* The UDP checksum covers a pseudo-header of the two addresses, the protocol and the length. */
static uint16_t udp_sum(uint32_t sip, uint32_t dip, const uint8_t *udp, size_t len)
{
	uint32_t sum = 0;
	sum += (sip >> 16) & 0xFFFF;
	sum += sip & 0xFFFF;
	sum += (dip >> 16) & 0xFFFF;
	sum += dip & 0xFFFF;
	sum += 17;                               /* protocol */
	sum += (uint32_t)len;
	for (size_t i = 0; i + 1 < len; i += 2)
		sum += get16(udp + i);
	if (len & 1)
		sum += (uint32_t)udp[len - 1] << 8;
	while (sum >> 16)
		sum = (sum & 0xFFFF) + (sum >> 16);
	uint16_t r = (uint16_t)~sum;
	return r ? r : 0xFFFF;                   /* a computed zero is sent as all ones */
}

size_t net_build_udp(uint8_t *out, const uint8_t dmac[6], const uint8_t smac[6], uint32_t sip,
		     uint32_t dip, uint16_t sport, uint16_t dport, const uint8_t *payload,
		     size_t plen, uint16_t id)
{
	size_t room = NET_FRAME_MAX - 14 - 20 - 8;
	if (plen > room)
		plen = room;
	uint8_t *udp = out + 14 + 20;
	put16(udp, sport);
	put16(udp + 2, dport);
	put16(udp + 4, (uint16_t)(8 + plen));
	put16(udp + 6, 0);
	if (plen)
		memcpy(udp + 8, payload, plen);
	put16(udp + 6, udp_sum(sip, dip, udp, 8 + plen));
	return net_build_ip(out, dmac, smac, 17, sip, dip, NET_IP_TTL, id, udp, 8 + plen);
}

bool net_parse_udp(const uint8_t *frame, size_t len, struct net_udp_pkt *p)
{
	if (!p)
		return false;
	if (!net_parse_ip(frame, len, &p->ip))
		return false;
	if (p->ip.proto != 17 || p->ip.payload_len < 8 || p->ip.more_fragments)
		return false;
	const uint8_t *udp = p->ip.payload;
	uint16_t ulen = get16(udp + 4);
	if (ulen < 8 || (size_t)ulen > p->ip.payload_len)
		return false;
	uint16_t sum = get16(udp + 6);
	if (sum) {
		/* verify in place: the same sum, but with the checksum field folded in, is zero */
		uint32_t s = 0;
		s += (p->ip.src_ip >> 16) & 0xFFFF;
		s += p->ip.src_ip & 0xFFFF;
		s += (p->ip.dst_ip >> 16) & 0xFFFF;
		s += p->ip.dst_ip & 0xFFFF;
		s += 17;
		s += (uint32_t)ulen;
		for (size_t i = 0; i + 1 < ulen; i += 2)
			s += get16(udp + i);
		if (ulen & 1)
			s += (uint32_t)udp[ulen - 1] << 8;
		while (s >> 16)
			s = (s & 0xFFFF) + (s >> 16);
		if ((uint16_t)~s != 0)
			return false;
	}
	p->sport = get16(udp);
	p->dport = get16(udp + 2);
	p->payload = udp + 8;
	p->payload_len = (size_t)ulen - 8;
	return true;
}
