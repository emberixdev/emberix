/* SPDX-License-Identifier: Apache-2.0 */
/*
 * TCP: one connection's state machine, its buffers, its retransmit timer and its close. RFC 793
 * plus the two things every real stack needs and the RFC leaves to the implementer - a
 * retransmit with backoff, and a queue for data that arrives before the gap in front of it.
 *
 * No allocation and no clock of its own: the caller passes `now` in milliseconds, so a dropped
 * segment and a backoff can be tested on the host without waiting.
 *
 * What it is not: no congestion control (a fixed 4 KiB send buffer and the peer's window), no
 * window scaling or timestamps, no SACK, and TIME_WAIT is entered and left after a fixed 2 s
 * rather than the RFC's 2 MSL. Every one of those is written down so nobody mistakes this for a
 * general stack.
 */
#ifndef DRIVERS_NETTCP_H
#define DRIVERS_NETTCP_H
#include <emberix/types.h>
#include "netstack.h"
#include "netip.h"

#define TCP_RX_MAX     4096
#define TCP_TX_MAX     4096
#define TCP_OOO_SLOTS  2         /* out-of-order segments held while the gap is open */
#define TCP_OOO_MAX    1400
#define TCP_MSS        1400
#define TCP_RETX_MS    200       /* first retransmit, doubling to 3200 */
#define TCP_RETX_TRIES 5
#define TCP_TIME_WAIT_MS 2000u

#define TCP_F_FIN 0x01
#define TCP_F_SYN 0x02
#define TCP_F_RST 0x04
#define TCP_F_PSH 0x08
#define TCP_F_ACK 0x10

enum tcp_state {
	TCP_CLOSED = 0,
	TCP_SYN_SENT,
	TCP_ESTABLISHED,
	TCP_FIN_WAIT,
	TCP_CLOSE_WAIT,
	TCP_LAST_ACK,
	TCP_TIME_WAIT,
};

struct tcp_pkt {
	struct net_ip_pkt ip;
	uint16_t sport, dport;
	uint32_t seq, ack;
	uint8_t flags;
	uint16_t window;
	size_t payload_len;
	const uint8_t *payload;
};

struct tcp_ooo {
	bool used;
	uint32_t seq;
	size_t len;
	uint8_t data[TCP_OOO_MAX];
};

struct tcp_conn {
	enum tcp_state state;
	uint32_t peer_ip;
	uint16_t my_port, peer_port;
	uint32_t iss, irs;
	uint32_t snd_una, snd_nxt, rcv_nxt;
	uint16_t snd_wnd;
	uint8_t tx[TCP_TX_MAX];
	size_t tx_len;
	uint8_t rx[TCP_RX_MAX];
	size_t rx_len;
	struct tcp_ooo ooo[TCP_OOO_SLOTS];
	uint32_t retx_at;
	unsigned retx_count;
	uint32_t last_ack_sent;
	bool ack_due;
	bool fin_sent, fin_received;
	uint32_t closed_at;
	/* what happened, for the log and the tests */
	unsigned sent, recd, retransmits, ooo_held, ooo_dropped, resets, bad;
};

void tcp_reset(struct tcp_conn *c, uint16_t my_port);
/* The segment builder: a TCP header in an IPv4 datagram in an Ethernet frame. */
size_t tcp_build(uint8_t *out, const uint8_t dmac[6], const uint8_t smac[6], uint32_t sip,
		 uint32_t dip, uint16_t sport, uint16_t dport, uint32_t seq, uint32_t ack,
		 uint8_t flags, uint16_t window, const uint8_t *payload, size_t plen, uint16_t id);
/* Parse and verify a segment (checksum over the pseudo-header). False on anything damaged. */
bool tcp_parse(const uint8_t *frame, size_t len, struct tcp_pkt *p);
/* Start a connection: fills in iss, sends nothing, puts the state at SYN_SENT. */
void tcp_connect(struct tcp_conn *c, uint32_t peer_ip, uint16_t peer_port, uint16_t my_port,
		 uint32_t iss);
/* Handle one incoming segment. Returns the flags of the segment the caller must send back, or 0
 * when nothing is due; the caller builds it with tcp_build from the connection's fields. */
uint8_t tcp_input(struct tcp_conn *c, const struct tcp_pkt *p, uint32_t now);
/* Put bytes in the send buffer. False when there is no room: the caller sends the rest later. */
bool tcp_send(struct tcp_conn *c, const uint8_t *data, size_t len);
/* The timer: retransmit what is unacknowledged, with backoff, and give up after TCP_RETX_TRIES.
 * Returns the flags to send now, 0 when nothing is due. */
uint8_t tcp_tick(struct tcp_conn *c, uint32_t now);
/* Ask to close: FIN after the buffered data. */
uint8_t tcp_close(struct tcp_conn *c);
/* Take the received bytes out, in order. */
size_t tcp_read(struct tcp_conn *c, uint8_t *out, size_t cap);
/* Build the segment to send now: the flags given, plus up to TCP_MSS bytes of unsent data. This
 * is the one place the sequence number advances, so a caller cannot send the same bytes twice by
 * accident. Returns the frame length, 0 when there is nothing to send. */
size_t tcp_emit(struct tcp_conn *c, uint8_t *out, const uint8_t dmac[6], const uint8_t smac[6],
		uint32_t sip, uint32_t dip, uint8_t flags, uint16_t id);
/* Build a retransmit of everything unacknowledged from snd_una, up to TCP_MSS. */
size_t tcp_emit_retx(struct tcp_conn *c, uint8_t *out, const uint8_t dmac[6],
		     const uint8_t smac[6], uint32_t sip, uint32_t dip, uint16_t id);

#endif
