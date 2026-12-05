/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "nettcp.h"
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

static uint16_t tcp_sum(uint32_t sip, uint32_t dip, const uint8_t *tcp, size_t len)
{
	uint32_t sum = 0;
	sum += (sip >> 16) & 0xFFFF;
	sum += sip & 0xFFFF;
	sum += (dip >> 16) & 0xFFFF;
	sum += dip & 0xFFFF;
	sum += 6;                                /* protocol */
	sum += (uint32_t)len;
	for (size_t i = 0; i + 1 < len; i += 2)
		sum += get16(tcp + i);
	if (len & 1)
		sum += (uint32_t)tcp[len - 1] << 8;
	while (sum >> 16)
		sum = (sum & 0xFFFF) + (sum >> 16);
	uint16_t r = (uint16_t)~sum;
	return r ? r : 0xFFFF;
}

void tcp_reset(struct tcp_conn *c, uint16_t my_port)
{
	if (!c)
		return;
	memset(c, 0, sizeof(*c));
	c->state = TCP_CLOSED;
	c->my_port = my_port;
}

size_t tcp_build(uint8_t *out, const uint8_t dmac[6], const uint8_t smac[6], uint32_t sip,
		 uint32_t dip, uint16_t sport, uint16_t dport, uint32_t seq, uint32_t ack,
		 uint8_t flags, uint16_t window, const uint8_t *payload, size_t plen, uint16_t id)
{
	if (plen > TCP_MSS)
		plen = TCP_MSS;
	uint8_t *tcp = out + 14 + 20;
	put16(tcp, sport);
	put16(tcp + 2, dport);
	put32(tcp + 4, seq);
	put32(tcp + 8, ack);
	tcp[12] = (uint8_t)((5u << 4) & 0xF0);   /* data offset 5 words, no options */
	tcp[13] = flags;
	put16(tcp + 14, window);
	put16(tcp + 16, 0);
	put16(tcp + 18, 0);
	if (plen)
		memcpy(tcp + 20, payload, plen);
	put16(tcp + 16, tcp_sum(sip, dip, tcp, 20 + plen));
	return net_build_ip(out, dmac, smac, 6, sip, dip, NET_IP_TTL, id, tcp, 20 + plen);
}

bool tcp_parse(const uint8_t *frame, size_t len, struct tcp_pkt *p)
{
	if (!p)
		return false;
	if (!net_parse_ip(frame, len, &p->ip))
		return false;
	if (p->ip.proto != 6 || p->ip.payload_len < 20 || p->ip.more_fragments)
		return false;
	const uint8_t *t = p->ip.payload;
	unsigned doff = (unsigned)(t[12] >> 4) * 4u;
	if (doff < 20 || doff > p->ip.payload_len)
		return false;
	uint16_t sum = get16(t + 16);
	if (sum) {
		uint32_t s = 0;
		s += (p->ip.src_ip >> 16) & 0xFFFF;
		s += p->ip.src_ip & 0xFFFF;
		s += (p->ip.dst_ip >> 16) & 0xFFFF;
		s += p->ip.dst_ip & 0xFFFF;
		s += 6;
		s += (uint32_t)p->ip.payload_len;
		for (size_t i = 0; i + 1 < p->ip.payload_len; i += 2)
			s += get16(t + i);
		if (p->ip.payload_len & 1)
			s += (uint32_t)t[p->ip.payload_len - 1] << 8;
		while (s >> 16)
			s = (s & 0xFFFF) + (s >> 16);
		if ((uint16_t)~s != 0)
			return false;
	}
	p->sport = get16(t);
	p->dport = get16(t + 2);
	p->seq = get32(t + 4);
	p->ack = get32(t + 8);
	p->flags = t[13];
	p->window = get16(t + 14);
	p->payload = t + doff;
	p->payload_len = p->ip.payload_len - doff;
	return true;
}

void tcp_connect(struct tcp_conn *c, uint32_t peer_ip, uint16_t peer_port, uint16_t my_port,
		 uint32_t iss)
{
	if (!c)
		return;
	memset(c, 0, sizeof(*c));
	c->state = TCP_SYN_SENT;
	c->peer_ip = peer_ip;
	c->my_port = my_port;
	c->peer_port = peer_port;
	c->iss = iss;
	c->snd_una = iss;
	c->snd_nxt = iss;
	c->rcv_nxt = 0;
	c->snd_wnd = TCP_MSS;
}

/* Deliver what the out-of-order slots hold, in order, as far as the gap allows. */
static void tcp_drain_ooo(struct tcp_conn *c)
{
	bool progress = true;
	while (progress) {
		progress = false;
		for (unsigned i = 0; i < TCP_OOO_SLOTS; i++) {
			struct tcp_ooo *o = &c->ooo[i];
			if (!o->used || o->seq != c->rcv_nxt)
				continue;
			size_t room = TCP_RX_MAX - c->rx_len;
			if (o->len > room) {
				o->used = false;
				c->ooo_dropped++;
				continue;
			}
			memcpy(c->rx + c->rx_len, o->data, o->len);
			c->rx_len += o->len;
			c->rcv_nxt += (uint32_t)o->len;
			o->used = false;
			progress = true;
		}
	}
}

