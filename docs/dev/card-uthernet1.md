# Uthernet I (CS8900A)

How the Uthernet I's Ethernet chip behaves register by register, where POM2 leaves MAME for the data sheet, and what silicon has still to settle.

Files: `src/UthernetCard.*` (card, catalog key `uthernet`), `src/Cs8900aDevice.*` (chip), `src/Uthernet_ImGui.*` · Transport: [network-backends.md](network-backends.md)

Port of MAME `src/devices/bus/a2bus/uthernet.cpp` (BSD-3, R. Belmont) over
`src/devices/machine/cs8900a.cpp` (GPL-2.0+, Rhett Aultman, from Spiro Trikaliotis'
VICE model; GPL-3.0 POM2 may use it). Every function in `Cs8900aDevice.cpp` carries the
MAME line range it mirrors.

The card is a thin shim: `$C0nX` forwards the low nibble to the chip, the *whole*
address decode. **No slot ROM**: a2RetroSystems left the CS8900A's boot-PROM interface
unpopulated, so `slotRomRead` keeps the default (the floating bus) and every driver
loads from disk. A signature here would make ProDOS probe a device that does not exist.

## Chip shape

16 bytes of I/O space hide a 4 KB indirect register file, the *PacketPage*: pointer at
`$C0nA/B`, data window at `$C0nC/D`. Frames are not DMA'd: a received one lands at
PacketPage `$0400` and is read a byte at a time through RXTXDATA (`$C0n0/1`).

- Pointer bit 15 = auto-increment: [B] DS271F5 Fig. 18 p.76, to the next word; POM2 adds
  one per byte access, as [D] MAME @ mame0289, so a low-high pair moves two. [B] AN181
  REV1 p. 2: it "cannot be used in 8 bit mode".
- Pointer bits C-E always read 011b ([B] §4.10.5 p.76; MAME keeps a written bit E).

## Transmit: four steps, skipping one must emit nothing (pinned)

([D] `cs8900a.cpp:210-215, 839-904 @ mame0289`)

1. write TxCMD (`$0144`) → `GOT_CMD`
2. write TxLength (`$0146`) → `GOT_LEN`, if `3 <= len <= 1518` ([B] Cirrus Logic CS8900A
   DS271F5 §4.5.1 p. 69 gives the minimum; §4.5.2 p.70 and Table 36 say '>3': [F]
   TxLength = 3 on silicon; [D] MAME uses 4)
3. **read** BusST (`$0138`) and observe `Rdy4TxNOW` → `READ_BUSST`. Observed on the odd
   (high-byte) read: MAME parity ([D])
4. push `len` bytes through RXTXDATA; the last releases the frame. With TxCMD's
   InhibitCRC the last four are the driver's own FCS ([B] DS271F2 Table 36 p. 106) and
   do not reach the backend, from 64 bytes up

LineCTL's SerTxON and SerRxON each gate their own half: a change of SerRxON neither
cancels a transmit nor frees a buffered frame, it stops arrivals ([B] DS271F2 §4.4.16
p. 62, §5.2.5 p. 85).

## LineST (`$0134`)

