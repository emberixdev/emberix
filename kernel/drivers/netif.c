/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "netif.h"

static void set_err(struct netif *n, const char *why)
{
	size_t i = 0;
	while (why[i] && i + 1 < sizeof n->last_error) {
		n->last_error[i] = why[i];
		i++;
	}
	n->last_error[i] = '\0';
}

void netif_init(struct netif *n, const struct net_link *l, const uint8_t mac[6])
{
	if (!n)
		return;
	memset(n, 0, sizeof(*n));
	n->link = l;
	if (mac)
		memcpy(n->mac, mac, 6);
	net_arp_reset(&n->arp);
	dhcp_reset(&n->dhcp, 0x5EED0001u);
	tcp_reset(&n->tcp, 0);
	n->id = 1;
}

uint32_t netif_now(struct netif *n)
{
	return n ? n->now : 0;
}

/* One step of the wait loops: the real clock when the caller gave one, otherwise one poll. */
static void netif_tick(struct netif *n)
{
	if (n->clock)
		n->now = n->clock();
	else
		n->now++;
}

/* Send one frame, counting what happened. */
static bool tx(struct netif *n, const uint8_t *f, size_t len)
{
	if (!n->link || !n->link->send)
		return false;
	if (!n->link->send(n->link->ctx, f, len)) {
		n->tx_failed++;
		return false;
	}
	n->tx_frames++;
	return true;
}


/* The MAC for ip, asking once and polling for the answer. False with last_error set when the
 * deadline passes, which is what a missing host on the wire looks like. */
static bool resolve_mac(struct netif *n, uint32_t ip, uint8_t mac[6], uint32_t wait_ms)
{
	if (net_arp_lookup(&n->arp, ip, mac, n->now))
		return true;
	uint8_t frame[NET_FRAME_MAX];
	const uint8_t nomac[6] = { 0, 0, 0, 0, 0, 0 };
	size_t an = net_build_arp(frame, false, n->mac, n->ip, nomac, ip);
	tx(n, frame, an);
	uint32_t until = n->now + wait_ms;
	while (n->now < until) {
		netif_poll(n);
		if (net_arp_lookup(&n->arp, ip, mac, n->now))
			return true;
		netif_tick(n);
	}
	set_err(n, "no ARP answer for the address");
	return false;
}

/* Who has to answer the ARP: the destination itself when it is on our subnet, and the router when
 * it is not. A card that ARPs for a host on the far side of the gateway waits forever - the gateway
 * is the only machine on the wire that can answer. */
static uint32_t next_hop(struct netif *n, uint32_t dst)
{
	if (n->have_ip && n->mask && (dst & n->mask) != (n->ip & n->mask))
		return n->router ? n->router : dst;
	return dst;
}

static void udp_send(struct netif *n, uint32_t dst, uint16_t sport, uint16_t dport,
		     const uint8_t *payload, size_t plen)
{
	uint8_t frame[NET_FRAME_MAX];
	uint8_t dmac[6];
	bool bcast = dst == 0xFFFFFFFFu;
	if (bcast) {
		memset(dmac, 0xFF, 6);
	} else if (!net_arp_lookup(&n->arp, next_hop(n, dst), dmac, n->now)) {
		set_err(n, "no ARP answer for the destination");
		return;
	}
	size_t len = net_build_udp(frame, dmac, n->mac, n->ip, dst, sport, dport, payload, plen,
				   (uint16_t)n->id++);
	tx(n, frame, len);
}

static void handle_udp(struct netif *n, const uint8_t *frame, size_t len)
{
	struct net_udp_pkt up;
	if (!net_parse_udp(frame, len, &up))
		return;
	if (up.dport == 1025 && n->dns_pending) {
		uint32_t ip = 0;
		const char *why = "not read";
		if (dns_parse_reply(up.payload, up.payload_len, n->dns_id, &ip, &why)) {
			n->dns_answer = ip;
			n->dns_ok = true;
			n->dns_pending = false;
		} else {
			n->dns_why = why;
		}
		return;
	}
	if (up.dport == 68 && n->dhcp.state != DHCP_BOUND) {
		if (dhcp_input(&n->dhcp, up.payload, up.payload_len, n->now) &&
		    n->dhcp.state == DHCP_BOUND) {
			n->ip = n->dhcp.lease.ip;
			n->mask = n->dhcp.lease.mask;
			n->router = n->dhcp.lease.router;
			n->dns = n->dhcp.lease.dns;
			n->have_ip = true;
		}
	}
}