static void tcp_hold_ooo(struct tcp_conn *c, const struct tcp_pkt *p)
{
	if (p->payload_len > TCP_OOO_MAX) {
		c->ooo_dropped++;
		return;
	}
	for (unsigned i = 0; i < TCP_OOO_SLOTS; i++) {
		struct tcp_ooo *o = &c->ooo[i];
		if (o->used && o->seq == p->seq)
			return;                  /* already held */
	}
	for (unsigned i = 0; i < TCP_OOO_SLOTS; i++) {
		struct tcp_ooo *o = &c->ooo[i];
		if (o->used)
			continue;
		o->used = true;
		o->seq = p->seq;
		o->len = p->payload_len;
		memcpy(o->data, p->payload, p->payload_len);
		c->ooo_held++;
		return;
	}
	c->ooo_dropped++;                        /* no room: the peer will send it again */
}

uint8_t tcp_input(struct tcp_conn *c, const struct tcp_pkt *p, uint32_t now)
{
	if (!c || !p)
		return 0;
	c->recd++;
	if (p->flags & TCP_F_RST) {
		c->resets++;
		c->state = TCP_CLOSED;
		return 0;
	}
	switch (c->state) {
	case TCP_SYN_SENT:
		if ((p->flags & (TCP_F_SYN | TCP_F_ACK)) != (TCP_F_SYN | TCP_F_ACK))
			return 0;
		if (p->ack != c->iss + 1) {
			c->bad++;
			return 0;
		}
		c->irs = p->seq;
		c->rcv_nxt = p->seq + 1;
		c->snd_una = p->ack;
		c->snd_nxt = p->ack;
		c->snd_wnd = p->window;
		c->state = TCP_ESTABLISHED;
		return TCP_F_ACK;
	case TCP_ESTABLISHED:
	case TCP_CLOSE_WAIT:
	case TCP_FIN_WAIT:
	case TCP_LAST_ACK:
		break;
	case TCP_TIME_WAIT:
		if (p->flags & TCP_F_FIN)
			return TCP_F_ACK;        /* the peer retried its FIN: acknowledge again */
		return TCP_F_ACK;
	default:
		return 0;
	}
	if (p->flags & TCP_F_ACK) {
		if ((int32_t)(p->ack - c->snd_nxt) > 0) {
			c->bad++;                /* acknowledging what we never sent */
		} else if ((int32_t)(p->ack - c->snd_una) > 0) {
			uint32_t acked = p->ack - c->snd_una;
			if (acked >= c->tx_len) {
				c->tx_len = 0;
			} else {
				memmove(c->tx, c->tx + acked, c->tx_len - acked);
				c->tx_len -= acked;
			}
			c->snd_una = p->ack;
			c->retx_count = 0;
			c->retx_at = 0;
			c->snd_wnd = p->window;
			if (c->state == TCP_FIN_WAIT && c->tx_len == 0 && c->fin_sent) {
				c->state = TCP_CLOSED;
				c->closed_at = now;
			}
			if (c->state == TCP_LAST_ACK && c->fin_sent) {
				c->state = TCP_CLOSED;
				c->closed_at = now;
			}
		}
	}
	if (p->payload_len) {
		if (p->seq == c->rcv_nxt) {
			size_t room = TCP_RX_MAX - c->rx_len;
			size_t n = p->payload_len;
			if (n > room) {
				n = room;
				c->ooo_dropped++;     /* the window was closed: the peer sends again */
			}
			if (n) {
				memcpy(c->rx + c->rx_len, p->payload, n);
				c->rx_len += n;
				c->rcv_nxt += (uint32_t)n;
			}
			tcp_drain_ooo(c);
		} else if ((int32_t)(p->seq - c->rcv_nxt) > 0) {
			tcp_hold_ooo(c, p);          /* ahead of the gap */
		} else {
			c->bad++;                    /* a duplicate: acknowledge where we are */
		}
	}
	if (p->flags & TCP_F_FIN) {
		if (p->seq + p->payload_len == c->rcv_nxt) {
			c->rcv_nxt++;
			c->fin_received = true;
			if (c->fin_sent)
				c->state = TCP_TIME_WAIT;
			else
				c->state = TCP_CLOSE_WAIT;
		}
	}
	c->ack_due = true;
	return TCP_F_ACK;
}

bool tcp_send(struct tcp_conn *c, const uint8_t *data, size_t len)
{
	if (!c || !data)
		return false;
	size_t room = TCP_TX_MAX - c->tx_len;
	if (len > room)
		return false;
	memcpy(c->tx + c->tx_len, data, len);
	c->tx_len += len;
	return true;
}

