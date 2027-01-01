# The built-in virtual network (`BuiltinNatBackend`)

What POM2's own user-mode NAT carries, its port forwards, its fence and its DNS, UDP and TCP rules.

Files: `src/BuiltinNatBackend.*`, `src/NatPacket.*`, `src/NatDhcp.*`, `src/NatDns.*`, `src/NatUdp.*`, `src/NatTcp.*`, `src/NatHost.h`, `src/NatHostSockets.cpp`, `src/NatGuestSink.h` · Choosing a backend, addresses, threading: [network-backends.md](network-backends.md)

A user-mode NAT over the portable sockets of the Uthernet II (`SocketCompat.h`), in
every desktop build; the only frame transport on Windows. It keeps libslirp's
numbering on purpose (10.0.2.0/24, gateway .2, DNS .3, lease .15), so one guest
configuration works on either.

| File | Owns |
|---|---|
| `NatPacket.*` | Ethernet / ARP / IPv4 / IPv6 / ICMP echo / UDP / TCP, checksums, bounded fragment reassembly |
| `NatDhcp.*` | one guest, one fixed lease |
| `NatDns.*` | DNS at 10.0.2.3 and fd00:2::3; asynchronous host lookups and native DNS records; a host "no" is checked with the DNS server (`sayNo`), so the guest hears NXDOMAIN, no data or SERVFAIL as it is |
| `NatUdp.*`, `NatTcp.*` | the two relays |
| `NatHost.h`, `NatHostSockets.cpp` | the host socket seam and its real implementation |
| `BuiltinNatBackend.*` | the gateway (ARP, ping, DHCP), the frame queue, **the fence** |

## What it carries

IPv4/IPv6 UDP and TCP, IPv4 DHCP, ping to the gateway and the DNS address, DNS records,
fragment reassembly, explicit TCP/UDP port forwards. Other ICMP is not relayed.

- IPv6: `fd00:2::/64` by SLAAC, router `fe80::2`, gateway `fd00:2::2`, DNS `fd00:2::3`.
  ND validates hop limit and options; RAs every 200 s.
- Reassembly: 32 datagrams per family, 60 s expiry, conflicting IPv4 overlaps and every
  IPv6 overlap rejected. Large host UDP replies are fragmented to the 1500-byte MTU.
