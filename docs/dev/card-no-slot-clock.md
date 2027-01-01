# No-Slot Clock (DS1216E SmartWatch)

How is the clock under a ROM socket unlocked and read, where does POM2 place it on each machine, and which drivers find it?

Files: `src/NoSlotClock.h`, `src/NoSlotClock.cpp`, hooks in `src/Memory.h` / `src/Memory.cpp`

The DS1216E is a 28-pin socket that sits *under* a ROM chip and intercepts reads to it: a clock without using a slot, for
a //c or a full //e / II+. On by default (`nsclock_enable`), a no-op for software that never walks the magic key.

Sources: [B] Dallas `DS1216E SmartWatch ROM 64/256K`, pp. 5-22..5-25 of the `1992 Dallas Semiconductor Product Data Book`
(bitsavers, `components/dallasSemiconductor/_dataBooks/`); [D] MAME `ds1215.cpp @ mame0289` (`ds1216e_device`);
cross-checked against AppleWin's `NoSlotClock.cpp`.

## Protocol

The host drives the chip through *addresses*, not data: A2 selects the operation, A0 carries the payload bit.

- **A2 = 0**, "write" cycle: feed the next bit of the 64-bit magic key from A0 (`$F800` sends 0, `$F801` sends 1, …). 64
  consecutive matches move the chip into clock-readout phase.
- **A2 = 1**, "read" cycle: emit the next clock-register bit on D0. During pattern-matching a read instead **resets** the
  matcher.
- A single wrong A0 bit **disables further writes** until a read (or a reset). Data sheet, OPERATION: *"If a match is not
  found, the pointer does not advance and all subsequent write cycles are ignored"*, and *"if a read cycle occurs at any
  time during pattern recognition, the present sequence is aborted and the comparison register pointer is reset"*.
- The key is Figure 1's `C5 3A A3 5C C5 3A A3 5C`, *"sent to the SmartWatch LSB to MSB"*. **Read the figure, not the prose
  NOTE under it**, which lists only seven bytes (it drops the first `A3`).
- **Guest reads and writes drive the same matcher**: R/W is irrelevant to it (AppleWin's `CNoSlotClock::Write(address)`
  calls the identical pair). POM2 hooks both, because some drivers feed the key with `STA`.

## Registers

Stepped *"starting with bit 0 of register 0 and ending with bit 7 of register 7"*, BCD:

| # | Content |
|---|---|
| 0 | hundredths of a second, 00-99 ([B] Dallas DS1215 sheet, Figure 5): of the host's second, or of the emulated one in a recording and in the SDK, so a replay reads the same bytes. A written value is kept in the offset |
| 1, 2 | seconds, minutes |
| 3 | hour. **Bit 7 = 12/24-hour mode** (high = 12-hour, then bit 5 is AM/PM with high = PM; in 24-hour mode bit 5 is the second 10-hour bit): 3 PM is `$A3`, or `$15` in 24-hour form. The clock reads back in the form it was set in |
| 4 | day of week: a counter of its own, kept as written (an offset from the date's weekday) |
| 5, 6 | date, month |
| 7 | year, 2 digits, placed in the host's century |

The hour mode and the weekday offset travel in the chip's record (v3; older records load as 24-hour).

**Divergence kept on purpose**: bits 4 and 5 of the DAY register are the RESET-pin enable and the oscillator control
(*"when set to logic 1, the oscillator is turned off"*), and the data sheet says both ship as 1. POM2 reads them back as 0
(a running clock whose RESET pin is live) and ignores them on a write. Honouring the oscillator bit would let any driver
that writes the day register with bit 5 set freeze the user's clock, and no Apple II NSC driver POM2 has read does that
deliberately.

## Where the chip sits

| Placement | Window | Why |
|---|---|---|
| II / II+ motherboard | `$F800-$FFFF` (Monitor ROM), only while ROM is mapped and INH released (AppleWin's gate also tests the write enable) | no internal slot-3/8 ROM to hide under; DOS 3.3-era II+ patches read the Monitor ROM |
| //e, //c-class motherboard | `$C300-$C3FF` and `$C800-$C8FF` | where the ProDOS NSC **drivers** scan (AppleWin `IsPotentialNoSlotClockAccess`) |
| under a slot card's ROM (`NoSlotClock::setSlot`, setting `nsclock_slot`, default **1**, the fresh-install Grappler+; combo in the No-Slot Clock panel) | that slot's `$Cn00-$CnFF`, reads and writes, only while a card is plugged there (the chip needs a socket) | how a II+ was really fitted: a 28-pin ROM as it is, a 24-pin one (Super Serial, Videoterm) with pins 1, 26, 27 and 28 joined ([E] ReActiveMicro wiki, "No-Slot Clock") |

The motherboard and slot windows both answer: a POM2 convenience, not one chip decoding both. A card's own firmware
walking the 64-bit key by accident is not a practical risk.

**Hooks.** The slot hook is in `memReadSlow`'s slot-ROM tail and the `slotRomWrite` branch of `memWriteSlow`. The `$D000`
ROM fast path in `Memory::memRead` (`Memory.h`) carries `!(noSlotClock_ && !iieMode && addr >= 0xF800)`, stepping aside
for the II/II+ window only; the //e / //c hooks live inside the INTCXROM / SLOTC3ROM branches, and the
`iieMode && addr >= 0xC100` fast path just below (`$C100-$CFFF`) is skipped whenever a No-Slot Clock is fitted (`!noSlotClock_`).

## What actually probes it

ProDOS 8 has **no built-in No-Slot Clock support at any version**: its only built-in clock driver (1.x, 2.0, 2.4) is the
ThunderClock's, and an NSC needs a `.SYSTEM` driver. The two that exist, SMT's 1991 `NS.CLOCK.SYSTEM` (disassembled in
bobbimanners/ProDOS-Utils) and a2stuff's `prodos-drivers` rework, probe identically: `$C300` first, then slots 1 to 7
(`LDA $CFFF / STA $Cn00 / LDA $Cn04`, key walk on `$Cn00,Y`, data on `$Cn04`), then `$C800-$C805` with INTCXROM forced on.

- On a **//e** the chip is found at the first place looked, `$C300`.
- On a **II+** neither driver ever touches `$F800`: a chip under the Monitor ROM is unreachable by the ProDOS software that
  exists, hence the slot placement.

## Tests

- `no_slot_clock_smoke` (`tests/no_slot_clock_test.cpp`): `testTwelveHourMode`, `testWrittenDayOfWeekKept`; the time source
  is injectable (`NoSlotClock::TimeFn`) for a deterministic clock.
- `no_slot_clock_prodos_driver` boots ProDOS 2.4.3 and runs the a2stuff driver from a second drive: //e at `$C300`; II+
  motherboard-only *Not Found*; II+ with the chip under slot 1 found at `$C100` on the driver's second probe. The drivers
  disk is not redistributed: the test SKIPs without it and its header says where it comes from.