[B] DS271F2 Table 12 and §§3.10.4, 4.4.17 separate interface selection and LinkOK.
AUIonly wins. Auto selects AUI without 10BASE-T activity (`$0114`) and 10BASE-T with an
active partner (`$1294` for normal polarity). With no cable and 10BASE-T forced, POM2
returns the reset value `$0014` while RX and TX are off and `$0214` with either on.
[F] That boundary and the link delays need a
[card test](../audits/sources-research-2026-12-28/decisions.md#cs8900a-interface-selection).
The two data-port bytes share the sample taken on the low read.

## Receive

Polled. Reading RxEvent (`$0124`) pops the next accepted frame into PacketPage and goes
to `GOT_FRAME`. Reading it *again* before the payload is drained can be an "implied
skip" when another frame waits; an empty event leaves the committed `RxStatus` intact.
With no frame committed, a read of `RxStatus` (`$0400`) stages the next one too ([B]
DS271F2 §5.2.6 p. 85), and the next RxEvent read answers for that frame.

- Readback order, [B] Cirrus AN181 REV1 p.2 (8-bit mode): RxStatus H/L, RxLength H/L,
  then payload L/H per word. The `readRxBuffer` advance asymmetry is **not** a defect:
  MAME's order ([D]), deliberate and pinned.
- The inbound queue is byte-capped (~4 KB, as on the chip) and drops the **arriving**
  frame, counting `RxMISS` + BufEvent.
- `RxCFG.Skip_1` discards the committed receive frame: [B] data sheet §§ 4.4.6, 5.2.5.
- The PacketPage RX window (`$0400-$09FF`) reads its stored bytes: POM2's own [E]
  choice; MAME @ mame0289 returns 0 (cs8900a.cpp:1104-1109). The TX window reads 0, as
  in MAME.

**Address filter.** `shouldAccept` tests `hashMask_`, the decoded copy of the Logical
Address Filter (PacketPage `$0150-$0157`), and the decoded RxCTL. **Trap:** a reset must
clear the decoded copies too, not only the registers: a driver that wants no groups
never writes the LAF and would inherit the previous driver's groups.

- Multicast is bit 0 of the first address byte ([B] 802.3, CS8900A data sheet), so a real
  multicast MAC goes through `MulticastA`; index
  from CRC bits A-F. [D] MAME/VICE's `should_accept` tests bit 7 (`buffer[0] & 0x80`) and
  shifts by 9: a [B] over a [D]. `crc32Ieee()` (IEEE 802.3,
  reflected, poly `0xEDB88320`) equals MAME's `util::crc32_creator::simple`; [B] DS271F5
  §5.2.12.1 p.88 + Table 26 note 6 p.89 (FF..FF → LAF bit 47) confirm the index.
- RxEvent's IndividualAdr / Broadcast / IAHash need RxOK and their RxCTL enables ([B]
  DS271F5 §4.4.7 p.55, Table 26 p.89), those in force when the frame arrived, IAHashA
  included across a session save. [F] Verify the sampling time by changing RxCTL with a
  frame queued.
- One broadcast exception: with LAF bit 47 alone and `RxCTL` = `$0F45`, a broadcast
  reads `$0B04`, Hashed set ([B] DS271F4 Table 26 note 6 p. 89).
