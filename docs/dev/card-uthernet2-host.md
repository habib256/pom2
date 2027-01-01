# Uthernet II: the host side

What a W5100 socket may reach on the host, how it listens and resolves names, and what survives a rewind, a session or a browser build.

Files: `src/W5100Device.cpp`, `src/W5100HostSockets.h/.cpp`, `src/W5100NameResolver.h/.cpp`, `src/OwnListenerPorts.h`, `src/NetworkCardSettings.h/.cpp`, `src/SessionCardsNet.cpp`

The chip itself: [card-uthernet2.md](card-uthernet2.md).

## Settings

| Key | Default | Effect |
|---|---|---|
| `uthernet_allow_loopback` | false | `setAllowLoopback`: opens the loopback fence, here and in libslirp together |
| `uthernet_slirp_restricted` | false | the card gets no host sockets and no resolver; the NAT / libslirp backend is restricted too |
| `uthernet2_virtual_dns` | true | the virtual DNS extension |

## The loopback fence

The rule, its reason and the other fences it must stay in step with:
[conventions](../conventions.md) ("The guest is inside the loopback perimeter"). A W5100 socket is a **host**
socket, so an unfenced guest could `CONNECT` to `127.0.0.1:6503` and drive POM2's own AI control server,
which reads a loopback peer with no `Origin` as native. libslirp's
virtual router at `10.0.2.2` is the same escape (docs/dev/network-backends.md § Ethernet backends and the libslirp fence): opting one card out only moves the
escape to the other, hence one key.

**Destinations.** `checkDestination(addr, allowLoopback)` refuses `0/8`, `127/8`, `169.254/16`, the cloud metadata
service `100.100.100.200`, Azure's platform services `168.63.129.16`, `224/4` and `240/4`. RFC 1918 stays allowed:
a LAN is what a period network client is for. The refusal speaks the chip's language, the failure every driver
handles: a CONNECT gives `clearSocket()`, `SOCK_CLOSED` plus `TIMEOUT`; a UDP datagram gives `TIMEOUT` alone in
`Sn_IR`, the socket staying `SOCK_UDP`.

**Local ports.** `localPortAllowed()` refuses a guest-chosen port below 1024 or one POM2 itself listens on, as
configured. A refused LISTEN is `SOCK_CLOSED` + `TIMEOUT`; a refused UDP source port falls back to an ephemeral one
and logs once.

- The list is `setOwnListenerPorts`, fed by `ownListenerPorts(settings)` (shared with the SSC's Hayes dial fence)
  through `configureUthernetII`: `ai_control_port`, the port the AI server really bound
  (`AiControlServer::lastListenPort`, also pushed to cards already plugged by `reserveOwnListenerPort`),
  `ssc_port[_slotN]`, `fujinet_port_slotN` and `adtpro_udp_port`, the defaults 6503 / 6502 / 1985 included.
- Trap: knowing the defaults only is not enough. With the opt-in, a guest LISTEN on a moved, stopped AI port would
  answer the agent and take its token.
- **The UDP bind never sets `SO_REUSEADDR`** (`W5100HostSockets.cpp`): on BSD it lets a guest socket bound to
  `INADDR_ANY` share a port a host program already holds, and siphon its datagrams.
- `Sn_PORT` is bound on the host socket for **UDP**, and deliberately **not for a TCP client**: WIZnet drivers reuse
  one fixed source port, and the second connect would hit `EADDRINUSE` against the first 4-tuple's TIME_WAIT.

## Local inbound TCP (LISTEN)

Under `uthernet_allow_loopback`, `LISTEN` opens a nonblocking desktop listener on `127.0.0.1:Sn_PORT`.
INIT → LISTEN → ESTABLISHED fills DIPR/DPORT and raises CON; the accepted stream uses the normal TCP rings.
Revoking loopback closes a pending listener on the next poll. Unsupported, denied or busy requests return CLOSED +
TIMEOUT and warn once per socket/reset. LAN-interface mapping, host-port translation and libslirp forwarding are not
implemented.

## Virtual DNS

An AppleWin extension the real card does not have ([D] `Uthernet2.cpp:32-37` @ d3c98bae): bit 3 of a socket's
protocol nibble means "the destination is a hostname". The length-prefixed name lives at socket offset `$2A-$FF`,
`OPEN` resolves it into `DIPR`, and software detects the extension by reading `PTIMER` as 0. POM2 keeps it because
it lets a guest reach `irc.libera.chat` without carrying a resolver.

**Resolved off the CPU thread**: a blocking `getaddrinfo()` under `stateMutex` could stall emulation for seconds.
The lookup runs on a detached thread with a bounded `kDnsWaitMs = 120` wait; on timeout the answer lands in a
mutex-guarded mailbox that `poll()` folds into the cache on the CPU thread, so the guest's retry (every practical
client retries a failed connect) succeeds instantly.

