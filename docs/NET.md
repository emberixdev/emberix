# The network, layer by layer

The goal is one sentence: `wget http://host/file` in the shell writes a file whose size and md5
match what the host serves. Everything below is in service of that, in this order, with a host
test per layer before the next one starts.

## What exists today

`kernel/drivers/net.c` (433 lines), `netstack.c` (211), and their headers. The e1000 driver
brings the card up and moves frames; the stack can build an ARP reply, build and answer an
ICMP echo, parse an Ethernet/ARP/IPv4 frame and answer a ping. `ping` in the shell uses it.
There is no cache, no timer, no retransmit, no UDP, no TCP, and nothing that writes to the
file system. Everything is host-tested against a synthesised frame, never against a card.

## The layers, in order

1. **ARP cache.** Sixteen entries, 60-second ageing on the tick, request with backoff (3 tries,
   1 s apart), a pending queue of up to four frames held while the answer is in flight.
   Test: request, answer, entry present; expiry after 60 ticks; a second frame to the same
   address goes out without a new request.
2. **IPv4.** Header build/parse with options rejected, checksum both ways, fragmentation
   refused on receive (record and report, do not silently drop), identification counter.
   Test: build, checksum to zero, parse round trip, a bad checksum rejected, a fragment noted.
3. **UDP.** Port table of eight sockets, checksum optional on send, verified on receive,
   `udp_recv` with a timeout that returns an error rather than blocking forever.
4. **DHCP client.** DISCOVER, OFFER, REQUEST, ACK. Lease kept (address, mask, router, DNS,
   lease time), renewal at half the lease. Test: a scripted four-packet exchange produces the
   lease QEMU's user-mode network hands out (10.0.2.15/24, gateway 10.0.2.2, DNS 10.0.2.3).
5. **DNS resolver.** A-record query over UDP, name compression on parse, a 2-second retry,
   two servers tried, a 512-byte response limit. Test: a canned response for a real name.
6. **TCP.** This is the bulk. States (closed, syn-sent, established, fin-wait, close-wait,
   time-wait), a 4 KiB send buffer with a retransmit timer and exponential backoff, an
   out-of-order receive queue that reassembles by sequence number, window updates, and a
   graceful close both ways. Test: a scripted peer that drops a segment, reorders two, and
   closes first.
7. **HTTP/1.0 GET.** Request build, status line and header parse, `Content-Length` or read to
   close, and a sink callback that hands each chunk to the file system as it arrives, so a
   1 MB body never sits in memory.
8. **`wget` in the shell.** `wget <url> [path]`, progress lines, and on completion the byte
   count plus the md5, so the host's own number can be compared without trusting us.

## The acceptance test

`http://10.0.2.2:8000/probe.bin` served by a host `python3 -m http.server` in a known
directory. The file is 1 MiB of a fixed pattern, so its md5 is known before the boot. Success
is the shell printing that md5. A partial file, a wrong length or a wrong hash is a failure
that names itself in the log.

This test needs a boot: it goes through QEMU's user-mode network to a server on the host, and
nothing on the host can stand in for that. What is proven on the host is the same path with a
peer written in the test (below), and the shell command that runs it on a machine is built and
compiles into the kernel - but it has not been run on a machine yet. Say "host-tested" for the
stack and "not yet booted" for the acceptance test until that run happens.

## What this is not

No TLS (no https), no IPv6, no reassembly of fragments, no congestion control beyond a fixed
window, no retransmit of a FIN more than twice. Each of those is named here so that nobody
mistakes this stack for a general one.

## Where it stands

Built and host-tested: ARP cache, IPv4, UDP, a DHCP client, a DNS resolver's codec, TCP with
retransmit and out-of-order reassembly and a close, HTTP/1.0 parsed as it arrives, `netif` -
the piece that ties them together over one link - and `wget`, which writes the body straight
into the file system as it arrives and then digests what ended up on the disk rather than what
came off the wire.

`tests/test_netstack.c` runs the whole path against a scripted server on the other end of a
simulated link: the client takes a lease (10.0.2.15/24, router and DNS 10.0.2.2), resolves a
name to an address, opens a connection, sends a GET, the body arrives in order, and `wget`
writes it to `/Home/dl.bin`. The file is read back, its size and bytes match what the server
sent, and its md5 equals the md5 the host computes for the same 200-byte pattern
(`4c79b81ac94bad7a875519ce6b964c66`). A URL that cannot work (`https`, another port, no host)
fails with a reason and leaves no file behind. 264 checks, 0 failed.

md5 itself is checked against the vectors in RFC 1321 (empty, `abc`, the 200-byte pattern) and
against a split feed, because a digest that depends on how the bytes were chunked would pass a
single-shot test and fail on a real stream.

The shell command is `wget <url> [file]`, and it names what it is: on the host build it says
there is no card and points at the test; on a machine it takes the card's link, keeps a lease,
resolves the name, and prints the byte count, the md5 of the file and the frame counts, or the
reason it stopped. Its clock is the real monotonic one, so its timeouts are seconds.

Not done yet: the 1 MiB acceptance boot above, and a transfer big enough to need the window to
move (the host test's body is 200 bytes, one segment pair). Both are the next network work;
neither is claimed here.
