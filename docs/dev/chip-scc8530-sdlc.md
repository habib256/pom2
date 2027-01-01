# Z8530 SCC: SDLC and LocalTalk

How the SCC model handles synchronous frames, and what a LocalTalk peer would have to respect. The rest of the chip: [chip-scc8530.md](chip-scc8530.md).

Files: `src/Scc8530Device.h/.cpp`; tests `scc8530_sdlc_recovery`, `scc8530_smoke`, `workstation_card_smoke`.

**SDLC is NOT a MAME port.** MAME does not model it (`do_sccreg_wr4` logs *"SDLC - not
implemented"* and every CRC reset code in WR0 is a no-op), so POM2 models it from the Zilog
SCC/ESCC user manual (UM010902), [B]. Every site is marked `SDLC (datasheet, not MAME)`.

Below, "Zilog 1992" and a bare page number are the SCC User's Manual (1992), [B].

## What is modelled

| Modelled (what a byte seam can carry) | Not modelled (what exists between the bytes) |
|---|---|
| frame delimitation; the Tx Underrun/EOM latch that closes a frame; Sync/Hunt and Enter Hunt; address search against WR6 with the `$FF` broadcast; Send Abort; End Of Frame with its residue code as a special receive condition (the FIFO locks until Error Reset) | bit stuffing, the flag patterns, the FM0/DPLL line coding |

- **CRC**: on transmit a *guarantee* rather than two bytes on a wire; a received frame does put its
  two FCS bytes in the FIFO. `receiveFrame` takes a `crcError` flag for a caller that wants to
  present a bad FCS.
- **RR10 D7/D6** (One and Two Clocks Missing, Zilog 1992 p. 5-26, page image) are always 0 here.
  The card's firmware tests D7 as carrier sense before it transmits ([C] 341-0358-A
  `$DD45-$DD51`), so a LocalTalk peer would have to drive it.

## Byte time

**An SDLC byte is exactly its data bits.** MAME's `update_serial` always hands diserial a start
bit, which would make every byte 9/8 too long and put a 230.4 kbit/s LocalTalk driver 12 % off;
`frameHalfBits` special-cases it. The byte-synchronous modes (monosync, bisync, external sync) have
no start bit either but keep their parity bit: Zilog's manual § 2.3.2, "Start and stop bits are not
required in synchronous modes". WR4 D0's parity bit counts in SDLC too (Zilog 1992 p. 4-20, page
image: appended to every character, though "not normally used in SDLC mode"): nine bit times, not
eight; pinned by `scc8530_smoke`.

## Transmit

- **End of frame.** The CRC takes 16 bit times with RR0 D2 at 0, then sets it and the transmit
  interrupt, even after Reset Tx Int Pending (Zilog 1992 p. 2-25, p. 5-3, page images). The host
  gets the frame then. A byte written during the CRC replaces it with a flag and starts the next
  frame (p. 2-27): the first frame, bad at any receiver, is dropped; the flag's own time is not
  modelled.
- **Underrun without a CRC**: the frame is delivered only with the EOM latch reset, WR5 D0 set and
  WR10 D2 clear ([B] AMD Am8530H/Am85C30 Technical Manual 1992 p. 4-28, page image); otherwise it
  is dropped (`traComplete`).
- **Tx Enable falling** ends the frame undelivered.
- **Reset Tx Underrun/EOM** preserves the latch with the transmitter disabled (p. 5-3). An enabled
  external/status interrupt can still present D6 low in the latched copy: `checkDisabledEom`.
- **RR0 D6** (p. 5-21): only its 0-to-1 edge interrupts, from an underrun, Send Abort or a disabled
  transmitter (`raiseTxUnderrun`). Pinned by `scc8530_smoke`.
- **All Sent**: RR1 D0 always reads 1 in synchronous and SDLC modes (p. 5-24, page image;
  `rr1View`), and /RTS follows WR5 at once there, Auto Enables or not (pp. 4-11, 4-22).
  Pinned by `scc8530_smoke`.
- **WR0 Send Abort also empties the one-byte transmit buffer**: on a 1-slot FIFO `dataWrite`'s
  `full` test *is* `!TBE`, so a stale byte would open the retransmission.

## Receive

- **`receiveFrame` never pushes past the FIFO's three characters**: `Channel::rxPending` holds the
  tail and `pumpRxPending()` feeds it as the reader drains, putting EOF and the FCS verdict on the
  byte that really closes the frame.
- **Sync/Hunt** interrupts on both edges, Enter Hunt included ([B] AMD 1992 § 3.8.1 p. 3-13, page
  image), and the abort that ends a frame sets it again (Zilog 1992 pp. 2-31, 4-27, 5-7, against its p. 5-22;
  `pumpRxPending`).
- **Address range.** WR3 D1 compares the address's high four bits only (p. 5-8, page image); `$FF`
  is still the broadcast.

Pinned by `scc8530_sdlc_recovery`.

## LocalTalk, from Apple's own driver

On the card's 65C02, Apple's LAP driver puts real LocalTalk frames on the wire: `0B 0B 81` is
**lapENQ**, LLAP node-address acquisition; once the node has claimed `$0B` it broadcasts `FF 0B 84`
and short DDP datagrams `FF 0B 01 00 06 …`, and WR6 ends up holding `$0B`. Pinned by
`workstation_card_smoke`.

- **The card disables its receiver while it transmits** (LocalTalk is half-duplex) and re-enables
  it afterwards. A host-side endpoint that answers a frame must wait for WR3 D0 to come back, not
  just for an inter-frame gap: a reply 100 cycles after the frame closes is dropped because
  `receiveFrame` correctly finds the receiver off.
- **Answering lapENQ with lapACK does not (yet) move the card off `$0B`.** The frame is accepted
  (the FIFO fills and the interrupt fires) but the driver keeps enquiring. Open: a timing window, a
  missing status bit, or what this firmware does with no real network.
  → [CARDS-002](../backlog/cards.md#cards-002)
