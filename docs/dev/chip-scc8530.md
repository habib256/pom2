# Zilog Z8530 SCC (`Scc8530Device`)

What the serial chip of the Workstation Card models, where it departs from MAME, and which manual page says so. SDLC and LocalTalk: [chip-scc8530-sdlc.md](chip-scc8530-sdlc.md).

Files: `src/Scc8530Device.h/.cpp`. Port of MAME `src/devices/machine/z80scc.{h,cpp}`. User: [card-workstation.md](card-workstation.md), whose firmware drives it at `$7500-$7503` of the card's address space. Also the Macintosh's and IIgs's serial chip.

## Contract

- **`tick()` counts PCLK, not CPU cycles.** Every rate descends from PCLK, so the caller scales;
  that keeps the datasheet's `TC = clock / (2 × rate × mode) − 2`. Both internal clocks run on an
  exact integer accumulator (`acc += ticks × rate`, whole periods drawn out), so a caller that
  ticks once per 4096-cycle chunk loses no edges and drifts no more than one that ticks every
  cycle. The Zero Count timer draws them with a modulo and raises once: it can be programmed faster
  than the caller's grain (time constant 0 is PCLK/2), and its interrupt is a level in RR3, so N
  raises and one are indistinguishable.
- **Abstraction level.** The register file, interrupt block and status bits are LLE. The wire is
  **byte-granular**: MAME shifts bits through `device_serial_interface`; POM2 holds a byte in the
  shift register for exactly its frame time and hands it over whole. `frameHalfBits` reproduces
  `set_data_frame(1, data, parity, stop)` in half-bit units, so 1.5 stop bits lands on a boundary.
  Nothing on an Apple II can observe the difference, and a host-side LocalTalk endpoint would
  attach at that seam. → [lle_vs_hle](../lle_vs_hle.md)
- **Variant fold.** Of the eight parts behind MAME's `m_variant`, POM2 instantiates only the NMOS
  `TYPE_SCC8530`: no Z-Bus accessors (`SET_Z80X30`), no extended read or WR7' (`SET_ESCC`/`85C30`),
  3-byte receive FIFO, **one-slot** transmit buffer. Every folded branch is marked at its site. So
  the NMOS remap in `scc_register_read` is unconditional: RR4-RR7, RR9 and RR11 are permanently
  images of RR0/RR1/RR2/RR3, RR13 and RR15, and have no handlers because they are unreachable.
  Re-widening to the ESCC is un-folding, not re-deriving.