- Timers (TCP retransmission and idle, connect, DHCP lease, DNS, UDP flow, reassembly)
  run on the host's steady clock: the virtual network is a real network peer under the
  host-pacing law. They do not advance while the machine is stopped (`poll()` runs from
  the card's cycle hook).
- A DHCPREQUEST in INIT-REBOOT for another address gets a DHCPNAK ([B] RFC 2131 § 4.3.2).

## Port forwards: two POM2 computers on one LAN

With POM2 closed, in each computer's `state.cfg` (plain values, no quotation marks),
then relaunch or replug the card:

```ini
ethernet_backend=builtin
uthernet_nat_forwards=tcp:0.0.0.0:6502:23;udp:0.0.0.0:6502:6502
```

- Rule: `tcp|udp:bind-ip:host-port:guest-port`, separated by semicolons. Here host TCP
  6502 reaches the guest's telnet port 23; UDP 6502 reaches guest UDP 6502 and keeps
  host source port 6502 when that guest service initiates traffic.
- `0.0.0.0` listens on the LAN interfaces, a specific LAN address on one, `127.0.0.1`
  locally only. No rule, no published port: publish only what should be reachable.
- At most 32 rules; a malformed list is rejected as a whole; bind failures are logged
  with the host port. A nonempty list selects the built-in NAT even under `slirp`.
- Both guests can keep 10.0.2.15 (separate virtual networks). With computers at
  192.168.1.10 and .11, guest A contacts **192.168.1.11:6502**, guest B
  **192.168.1.10:6502**; the guest applications must listen on the rules' guest ports
  and the computers' firewalls must allow the published ones.
- IP services only: Ethernet broadcasts and non-IP protocols do not cross. For Uthernet
  I and Uthernet II MACRAW/IPRAW; W5100 TCP/UDP offload has its own host sockets and
  LISTEN controls.

## The fence

One pure function, `nat::routeDestination`, pinned as a table. Same decision and same
setting (`uthernet_allow_loopback`) as `W5100Device::checkDestination` and
`SlirpOptions::allowHostLoopback`.

| Destination | Default | With the opt-in |
|---|---|---|
| The gateway 10.0.2.2 (beyond ping, DHCP) | **not** the host's loopback | the loopback; replies shown as coming from the gateway |
| 127/8 | refused | allowed |
| 0/8, 169.254/16 | refused | refused |
| Cloud metadata: 100.100.100.200 (Alibaba), fd00:ec2::254 (AWS), fd20:ce::254 (Google), fd00:c1::a9fe:a9fe (Oracle), fd00:42::42 (Scaleway); Azure's platform services 168.63.129.16; the EKS Pod Identity Agent's credentials service fd00:ec2::23 | refused | refused |
| 224/4, 240/4 (DHCP's broadcast is intercepted before the fence) | refused | refused |
| The rest of 10.0.2.0/24 | nobody, refused | refused |
| The DNS address | UDP port 53 only | same |

- In Casso, whose virtual network this design follows, the gateway always is the host's
  loopback (`VirtualSubnet::GuestToHost`: gateway → 127.0.0.1). Deliberately not taken:
  it is the route to POM2's own AI control server.
- libslirp 4.1 and 4.2 re-dial the DNS address on the host's resolver keeping the
  guest's port: 127.0.0.1 under dnsmasq and several VPN clients (the hole
  `framesNamesHostLoopback` closes); from 4.3.0 libslirp passes port 53 only ([D]
  libslirp `src/socket.c` `sotranslate_out4`, read at v4.2.0, v4.3.0 and v4.9.3).
  Nothing is re-dialled here. libslirp ≥ 4.9.6 also relays 10.0.2.2:53 to the host's
  resolver (commit 7ae00419); the built-in NAT does not.
- `uthernet_slirp_restricted` leaves DHCP, ping to .2/.3 and the published forwards; no
  DNS, as libslirp.
- A refused TCP connection is **reset** and opens no host socket; a refused datagram is
  dropped.

## DNS

- A queries use the host resolver, `W5100Resolver`, with its cache and hosts-file
  behaviour. `W5100Resolver::peek` checks late A answers without starting another lookup.
- Other IN records use native wire queries on capped workers (`res_nsend` on Unix; the
  system DNS-server list on Windows, with TCP fallback for truncated UDP answers),
  which preserves AAAA/MX/TXT/PTR/SRV data, compression and negative codes.
- Queries are validated; eight pending per virtual DNS server; retries share a lookup;
  four new wire lookups a second; 8 s deadlines. No native call blocks the emulator lock.
- A native answer longer than 512 bytes goes out whole, with no TC bit: a deliberate
  departure from [B] RFC 1035 § 4.2.1. TC tells the guest to ask again over TCP, and
  nothing answers DNS over TCP here; a guest whose buffer holds 512 bytes may not take it.

## UDP and TCP

**UDP is address-restricted**: a datagram reaches the guest only from an address that
flow has written to, any port of it (TFTP answers from a port it picks); libslirp
forwards whatever arrives. The host socket takes an ephemeral port; Casso binds the
guest's own number, which would let the guest choose a host port.

**TCP:**

- The SYN-ACK waits for the host connect, so "refused" is a reset, not a connection
  that opens and dies. Accepted inbound connections send a guest-side SYN and wait for
  its SYN-ACK before exchanging data.
- No congestion control on the virtual wire. Retransmission backs off 1 s to 60 s,
  eight retries. Zero-window probes have a separate persist timer (also to 60 s) that
  does not use that budget; opening the window resumes at the first byte the guest has
  not acknowledged, the probe's included.
- A keep-alive with no data (sequence one below the next expected) gets an ACK ([B]
  RFC 9293 § 3.8.4), at most once a second. An older sequence does not: a guest rewound
  by a snapshot would trade ACKs with the NAT without end. A rewind over exactly one
  byte looks like a keep-alive; the limit ends that exchange, and a keep-alive left
  unanswered does not count as activity for the idle timeout.

Limits: 32 TCP connections, 32 UDP flows, 2081 IPv6 peer/address aliases
(`kMaxAliases6`: one more than the relays can name at once, so a sweep of a full table
always frees one).

## Evidence and tests

Protocols [B]: RFCs 768, 791-793, 826, 894, 1035, 1071, 2131, 2132, and 1122, 1542,
4861, 5227, 5382, 5961, 6298, 8200, 9293, cited at their sites. Structure [D] Casso @
2d899adf (MIT); numbering [D] libslirp.

- **Not verified: a Windows build.** Windows CI compiles it (`SocketCompat.h`), but
  nothing here has run on Winsock.
- Real guest stacks: `a2osx_boot` boots A2osX on each of its three Ethernet drivers
  (Uthernet II MACRAW, Uthernet II IP-offload, Uthernet I) over each transport; its
  `libtcpip` takes a DHCP lease and gets `ping 10.0.2.2` answered (ARP, DHCP, ICMP).
  IP65's own stack: `uthernet2_ip65_integration`, `_telnet`, `_gopher` (DHCP, DNS, TCP
  to a local server).
- The UDP relay to a host peer has met only the test's own datagrams: settled by an
  IP65 NTP/TFTP client.
- `builtin_nat`: the test is the guest and, through the `NatHost.h` seam, the remote
  peer, with its own clock; then real sockets on 127.0.0.1. Five negative controls run
  by hand each fail it: gateway aliased, 127/8 allowed, `peek` replaced by `resolve`,
  strangers' datagrams accepted, SYN-ACK before the connect.
