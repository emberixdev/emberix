/* SPDX-License-Identifier: Apache-2.0 */
/* Ethernet/ARP/ICMP echo and PCM synthesis, against a simulated peer and independent oracles. */
#include <stdio.h>
#include <string.h>
#include "../kernel/drivers/netstack.h"
#include "../kernel/drivers/netip.h"
#include "../kernel/drivers/netdhcp.h"
#include "../kernel/drivers/netdns.h"
#include "../kernel/drivers/nettcp.h"
#include "../kernel/drivers/nethttp.h"
#include "../kernel/drivers/netif.h"
#include "../kernel/drivers/netwget.h"
#include "../kernel/lib/md5.h"
#include "../kernel/fs/vfs.h"
#include "../kernel/drivers/pcm.h"
#include "harness.h"

static const uint8_t MY[6] = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 };
static const uint8_t PEER[6] = { 0x52, 0x55, 0x0A, 0x00, 0x02, 0x02 };
#define MYIP 0x0A00020Fu
#define PEERIP 0x0A000202u

/* a simulated peer on the other end of the link; modes make it misbehave */
struct sim {
	uint8_t queue[4][NET_FRAME_MAX];
	size_t qlen[4];
	unsigned head, tail;
	int mode;           /* 0 good, 1 silent, 2 corrupt echo reply, 3 wrong id, 4 refuses send */
	unsigned sent;
};

static bool sim_send(void *c, const uint8_t *f, size_t n)
{
	struct sim *s = c;
	s->sent++;
	if (s->mode == 4)
		return false;
	if (s->mode == 1)
		return true;
	uint8_t out[NET_FRAME_MAX];
	size_t m = net_respond(PEER, PEERIP, f, n, out);
	if (!m)
		return true;
	struct net_pkt p;
	if (net_parse(out, m, &p) && p.kind == NP_ECHO_REPLY) {
		if (s->mode == 2)
			out[m - 1] ^= 0x40;                /* damage the payload: checksum must catch it */
		if (s->mode == 3)
			out[14 + 20 + 4] ^= 1;             /* id changes (checksum then wrong too) */
	}
	memcpy(s->queue[s->tail % 4], out, m);
	s->qlen[s->tail % 4] = m;
	s->tail++;
	return true;
}

static size_t sim_recv(void *c, uint8_t *buf, size_t cap)
{
	struct sim *s = c;
	if (s->head == s->tail)
		return 0;
	size_t n = s->qlen[s->head % 4];
	if (n > cap)
		n = cap;
	memcpy(buf, s->queue[s->head % 4], n);
	s->head++;
	return n;
}

/* the oracle: a Taylor series on the reduced angle, no libm */
static double tsin(double x)
{
	const double pi = 3.14159265358979323846;
	while (x > pi)
		x -= 2 * pi;
	while (x < -pi)
		x += 2 * pi;
	double term = x, sum = x;
	for (int k = 1; k < 12; k++) {
		term *= -x * x / ((2 * k) * (2 * k + 1));
		sum += term;
	}
	return sum;
}


/* the HTTP body sink: it appends what it is given, so the test can compare bytes */
static char g_body[4096];
static size_t g_body_len;
static bool body_sink(void *ctx, const uint8_t *d, size_t n)
{
	(void)ctx;
	if (g_body_len + n > sizeof g_body)
		return false;
	memcpy(g_body + g_body_len, d, n);
	g_body_len += n;
	return true;
}
static bool refusing_sink(void *ctx, const uint8_t *d, size_t n)
{
	(void)ctx; (void)d; (void)n;
	return false;
}


/* ---- a scripted server on the other end of the link, for the end-to-end download ---- */
#define SRV_SLOTS 16
static struct {
	uint8_t f[SRV_SLOTS][NET_FRAME_MAX];
	size_t len[SRV_SLOTS];
	unsigned head, tail;
} g_srvq;
static const uint8_t SRV_MAC[6] = { 2, 0, 0, 0, 0, 2 };
static const uint8_t CLI_MAC[6] = { 2, 0, 0, 0, 0, 1 };
static const uint32_t SRV_IP = 0x0A000202u, CLI_IP = 0x0A00020Fu;
static uint8_t g_served[512];
static size_t g_served_len = 200;
static unsigned g_served_sent;
static int g_status = 200;   /* what the scripted server answers with */
/* A body too big for one frame: the server sends it a window at a time, on the client's ACKs,
 * which is the only way to exercise a transfer long enough to move the window. */
static size_t g_stream_total;
static size_t g_stream_sent;
static unsigned g_stream_started;
static size_t g_stream_head;   /* the head occupies sequence space before the body */

static uint8_t stream_byte(size_t i)
{
	return (uint8_t)((i * 7 + 3) & 0xFF);
}

static void srv_push(const uint8_t *f, size_t n)
{
	if (g_srvq.tail - g_srvq.head >= SRV_SLOTS)
		return;
	memcpy(g_srvq.f[g_srvq.tail % SRV_SLOTS], f, n);
	g_srvq.len[g_srvq.tail % SRV_SLOTS] = n;
	g_srvq.tail++;
}

static void srv_dhcp(const uint8_t *q, unsigned type)
{
	uint8_t msg[DHCP_MSG_MAX], f[NET_FRAME_MAX];
	memset(msg, 0, DHCP_MSG_MIN);
	msg[0] = 2; msg[1] = 1; msg[2] = 6;
	msg[4] = q[4]; msg[5] = q[5]; msg[6] = q[6]; msg[7] = q[7];
	msg[16] = 10; msg[18] = 2; msg[19] = 15;         /* yiaddr 10.0.2.15 */
	msg[236] = 0x63; msg[237] = 0x82; msg[238] = 0x53; msg[239] = 0x63;
	size_t o = DHCP_MSG_MIN;
	msg[o++] = 53; msg[o++] = 1; msg[o++] = (uint8_t)type;
	msg[o++] = 54; msg[o++] = 4; msg[o++] = 10; msg[o++] = 0; msg[o++] = 2; msg[o++] = 2;
	if (type == 5) {
		msg[o++] = 1; msg[o++] = 4; msg[o++] = 255; msg[o++] = 255; msg[o++] = 255;
		msg[o++] = 0;
		msg[o++] = 3; msg[o++] = 4; msg[o++] = 10; msg[o++] = 0; msg[o++] = 2; msg[o++] = 2;
		msg[o++] = 6; msg[o++] = 4; msg[o++] = 10; msg[o++] = 0; msg[o++] = 2; msg[o++] = 2;
		msg[o++] = 51; msg[o++] = 4; msg[o++] = 0; msg[o++] = 0; msg[o++] = 0x0E;
		msg[o++] = 0x10;
	}
	msg[o++] = 255;
	size_t n = net_build_udp(f, CLI_MAC, SRV_MAC, SRV_IP, 0xFFFFFFFFu, 67, 68, msg, o, 900);
	srv_push(f, n);
}