- **Two pin orderings.** `readAbDc`/`writeAbDc` (A1 = A//B, A0 = D//C) and `readDcAb`/`writeDcAb`
  (the other way round), as MAME's `ab_dc_*` and `dc_ab_*`. The Workstation Card wires the first:
  `$7500` is channel B control, `$7502` channel A control, `$7503` channel A data. The ROM shows
  it: `LDA #$03 / STA $7502 / LDA $7502` polls **RR3**, which exists in channel A only, and
  `$10`/`$30` written to `$7500` are Reset External/Status and Error Reset.
- **Snapshot**: v3 appends fields after the variable-length tx frame; v4 carries the 4-slot receive
  ring (a v3 blob restores with its ring re-laid in read order); v5 adds one byte, the channels
  sending a frame's CRC, and is written only then. `restoreSnapshot` budgets per channel, including
  the variable-length SDLC `txFrame`, so a truncated `.p2s` cannot over-read (reachable through
  `WorkstationCard::loadSnapshotState`).

## Upstream state (as of 2026-12-23; WR14 row 2026-12-30)

When you take another upstream fix, add its row: a pin must list what it does **not** include.
Anything after `75b70f719d` is unexamined. Audit:
[parite-z80scc-2026-11-01](../archive/parite-z80scc-2026-11-01.md).

| Upstream | Date | Taken here? |
|---|---|---|
| `588eeb33` (the original pin) → `19d729b6` | 2026-08-29 → 10-11 | **Yes**, in full. `19d729b6` is receive-overrun reporting and special receive conditions. |
| `2071f9aa` | 2026-10-12 | **Yes.** Rx-Int-on-First-Character arms on mode selection (`doWr1`). |
| `17842be9` | 2026-10-12 | **Partly.** The WR5 fix is taken (a change confined to RTS / DTR / Send Break does not reset the transmitter, `doWr5`; POM2 goes further, below). **Not taken**: the per-slot receive-error FIFO that reports parity and framing errors with the character they belong to, and break/abort detection in `write_rx`. |
| `c80d0854` | 2026-10-14 | **Yes.** Auto Enables *gates* the transmitter and receiver (`receiveAllowed` / `transmitAllowed` / `resumeTransmit`) instead of rewriting WR3 D0 / WR5 D3 from the pins. RR2B reports no pending interrupt as a channel-B special receive condition (`doRr2`). |
| `ee22203c` | 2026-10-07 | **Yes** (the loopback half). In Local Loopback the external RxD pin is ignored; Auto Echo is the exception. |
| `45b6864291` | 2026-11-15 | **Yes** (the value, 2026-12-30). Hardware reset of WR14 is `(wr14 & 0xc0) \| 0x20` (below). |
| `9238ecee96` | 2026-11-17 | **Yes.** A baud-rate generator switched off and on again does not strand the byte waiting behind the character in flight (`updateSerial`). |
| `75b70f719d` | 2026-11-18 | **No.** /RTxC and /TRxC as edge inputs: nothing in POM2 drives them that way. |

Checked verbatim against MAME: the BRG zero-count gating, `update_extint`'s latch advance,
`data_write`'s TBE/`tx_int_disarm` order, the WR0 pointer protocol, RR3 A-only, RR2 status
modification, the baud rate (WR12/13 = 6 → exactly 230 400), the foreign-bus dummy accesses (a
no-op on the CMOS core), and the card CPU across a host reset
([printer plan 2 § 5.1](../printer_plan_2.md#51-the-341-0358-a-dump)).

Below, a bare page number is the Zilog SCC User's Manual (1992), [B].

## Transmitter: divergences from MAME

- **The character in the shifter completes.** [B] Zilog SCC User's Manual (1992) p. 5-10 (page
  image) and p. 4-21. MAME resets the shift register when WR4 changes or when WR5 changes Tx Enable
  or the length, which loses the character and, after a WR4 change, hangs a byte waiting behind it.
  Here a new length acts on the next character (`loadShifter`), Tx Enable stops the next load, and
  Send Break hides the character while the shifter runs on.
- **Word length is WR5 D6-D5**, independent of WR3's receive length, and "in the Six or Seven
  Bits/Character modes, unused data bits are ignored": [B] Zilog Z8030/Z8530 SCC Technical Manual
  00-2057-03 (1986) § 7.1.6, Table 7-3. MAME's `update_serial` (`z80scc.cpp:2853` @ `mame0289`)
  builds one frame from the RECEIVE length for both directions (`AMONT FAUX`; Rx 8 / Tx 7 would
  send `$C1` in 10 bit times instead of `$41` in 9:
  [audit](../archive/provenance-P1a-guess-arbitrary-2026-11-06.md)). `txWordLength` also decodes
  one to five bits in synchronous modes. Pinned by `scc8530_smoke`.
- **Auto Echo**: the transmitter runs but reaches neither the host nor the receiver (p. 2-39, page
  image). Not modelled: TxD tied to RxD, so the received bytes are not sent back out.
- **WR14 reset**: Local Loopback (D4) is clear after a hardware reset (`0x20`), as the text of both
  Zilog manuals (1986 § 7.1.15, 1992 p. 5-19), Zilog 1986 Fig. 3-8 and AMD 1992 Table 7-3 say; only
  the 1992 Table 2-7 and its reprint print it set ([B] on both sides). Apple's 341-0358-A firmware
  writes WR14 with loopback off (`scc8530_workstation_firmware`). Settled by: a real Z8530's
  receiver right after /RESET. Pinned by `scc8530_smoke`.

## Receiver

- **Parity and loopback.** With fewer than eight async data bits and parity enabled, `receiveByte`
  takes parity immediately above the payload. `receiveAsyncFrame` accepts explicit parity even at
  eight bits and checks the first stop sample. Local loopback builds the transmitted word at WR5
  width, then samples it at WR3 width. The
  [isolated character tests](../audits/sources-research-2026-12-28/decisions.md#z8530-asynchronous-reception)
  assume idle after the stop bit. The
  [ten manual checks](../audits/sources-research-2026-12-28/decisions.md#z8530-ten-checks-against-the-1986-manual)
  cover the shared pointer, vector layout, clocks and parity.
- **Unused bits.** A 5, 6 or 7-bit asynchronous character reads with 1s above it; with parity on,
  the parity bit comes first ([B] Zilog 1992 p. 5-7, p. 5-9, page images).
- **Overrun** overwrites the **newest** FIFO entry, which carries the Overrun flag: *"only the
  character that has been written over is flagged"* (RR1 D5), as Zilog documents and MAME master
  (`19d729b6`) does. Pinned by `scc8530_smoke` (`testReceiveFifoOverrun`).
- **The fourth unread character overruns** (the ring is `3 + 1` slots, so three fit). [B] Zilog
  00-2057-03 p. 2-2 (page image): the three-deep FIFO "creates a 3-byte delay time" for the first
  interrupt, so the loss comes with the fourth; [B] AMD's Am8530H/Am85C30 manual 1992 p. 4-6 (page
  image) says the same; [B] Zilog 1992 p. 4-2 (page image) counts the ESCC alike, 8 bytes deep, "a
  8-character buffer", the shift register not counted; [B] Zilog's *Z80-SIO Technical Manual*
  (OCR), the receiver the SCC descends from: "the fourth character assembled replaces the third".
  MAME does this too. Against: Zilog 1992 p. 8-3 (page image), "the fifth character just arrived
  causes an overrun", which its own p. 4-2 contradicts. No measurement was found; four characters
  sent to a real 8530 before the first read would be [A].
- **A read of the empty FIFO returns the last character again**, [B] the same p. 8-3: "You read the
  last character in the buffer" (MAME returns 0). [F] What it returns after a reset. Pinned by
  `scc8530_smoke`.
- **A character landing in a FIFO slot clears CRC along with OVERRUN** in that slot's error byte
  (MAME rewrites framing/parity per byte in `rcv_complete`), so one bad-FCS frame cannot taint
  later clean bytes. Pinned by `scc8530_smoke`.

## Interrupts

The WR9, WR1, MIE, Zero Count IP and Special Receive Condition rules are MAME master's ([D]
`z80scc.cpp`, lines and revisions cited in the source).

- **WR9 channel reset** clears only *that* channel's IP/IUS and RR3 bits
  (`reset_interrupts(int index)`).
- **WR1**: turning a source off withdraws its IP (`reset_ip`); a held Ext/Status latch or a waiting
  character is re-raised when the enable returns.
- **MIE** gates `/INT` and the acknowledge but **not** the IP bits: RR3 polling with MIE clear
  works as Zilog documents, and clearing MIE drops a live `/INT`.
- **Zero Count**'s IP needs WR1 D0, its RR0 bit does not. It shows live in RR0 D1 and interrupts
  once until Reset Ext/Status ([B] AMD Am8530H/Am85C30 Technical Manual 1992 § 3.8.3
  p. 3-14, text layer; `raiseExtStatus`). Pinned by `scc8530_sdlc_recovery`.
- **Special Receive Condition** needs a non-zero WR1 Rx mode; the FIFO locks in modes 01 and 11
  only. In "Rx Int on All Characters", RR2B and the acknowledge report it BEFORE the read, for the
  next character's own error or End Of Frame, and for every character while an overrun is latched
  ([B] Zilog 1992 p. 5-23, p. 2-23, page images; `pendingSource`). That latch does not lock the
  FIFO.
- **The acknowledge's vector** is the acknowledged source's (pp. 2-21, 5-14), and a source in
  service hides those below it (`intAck`; no POM2 machine calls it yet).
- **The Ext/Status latch must be refreshed, not only released.** `updateExtInt` (MAME
  `z80scc_device::update_extint`, `z80scc.cpp:793 @ mame0289`) keeps upstream's `else` branch
  (`z80scc.cpp:819-826 @ b84b1638`, *"Update latched value to match current status"*): without it,
  once a second source moves while the first is pending, the latch and the live status never agree
  again and the Workstation ROM's ISR at `$EE13` loops for ever. Pinned by `scc8530_smoke`.

## Tests

| Test | Pins |
|---|---|
| `scc8530_smoke` (`tests/scc8530_smoke_test.cpp`) | reset values, the two-step register pointer with Point High, the card firmware's RR3 poll, BRG arithmetic (TC 10 → 9600 baud at 3.6864 MHz ×16), byte-time-accurate local loopback, the receive FIFO, vector modification + IUS + the MIE gate, Zero Count, both pin orderings, the WR9 reset commands; a character completing in the shifter, Auto Echo, the acknowledge's vector; the snapshot over-read against a `PROT_NONE` guard page, a crash on every POSIX runner |
| `scc8530_sdlc_recovery` | [the SDLC page](chip-scc8530-sdlc.md), plus the Zero Count status |
| `scc8530_workstation_firmware` | Apple's 341-0358-A ROM runs its power-on self-test, a **255-byte loopback ping-pong on both channels inside a fixed 8000-poll budget** (so transmit timing, TBE/RxCA and the one-slot buffer must agree), then leaves the chip in SDLC at **230400 bit/s** |

From the firmware test:

- The POST's budget puts a **ceiling** on the card CPU relative to the chip clock: with no wait
  state it passes up to 2.0 MHz against a 3.6864 MHz /RTxC and fails from 2.05 MHz. An upper bound,
  not a measurement of the rate ([card clock](card-workstation.md#clock)).
- `3686400 / (6 + 2) / 2 = 230400` with the firmware's own divisor identifies the /RTxC crystal.
- The harness borrows `Memory` in flat test mode and shims the I/O page by decoding effective
  addresses around each step: deliberately not a card emulation, documented as disposable in the
  test's header. → [printer plan 2 § 5.2](../printer_plan_2.md#52-the-memory-map-the-dump-implies)