- An own-address frame that passes the hash filter reports the hash form: [B] DS271F2
  pp. 55, 88–89 distinguish Hashed and IAHash. POM2 keeps the index even with IAHashA
  clear and clears bit 6 then. [F]
  [Test this combination](../audits/sources-research-2026-12-28/decisions.md#cs8900a-receive-status)
  on silicon: Table 26 gives only one individual hash-hit row.

## ISQ and event registers

The ISQ is synthesised from the event registers, so the idiom "read `$C0n8` until it
returns 0" sees frames and `TxOK`. Each point disarms it when wrong:

- **`RxMISS` is BufEvent bit 10** (`kBufEventRxMiss = 0x0400`; [B] DS271F5 §4.4.13
  p.60); bit 9 (`$0200`) is `TxUnderrun`.
- **BufEvent and RxMISS clear on read**, on the way *out* of the access so the guest
  gets the word it is fetching (`sideEffectsAfterReadPp`): the idiom's exit condition.
- **Reading the ISQ clears the register it reports, `RxEvent` included** ([B] DS271F4
  §5.1 p. 78): a direct `RxEvent` read after it learns of the next frame, or reads
  `$0004`. A frame learnt from `RxStatus` (`$0400`) is still `RxEvent`'s next answer
  (`isqStagedFrame_`).
- **`TxOK` follows the transmitter, not the backend**: gated on `txEnabled_` alone,
  POM2's own condition (neither MAME @ mame0289 nor AppleWin @ 0aee064a sets TxOK), so a
  card with no host transport (`ethernet_backend = none`, or a build with neither libslirp
  nor sockets) still completes a transmit. TxEvent is the last packet's status ([B] DS271F4 §4.4.10 p. 57), not a sum. [F] On silicon: [B] DS271F2 §4.4.22
  p. 67 allows no transmission without a link, and does not say what TxEvent then shows.
- **TxEvent and BufEvent reach the ISQ only through their interrupt enables** (TxCFG,
  BufCFG; [B] DS271F5 §5.1 p.78), so draining the ISQ does not rob a driver polling them;
  RxEvent is reported regardless ([F] POM2's choice; [B] AN181 p.2: 8-bit mode is
  polled, interrupts unsupported).
- **Act-once bits read back clear** ([B] DS271F2 §4.4.3.1 p. 50): SWint-X raises
  BufEvent's SWint, which reaches the ISQ without an enable; ResetRxDMA empties the
  receive buffers (p. 66).

## ENDEC loopback and counters

TestCTL's ENDECloop keeps the frame inside the chip ([B] DS271F2 p. 67, Table 37 p. 107).
In 10BASE-T mode FDX receives the frame.
[InhibitCRC](../audits/sources-research-2026-12-28/decisions.md#cs8900a-loopback-check-sequence)
lets the driver supply an incorrect FCS; CRCerrorA controls its admission; BufferCRC
returns the received bytes. Half duplex stops on the first collision with Onecoll,
otherwise on the sixteenth.
[Counter reports](../audits/sources-research-2026-12-28/decisions.md#cs8900a-collisions-and-counter-reports)
enter the ISQ on an enabled 511 to 512 transition; RxMISS precedes TxCOL. [F] Verify the
internal loopback contribution to TxCOL on silicon.

## Other deliberate deltas from MAME

- MAME is *pushed* frames by `device_network_interface::recv_start_cb`
  (`cs8900a.cpp:1483-1512 @ mame0289`); `pumpBackend()` pulls from the `NetworkBackend`
  on the cycle hook and applies the same `shouldAccept()` pre-filter, at most 32 frames
  per call so a busy link cannot stall the CPU thread in one `advanceCycles`.
- MAME's `assert()`-heavy PacketPage macros are clamped accessors: a mis-decoded `$C0nX`
  must never take the emulator down.
- `peek()` stands in for `machine().side_effects_disabled()` in the debug panel.

## Reset and power

[Audit](../archive/reset-wiring-2026-11-29.md) § 3.

- [B] The card stores **no MAC**: the IET8900 "IP Dragon" module that carries the
  CS8900A ties EEDI to GND (data sheet PB1 p. 2), and DS271F4 § 4.6.2 makes the
  Individual Address undefined after any reset without an EEPROM. So `onPowerCycle()`
  puts the configured address back (`setMacAddress`, else `kDefaultMac`, an [F]
  stand-in for "undefined") before the reset: a guest-programmed IA must not survive a
  cold boot.
- `onReset()` is a full chip reset that **keeps** the IA. Graded, not settled: [F]
  whether the carrier wires slot pin 31 (active low) to the module's RESET (J1.6, active
  high, so through its 74LS04: [E], inferred from the parts list) is undocumented; [D]
  MAME `uthernet.cpp:55` @ mame0289 resets the chip on Ctrl-Reset while AppleWin
  `Uthernet1.cpp:1033` @ 0aee064a does nothing; the kept IA is [F] (MAME/VICE's "real HW
  keeps the last set address" is [E]). No driver found cares: [C] IP65's `reset:`
  rewrites the IA every time. A software test that would settle both:
  [measurement disk plan](../measurement_disk_plan.md) § 1.

## Snapshot and sessions

- **Rewind blob:** the whole 4 KB PacketPage; `RewindBuffer.cpp` XOR-deltas it, so a
  mostly idle NIC costs a handful of bytes a frame. The *inbound frame queue* is
  deliberately NOT saved: it mirrors host network state that has moved on, and restoring
  it would re-deliver consumed packets. v3 adds the ISQ staged-frame flag as its last byte (v1 and v2
  load with it clear); pending counter reports select v4, bits 1–2 of that same byte.
- **Session (kind 42):** the rewind blob plus the frames the chip has taken off the wire
  and not handed over (its 4 KB buffer memory, [B] DS271F5 §1.1.2 p.8 / §4.1.1 p.41, [F]
  the exact receive capacity not stated; bounded by `kMaxFrameQueueBytes`). A session
  with a v2 blob still loads. The identity carries the configured MAC, the address
  `onPowerCycle` puts back.
- The backend is the loading host's (`ethernet_backend`); a transmit completed after the
  load goes there. LineST is not saved: derived at each read from the attached backend
  (`Cs8900aDevice::lineStatus`), so a restored card reads "link failed" until the host
  attaches one that moves frames.
- The loader refuses a blob version other than 2, 3 or 4, a frame of 0 or more than 1518
  bytes, more than 4096 in all, an RxEvent read mask past two bits and a decoded filter
  that is not RxCTL's. Contract:
  [session-format.md](../session-format.md#the-cable-is-unplugged-kinds-42-44-serial-kind-7).

Tests: `uthernet_cs8900_smoke`, `session_cards_net`.