static void srv_dns(const uint8_t *q, size_t qlen)
{
	uint8_t r[DNS_MSG_MAX], f[NET_FRAME_MAX];
	memcpy(r, q, qlen);
	r[2] = 0x81; r[3] = 0x80;
	r[6] = 0; r[7] = 1;
	size_t o = qlen;
	r[o++] = 0xC0; r[o++] = 12;
	r[o++] = 0; r[o++] = 1; r[o++] = 0; r[o++] = 1;
	r[o++] = 0; r[o++] = 0; r[o++] = 0; r[o++] = 60;
	r[o++] = 0; r[o++] = 4;
	r[o++] = 10; r[o++] = 0; r[o++] = 2; r[o++] = 2;
	size_t n = net_build_udp(f, CLI_MAC, SRV_MAC, SRV_IP, CLI_IP, 53, 1025, r, o, 901);
	srv_push(f, n);
}

static void srv_tcp(const struct tcp_pkt *p)
{
	uint8_t f[NET_FRAME_MAX];
	if (p->flags & TCP_F_SYN) {
		size_t n = tcp_build(f, CLI_MAC, SRV_MAC, SRV_IP, CLI_IP, 80, p->sport, 5000,
				     p->seq + 1, TCP_F_SYN | TCP_F_ACK, 4096, 0, 0, 902);
		srv_push(f, n);
		return;
	}
	if (g_stream_total && p->payload_len > 0 && !g_stream_started) {
		char head[96];
		const char *pre = "HTTP/1.0 200 OK\r\nContent-Length: ";
		size_t hl = 0;
		while (pre[hl]) {
			head[hl] = pre[hl];
			hl++;
		}
		char digits[12];
		int dn = 0;
		size_t v = g_stream_total;
		if (v == 0)
			digits[dn++] = '0';
		while (v) {
			digits[dn++] = (char)('0' + (v % 10));
			v /= 10;
		}
		while (dn)
			head[hl++] = digits[--dn];
		const char *post = "\r\nServer: sim\r\n\r\n";
		for (size_t i = 0; post[i]; i++)
			head[hl++] = post[i];
		size_t n = tcp_build(f, CLI_MAC, SRV_MAC, SRV_IP, CLI_IP, 80, p->sport, 5001, p->seq,
				     TCP_F_ACK | TCP_F_PSH, 4096, (const uint8_t *)head, hl, 905);
		srv_push(f, n);
		g_stream_head = hl;
		g_stream_started = 1;
		return;
	}
	if (g_stream_total && g_stream_started && p->payload_len == 0 &&
	    (p->flags & TCP_F_ACK) && g_stream_sent < g_stream_total) {
		uint8_t chunk[1024];
		size_t n = g_stream_total - g_stream_sent;
		size_t win = p->window;              /* never more than the client can hold */
		if (n > win)
			n = win;
		if (n > sizeof chunk)
			n = sizeof chunk;
		if (n == 0)
			return;
		for (size_t i = 0; i < n; i++)
			chunk[i] = stream_byte(g_stream_sent + i);
		size_t frame = tcp_build(f, CLI_MAC, SRV_MAC, SRV_IP, CLI_IP, 80, p->sport,
					 5001 + (uint32_t)(g_stream_head + g_stream_sent), p->seq,
					 TCP_F_ACK | TCP_F_PSH, 4096, chunk, n, 906);
		srv_push(f, frame);
		g_stream_sent += n;
		return;
	}
	if (p->payload_len > 0 && !g_served_sent) {
		uint8_t resp[1024];
		const char *head = g_status == 200
			? "HTTP/1.0 200 OK\r\nContent-Length: 200\r\nServer: sim\r\n\r\n"
			: "HTTP/1.0 404 Not Found\r\nContent-Length: 0\r\n\r\n";
		size_t hl = 0;
		while (head[hl])
			hl++;
		memcpy(resp, head, hl);
		size_t body = g_status == 200 ? g_served_len : 0;
		for (size_t i = 0; i < body; i++)
			resp[hl + i] = g_served[i];
		size_t total = hl + body;
		size_t first = total < 120 ? total : 120;
		size_t n = tcp_build(f, CLI_MAC, SRV_MAC, SRV_IP, CLI_IP, 80, p->sport, 5001, p->seq,
				     TCP_F_ACK | TCP_F_PSH, 4096, resp, first, 903);
		srv_push(f, n);
		if (total > first) {
			n = tcp_build(f, CLI_MAC, SRV_MAC, SRV_IP, CLI_IP, 80, p->sport,
				      5001 + (uint32_t)first, p->seq, TCP_F_ACK | TCP_F_PSH, 4096,
				      resp + first, total - first, 904);
			srv_push(f, n);
		}
		g_served_sent = 1;
	}
}

static bool srv_send(void *ctx, const uint8_t *f, size_t n)
{
	(void)ctx;
	struct net_pkt np;
	if (net_parse(f, n, &np) && np.kind == NP_ARP_REQUEST) {
		if (np.dst_ip == SRV_IP) {
			uint8_t r[NET_FRAME_MAX];
			size_t rn = net_build_arp(r, true, SRV_MAC, SRV_IP, np.src_mac, np.src_ip);
			srv_push(r, rn);
		}
		return true;
	}
	struct net_ip_pkt ip;
	if (!net_parse_ip(f, n, &ip))
		return true;
	if (ip.proto == 17) {
		struct net_udp_pkt up;
		if (!net_parse_udp(f, n, &up))
			return true;
		if (up.dport == 67) {
			unsigned type = 1;
			for (size_t i = DHCP_MSG_MIN; i + 2 < up.payload_len;) {
				if (up.payload[i] == 53)
					type = up.payload[i + 2] == 3 ? 5 : 2;
				if (up.payload[i] == 255)
					break;
				i += 2 + up.payload[i + 1];
			}
			srv_dhcp(up.payload, type);
		} else if (up.dport == 53) {
			srv_dns(up.payload, up.payload_len);
		}
		return true;
	}
	if (ip.proto == 6) {
		struct tcp_pkt tp;
		if (tcp_parse(f, n, &tp))
			srv_tcp(&tp);
	}
	return true;
}

static size_t srv_recv(void *ctx, uint8_t *buf, size_t cap)
{
	(void)ctx;
	if (g_srvq.head == g_srvq.tail)
		return 0;
	size_t n = g_srvq.len[g_srvq.head % SRV_SLOTS];
	if (n > cap)
		n = cap;
	memcpy(buf, g_srvq.f[g_srvq.head % SRV_SLOTS], n);
	g_srvq.head++;
	return n;
}