size_t tcp_emit(struct tcp_conn *c, uint8_t *out, const uint8_t dmac[6], const uint8_t smac[6],
		uint32_t sip, uint32_t dip, uint8_t flags, uint16_t id)
{
	if (!c || !out)
		return 0;
	uint32_t seq = c->snd_nxt;
	size_t off = (size_t)(c->snd_nxt - c->snd_una);
	size_t plen = 0;
	const uint8_t *payload = 0;
	if ((flags & TCP_F_SYN) || (flags & TCP_F_FIN)) {
		seq = (flags & TCP_F_SYN) ? c->iss : c->snd_nxt;
	} else if (off < c->tx_len) {
		plen = c->tx_len - off;
		if (plen > TCP_MSS)
			plen = TCP_MSS;
		if (plen > c->snd_wnd && c->snd_wnd)
			plen = c->snd_wnd;       /* never send past the peer's window */
		payload = c->tx + off;
	}
	size_t n = tcp_build(out, dmac, smac, sip, dip, c->my_port, c->peer_port, seq, c->rcv_nxt,
			     flags, (uint16_t)(TCP_RX_MAX - c->rx_len), payload, plen, id);
	if (flags & TCP_F_SYN)
		c->snd_nxt = c->iss + 1;
	else if (flags & TCP_F_FIN) {
		c->snd_nxt = c->snd_nxt + 1;
		c->fin_sent = true;
	} else
		c->snd_nxt += (uint32_t)plen;
	if (plen && !c->retx_at)
		c->retx_at = 0;                  /* armed by the caller's tick, not here */
	c->sent++;
	c->ack_due = false;
	c->last_ack_sent = c->rcv_nxt;
	return n;
}

size_t tcp_emit_retx(struct tcp_conn *c, uint8_t *out, const uint8_t dmac[6],
		     const uint8_t smac[6], uint32_t sip, uint32_t dip, uint16_t id)
{
	if (!c || !out)
		return 0;
	size_t unacked = (size_t)(c->snd_nxt - c->snd_una);
	size_t plen = unacked < c->tx_len ? unacked : c->tx_len;
	if (plen > TCP_MSS)
		plen = TCP_MSS;
	uint8_t flags = TCP_F_ACK;
	if (plen == 0 && c->fin_sent)
		flags |= TCP_F_FIN;
	c->sent++;
	return tcp_build(out, dmac, smac, sip, dip, c->my_port, c->peer_port, c->snd_una, c->rcv_nxt,
			 flags, (uint16_t)(TCP_RX_MAX - c->rx_len), plen ? c->tx : 0, plen, id);
}

uint8_t tcp_tick(struct tcp_conn *c, uint32_t now)
{
	if (!c)
		return 0;
	if (c->state == TCP_TIME_WAIT && (uint32_t)(now - c->closed_at) >= TCP_TIME_WAIT_MS) {
		c->state = TCP_CLOSED;
		return 0;
	}
	size_t unacked = (size_t)(c->snd_nxt - c->snd_una);
	if (c->state == TCP_CLOSED || (unacked == 0 && !c->fin_sent))
		return 0;
	if (unacked == 0 && c->fin_sent && c->state == TCP_TIME_WAIT)
		return 0;
	if (!c->retx_at) {
		c->retx_at = now + TCP_RETX_MS;   /* the first timer starts when data goes out */
		return 0;
	}
	if ((int32_t)(now - c->retx_at) < 0)
		return 0;
	if (++c->retx_count > TCP_RETX_TRIES) {
		c->state = TCP_CLOSED;            /* the peer is gone; the caller reports it */
		return 0;
	}
	uint32_t backoff = TCP_RETX_MS << (c->retx_count - 1);
	c->retx_at = now + backoff;
	c->retransmits++;
	return TCP_F_ACK;
}

uint8_t tcp_close(struct tcp_conn *c)
{
	if (!c)
		return 0;
	if (c->state == TCP_ESTABLISHED || c->state == TCP_CLOSE_WAIT) {
		if (c->state == TCP_CLOSE_WAIT && c->fin_received)
			c->state = TCP_LAST_ACK;
		else
			c->state = TCP_FIN_WAIT;
		return TCP_F_FIN | TCP_F_ACK;
	}
	return 0;
}

size_t tcp_read(struct tcp_conn *c, uint8_t *out, size_t cap)
{
	if (!c || !out || cap == 0 || c->rx_len == 0)
		return 0;
	size_t n = c->rx_len < cap ? c->rx_len : cap;
	memcpy(out, c->rx, n);
	if (n < c->rx_len)
		memmove(c->rx, c->rx + n, c->rx_len - n);
	c->rx_len -= n;
	return n;
}
