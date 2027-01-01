# Uthernet II (W5100): the chip and the card

How the W5100 behaves as the 6502 sees it: registers, rings, SEND/RECV/DISCON rules, slot IRQ, known limits.

Files: `src/UthernetIICard.h/.cpp` (card, catalog key `uthernet2`), `src/W5100Device.h/.cpp` (chip)

Host side (loopback fence, listening, virtual DNS, snapshots, sessions, browser): [card-uthernet2-host.md](card-uthernet2-host.md).

## Model and references

**Not a packet-level model, on purpose.** The W5100 is a TCP/IP *offload engine*: the guest writes an address
and a port into registers, issues `CONNECT`, then pushes payload at a ring buffer; the protocol work happens in
the chip. Each of the four sockets in TCP or UDP mode therefore owns a real non-blocking host socket, and those
modes need **no Ethernet backend**. IPRAW and MACRAW go through the `NetworkBackend`, never a host socket.

**MAME has no W5100 device** (its Apple II Ethernet stops at the Uthernet I). The reference is [D] AppleWin
`source/Uthernet2.cpp` + `source/W5100.h` (GPL-2.0+, Andrea Odetti), cross-checked against the WIZnet W5100
datasheet v1.2.8 and the Uthernet II manual (2018-11-17). Bare line citations in `W5100Device.cpp` are AppleWin's
@ d3c98bae.

## Memory map (32 KB, through the indirect window)

| Range | Contents |
|---|---|
| `$0000-$002F` | common registers: mode, gateway, subnet, MAC, our IP, retry timing, RX/TX memory allocation |
| `$0400-$07FF` | four 256-byte socket register banks (S0..S3) |
| `$4000-$5FFF` | 8 KB TX buffer, carved between sockets by TMSR |
| `$6000-$7FFF` | 8 KB RX buffer, carved between sockets by RMSR |

## Bus decode

- **Only A0 and A1 reach the card**, so the four registers repeat four times across `$C0nX`. Canonical group:
  `$C0n4` mode, `$C0n5` addr-hi, `$C0n6` addr-lo, `$C0n7` data. The aliasing is real hardware behaviour and
  drivers rely on it: POM2 masks, it does not range-check.
- Auto-increment (mode bit 1) wraps *inside* each 8 KB buffer, never into the next region (manual p. 12).
- The address and data ports exist only with IND (mode bit 0) set. Clear, as after any reset, the four ports are
  `$0000-$0003` = MR, GAR0-GAR2, because the card grounds ADDR2-14 ([B] manual p. 48 and data sheet v1.2.8 § 6.1
  p. 60, page images; inferred, not read on a card). Every driver read sets IND first
  (`UthernetIICard::directBus`).

## Receive

The chip prepends a header to received data in the RX ring, and `SN_RX_RSR` counts it ([B] W5100 datasheet v1.2.8
§§ 5.2.2-5.2.4 pp. 52, 58-59; MACRAW is socket 0 only, p. 58):

| Socket mode | Header |
|---|---|
| TCP (`ESTABLISHED`) | none, raw stream |
| UDP | source IP (4) + source port (2) + length (2) |
| IPRAW | source IP (4) + length (2) |
| MACRAW | length (2), and it **includes the two length bytes** |

- MACRAW and IPRAW receive raise RECV like the others: [B] data sheet v1.2.8 § 4.2 Sn_IR p. 29 makes RECV
  mode-independent, and the common `IR` is derived from `Sn_IR`.
