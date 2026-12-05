/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "netstack.h"

static const uint8_t bcast[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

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

uint16_t net_checksum(const void *data, size_t len)
{
	const uint8_t *p = data;
	uint32_t sum = 0;
	for (size_t i = 0; i + 1 < len; i += 2)
		sum += get16(p + i);
	if (len & 1)
		sum += (uint32_t)p[len - 1] << 8;
	while (sum >> 16)
		sum = (sum & 0xFFFF) + (sum >> 16);
	return (uint16_t)~sum;
}

size_t net_build_arp(uint8_t *out, bool reply, const uint8_t smac[6], uint32_t sip,
		     const uint8_t tmac[6], uint32_t tip)
{
	memcpy(out, reply ? tmac : bcast, 6);
	memcpy(out + 6, smac, 6);
	put16(out + 12, 0x0806);
	uint8_t *a = out + 14;
	put16(a, 1);            /* Ethernet */
	put16(a + 2, 0x0800);   /* IPv4 */
	a[4] = 6;
	a[5] = 4;
	put16(a + 6, reply ? 2 : 1);
	memcpy(a + 8, smac, 6);
	put32(a + 14, sip);
	if (reply)
		memcpy(a + 18, tmac, 6);
	else
		memset(a + 18, 0, 6);
	put32(a + 24, tip);
	return 42;
}

size_t net_build_echo(uint8_t *out, bool reply, const uint8_t smac[6], const uint8_t dmac[6],
		      uint32_t sip, uint32_t dip, uint16_t id, uint16_t seq, const uint8_t *payload,
		      size_t plen)
{
	if (plen > 1400)
		plen = 1400;
	memcpy(out, dmac, 6);
	memcpy(out + 6, smac, 6);
	put16(out + 12, 0x0800);
	uint8_t *ip = out + 14;
	ip[0] = 0x45;
	ip[1] = 0;
	put16(ip + 2, (uint16_t)(20 + 8 + plen));
	put16(ip + 4, 0);
	put16(ip + 6, 0);
	ip[8] = 64;
	ip[9] = 1;              /* ICMP */
	put16(ip + 10, 0);
	put32(ip + 12, sip);
	put32(ip + 16, dip);
	put16(ip + 10, net_checksum(ip, 20));
	uint8_t *ic = ip + 20;
	ic[0] = reply ? 0 : 8;
	ic[1] = 0;
	put16(ic + 2, 0);
	put16(ic + 4, id);
	put16(ic + 6, seq);
	if (plen)
		memcpy(ic + 8, payload, plen);
	put16(ic + 2, net_checksum(ic, 8 + plen));
	return 14 + 20 + 8 + plen;
}

bool net_parse(const uint8_t *f, size_t len, struct net_pkt *p)
{
	memset(p, 0, sizeof(*p));
	if (len < 14)
		return false;
	memcpy(p->dst_mac, f, 6);
	memcpy(p->src_mac, f + 6, 6);
	uint16_t et = get16(f + 12);
	if (et == 0x0806) {
		if (len < 42 || get16(f + 14) != 1 || get16(f + 16) != 0x0800 || f[18] != 6 || f[19] != 4)
			return false;
		uint16_t op = get16(f + 20);
		if (op != 1 && op != 2)
			return false;
		p->kind = op == 1 ? NP_ARP_REQUEST : NP_ARP_REPLY;
		memcpy(p->src_mac, f + 22, 6);
		p->src_ip = get32(f + 28);
		p->dst_ip = get32(f + 38);
		return true;
	}
	if (et != 0x0800 || len < 14 + 20 + 8)
		return false;
	const uint8_t *ip = f + 14;
	if ((ip[0] >> 4) != 4 || (ip[0] & 15) != 5 || ip[9] != 1)
		return false;
	size_t total = get16(ip + 2);
	if (total < 28 || 14 + total > len)
		return false;
	if (net_checksum(ip, 20) != 0)
		return false;
	const uint8_t *ic = ip + 20;
	if (net_checksum(ic, total - 20) != 0)
		return false;
	if (ic[1] != 0 || (ic[0] != 8 && ic[0] != 0))
		return false;
	p->kind = ic[0] == 8 ? NP_ECHO_REQUEST : NP_ECHO_REPLY;
	p->src_ip = get32(ip + 12);
	p->dst_ip = get32(ip + 16);
	p->id = get16(ic + 4);
	p->seq = get16(ic + 6);
	p->payload = ic + 8;
	p->payload_len = total - 28;
	return true;
}

size_t net_respond(const uint8_t mac[6], uint32_t ip, const uint8_t *frame, size_t len,
		   uint8_t *out)
{
	struct net_pkt p;
	if (!net_parse(frame, len, &p))
		return 0;
	if (p.kind == NP_ARP_REQUEST && p.dst_ip == ip)
		return net_build_arp(out, true, mac, ip, p.src_mac, p.src_ip);
	if (p.kind == NP_ECHO_REQUEST && p.dst_ip == ip)
		return net_build_echo(out, true, mac, p.src_mac, ip, p.src_ip, p.id, p.seq, p.payload,
				      p.payload_len);
	return 0;
}

static void why(struct net_ping_result *r, const char *s)
{
	size_t i = 0;
	while (s[i] && i + 1 < sizeof(r->why)) {
		r->why[i] = s[i];
		i++;
	}
	r->why[i] = 0;
}

bool net_ping(const struct net_link *l, const uint8_t mymac[6], uint32_t myip, uint32_t dst,
	      unsigned max_polls, struct net_ping_result *r)
{
	memset(r, 0, sizeof(*r));
	uint8_t buf[NET_FRAME_MAX], rx[NET_FRAME_MAX];
	uint8_t peer[6] = { 0 };
	size_t n = net_build_arp(buf, false, mymac, myip, peer, dst);
	if (!l->send(l->ctx, buf, n)) {
		why(r, "the link refused the ARP request");
		return false;
	}
	bool got = false;
	for (unsigned i = 0; i < max_polls && !got; i++) {
		r->polls++;
		size_t m = l->recv(l->ctx, rx, sizeof(rx));
		struct net_pkt p;
		if (m && net_parse(rx, m, &p) && p.kind == NP_ARP_REPLY && p.src_ip == dst) {
			memcpy(peer, p.src_mac, 6);
			got = true;
		}
	}
	if (!got) {
		why(r, "no ARP reply: nobody answered for that address");
		return false;
	}
	r->arp_ok = true;
	static const uint8_t data[16] = "emberix ping 123";
	n = net_build_echo(buf, false, mymac, peer, myip, dst, 0xE1B3, 1, data, sizeof(data));
	if (!l->send(l->ctx, buf, n)) {
		why(r, "the link refused the echo request");
		return false;
	}
	for (unsigned i = 0; i < max_polls; i++) {
		r->polls++;
		size_t m = l->recv(l->ctx, rx, sizeof(rx));
		struct net_pkt p;
		if (m && net_parse(rx, m, &p) && p.kind == NP_ECHO_REPLY && p.src_ip == dst &&
		    p.id == 0xE1B3 && p.seq == 1 && p.payload_len == sizeof(data) &&
		    !memcmp(p.payload, data, sizeof(data))) {
			r->ok = true;
			return true;
		}
	}
	why(r, "ARP worked but the echo got no reply");
	return false;
}
