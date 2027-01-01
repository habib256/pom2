# Built-in FujiNet `N:` and the loopback fence

What POM2's own `N:` network device serves, where it sits in the SmartPort chain, and what the guest may reach through it or through the peer.

Files: `src/FujiNetNetDevice.*`, `src/FujiNetNetwork.h`, `src/FujiNetCard.cpp`, `src/NetworkCardSettings.*` · [card-fujinet.md](card-fujinet.md) · Policy: [conventions.md](../conventions.md) ("The guest is inside the loopback perimeter")

On by default; `fujinet_builtin_network_slot<N> = false` turns it off. It exists
because the go-desktop peer's `N:` is
[inert](network-fujinet-peer-notes.md#quirks-of-the-peer-pom2-works-around): relaying
to it means the guest never fetches anything. Disks, CONFIG and the clock still go to
the peer.

## What it answers

[C] fujinet-firmware @ a42569f, sources at the code. One connection, `N1:`, an HTTP
GET over plain TCP (open modes 4 and 12), with the OPEN's end-of-line translation. No
TLS, SSH or JSON.

| Result | Status error byte |
|---|---|
| 404/410 | 170 |
| 401-403/407 | 212 |
| 405 | 146 |
| 408, a timeout | 138 |
| 423/451 | 167 |
| other 4xx / 5xx (page still readable) | 214 / 215 |
| no such host, no connection | 207 |
| a cut or oversized page | 144 |
| `N2:` to `N8:`, other open modes, PETSCII: refused | 146 |
| `TCP://`, `HTTPS://`, every other scheme: refused | 144 |

CONTROL codes the firmware carries out and POM2 does not (rename, delete, mkdir,
prefix, login, password, write, JSON mode / parse / query, HTTP header modes) answer
SmartPort `$27`; codes the firmware itself ignores stay OK (`netControlIsServed`).
fujinet-lib's `network_json_parse` (@ a0eeb24b) reports the refusal as an I/O error.

Two traps in the protocol:

- **The devicespec is NOT the whole control list.** The guest sends aux1 (open mode),
  aux2 (translation), THEN the spec: `04 00 4E 3A 68 74 74 70 …` off the wire from the
  FujiNet Contiki browser. Taken verbatim, the list puts two binary bytes before the URL.
- **Guest read loops end when STATUS stops saying "connected"**, so that flag tracks
  "bytes remaining", not "socket open".

## Its place in the chain

It answers the DIB as "NETWORK" and is counted in the unit-0 device count, so a guest
finds it **even with no peer attached** (the peer dies easily, and its device list is
cleared when it does).

A SmartPort chain is contiguous `1..N`: unit 0 answers a COUNT, and every standard
walk (`SpOverSlipLink::enumerateDevices` too) stops at the first "no device". A fixed
unit 11 would be invisible with no peer. So: the peer's NETWORK unit when it has one
(overridden in place), otherwise the slot just past its last device. Rules:

- never answer for a unit the peer really holds (a remembered unit plus a peer back
  with a different chain = ProDOS I/O errors on a good volume);
- never claim a unit while a CONNECTED peer is still enumerating: its list is empty
  for the whole sweep and about to be published;
- hold the unit steady while the guest has a session open, so a peer dying mid-fetch
  does not move the device.

## Every wait is bounded

One deadline covers DNS, connect, request and body. The fetch runs on its own guarded
worker (`FujiNetNetDevice::open`, tag `FujiNetN`), not under the state lock; the
deadline stays because a fetch that cannot end is a socket and a thread that never go
away. `cancel` is noticed within one `kWaitSliceMs = 100` slice. Traps, measured:

- `SO_SNDTIMEO` does **not** bound `connect()` (macOS, 192.0.2.1: 75 s against an 8 s
  request).
- A per-recv timeout never bounds a *transfer*: a server drip-feeding one byte just
  inside it holds on for ever.
- `getaddrinfo` is unbounded and has no portable async form: the lookup runs on its
  own thread and is abandoned if it overruns.
- A short read is an ERROR, never a short page: nobody can diagnose a truncated
  document from the Apple II side.

Verified: the FujiNet Contiki browser fetches theoldnet.com through it, 77 169 bytes,
with no peer running.

## The fence on the built-in `N:`

`destinationAllowed` (a free function in `FujiNetNetDevice.cpp`) applies the W5100's
policy to the RESOLVED address (so `localhost`, `127.1` and a hostname pointing at
127/8 are caught), under the same opt-in `uthernet_allow_loopback`; otherwise
`N:HTTP://127.0.0.1:6503/…` reaches POM2's own AI control server. `parseSpec` refuses
control bytes and spaces, since the devicespec is spliced into the request line and
the `Host:` header. A 301 or 302 is followed, ten at most under one deadline, **every
hop resolved and fenced again**; only plain `http://` targets.

## The peer dials from this host too

The relay forwards SmartPort calls to a peer that usually runs on the same machine
(the FujiNet-PC helper), and some peer devices open connections on the guest's say-so.

**The modem is fenced, as defence in depth.** A FujiNet modem connects to any
host:port it is handed ([C] fujinet-firmware `lib/device/iwm/modem.cpp:633` @ v1.5.2
a42569f, `tcpClient.connect(host, portInt)`, no address filter), but only on
ESP_PLATFORM: the modem task and the queue its WRITE feeds exist only there
(`modem.cpp:99-103` and `:1458-1461` @ a42569f). FujiNet-PC, the only build that
speaks SP-over-SLIP, accepts the bytes and drops them, so no peer that reaches POM2
today dials through its modem. While `uthernet_allow_loopback` is false (the default):

| Unit | OPEN, WRITE, CONTROL | STATUS, READ |
|---|---|---|
| The modem: named `MODEM`, or type `$15` unless named `PRINTER` | `$27` and one log line | pass |
| A unit whose DIB STATUS failed in the walk (no name, type 0): could be the modem | `$27` | pass |
| ANY unit while the chain is unknown (no peer when the card looked, or one being enumerated) | `$28`, as with no peer or past the chain; the built-in N: answers first | not fenced |

HEAD's printer sends `$15` (`printer.cpp:41` @ 3e27b25); the modem is `MODEM`/`$15` in
both revisions (`modem.cpp:1366-1371` @ a42569f, `:1397-1399` @ 3e27b25). The test does
not depend on `isConnected()`: the link checks its transport again under its own lock,
and a peer that connected in between would get the call. The key reaches the card
through `makeFujiNetCard` and `configureFujiNet`.

**Still open, stated rather than fenced:** the peer's OWN `N:` (reached when the
built-in one is off) and its TNFS client (host slots the guest writes through the Fuji
device, then mounts) connect wherever the guest asks, loopback included. FujiNet-PC
v1.5.2's `N:TCP` opens real sockets with no address filter ([C]
`lib/network-protocol/TCP.cpp:335`, `lib/tcpip/fnTcpClient.cpp:267` @ a42569f; the
older desktop build's did not). Fencing them means parsing Fuji and N: commands POM2
otherwise only relays. Until then such a peer is outside the perimeter, and so is the
AI control server without a token while it is attached.

## Tests

`fujinet_net_device` (fence, redirects, a stalled server, a blackholed host);
`fujinet_card` (answers; `testModemIsFencedByDefault`); `fujinet_link_seam` (modem name
and type; the enumeration and no-peer windows; a unit with no DIB).