- `Sn_RX_RSR` pulls a packet on one byte read only (no tearing).
- `Sn_RX_RD` must run free: masked, a full ring reads as unread.
- [Receive capacity](../audits/sources-research-2026-12-28/decisions.md#w5100-receive-capacity) uses the full RX
  allocation. The chip's write counter wraps at 16 bits; only buffer accesses use the physical offset. Sessions
  retain the counter across a full turn in `W5S` 3.

## SEND, and how a socket ends

All reachable from the stock WIZnet driver, whose `send()` spins on SEND_OK. `Sn_IR` and the common `IR`/`IMR`
have the usual write-1-to-clear semantics.

- A SEND of **exactly** `Sn_TX_FSR` bytes transmits the full ring (the driver's max-throughput path): the pointers
  are differenced before being masked.
- **Both `Sn_TX` pointer conventions are accepted.** `Sn_TX_WR` runs free ([B] W5100 v1.2.8 p. 46); one masked
  into the ring is tolerated ([E], no driver known). `stagedTxBytes(rd, wr, size)` takes the unmasked difference
  when it *can* be a byte count (`wr - rd <= size`), the modulo when it cannot.
- A TCP SEND is allowed in ESTABLISHED and in CLOSE_WAIT (`sendData`): the peer has half-closed, the guest still answers.
- A SEND in a **non-transmitting** state (SYN_SENT, say) does not advance `Sn_TX_RD`.
- `SEND_OK` does not wait for the peer's ACK.
- `SEND_MAC` (`$21`) and `SEND_KEEP` (`$22`) are handled.
- **DISCON with no connection** (`SOCK_INIT`, `SOCK_LISTEN`) is ignored: only CLOSE frees such a socket ([C]
  Spectranet ROM and WIZnet's ioLibrary).
- **DISCON with a tail still owed** parks the socket in FIN_WAIT from ESTABLISHED, in LAST_ACK from CLOSE_WAIT
  (the peer half-closed, the guest answered, the host took part of it: the HTTP/1.0 and IRC shape). `poll()` closes
  it once the tail is out. [B] W5100 datasheet v1.1.6 § 4.2 lists both among the statuses "shown in the process of
  connection termination"; [B] RFC 793 § 3.2 places CLOSE from CLOSE-WAIT in LAST-ACK. The deferred close raises
  Sn_IR DISCON as the immediate one does: § 5.2.1.1's "First method" waits on that bit after the DISCON. A tail the
  host can no longer send ends in TIMEOUT (§ 4.2 Sn_CR DISCON: "If connection termination is failed, Timeout
  interrupt will occur").
- **A TCP send that fails** (at once, from the kept tail, or a peer that leaves more than 1 MiB unsent) closes the
  socket **and raises `TIMEOUT`**: [B] W5100 data sheet v1.2.8 § 4.2 Sn_IR p. 29, `TIMEOUT` "during connection
  establishment or termination and data transmission".
- **A peer's reset met while receiving** closes the socket and raises DISCON: [B] W5100S v1.2.0 p. 43, inferred for
  the W5100, whose sheet (v1.2.8 p. 47) names no reset; settled by a real card whose peer resets the connection,
  `Sn_IR` and `Sn_SR` read after it.
- **A discarded datagram is one datagram, not the socket.** `W5100HostSocket::send` has three failure classes:

| Result on a UDP socket | Cause | Guest sees |
|---|---|---|
| `Discarded` | `ENETUNREACH`, `EHOSTUNREACH` and the like | `TIMEOUT`, not `SEND_OK`; socket kept ([B] data sheet v1.2.8 p. 55: "Timeout occurs if remote peer does not exist") |
| `EarlierRefused` | `ECONNREFUSED`, the ICMP answer to an earlier datagram | `SEND_OK` stands. The chip reports it in IR bit 6 (UNREACH) with UIPR/UPORT (p. 22), which POM2 does not model |
| `Failed` | any other error (a would-block is not one) | socket torn down (`clearSocket`), `TIMEOUT` raised |

## Writable timing registers

`RTR`/`RCR`/`IMR`/`PMAGIC` writes land. [B]
[W5100 v1.2.8 p. 25](../audits/sources-research-2026-12-28/decisions.md#w5100-ptimer-and-pmagic) also makes
`PTIMER` writable on a stock card. Rewind and sessions preserve guest values including zero. The virtual-DNS marker
masks reads of it while that extension is enabled. Old `W5S` records with zero recover the stock default `$28`.

## Slot IRQ

`UthernetIICard::updateIrq` drives the slot line with `W5100Device::interruptAsserted()` = `(IR & IMR) != 0`, a
level, after every access, every service pass, a reset, a snapshot or session load and a plug.

- [B] Uthernet II manual (2018-11-17) pp. 44-45 has software arm IMR ($EF at $0016); its schematic (printed
  pp. 47-48, PDF 50-51, page image) runs the W5100's pin 56 /INT (net INT_W) through IC3, a 1G07 buffer, to the
  connector's /IRQ. [B] W5100 data sheet v1.2.8 § 4.1 IR p. 22 holds /INT low "as long as any masked signal is
  set"; IMR p. 23.
- IMR resets to 0 and no driver POM2 knows writes it: ip65 @ 25a9c5a `drivers/w5100.s`, Contiki @ 919124f
  `cpu/6502/net/w5100.S`, A2osX @ f3fe66f7 `DRV/UTHERNET2.DRV.S.txt` (A2osX names `W5100.AR.IMR` in
  `INC/NIC.W5100.I.txt` and never uses it).
- A program that arms IMR with no handler hangs on the unclaimed interrupt, as on the card.
- The session record needs no extra field (IMR is a common register, Sn_IR is in the socket table); a load asserts
  the level they give and the guest's acknowledgement releases it.

## Known limits

- The chip's own answer to a ping (MR bit 4, PB, clear) is not modelled.
- An IPRAW SEND above 1480 bytes leaves as one oversized frame ([F] on the chip).
- A UDP SEND above 1472 bytes is cut into 1472-byte datagrams, as the W5100S (p. 42), W5300 (p. 73) and W5200
  (v1.4.0 p. 35) do; the W5100's sheet does not say.
- The chip can lose a UDP or IPRAW SEND that meets an arriving frame ([B] WIZnet errata sheet v2.6, erratum 1);
  POM2 never does.
- A received IP fragment is dropped, never handed to an IPRAW socket as a datagram ([B] data sheet p. 5 "Not
  support IP Fragmentation"; that the chip drops it is inferred).
- `Sn_MR` MULTI/ND is not offered: a missing feature, reviewed, not a wrong answer.

## Tests

| Test | Covers |
|---|---|
| `uthernet2_w5100_smoke` | registers, rings, RECV in MACRAW/IPRAW, `testSlotIrqFollowsIrAndImr`, and a **real TCP session** (OPEN, CONNECT, SEND, RECV, CLOSE) against a loopback listener the test opens, with no `NetworkBackend` plugged: the proof that none is needed |
| `w5100_socket_seam` | DISCON tails, send failures, peer reset, discarded datagrams at device level. The host errno half is unpinned: no unprivileged probe could raise one |
| `uthernet2_ip65_integration`, `uthernet2_telnet_integration`, `uthernet2_gopher_integration` | unmodified binaries from sbabcoc/Uthernet2 through the production CPU, Memory, SlotBus, card and built-in NAT. IP65: DHCP, DNS, TCP echo. Telnet: negotiation, ANSI, input, FIN. Gopher: menu selection, document paging. Local servers only: no Internet service, downloaded Apple ROM or libslirp |
| `session_cards_net` | the IRQ level across a session |

Fixtures, source revision, hashes, notices and the ROM substitute's limits: `tests/fixtures/uthernet2/README.md`.