int main(void)
{
	/* the checksum against the RFC 1071 worked example */
	static const uint8_t rfc[8] = { 0x00, 0x01, 0xf2, 0x03, 0xf4, 0xf5, 0xf6, 0xf7 };
	CHECK(net_checksum(rfc, 8) == (uint16_t)~0xddf2);
	CHECK(net_checksum("\x01", 1) == 0xFEFF);

	/* an ARP request has the exact bytes a capture of one has */
	uint8_t f[NET_FRAME_MAX];
	static const uint8_t zero[6] = { 0 };
	size_t n = net_build_arp(f, false, MY, MYIP, zero, PEERIP);
	static const uint8_t want_arp[42] = {
		0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x52, 0x54, 0x00, 0x12, 0x34, 0x56, 0x08, 0x06,
		0x00, 0x01, 0x08, 0x00, 0x06, 0x04, 0x00, 0x01, 0x52, 0x54, 0x00, 0x12, 0x34, 0x56,
		0x0a, 0x00, 0x02, 0x0f, 0, 0, 0, 0, 0, 0, 0x0a, 0x00, 0x02, 0x02 };
	CHECK(n == 42 && !memcmp(f, want_arp, 42));
	struct net_pkt p;
	CHECK(net_parse(f, n, &p) && p.kind == NP_ARP_REQUEST && p.src_ip == MYIP && p.dst_ip == PEERIP);
	CHECK(!net_parse(f, 41, &p));                      /* truncated */

	/* an echo round trips through build/parse; damage anywhere is refused */
	static const uint8_t pay[5] = { 'h', 'e', 'l', 'l', 'o' };
	n = net_build_echo(f, false, MY, PEER, MYIP, PEERIP, 7, 9, pay, 5);
	CHECK(n == 14 + 20 + 8 + 5);
	CHECK(net_parse(f, n, &p) && p.kind == NP_ECHO_REQUEST && p.id == 7 && p.seq == 9);
	CHECK(p.payload_len == 5 && !memcmp(p.payload, pay, 5));
	CHECK(net_checksum(f + 14, 20) == 0);
	for (size_t i = 14; i < n; i++) {
		uint8_t save = f[i];
		f[i] ^= 0x01;
		bool ok = net_parse(f, n, &p);
		/* flipping TTL (8) is covered by the IP checksum too; every byte is covered */
		CHECK(!ok);
		f[i] = save;
	}
	CHECK(net_parse(f, n, &p));
	/* a peer answers for its address only */
	uint8_t out[NET_FRAME_MAX];
	CHECK(net_respond(PEER, PEERIP + 1, f, n, out) == 0);
	CHECK(net_respond(PEER, PEERIP, f, n, out) == n);

	/* ping against the simulated peer */
	struct sim s;
	struct net_link l = { sim_send, sim_recv, &s };
	struct net_ping_result r;
	memset(&s, 0, sizeof(s));
	CHECK(net_ping(&l, MY, MYIP, PEERIP, 4, &r));
	CHECK(r.ok && r.arp_ok && r.polls == 2 && s.sent == 2);
	memset(&s, 0, sizeof(s));
	s.mode = 1;
	CHECK(!net_ping(&l, MY, MYIP, PEERIP, 4, &r));
	CHECK(!r.arp_ok && r.polls == 4 && strstr(r.why, "no ARP reply"));
	memset(&s, 0, sizeof(s));
	CHECK(!net_ping(&l, MY, MYIP, PEERIP + 5, 4, &r));        /* nobody owns that address */
	CHECK(!r.arp_ok);
	memset(&s, 0, sizeof(s));
	s.mode = 2;
	CHECK(!net_ping(&l, MY, MYIP, PEERIP, 4, &r));
	CHECK(r.arp_ok && strstr(r.why, "echo got no reply"));
	memset(&s, 0, sizeof(s));
	s.mode = 3;
	CHECK(!net_ping(&l, MY, MYIP, PEERIP, 4, &r));
	memset(&s, 0, sizeof(s));
	s.mode = 4;
	CHECK(!net_ping(&l, MY, MYIP, PEERIP, 4, &r) && strstr(r.why, "refused"));

	/* PCM: a 440 Hz sine at 8000 Hz for one second */
	static int16_t pcm[8000];
	pcm_sine(pcm, 8000, 8000, 440, 20000);
	int peak;
	unsigned rz;
	pcm_stats(pcm, 8000, &peak, &rz);
	CHECK(peak <= 20000 && peak >= 19900);
	CHECK(rz >= 438 && rz <= 441);                          /* 440 cycles */
	CHECK(pcm[0] == 0);
	/* against libm as an oracle, within the 256-step table's error */
	int worst = 0;
	for (int i = 0; i < 8000; i++) {
		double ph = 2.0 * 3.14159265358979 * 440.0 * i / 8000.0;
		int ex = (int)(tsin(ph) * 20000.0);
		int d = pcm[i] - ex;
		if (d < 0)
			d = -d;
		if (d > worst)
			worst = d;
	}
	CHECK(worst < 700);
	pcm_sine(pcm, 100, 8000, 1000, 99999);                  /* amplitude is clamped */
	pcm_stats(pcm, 100, &peak, &rz);
	CHECK(peak <= 32767);
	pcm_sine(pcm, 100, 0, 1000, 1000);                      /* a zero rate is silence, not a crash */
	pcm_stats(pcm, 100, &peak, &rz);
	CHECK(peak == 0);

	/* ---- the ARP cache, IPv4 and UDP ---- */
	{
		struct net_arp_cache ac;
		struct net_ip_pkt ip;
		struct net_udp_pkt up;
		uint8_t mac[6], f[NET_FRAME_MAX], g[NET_FRAME_MAX], bad[NET_FRAME_MAX];
		const uint8_t m1[6] = { 2, 0, 0, 0, 0, 1 };
		const uint32_t me = 0x0A00020Fu, peer = 0x0A000202u;

		net_arp_reset(&ac);
		CHECK(!net_arp_lookup(&ac, peer, mac, 0));
		net_arp_learn(&ac, peer, m1, 1000);
		CHECK(net_arp_lookup(&ac, peer, mac, 2000));
		CHECK(memcmp(mac, m1, 6) == 0);
		/* an entry older than the TTL is stale and says so rather than being handed out */
		CHECK(!net_arp_lookup(&ac, peer, mac, 1000 + NET_ARP_TTL_MS));

		size_t n1 = net_build_ip(g, m1, m1, 1, me, peer, 64, 7, (const uint8_t *)"abc", 3);
		CHECK(n1 == 14 + 20 + 3);
		/* held frames come back oldest first, and a full queue refuses instead of dropping */
		CHECK(net_arp_hold(&ac, 0x0A000203u, g, n1, 0));
		CHECK(net_arp_hold(&ac, 0x0A000203u, g, n1, 0));
		CHECK(net_arp_take(&ac, 0x0A000203u, f, sizeof f, 0) == n1);
		CHECK(memcmp(f, g, n1) == 0);
		CHECK(net_arp_take(&ac, 0x0A000203u, f, sizeof f, 0) == n1);
		CHECK(net_arp_take(&ac, 0x0A000203u, f, sizeof f, 0) == 0);
		for (int i = 0; i < NET_ARP_PENDING; i++)
			CHECK(net_arp_hold(&ac, 0x0A000204u, g, n1, 0));
		CHECK(!net_arp_hold(&ac, 0x0A000204u, g, n1, 0));
		CHECK(ac.refused == 1);
		net_arp_drop(&ac, 0x0A000204u);
		CHECK(net_arp_take(&ac, 0x0A000204u, f, sizeof f, 0) == 0);
		net_arp_learn(&ac, 0x0A000205u, m1, 0);
		CHECK(net_arp_age(&ac, NET_ARP_TTL_MS) >= 1);
		CHECK(!net_arp_lookup(&ac, 0x0A000205u, mac, NET_ARP_TTL_MS));

		/* IPv4: build, checksum, parse, and every way a frame can be wrong */
		size_t n = net_build_ip(g, m1, m1, 17, me, peer, 64, 42, (const uint8_t *)"hello", 5);
		CHECK(n == 14 + 20 + 5);
		CHECK(net_parse_ip(g, n, &ip));
		CHECK(ip.src_ip == me && ip.dst_ip == peer);
		CHECK(ip.proto == 17 && ip.id == 42 && ip.payload_len == 5 && !ip.more_fragments);
		CHECK(memcmp(ip.payload, "hello", 5) == 0);
		memcpy(bad, g, n);
		bad[14 + 10] ^= 0xFF;
		CHECK(!net_parse_ip(bad, n, &ip));
		CHECK(!net_parse_ip(g, n - 3, &ip));
		memcpy(bad, g, n);
		bad[14] = 0x46;                      /* options: refused, not guessed at */
		CHECK(!net_parse_ip(bad, n, &ip));
		memcpy(bad, g, n);
		bad[14 + 6] = 0x20;                  /* more fragments */
		bad[14 + 10] = 0;
		bad[14 + 11] = 0;
		uint16_t hc = net_checksum(bad + 14, 20);
		bad[14 + 10] = (uint8_t)(hc >> 8);
		bad[14 + 11] = (uint8_t)hc;
		CHECK(net_parse_ip(bad, n, &ip) && ip.more_fragments);

		/* UDP: the pseudo-header checksum, odd lengths, the zero-checksum case */
		size_t u = net_build_udp(g, m1, m1, me, peer, 1234, 53, (const uint8_t *)"query", 5, 9);
		CHECK(net_parse_udp(g, u, &up));
		CHECK(up.sport == 1234 && up.dport == 53 && up.payload_len == 5);
		CHECK(memcmp(up.payload, "query", 5) == 0);
		memcpy(bad, g, u);
		bad[14 + 20 + 6] ^= 0xFF;
		CHECK(!net_parse_udp(bad, u, &up));
		size_t u2 = net_build_udp(g, m1, m1, me, peer, 1, 2, (const uint8_t *)"abc", 3, 10);
		CHECK(net_parse_udp(g, u2, &up) && up.payload_len == 3);
		memcpy(bad, g, u2);
		bad[14 + 20 + 6] = 0;                /* a sender that did not compute it */
		bad[14 + 20 + 7] = 0;
		CHECK(net_parse_udp(bad, u2, &up));
		CHECK(!net_parse_udp(g, u2 - 2, &up));
	}

	/* ---- the DHCP client: discover, offer, request, ack, nak ---- */
	{
		struct dhcp_client dc;
		uint8_t mac[6] = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 };
		uint8_t msg[DHCP_MSG_MAX], srv[DHCP_MSG_MAX];
		const uint32_t xid = 0x1234ABCDu;

		dhcp_reset(&dc, xid);
		CHECK(dc.state == DHCP_INIT);
		size_t n = dhcp_build(&dc, msg, sizeof msg, mac, false, 1000);
		CHECK(n > DHCP_MSG_MIN && n <= DHCP_MSG_MAX);
		CHECK(msg[0] == 1 && msg[2] == 6);
		CHECK(msg[236] == 0x63 && msg[237] == 0x82 && msg[238] == 0x53 && msg[239] == 0x63);
		CHECK(memcmp(msg + 28, mac, 6) == 0);
		CHECK(msg[240] == 53 && msg[242] == 1);          /* DISCOVER */
		CHECK(msg[n - 1] == 255);
		CHECK(dc.state == DHCP_SELECTING && dc.discovers == 1);

		/* a canned OFFER from the server: the address it hands out and who it is */
		memset(srv, 0, sizeof srv);
		srv[0] = 2;
		srv[1] = 1;
		srv[2] = 6;
		srv[4] = (uint8_t)(xid >> 24);
		srv[5] = (uint8_t)(xid >> 16);
		srv[6] = (uint8_t)(xid >> 8);
		srv[7] = (uint8_t)xid;
		srv[16] = 10;
		srv[17] = 0;
		srv[18] = 2;
		srv[19] = 15;                                    /* yiaddr 10.0.2.15 */
		srv[236] = 0x63;
		srv[237] = 0x82;
		srv[238] = 0x53;
		srv[239] = 0x63;
		size_t so = DHCP_MSG_MIN;
		srv[so++] = 53; srv[so++] = 1; srv[so++] = 2;    /* OFFER */
		srv[so++] = 54; srv[so++] = 4; srv[so++] = 10; srv[so++] = 0; srv[so++] = 2; srv[so++] = 2;
		srv[so++] = 255;
		CHECK(dhcp_input(&dc, srv, so, 1100));
		CHECK(dc.state == DHCP_REQUESTING && dc.offers == 1);
		CHECK(dc.offered_ip == 0x0A00020Fu && dc.offered_server == 0x0A000202u);

		/* the REQUEST carries the address and the server it took the offer from */
		n = dhcp_build(&dc, msg, sizeof msg, mac, true, 1200);
		CHECK(msg[242] == 3);
		int saw50 = 0, saw54 = 0;
		for (size_t i = DHCP_MSG_MIN; i + 2 < n;) {
			uint8_t opt = msg[i], olen = msg[i + 1];
			if (opt == 255)
				break;
			if (opt == 50 && olen == 4)
				saw50 = msg[i + 2] == 10 && msg[i + 5] == 15;
			if (opt == 54 && olen == 4)
				saw54 = msg[i + 2] == 10 && msg[i + 5] == 2;
			i += 2 + olen;
		}
		CHECK(saw50 && saw54);
		CHECK(dc.state == DHCP_REQUESTING && dc.requests == 1);

		/* the ACK: the lease, with renewal at half of it */
		so = DHCP_MSG_MIN;
		srv[242 - 2] = 0;
		memset(srv + DHCP_MSG_MIN, 0, sizeof srv - DHCP_MSG_MIN);
		srv[so++] = 53; srv[so++] = 1; srv[so++] = 5;    /* ACK */
		srv[so++] = 1; srv[so++] = 4; srv[so++] = 255; srv[so++] = 255; srv[so++] = 255; srv[so++] = 0;
		srv[so++] = 3; srv[so++] = 4; srv[so++] = 10; srv[so++] = 0; srv[so++] = 2; srv[so++] = 2;
		srv[so++] = 6; srv[so++] = 4; srv[so++] = 10; srv[so++] = 0; srv[so++] = 2; srv[so++] = 3;
		srv[so++] = 51; srv[so++] = 4; srv[so++] = 0; srv[so++] = 0; srv[so++] = 0x0E; srv[so++] = 0x10;
		srv[so++] = 255;
		CHECK(dhcp_input(&dc, srv, so, 5000));
		CHECK(dc.state == DHCP_BOUND && dc.lease.valid);
		CHECK(dc.lease.ip == 0x0A00020Fu);
		CHECK(dc.lease.mask == 0xFFFFFF00u);
		CHECK(dc.lease.router == 0x0A000202u);
		CHECK(dc.lease.dns == 0x0A000203u);
		CHECK(dc.lease.lease_ms == 3600000u);
		CHECK(dc.lease.renew_at == 5000 + 1800000u);
		CHECK(!dhcp_renew_due(&dc, 5000));
		CHECK(dhcp_renew_due(&dc, 5000 + 1800000u));

		/* a NAK sends it back to the start, with no lease */
		memset(srv + DHCP_MSG_MIN, 0, sizeof srv - DHCP_MSG_MIN);
		srv[DHCP_MSG_MIN] = 53;
		srv[DHCP_MSG_MIN + 1] = 1;
		srv[DHCP_MSG_MIN + 2] = 6;
		srv[DHCP_MSG_MIN + 3] = 255;
		CHECK(dhcp_input(&dc, srv, DHCP_MSG_MIN + 4, 6000));
		CHECK(dc.state == DHCP_INIT && !dc.lease.valid && dc.naks == 1);

		/* and the ways a datagram is not ours */
		srv[4] ^= 0xFF;                                  /* someone else's transaction */
		CHECK(!dhcp_input(&dc, srv, DHCP_MSG_MIN + 4, 7000));
		CHECK(dc.ignored == 1);
		srv[4] ^= 0xFF;
		CHECK(!dhcp_input(&dc, srv, 100, 7000));          /* short */
		CHECK(dc.malformed == 1);
		srv[DHCP_MSG_MIN + 1] = 200;                     /* an option longer than the datagram */
		CHECK(!dhcp_input(&dc, srv, DHCP_MSG_MIN + 4, 7000));
		CHECK(dc.malformed == 2);
	}

	/* ---- the DNS codec: a query out, an A record back, and the replies that must be refused ---- */
	{
		uint8_t q[DNS_MSG_MAX], r[DNS_MSG_MAX];
		uint32_t ip = 0;
		const char *why = 0;
		const uint16_t id = 0x4A2Bu;

		size_t qn = dns_build_query(q, sizeof q, id, "example.com");
		CHECK(qn == 12 + 1 + 7 + 1 + 3 + 1 + 4);
		CHECK(q[0] == 0x4A && q[1] == 0x2B);
		CHECK(q[2] == 0x01 && q[3] == 0x00);            /* a query, recursion wanted */
		CHECK(q[4] == 0 && q[5] == 1);                   /* one question */
		CHECK(q[12] == 7 && memcmp(q + 13, "example", 7) == 0);
		CHECK(q[20] == 3 && memcmp(q + 21, "com", 3) == 0);
		CHECK(q[24] == 0 && q[25] == 0 && q[26] == 1);   /* root, then QTYPE A */
		/* names that are not names */
		CHECK(dns_build_query(q, sizeof q, id, "") == 0);
		CHECK(dns_build_query(q, sizeof q, id, "a..b") == 0);
		CHECK(dns_build_query(q, sizeof q, id,
				      "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa.com") == 0);

		/* a canned reply: one question, one A answer named by a compression pointer */
		memset(r, 0, sizeof r);
		r[0] = 0x4A;
		r[1] = 0x2B;
		r[2] = 0x81;
		r[3] = 0x80;
		r[5] = 1;
		r[7] = 1;
		size_t o = 12;
		r[o++] = 7; memcpy(r + o, "example", 7); o += 7;
		r[o++] = 3; memcpy(r + o, "com", 3); o += 3;
		r[o++] = 0;
		r[o++] = 0; r[o++] = 1;
		r[o++] = 0; r[o++] = 1;
		r[o++] = 0xC0; r[o++] = 12;                      /* the name, by pointer */
		r[o++] = 0; r[o++] = 1;                          /* TYPE A */
		r[o++] = 0; r[o++] = 1;                          /* CLASS IN */
		r[o++] = 0; r[o++] = 0; r[o++] = 0; r[o++] = 60;
		r[o++] = 0; r[o++] = 4;
		r[o++] = 93; r[o++] = 184; r[o++] = 216; r[o++] = 34;
		CHECK(dns_parse_reply(r, o, id, &ip, &why));
		CHECK(ip == 0x5DB8D822u);
		CHECK(why && why[0] == 'o');                     /* "ok" */

		/* a CNAME first, then the A record that matters */
		{
			uint8_t c[DNS_MSG_MAX];
			memcpy(c, r, 12);
			c[7] = 2;                                /* two answers */
			size_t p = 12;
			c[p++] = 7; memcpy(c + p, "example", 7); p += 7;
			c[p++] = 3; memcpy(c + p, "com", 3); p += 3;
			c[p++] = 0;
			c[p++] = 0; c[p++] = 1; c[p++] = 0; c[p++] = 1;
			/* answer 1: a CNAME pointing at the same name */
			c[p++] = 0xC0; c[p++] = 12;
			c[p++] = 0; c[p++] = 5; c[p++] = 0; c[p++] = 1;
			c[p++] = 0; c[p++] = 0; c[p++] = 0; c[p++] = 60;
			c[p++] = 0; c[p++] = 2; c[p++] = 0xC0; c[p++] = 12;
			/* answer 2: the A record */
			c[p++] = 0xC0; c[p++] = 12;
			c[p++] = 0; c[p++] = 1; c[p++] = 0; c[p++] = 1;
			c[p++] = 0; c[p++] = 0; c[p++] = 0; c[p++] = 60;
			c[p++] = 0; c[p++] = 4; c[p++] = 10; c[p++] = 0; c[p++] = 2; c[p++] = 3;
			uint32_t got = 0;
			CHECK(dns_parse_reply(c, p, id, &got, &why));
			CHECK(got == 0x0A000203u);
		}

		/* the replies that must be refused, each for its own reason */
		{
			uint8_t b[DNS_MSG_MAX];
			uint32_t got = 0;
			memcpy(b, r, o);
			CHECK(!dns_parse_reply(b, o, (uint16_t)(id + 1), &got, &why));
			memcpy(b, r, o);
			b[3] = 0x83;                             /* rcode 3: no such name */
			CHECK(!dns_parse_reply(b, o, id, &got, &why));
			memcpy(b, r, o);
			b[6] = 0; b[7] = 0;                      /* no answers */
			CHECK(!dns_parse_reply(b, o, id, &got, &why));
			memcpy(b, r, o);
			b[2] = 0x01;                             /* a query, not a reply */
			CHECK(!dns_parse_reply(b, o, id, &got, &why));
			CHECK(!dns_parse_reply(r, o - 2, id, &got, &why));   /* truncated mid-record */
			memcpy(b, r, o);
			b[12] = 0xC0;                            /* a name that points at itself */
			b[13] = 12;
			CHECK(!dns_parse_reply(b, o, id, &got, &why));
			memcpy(b, r, o);
			b[o - 6] = 0; b[o - 5] = 8;              /* rdlength past the end */
			CHECK(!dns_parse_reply(b, o, id, &got, &why));
		}
	}

	/* ---- TCP against a scripted peer: handshake, data, a dropped segment, a gap, a close ---- */
	{
		struct tcp_conn tc;
		struct tcp_pkt p;
		uint8_t f[NET_FRAME_MAX], bad[NET_FRAME_MAX], data[3000];
		const uint8_t mac[6] = { 2, 0, 0, 0, 0, 1 };
		const uint32_t me = 0x0A00020Fu, peer = 0x0A000202u;
		for (int i = 0; i < 3000; i++)
			data[i] = (uint8_t)i;

		tcp_reset(&tc, 40000);
		tcp_connect(&tc, peer, 80, 40000, 1000);
		CHECK(tc.state == TCP_SYN_SENT);
		size_t n = tcp_emit(&tc, f, mac, mac, me, peer, TCP_F_SYN, 1);
		CHECK(tcp_parse(f, n, &p));
		CHECK(p.flags == TCP_F_SYN && p.seq == 1000);
		CHECK(p.sport == 40000 && p.dport == 80 && p.payload_len == 0);
		CHECK(tc.snd_nxt == 1001);

		/* the SYN-ACK, and the connection is up */
		size_t m = tcp_build(f, mac, mac, peer, me, 80, 40000, 5000, 1001,
				     TCP_F_SYN | TCP_F_ACK, 4096, 0, 0, 2);
		CHECK(tcp_parse(f, m, &p));
		CHECK(tcp_input(&tc, &p, 10) == TCP_F_ACK);
		CHECK(tc.state == TCP_ESTABLISHED);
		CHECK(tc.rcv_nxt == 5001 && tc.snd_una == 1001 && tc.snd_nxt == 1001);

		/* 3000 bytes go out as whole segments, and the sequence number advances by exactly
		 * what was put on the wire */
		CHECK(tcp_send(&tc, data, 3000));
		CHECK(!tcp_send(&tc, data, TCP_TX_MAX));          /* no room: refused, not truncated */
		n = tcp_emit(&tc, f, mac, mac, me, peer, TCP_F_ACK | TCP_F_PSH, 3);
		CHECK(tcp_parse(f, n, &p));
		CHECK(p.payload_len == TCP_MSS && p.seq == 1001);
		CHECK(memcmp(p.payload, data, TCP_MSS) == 0);
		CHECK(tcp_emit(&tc, f, mac, mac, me, peer, TCP_F_ACK | TCP_F_PSH, 4) > 0);
		CHECK(tc.snd_nxt == 1001 + 2800);

		/* the peer acknowledges the first segment: the buffer drops what is safe */
		m = tcp_build(f, mac, mac, peer, me, 80, 40000, 5001, 1001 + TCP_MSS, TCP_F_ACK, 4096, 0,
			      0, 5);
		CHECK(tcp_parse(f, m, &p));
		tcp_input(&tc, &p, 20);
		CHECK(tc.tx_len == 3000 - TCP_MSS && tc.snd_una == 1001 + TCP_MSS);

		/* nothing is due before the timer, and one retransmit is due after it */
		CHECK(tcp_tick(&tc, 100) == 0);
		CHECK(tcp_tick(&tc, 100 + TCP_RETX_MS) == TCP_F_ACK);
		CHECK(tc.retransmits == 1);
		n = tcp_emit_retx(&tc, f, mac, mac, me, peer, 6);
		CHECK(tcp_parse(f, n, &p));
		CHECK(p.seq == tc.snd_una && p.payload_len == TCP_MSS);

		/* data that arrives ahead of the gap is held, then delivered in order when it fills */
		uint32_t rn = tc.rcv_nxt;
		m = tcp_build(f, mac, mac, peer, me, 80, 40000, rn + 100, 3801, TCP_F_ACK | TCP_F_PSH,
			      4096, (const uint8_t *)"later", 5, 7);
		CHECK(tcp_parse(f, m, &p));
		tcp_input(&tc, &p, 30);
		CHECK(tc.ooo_held == 1 && tc.rx_len == 0 && tc.rcv_nxt == rn);
		uint8_t gap[100];
		memset(gap, 'g', sizeof gap);
		m = tcp_build(f, mac, mac, peer, me, 80, 40000, rn, 3801, TCP_F_ACK | TCP_F_PSH, 4096,
			      gap, sizeof gap, 8);
		CHECK(tcp_parse(f, m, &p));
		tcp_input(&tc, &p, 40);
		CHECK(tc.rx_len == 105 && tc.rcv_nxt == rn + 105);
		{
			uint8_t out[128];
			size_t got = tcp_read(&tc, out, sizeof out);
			CHECK(got == 105);
			CHECK(memcmp(out, gap, sizeof gap) == 0);
			CHECK(memcmp(out + sizeof gap, "later", 5) == 0);
			CHECK(tc.rx_len == 0);
		}

		/* the peer closes, we close, and the last acknowledgement ends it */
		m = tcp_build(f, mac, mac, peer, me, 80, 40000, tc.rcv_nxt, 3801, TCP_F_FIN | TCP_F_ACK,
			      4096, 0, 0, 9);
		CHECK(tcp_parse(f, m, &p));
		CHECK(tcp_input(&tc, &p, 50) == TCP_F_ACK);
		CHECK(tc.state == TCP_CLOSE_WAIT && tc.fin_received);
		CHECK(tcp_close(&tc) == (TCP_F_FIN | TCP_F_ACK));
		CHECK(tc.state == TCP_LAST_ACK);
		n = tcp_emit(&tc, f, mac, mac, me, peer, TCP_F_FIN | TCP_F_ACK, 10);
		CHECK(tcp_parse(f, n, &p) && (p.flags & TCP_F_FIN));
		m = tcp_build(f, mac, mac, peer, me, 80, 40000, tc.rcv_nxt, tc.snd_nxt, TCP_F_ACK, 4096, 0,
			      0, 11);
		CHECK(tcp_parse(f, m, &p));
		tcp_input(&tc, &p, 60);
		CHECK(tc.state == TCP_CLOSED);

		/* damaged segments never reach the state machine */
		m = tcp_build(f, mac, mac, peer, me, 80, 40000, 5001, 1001, TCP_F_ACK, 4096, 0, 0, 12);
		memcpy(bad, f, m);
		bad[14 + 20 + 16] ^= 0xFF;                        /* the checksum */
		CHECK(!tcp_parse(bad, m, &p));
		CHECK(!tcp_parse(f, m - 6, &p));                  /* truncated */
		{
			uint8_t h[NET_FRAME_MAX];
			size_t hn = tcp_build(h, mac, mac, peer, me, 80, 40000, 5001, 1001, TCP_F_ACK,
					      4096, 0, 0, 13);
			h[14 + 20 + 12] = 0x30;                   /* data offset 3: header too short */
			h[14 + 20 + 16] = 0;
			h[14 + 20 + 17] = 0;                      /* no checksum: accepted as absent */
			CHECK(!tcp_parse(h, hn, &p));
		}
	}

	/* ---- HTTP/1.0: the request, and a response parsed as it arrives ---- */
	{
		struct http_resp hr;
		uint8_t req[512];

		size_t rn = http_build_get(req, sizeof req, "example.com", "/probe.bin");
		CHECK(rn > 30);
		CHECK(memcmp(req, "GET /probe.bin HTTP/1.0\r\n", 23) == 0);
		CHECK(memcmp(req + rn - 4, "\r\n\r\n", 4) == 0);
		CHECK(!http_build_get(req, 8, "example.com", "/"));

		/* a whole response in one go */
		http_reset(&hr);
		g_body_len = 0;
		const char *ok = "HTTP/1.0 200 OK\r\nContent-Length: 5\r\n\r\nhello";
		CHECK(http_feed(&hr, (const uint8_t *)ok, strlen(ok), body_sink, 0));
		CHECK(http_complete(&hr) && hr.status == 200 && hr.body_bytes == 5);
		CHECK(g_body_len == 5 && memcmp(g_body, "hello", 5) == 0);

		/* the same response split in the middle of the header, then the body in two parts */
		http_reset(&hr);
		g_body_len = 0;
		const char *h1 = "HTTP/1.0 200 OK\r\nContent-Le";
		const char *h2 = "ngth: 6\r\n\r\nabc";
		const char *h3 = "def";
		CHECK(http_feed(&hr, (const uint8_t *)h1, strlen(h1), body_sink, 0));
		CHECK(hr.state == HTTP_HEADERS);
		CHECK(http_feed(&hr, (const uint8_t *)h2, strlen(h2), body_sink, 0));
		CHECK(http_feed(&hr, (const uint8_t *)h3, strlen(h3), body_sink, 0));
		CHECK(http_complete(&hr) && g_body_len == 6 && memcmp(g_body, "abcdef", 6) == 0);

		/* more body than the header promised: the promised length wins */
		http_reset(&hr);
		g_body_len = 0;
		const char *longer = "HTTP/1.0 200 OK\r\nContent-Length: 3\r\n\r\nabcdefgh";
		CHECK(http_feed(&hr, (const uint8_t *)longer, strlen(longer), body_sink, 0));
		CHECK(http_complete(&hr) && g_body_len == 3 && memcmp(g_body, "abc", 3) == 0);

		/* no content-length: the body is whatever arrives before the close */
		http_reset(&hr);
		g_body_len = 0;
		const char *nolen = "HTTP/1.0 200 OK\r\nServer: x\r\n\r\nbytes";
		CHECK(http_feed(&hr, (const uint8_t *)nolen, strlen(nolen), body_sink, 0));
		CHECK(hr.state == HTTP_BODY && !http_complete(&hr));
		CHECK(http_closed(&hr) && http_complete(&hr) && g_body_len == 5);

		/* and the responses that must be refused, each naming its reason */
		http_reset(&hr);
		const char *nf = "HTTP/1.0 404 Not Found\r\nContent-Length: 0\r\n\r\n";
		CHECK(!http_feed(&hr, (const uint8_t *)nf, strlen(nf), body_sink, 0));
		CHECK(hr.state == HTTP_ERROR && hr.status == 404 && hr.why[0] == 't');
		http_reset(&hr);
		const char *ch = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n";
		CHECK(!http_feed(&hr, (const uint8_t *)ch, strlen(ch), body_sink, 0));
		CHECK(hr.state == HTTP_ERROR && hr.why[0] == 'c');
		http_reset(&hr);
		const char *gz = "HTTP/1.0 200 OK\r\nContent-Encoding: gzip\r\n\r\nxx";
		CHECK(!http_feed(&hr, (const uint8_t *)gz, strlen(gz), body_sink, 0));
		CHECK(hr.state == HTTP_ERROR);
		http_reset(&hr);
		const char *junk = "NOT HTTP AT ALL\r\n\r\n";
		CHECK(!http_feed(&hr, (const uint8_t *)junk, strlen(junk), body_sink, 0));
		CHECK(hr.state == HTTP_ERROR && hr.why[0] == 'n');
		/* a sink that cannot write stops the transfer instead of pretending */
		http_reset(&hr);
		g_body_len = 0;
		CHECK(!http_feed(&hr, (const uint8_t *)ok, strlen(ok), refusing_sink, 0));
		CHECK(hr.state == HTTP_ERROR && hr.why[0] == 't');
	}

	/* ---- end to end: DHCP, then DNS, then a TCP download through HTTP, all over one link ---- */
	{
		struct netif nif;
		struct net_link link = { srv_send, srv_recv, 0 };
		uint32_t ip = 0;
		for (size_t i = 0; i < g_served_len; i++)
			g_served[i] = (uint8_t)(i * 7 + 3);
		g_srvq.head = g_srvq.tail = 0;
		g_served_sent = 0;
		g_body_len = 0;
		netif_init(&nif, &link, CLI_MAC);
		CHECK(netif_dhcp(&nif, 3000));
		CHECK(nif.have_ip && nif.ip == CLI_IP);
		CHECK(nif.mask == 0xFFFFFF00u && nif.router == SRV_IP && nif.dns == SRV_IP);
		CHECK(netif_resolve(&nif, "example.com", nif.now + 3000, &ip));
		CHECK(ip == SRV_IP);
		size_t got = 0;
		CHECK(netif_get(&nif, ip, "example.com", "/probe.bin", body_sink, 0, nif.now + 4000,
				&got));
		CHECK(got == g_served_len);
		CHECK(g_body_len == g_served_len);
		CHECK(memcmp(g_body, g_served, g_served_len) == 0);
		CHECK(nif.rx_frames > 3 && nif.tx_frames > 3);
		/* and a name that is not a name fails with a reason rather than hanging */
		CHECK(!netif_resolve(&nif, "a..b", nif.now + 100, &ip));
		CHECK(nif.last_error[0] != '\0');
	}

	/* ---- md5, against the vectors in RFC 1321 ---- */
	{
		uint8_t d[16];
		char hex[33], hex2[33];
		struct md5_ctx mc;
		md5_init(&mc);
		md5_final(&mc, d);
		md5_hex(d, hex);
		CHECK_STR(hex, "d41d8cd98f00b204e9800998ecf8427e");
		md5_init(&mc);
		md5_update(&mc, (const uint8_t *)"abc", 3);
		md5_final(&mc, d);
		md5_hex(d, hex);
		CHECK_STR(hex, "900150983cd24fb0d6963f7d28e17f72");
		uint8_t buf[200];
		for (size_t i = 0; i < sizeof buf; i++)
			buf[i] = (uint8_t)(i * 7 + 3);
		md5_init(&mc);
		md5_update(&mc, buf, sizeof buf);
		md5_final(&mc, d);
		md5_hex(d, hex);
		CHECK_STR(hex, "4c79b81ac94bad7a875519ce6b964c66");
		/* the digest cannot depend on how the bytes were split */
		md5_init(&mc);
		md5_update(&mc, buf, 1);
		md5_update(&mc, buf + 1, 62);
		md5_update(&mc, buf + 63, sizeof buf - 63);
		md5_final(&mc, d);
		md5_hex(d, hex2);
		CHECK_STR(hex2, hex);
	}

	/* ---- the URL, taken apart ---- */
	{
		char host[64], path[256], err[96];
		CHECK(wget_parse_url("http://example.com/a/b.bin", host, sizeof host, path, sizeof path,
				     err, sizeof err));
		CHECK_STR(host, "example.com");
		CHECK_STR(path, "/a/b.bin");
		CHECK(wget_parse_url("http://10.0.2.2:80/x", host, sizeof host, path, sizeof path, err,
				     sizeof err));
		CHECK_STR(host, "10.0.2.2");
		CHECK_STR(path, "/x");
		CHECK(wget_parse_url("http://example.com", host, sizeof host, path, sizeof path, err,
				     sizeof err));
		CHECK_STR(path, "/");
		CHECK(!wget_parse_url("https://example.com/", host, sizeof host, path, sizeof path, err,
				      sizeof err));
		CHECK_STR(err, "https needs TLS, which this stack does not have");
		CHECK(!wget_parse_url("ftp://example.com/y", host, sizeof host, path, sizeof path, err,
				      sizeof err));
		CHECK_STR(err, "only http:// URLs are supported");
		CHECK(!wget_parse_url("http://example.com:8080/", host, sizeof host, path, sizeof path,
				      err, sizeof err));
		CHECK_STR(err, "only port 80 is supported");
		CHECK(!wget_parse_url("http:///x", host, sizeof host, path, sizeof path, err,
				      sizeof err));
		CHECK_STR(err, "the URL has no host");
	}

	/* ---- wget end to end: a URL in, a file on the disk out, digested from the disk ---- */
	{
		static const uint8_t keep[] = "keep\n";
		struct vfs_embed embeds[] = { { "/Home/keep.txt", keep, sizeof(keep) - 1 } };
		CHECK(vfs_init(embeds, 1));
		struct netif nif;
		struct net_link link = { srv_send, srv_recv, 0 };
		for (size_t i = 0; i < g_served_len; i++)
			g_served[i] = (uint8_t)(i * 7 + 3);
		g_srvq.head = g_srvq.tail = 0;
		g_served_sent = 0;
		g_body_len = 0;
		netif_init(&nif, &link, CLI_MAC);
		char hex[33], err[96];
		size_t bytes = 0;
		err[0] = '\0';
		CHECK(wget_to_file(&nif, "http://example.com/probe.bin", "/Home/dl.bin", hex, &bytes,
				   err, sizeof err, 4000));
		CHECK(bytes == g_served_len);
		CHECK_STR(hex, "4c79b81ac94bad7a875519ce6b964c66");
		int node = vfs_find("/Home/dl.bin");
		CHECK(node > 0 && !vfs_is_dir(node));
		CHECK(vfs_size(node) == g_served_len);
		uint8_t back[256];
		CHECK(vfs_read(node, 0, back, sizeof back) == g_served_len);
		CHECK(memcmp(back, g_served, g_served_len) == 0);
		CHECK(vfs_find("/Home/keep.txt") > 0);
		/* a URL that cannot work says why and leaves no file behind */
		err[0] = '\0';
		CHECK(!wget_to_file(&nif, "https://example.com/probe.bin", "/Home/no.bin", hex, &bytes,
				    err, sizeof err, 4000));
		CHECK_STR(err, "https needs TLS, which this stack does not have");
		CHECK(vfs_find("/Home/no.bin") < 0);
	}
		/* a transfer that stops short leaves no file behind: the server answers 404, so the
		 * client fails after the file exists, and the partial file must be removed */
		{
			static const uint8_t keep2[] = "keep\n";
			struct vfs_embed embeds2[] = { { "/Home/keep.txt", keep2, sizeof(keep2) - 1 } };
			CHECK(vfs_init(embeds2, 1));
			struct netif nif2;
			struct net_link link2 = { srv_send, srv_recv, 0 };
			char err2[96], hex2[33];
			size_t bytes2 = 0;
			g_status = 404;
			g_srvq.head = g_srvq.tail = 0;
			g_served_sent = 0;
			netif_init(&nif2, &link2, CLI_MAC);
			err2[0] = '\0';
			CHECK(!wget_to_file(&nif2, "http://example.com/short.bin", "/Home/short.bin", hex2,
					    &bytes2, err2, sizeof err2, 2000));
			CHECK(err2[0] != '\0');
			CHECK(vfs_find("/Home/short.bin") < 0);
			CHECK(vfs_find("/Home/keep.txt") > 0);
			g_status = 200;
		}
		/* ---- a download far past the old 10 KiB file cap, a window at a time ---- */
		{
			static const uint8_t keep3[] = "keep\n";
			struct vfs_embed embeds3[] = { { "/Home/keep.txt", keep3, sizeof(keep3) - 1 } };
			CHECK(vfs_init(embeds3, 1));
			static struct netif nif3;
			static struct net_link link3 = { srv_send, srv_recv, 0 };
			char err3[96], hex3[33];
			size_t bytes3 = 0;
			link3.ctx = 0;
			g_srvq.head = g_srvq.tail = 0;
			g_served_sent = 0;
			g_stream_total = 200 * 1024;
			g_stream_sent = 0;
			g_stream_started = 0;
			g_stream_head = 0;
			netif_init(&nif3, &link3, CLI_MAC);
			err3[0] = '\0';
			CHECK(wget_to_file(&nif3, "http://example.com/stream.bin", "/Home/stream.bin",
					   hex3, &bytes3, err3, sizeof err3, 40000));
			CHECK(bytes3 == g_stream_total);
			int node3 = vfs_find("/Home/stream.bin");
			CHECK(node3 > 0);
			CHECK(vfs_size(node3) == g_stream_total);
			/* every byte, read back from the disk in pieces */
			{
				static uint8_t chunk[4096];
				size_t off = 0;
				bool same = true;
				while (off < g_stream_total) {
					size_t want = g_stream_total - off;
					if (want > sizeof chunk)
						want = sizeof chunk;
					if (vfs_read(node3, off, chunk, want) != want) {
						same = false;
						break;
					}
					for (size_t k = 0; k < want; k++)
						if (chunk[k] != stream_byte(off + k))
							same = false;
					off += want;
				}
				CHECK(same);
			}
			g_stream_total = 0;
		}
	TEST_DONE();
}
