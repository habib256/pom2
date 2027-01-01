# Ethernet backends and the libslirp fence

Which host transport carries a card's Ethernet frames, how to choose it, and what libslirp lets the guest reach.

Files: `src/NetworkBackend.h`, `src/SlirpNetworkBackend.*`, `src/NetworkCardSettings.*`, `src/BuiltinNatBackend.h` · The built-in NAT: [network-builtin-nat.md](network-builtin-nat.md) · [Uthernet I](card-uthernet1.md) · docs/dev/card-uthernet2.md § Uthernet II (W5100): the chip and the card · docs/dev/host-sockets.md § Host sockets (POSIX / Winsock)

`NetworkBackend.h` is the host side of raw Ethernet frames for the two Uthernet cards.
Its shape follows AppleWin's `source/Tfe/NetworkBackend.h` (GPL2+).

| Card | Mode | Needs a backend? |
|---|---|---|
| Uthernet I (CS8900A) | all | **yes**: a plain NIC; its guest software (IP65, Contiki, ADTPro-ethernet) carries its own stack |
| Uthernet II (W5100) | TCP, UDP | **no**: a TCP/IP offload engine, its four sockets are host sockets, so IRC / telnet / FTP work with no backend at all |
| Uthernet II (W5100) | MACRAW, IPRAW | yes |

## Choosing one

Key `ethernet_backend`, read at the next plug (profile switch or Slot Config change):

| Value | Backend |
|---|---|
| `slirp` (default) | "the NAT": `SlirpNetworkBackend` where the build has libslirp, else the built-in network (`resolveEthernetBackend`, `BuiltinNatBackend.h`) |
| `builtin` | `BuiltinNatBackend`, POM2's own user-mode NAT, in every desktop build |
| `loopback` | `LoopbackNetworkBackend`: `transmit()` feeds `receive()`. Self-test; also drives both pinned smoke tests (no real network in CI) |
| `none` | `NullNetworkBackend`, `isValid()` false: frames are dropped, nothing arrives; the cards stay pluggable and detectable |

A nonempty `uthernet_nat_forwards` selects the built-in NAT even under `slirp`.

**libslirp is an optional build dependency** (`POM2_HAVE_SLIRP`, set when `pkg-config`
finds `slirp`). CMake does not look for it on WIN32: vcpkg has a port, but
`SlirpNetworkBackend`'s poll loop is written against POSIX `poll()` over libslirp's
fds and cannot be verified without a Windows libslirp build. The built-in NAT carries
the frames there. libslirp stays the default where it exists: the more complete stack.

**Why not TAP/pcap:** they need root (`CAP_NET_ADMIN` / `CAP_NET_RAW`). libslirp
terminates the guest's IP in our process and re-opens user-space sockets: no
privileges, no host configuration, same behaviour in CI. The cost: outbound only (no
inbound without port forwarding), ICMP only where the host allows unprivileged ping
sockets, guest unreachable from the LAN.

## Virtual network

libslirp's defaults, same as QEMU `-net user`; the built-in NAT keeps the numbering:

```
10.0.2.0/24   the virtual network
10.0.2.2      virtual router / gateway (the host)
10.0.2.3      virtual DNS server
10.0.2.15     what the DHCP server hands out
```

Without DHCP, configure IP65 / Contiki with `10.0.2.15 / 255.255.255.0 / 10.0.2.2 /
10.0.2.3`.

`resolveMac()` synthesises `52:55:<ip bytes>`. libslirp's ARP responder answers only
for the gateway, the DNS address and guestfwd addresses, in that form ([C] libslirp
v4.9.6 `src/slirp.c:83` `special_ethaddr`, :1234-1254); for any other address POM2
makes the same form, and `slirp_input` never checks the destination MAC
(slirp.c:1278-1312), so an IPRAW frame is taken without an ARP round-trip.

## Threading

Driven from the CPU thread under `stateMutex`, via `SlotPeripheral::advanceCycles`.
**Nothing may block:** `receive()` returns <= 0 when idle, `poll()` uses a zero
timeout. Both cards throttle to one `poll()` per ~2048 CPU cycles (≈ 500 Hz): well
inside any Ethernet deadline, cheap enough to be unconditional in the cycle hook.

## The libslirp fence

`SlirpOptions` (`SlirpNetworkBackend.h`), read by `makeEthernetBackend`
(`NetworkCardSettings.cpp`), both false by default:

| Knob | Key | Effect |
|---|---|---|
| `allowHostLoopback` | `uthernet_allow_loopback`, shared with `W5100Device::setAllowLoopback`: one user decision about one perimeter | false → `cfg.disable_host_loopback = 1`: `10.0.2.2:<port>` is not re-opened as `127.0.0.1:<port>` |
| `restricted` | `uthernet_slirp_restricted` | false → the guest reaches the LAN and the internet; true → it does not, and DNS is dropped too (`SlirpNetworkBackend.h`) |

Closing the loopback costs nothing else: with both knobs at their defaults the LAN, the
internet and the virtual DHCP/DNS at 10.0.2.2-3 keep working.

**Trap: `disable_host_loopback` is only half of the fence.** It refuses the *alias*
route (`10.0.2.2`, in `sotranslate_out`); a frame naming `127.0.0.1` or `0.0.0.0`
directly is an ordinary foreign destination that an older libslirp dials. Three raw
guest paths land in `transmit()` (the CS8900A's TX buffer, the W5100's MACRAW and
IPRAW), so `SlirpBackend::transmit` filters IPv4 destinations:

- while `allowHostLoopback` is false, 127/8 and the DNS address on any port but 53
  ([why](network-builtin-nat.md#the-fence)) are dropped, said once (`framesNamesHostLoopback`);
- whatever the setting, 0/8, 169.254/16, 100.100.100.200 (a cloud metadata service),
  168.63.129.16 (Azure's platform services), 224/4 and 240/4 (`framesNamesReservedRange`).
  **The opt-in opens the loopback and nothing else**: otherwise it opens a cloud VM's
  metadata address on libslirp < 4.9.6;
- one exception: 255.255.255.255 to UDP port 67, the DHCP DISCOVER of a guest with no
  address, which slirp's own server answers in-process. DHCP never needs 224/4.

**libslirp ≥ 4.9.6 closes the direct route itself** (upstream 2026-10-25, "Reject
martians"): it drops a guest packet naming 127/8 or 0.0.0.0 (and 240/4 other than the
broadcast) whatever `disable_host_loopback` says, but not the rest of 0/8, nor
169.254/16 or 224/4 ([C] libslirp v4.9.6 `src/ip.h:245-278` `in_martian_destination`,
`src/ip_input.c:139-143`, read 2026-12-04 from the qemu/libslirp GitHub mirror's tag
and 2026-12-10 from gitlab.freedesktop.org, the library POM2 links). It also refuses
martian *sources*: 127/8, multicast, 240/4. Its 240/4 arms are `#ifdef
IN_EXPERIMENTAL` / `IN_CLASSE` / `IN_BADCLASS`, so they depend on the host's headers;
POM2's filter makes that moot. With the opt-in the guest then reaches the host only
through `10.0.2.2`, the route libslirp documents. POM2's own drop stays for older
libraries.

**Drift risk: the policy lives in four places** (`W5100Device`, `FujiNetNetDevice`, the
slirp backend, `nat::routeDestination`). Change them together, but they are not
interchangeable: an IPRAW DHCP broadcast must pass the backend and would fail
`checkDestination`.

Test: `slirp_loopback_fence` (opt-in on and off through the alias; the direct route is
only reported, since it depends on the library; exit 77 without libslirp).