void netif_poll(struct netif *n)
{
	if (!n || !n->link || !n->link->recv)
		return;
	uint8_t frame[NET_FRAME_MAX];
	for (;;) {
		size_t len = n->link->recv(n->link->ctx, frame, sizeof frame);
		if (len == 0)
			break;
		n->rx_frames++;
		uint16_t et = (uint16_t)((frame[12] << 8) | frame[13]);
		if (et == 0x0806) {
			struct net_pkt np;
			if (net_parse(frame, len, &np) && np.kind == NP_ARP_REPLY) {
				net_arp_learn(&n->arp, np.src_ip, np.src_mac, n->now);
				/* whatever was waiting for that address can go now */
				uint8_t held[NET_FRAME_MAX];
				size_t hn;
				while ((hn = net_arp_take(&n->arp, np.src_ip, held, sizeof held,
							  n->now)) > 0)
					tx(n, held, hn);
			}
			continue;
		}
		if (et == 0x0800) {
			struct net_ip_pkt ip;
			if (!net_parse_ip(frame, len, &ip)) {
				n->rx_dropped++;
				continue;
			}
			if (ip.proto == 17) {
				handle_udp(n, frame, len);
			} else if (ip.proto == 6) {
				struct tcp_pkt tp;
				if (!tcp_parse(frame, len, &tp)) {
					n->rx_dropped++;
					continue;
				}
				uint8_t flags = tcp_input(&n->tcp, &tp, n->now);
				if (flags) {
					uint8_t out[NET_FRAME_MAX];
					size_t on = tcp_emit(&n->tcp, out, n->mac, n->mac, n->ip,
							     n->tcp.peer_ip, flags,
							     (uint16_t)n->id++);
					if (on)
						tx(n, out, on);
				}
			} else {
				n->rx_dropped++;
			}
		}
	}
}

bool netif_dhcp(struct netif *n, uint32_t deadline_ms)
{
	if (!n)
		return false;
	uint8_t msg[DHCP_MSG_MAX];
	uint32_t sent = n->now;
	bool asked = false;
	while (n->now <= deadline_ms) {
		netif_poll(n);
		if (n->dhcp.state == DHCP_BOUND) {
			n->ip = n->dhcp.lease.ip;
			n->mask = n->dhcp.lease.mask;
			n->router = n->dhcp.lease.router;
			n->dns = n->dhcp.lease.dns;
			n->have_ip = true;
			return true;
		}
		if (!asked || (uint32_t)(n->now - sent) > 1000) {
			size_t len = dhcp_build(&n->dhcp, msg, sizeof msg, n->mac,
						n->dhcp.state == DHCP_REQUESTING, n->now);
			if (len) {
				udp_send(n, 0xFFFFFFFFu, 68, 67, msg, len);
				asked = true;
				sent = n->now;
			}
		}
		netif_tick(n);
	}
	set_err(n, "no DHCP lease before the deadline");
	return false;
}

bool netif_resolve(struct netif *n, const char *name, uint32_t deadline_ms, uint32_t *ip)
{
	if (!n || !name || !ip)
		return false;
	if (!n->dns) {
		set_err(n, "no DNS server in the lease");
		return false;
	}
	uint8_t q[DNS_MSG_MAX];
	uint16_t id = (uint16_t)(n->id++ & 0xFFFF);
	size_t qn = dns_build_query(q, sizeof q, id, name);
	if (!qn) {
		set_err(n, "that is not a name this resolver can ask for");
		return false;
	}
	uint32_t sent = n->now;
	unsigned tries = 0;
	uint8_t frame[NET_FRAME_MAX];
	uint8_t dmac[6];
	if (!net_arp_lookup(&n->arp, n->dns, dmac, n->now)) {
		/* ask for the resolver's address first, and wait for the answer */
		const uint8_t nomac[6] = { 0, 0, 0, 0, 0, 0 };
		size_t an = net_build_arp(frame, false, n->mac, n->ip, nomac, n->dns);
		tx(n, frame, an);
		uint32_t until = n->now + 200;
		while (n->now < until && !net_arp_lookup(&n->arp, n->dns, dmac, n->now)) {
			netif_poll(n);
			netif_tick(n);
		}
		if (!net_arp_lookup(&n->arp, n->dns, dmac, n->now)) {
			set_err(n, "no ARP answer from the DNS server");
			return false;
		}
	}
	n->dns_pending = true;
	n->dns_ok = false;
	n->dns_id = id;
	n->dns_why = "no answer";
	udp_send(n, n->dns, 1025, 53, q, qn);
	sent = n->now;
	tries = 1;
	while (n->now <= deadline_ms) {
		netif_poll(n);
		if (n->dns_ok) {
			*ip = n->dns_answer;
			return true;
		}
		if (tries < 2 && (uint32_t)(n->now - sent) > 2000) {
			udp_send(n, n->dns, 1025, 53, q, qn);
			sent = n->now;
			tries++;
		}
		netif_tick(n);
	}
	n->dns_pending = false;
	set_err(n, "no DNS answer before the deadline");
	return false;
}