**Validated and rate-limited**, because a name sent raw is an exfiltration path out of a fenced machine, and its
control bytes would reach a log line. `isValidHostname` enforces the RFC 1123 charset and the 253/63 length limits;
`W5100NameResolver::takeRateToken` is a token bucket, `kResolvesPerSecond = 4`, burst 16, consumed only on a cache
miss.

**Cache lifetimes**

| Case | Rule |
|---|---|
| "no" | kept 30 s |
| address | 60 s (the TTL the NAT's DNS announces) |
| address past 60 s | the next ask starts one refresh; while that is slower than the bounded wait, refused by the meter or unable to start, the old address is served (serve-stale, as RFC 8767 describes) |
| refresh gives an address | replaces the old one when it lands |
| refresh says "no" | the old address is held and asked again every 30 s: `getaddrinfo` says "no" for a network that is down as for a name that is gone |
| refresh never returns | asked again after 30 s |
| ten minutes past its lifetime (`kMaxStale`) | address dropped; a "no" is a "no" |

A late answer is stamped when the worker had it, not when `poll()` folds it, and the NAT drains the mailbox on
every pump, so an answer that came back long after its query cannot pass for a new one. `clearCache()` (the chip's
power cycle, the NAT's NIC reset) bumps a generation: a lookup started before it posts nothing after it.

## Snapshot (rewind)

- Only the datasheet-defined regions are saved; the reserved holes (`$0030-$03FF`, `$0800-$3FFF`) would bloat the
  rewind delta. Buffer geometry is *derived*, rebuilt from RMSR/TMSR on load.
- A live TCP connection, listener or UDP binding **must come back CLOSED**: the peer moved on while the ring was
  rewound and the fd is gone, so still reading `ESTABLISHED` would hang the guest.
- The raw modes carry no host state and do come back, with their Sn_IR (an optional tail of the card's record).

## Session: the cable is unplugged

Kind 43. The file may be loaded hours later on another computer, so it keeps what the rewind drops (Sn_IR, the bytes
staged in every RX ring) and is the chip *as the guest finds it with its cable pulled*.

- **A socket with a peer** (SYN_SENT, ESTABLISHED, CLOSE_WAIT, FIN_WAIT, LAST_ACK) is written SOCK_CLOSED + Sn_IR
  TIMEOUT: [B] W5100 data sheet v1.2.8 § 5.2.1.1 "ESTABLISHED : Timeout" (p. 47) and § 5.2.1.2 (p. 50), the chip's
  own lost-peer answer and the one POM2 gives a dead connect or a DISCON that cannot drain. Its unread RX bytes stay readable. [F] An idle connection on a real chip would show nothing
  until its next transmission timed out; settled by pulling a real card's cable.
- **A socket with no peer goes on.** UDP, INIT and LISTEN get a host socket back on the card's first access, through
  `openSystemSocket` / `listenSocket`, the guest's own path: the LOADING host's loopback opt-in, the local-port
  fence and the one-listener-per-port rule all apply, and a refused LISTEN reads SOCK_CLOSED + TIMEOUT. IPRAW and
  MACRAW go on through the backend.
- The decoder refuses every status with a peer, so no record can carry a connection past the loopback perimeter.
- **The reattach is lazy** (`W5100Device::reattachSessionSockets`, inline: tests link the card without the session
  layer), so it runs on the CPU thread after the desktop has applied its settings, never during the load.
- **`uthernet_slirp_restricted` holds across a load.** The load wires the card with the host's sockets and resolver
  (`wireNetSessionCard`); `configureUthernetII` gives or TAKES them away (`setW5100HostAccess`) before the first
  access reattaches the saved sockets. On a restricted host a saved UDP socket reads SOCK_CLOSED, a LISTEN
  SOCK_CLOSED + TIMEOUT.
- The session form of the chip is defined in `SessionCardsNet.cpp`, not `W5100Device.cpp`, to keep the latter under
  its line budget.

Contract: [session-format](../session-format.md#the-cable-is-unplugged-kinds-42-44-serial-kind-7).

## Browser build

No usable BSD-socket API, so the TCP/UDP paths compile out and those modes stay `CLOSED`. That line, 'no resolver'
and 'virtual DNS disabled' are logged once per card reset, not once per OPEN (as `SuperSerialCard` does for its
telnet listener). The register model, the rings and MACRAW/IPRAW are unaffected.

## Tests

`w5100_name_resolver`, `w5100_socket_seam`, `uthernet2_w5100_smoke` (snapshot round trip, a live TCP
socket coming back CLOSED), `session_cards_net` (sessions, restricted host).
