# Apple II Workstation Card (`WorkstationCard`) and the foreign bus

How the LocalTalk coprocessor card is wired, clocked and reset, how the two CPUs talk, and how a card CPU runs on its own `Memory`.

Files: `src/WorkstationCard.h/.cpp`, `Memory::ForeignBus` in `src/Memory.h/.cpp`. Its serial chip: [chip-scc8530.md](chip-scc8530.md).

**It is a coprocessor, not a ROM card**: a 65C02 of its own, 28 KB of RAM (the larger of the two
sizes the firmware accepts; the traced board has 16 KB), a Zilog 8530 SCC, an interval timer, and
64 KB of ROM banked into a 32 KB window. The Apple II never executes that firmware; it reaches the
card through a shared RAM page.

**State**: the AppleShare IIe Workstation disk boots, passes the card's power-up diagnostics and
reaches its menu. Nothing is on the other end of the wire: only the SCC's `setIntCallback` is
wired, `frameCb_`/`receiveFrame` have no owner, so the card's LLAP frames go nowhere and it can
never receive one (two SCCs back to back is the end-to-end shape). "Boots, does not netboot" is
upstream of the card, in the ProDOS/SmartPort boot of that image: measured 2026-09-09, zero `$Cn00`
accesses over 120 M instructions, byte-identical to a run with no card
([record](../archive/todo-2026-10-05.md#source-1935)).
→ [CARDS-002](../backlog/cards.md#cards-002)

## The map, and its evidence

There is **no MAME oracle**: MAME has no Workstation Card. Every line of the map in
`WorkstationCard.h` was read out of the 341-0358-A dump with a disassembler, then confirmed by
*running* the firmware. Derivation: [printer plan 2 § 5.2](../printer_plan_2.md#52-the-memory-map-the-dump-implies);
the header states the evidence per line.

| Address | What | Evidence |
|---|---|---|
| card `$7A00` | five bits wide; number of the card page behind `$Cn00` | the POST writes `$FF` with a `DEC`, then compares against `#$1F` (`$F131-$F139`); the RAM test moves pages 0-2 to `$0300-$05FF`, writes 5, then 2 when it has put them back (file `$072C-$0770`, `$090C`) |
| card `$7C00` | ROM bank select | a trampoline the firmware relocates *into RAM* at `$42D1`: `LDA $40BB / STA $7C00 / JSR $CC32 / LDA $029A / STA $7C00`; in RAM because it switches the ROM out from under itself |
| host `$Cn00` | a window on card RAM `$0200`, **not a ROM page** | the driver's own `$Cn00` code sets `$FB/$FC` to `$Cn00` and stores *through* it; the card copies the page out of ROM at boot (`$C0DA: LDX #$E3 / LDA $C3D9,X / STA $01FF,X`); the driver reads `$Cn9A`, and `$029A` is where the card keeps its ROM-bank value |
| host `$C800-$CBFF` | a 1 KB read/write window the host pages over the card's memory; `$C0n0` takes the card address >> 10 | [C] the card's `$D511` computes both halves (`$C8` + two bits of the high byte; the page in `$4176`) |
| host `$CC00-$CFFF` | ROM from file `$C800` (the page's `JMP $CC00`) | below |
| host `$C0nF` bit 4 | acknowledges the card's interrupt (`$7B00` bit 2, `updateHostIrq`): it ends an asynchronous AppleTalk call | |
| host `$C0nX` | reads `$FF`; `hostStrobeLog()` records the other strobes | |

- The host writes `$50` to `$C0n0` to reach the variables both CPUs share at `$4000-$41FF`: the
  completion queue, RAMRD (`$C974`, card `$4174`), the network boot's screen mailbox (`$C8C3`).
  Without the window no parameter or result crosses, and GetInfo answers error `$88`; with it,
  GetInfo returns the ROM version and the node number.
- **One number is easy to get wrong**: the ROM half of the `$C800` window is based at file
  **`0xC400`** (`$CC00` = `0xC800`), not `0xC800`. With the wrong base `JMP $CC00` lands on a
  block-copy loop instead of the driver prologue, and the two CPUs deadlock with nothing pointing
  at the cause. A change that unsticks a stuck system is not evidence that it is correct.

## The host handshake: the card rewrites the host's code

AppleShare's `ATINIT` calls the card at `$Cn14` in ProDOS-MLI style
(`JSR $Cn14 / .BYTE cmd / .WORD block`). In the shared page, the card:

- releases the host's spin loops by writing `$38` (`SEC`) over the `$18` (`CLC`) the host is
  executing;
- patches `$CnBB`/`$CnBC`, the operands of the host's own `JMP`, to steer where the host goes next;
- patches `$CnC3`/`$C4`/`$C6`/`$C7`, the address operands of the host's block-move loop, to say
  what it copies.

Data crosses a byte at a time through `$CnEA`, with `$02A9` as the handshake.

## Clock

- **The 65C02 runs at Q3, twice Φ0** (`kCardCyclesPerBusCycle = 2`). [A] The 820-0204-B trace
  (markadev AppleII-RevEng @ `c36f316b`, read from its KiCad source) takes edge pin 37 (Q3) through
  a 7405 to U10's Φ0IN; [B] the IIe Technical Reference Table 7-5 gives Q3 as 2.045 MHz,
  asymmetrical (OCR); [C] the firmware's LocalTalk transmit loop (61 cycles a byte) underruns below
  ~1.76 MHz, so a card at Φ0 could not send a data frame.
- **Each SCC access (`$7500-$75FF`) costs `kSccAccessWaitCycles = 1` extra card cycle**, folded
  into `cpuDebt_`. Q3 alone fails the POST: its SCC loopback (8000 polls against 255 characters at
  19200 baud) closes only below about 1.99 × Φ0 on NTSC. [F] in size and mechanism (the ASIC drives
  the CPU's RDY through LRDY and sits on the Φ0IN net), [C] bracketed 1..4 by the POST and the
  transmit loop; settled by a logic analyser on U10 RDY/Φ0IN and the SCC's /RD and /WR.
- **The interval timer counts 2048 card cycles = 1024 Φ0**: [C] the IRQ handler's correction
  cascade at `$EDBD-$EDF4` (1.0275197 per tick) matches 2^20 / 1 020 484 to 8 ppm.
- **SCC PCLK** is U10's Φ2 on the board, not the 3.6864 MHz crystal (which is /RTxC). POM2 keeps
  3.6864 MHz as a stand-in, since no WR14 the firmware writes takes the baud-rate generator from
  PCLK.
- **`advanceCycles` interleaves; the slice is correctness, not tuning.** The slot bus hands out one
  host instruction's cycles (2-7) at a time, up to 4096 in a test harness. Running the card CPU
  for a long span before the SCC moves makes the chip stand still for four byte-times while the
  firmware burns its fixed poll budget, and the POST fails on a timeout no real card would see.
  `kSliceCycles = 12` host cycles (24 card cycles at Q3) is below one 31-cycle poll iteration.
  Widen it and `workstation_card_smoke` says so.
- **The card's clock does not depend on the caller's slice.** `M6502::run(n)` finishes the
  instruction it is in and returns n..n+6 cycles; the caller is `M6502::step()` →
  `Memory::advanceCycles` → `SlotBus`, once per host instruction. `cpuDebt_` carries the overshoot
  into the next slice.
- **Cost**: a second 6502 at twice the Apple's rate, roughly three times the CPU emulation work
  while plugged.

## Reset: Ctrl-Reset is a warm start, power off/on a cold one

[A] The 820-0204-B trace (markadev AppleII-RevEng @ `c36f316b`) sends edge pin 31 through a TL7705
supervisor to `~{LRESET}`, which reaches the card's 65SC02, the U15 74HCT175 (`$7000`: SRAM A13,
ROM A15, two LEDs) and the ASIC, but **not the SRAMs**, which have no reset input. [C] The firmware
relies on that: `$C0F9` tests a warm-start mark at `$01FB-$01FD` (`$01FD = $01FC ^ $A5`), takes
`JMP ($01FB)` at `$C103` when it holds, the cold path at `$C106` when it does not, and saves
`$084E` and `$0AE4` on the stack around its RAM test.

| Call | Does |
|---|---|
| `onReset()` | restarts the CPU (`M6502::softReset`: SP − 3, I set, D clear), forces the upper ROM half, clears the ASIC's latches and timer ([F] stand-ins, which the POST rewrites anyway); **keeps the RAM** |
| `onPowerCycle()` | zeroes the RAM ([F]: SRAM power-up content is undefined; zeros fail the mark), loads POM2's power-on registers, then calls `onReset()`; plugging the card runs it too |

Still [F]: whether the ASIC can itself pull `~{LRESET}` (a host-side card reset), and whether it
holds the SCC's /RD and /WR low together during it (the SCC reset is kept as a stand-in; the
firmware issues WR9 = `$C0` on both paths at `$F0A7`). Not modelled: the TL7705's 1.3 ms release
delay ([B] TI SLVS028K). Audit: [reset wiring § 1](../archive/reset-wiring-2026-11-29.md).

## Foreign bus (`Memory::ForeignBus`)

POM2 has one 6502 core, and `M6502` reaches memory through `Memory`. A card CPU gets that core over
a different map through a `Memory` of its own carrying a `ForeignBus`, never a branch in `M6502`:
a branch on the bus path costs **+13-16 %** and *merely testing a flag* **+7.2 %**
([PERFORMANCE §§ 8.2/8.5](../PERFORMANCE.md)).

- `flatBus_` stands where both slow paths and `memWrite`'s fast path tested `testMode` (one byte
  load for another), and `foreignBus_` folds into the three derived read gates the way
  `readDivert_` does, so `memRead` is untouched.
- A Memory with a foreign bus takes the slow path for everything; nothing else in POM2 shares that
  instance.
- The setter also parks `vblNextEventCycle_` at the end of time, so a card's Memory never runs the
  Apple II's beam-race bookkeeping.
- Cost on both `pom2_bench` workloads (interleaved best-of-5, two passes each, RAM and framebuffer
  hashes byte-identical): −1.2 % to −2.3 %, that is **no measurable cost**; the sub-2 % is layout
  luck. Figures: [PERFORMANCE § 9](../PERFORMANCE.md).

## Tests

| Test | Pins |
|---|---|
| `workstation_card_smoke` | cold reset enters `$C000` in the high ROM half; the card's 65C02 completes the POST; the SCC ends in SDLC at 230400 bit/s; the card acquires a LocalTalk node address and transmits LLAP frames; the bank trampoline; `$Cn00` round-trips to card RAM both ways; `$C800` serves the host driver; the snapshot round-trips (chip included) and rejects foreign blobs; a bus reset keeps card RAM and takes `$C103` with `$084E`/`$0AE4` intact, a power cycle clears it and takes `$C106`, both re-pass the POST; through a real `SlotBus` the guest reads the shared page with `Memory::memRead`; two card cycles per host cycle, and the SCC wait (with none the POST times out, with 1 or 4 it passes) |
| `workstation_card_pacing` | the same firmware costs the same Apple II cycles at every slice grain, spread < 1 % |
| `workstation_card_cardcat` (`slow`: two 40 M-instruction boots) | from outside POM2: **CardCat** booted off `disks_3.5/CardCat 1.94.po` on an enhanced //e prints ` 4   Apple II Workstation Card`. It reads each slot's firmware signature bytes, so a wrong `$Cn00` page would give "Unknown" or "No Firmware Card Detected". **Negative control**: with the slot empty the name must not print |