bool netif_get(struct netif *n, uint32_t ip, const char *host, const char *path, http_sink sink,
	       void *ctx, uint32_t deadline_ms, size_t *body_bytes)
{
	if (!n || !host || !path || !sink)
		return false;
	struct http_resp hr;
	http_reset(&hr);
	n->http = hr;
	uint8_t dmac[6];
	if (!resolve_mac(n, next_hop(n, ip), dmac, 500))
		return false;
	uint32_t iss = 0x10000u + (n->id++ & 0xFFFF);
	tcp_connect(&n->tcp, ip, 80, 40000, iss);
	uint8_t out[NET_FRAME_MAX];
	size_t on = tcp_emit(&n->tcp, out, dmac, n->mac, n->ip, ip, TCP_F_SYN, (uint16_t)n->id++);
	if (!on || !tx(n, out, on)) {
		set_err(n, "the SYN could not be sent");
		return false;
	}
	uint8_t req[512];
	size_t rn = http_build_get(req, sizeof req, host, path);
	if (!rn) {
		set_err(n, "the request does not fit");
		return false;
	}
	bool sent_req = false;
	uint32_t last_retx = n->now;
	while (n->now <= deadline_ms) {
		netif_poll(n);
		n->http = hr;
		if (n->tcp.state == TCP_ESTABLISHED && !sent_req) {
			if (!tcp_send(&n->tcp, req, rn)) {
				set_err(n, "the request does not fit the send buffer");
				return false;
			}
			size_t sn = tcp_emit(&n->tcp, out, dmac, n->mac, n->ip, ip,
					     TCP_F_ACK | TCP_F_PSH, (uint16_t)n->id++);
			if (sn)
				tx(n, out, sn);
			sent_req = true;
		}
		if (n->tcp.state == TCP_ESTABLISHED || n->tcp.state == TCP_CLOSE_WAIT) {
			uint8_t buf[TCP_RX_MAX];
			size_t got;
			bool drained = false;
			while ((got = tcp_read(&n->tcp, buf, sizeof buf)) > 0) {
				if (!http_feed(&hr, buf, got, sink, ctx)) {
					set_err(n, hr.why);
					return false;
				}
				drained = true;
			}
			/* The receive buffer is empty again, so the window is open again - and the peer
			 * has to be told, or it sits at the window it last heard about and the transfer
			 * stops after the first bufferful. That is exactly what a download did. */
			if (drained) {
				size_t an = tcp_emit(&n->tcp, out, dmac, n->mac, n->ip, ip, TCP_F_ACK,
						     (uint16_t)n->id++);
				if (an)
					tx(n, out, an);
			}
			/* No content-length: the body ends when the peer closes, which is what
			 * CLOSE_WAIT with an empty receive buffer means. Close our side too, and the
			 * download is finished - waiting for the whole connection to reach CLOSED
			 * waits for a FIN nobody has been asked to send. */
			if (n->tcp.state == TCP_CLOSE_WAIT && n->tcp.rx_len == 0 &&
			    http_closed(&hr) && http_complete(&hr)) {
				uint8_t cf = tcp_close(&n->tcp);
				if (cf) {
					size_t cn = tcp_emit(&n->tcp, out, dmac, n->mac, n->ip, ip,
							     cf, (uint16_t)n->id++);
					if (cn)
						tx(n, out, cn);
				}
				if (body_bytes)
					*body_bytes = hr.body_bytes;
				return true;
			}
			if (http_complete(&hr)) {
				if (body_bytes)
					*body_bytes = hr.body_bytes;
				return true;
			}
		}
		uint8_t flags = tcp_tick(&n->tcp, n->now);
		if (flags) {
			size_t sn = tcp_emit_retx(&n->tcp, out, dmac, n->mac, n->ip, ip,
						  (uint16_t)n->id++);
			if (sn)
				tx(n, out, sn);
			last_retx = n->now;
		}
		(void)last_retx;
		if (n->tcp.state == TCP_CLOSED) {
			if (http_closed(&hr) && http_complete(&hr)) {
				if (body_bytes)
					*body_bytes = hr.body_bytes;
				return true;
			}
			set_err(n, "the connection closed before the body was complete");
			return false;
		}
		netif_tick(n);
	}
	set_err(n, "the download did not finish before the deadline");
	return false;
}
