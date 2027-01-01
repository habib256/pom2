# ThunderClock Plus (ProDOS clock card)

How does the ThunderClock card give ProDOS the time, and how do its uPD1990AC, TP interrupts, ROM and snapshot behave?

Files: `src/ClockCard.h`, `src/ClockCard.cpp`

Sources: [B] NEC `uPD1990AC Serial I/O Calendar & Clock CMOS LSI`, pp. 792-805 of the `1983 NEC Integrated Circuits for
Consumer Use` data book (bitsavers, `components/nec/_dataBooks/`), and its application note (pp. 1112, 1117); ThunderClock
Plus manual ch. IV-V. Audit: [parite-upd1990a](../archive/parite-upd1990a-2026-11-01.md). `$C800` release:
[slot-c800-release.md](slot-c800-release.md).

## How ProDOS reads it

ProDOS copies its clock driver to RAM (~$D742) and patches `$BF06-$BF08` to JMP it. That driver **calls the card's
firmware**: `LDA #$A3 / JSR $Cn0B` (write the format character), then `JSR $Cn08` (read), and parses the ASCII time
string the firmware leaves at `$0200`.

**Synthetic slot ROM** `$C400-$C4FF` (`ClockCard::buildRom`, used when no Thunderware EPROM dump is present):

- Signature `$08, $28, $58, $70` at offsets 0/2/4/6, falling into `$Cn08` = `SEC` (read entry) and `$Cn0B` = `CLC`
  (write entry), the Thunderware convention.
- The routine at `$Cn10` runs TIME_READ → SHIFT → 40 CLK pulses over the emulated chip and writes `mo,dw,dd,hh,mm,ss` to
  `$0200`. [B] ThunderClock Plus ch. IV and [C] U9 v1.3 return X = 17 before the carriage return (A = `$8D`).
- It accepts the three [rate selectors](../audits/sources-research-2026-12-28/decisions.md#thunderclock-plus-firmware)
  at `$Cn0B`: comma, period and slash. Its only read format is numeric.

**Real dump**: `roms/thunderclock_u9_v1.3.bin` (also `thunderclock_u9.bin`, `thunderclock.rom`,
`Thunderware_REV_1.3_ROM_U9.bin`). 256 B (slot ROM only) or 2 KB (slot ROM + `$C800` expansion ROM mirroring the same
chip into both windows so the firmware's `$C8nn` JMP continuations resolve; the card decodes the first 1 KB,
`$C800-$CBFF`). Source: markadev/AppleII-RevEng/Thunderware-Thunderclock-Plus. The load validates the ProDOS signature
and falls back to the synthetic ROM if absent.

## Register `$C0C0` (slot 4)

```
write bit 0 = DATA_IN; bit 1 = CLK; bit 2 = STB; bits 3..5 = C0/C1/C2;
      bit 6 = IRQ enable ($40)
read  bit 5 = IRQ asserted; bit 6 = TP; bit 7 = DATA_OUT (LSB of shift register)
```

## The chip

**Shift register: 40 bits, no year.** [B] Fig. 1 "40 Bit Shift Register": ten nibbles, month (**hexadecimal**, not BCD:
*"Binary Coded Decimal (except 'Month' which is Hexa-Decimal Code)"*), day of week, ten's/unit of days, hours, minutes,
seconds, output *"from LSB of Second"*. As bytes: sec, min, hour, day, `(month<<4)|dow`.

Read: arm TIME_READ with `$C0C0=$18`, pulse STB (`$1C`) to latch host time, drop STB, strobe SHIFT (`$08`), then read
bit 7 + pulse CLK **40** times.

**Commands** ([B] p. 796), latched from C0/C1/C2 on the **rising edge of STB**, the TP rate included:

| C2-C0 | Mode | DATA OUT | Note |
|---|---|---|---|
| `000` | Register Hold | 1 Hz square wave | TEST released |
| `001` | Shift | register LSB | the only mode in which CLK shifts |
| `010` | Time Set & Counter Hold | register LSB | the 40 bits are first loaded via DATA_IN + 40 CLK in SHIFT; STB in TIME_SET commits them (`commitTimeSetFromShiftReg()`) |
| `011` | Time Read | seconds' LSB, 0.5 Hz, starting at the latched bit | [B] p. 797, app. note p. 1117; MAME inverts on entry instead; 512 Hz in test mode |
| `100`/`101`/`110` | TP = 64/256/2048 Hz | unchanged | each releases TEST |
| `111` | TEST | unchanged | TP = 32 Hz (app. note p. 1112). Not a 4096 Hz tap: MAME `stb_w` maps a parallel C=7 to MODE_TEST, and the firmware never offers 4096 |

- **One latch per command group**: *"Groups '0' and '1' hold their functions independently"* (p. 796, page image), so a
  group-0 command cannot move the TP rate and a TP or TEST command changes nothing of DATA OUT or shifting. MAME
  @ mame0289 has one latch for both. `testCommandGroupsAreIndependent`.
- **CLK shifts in MODE_SHIFT only** (MAME `upd1990a.cpp:393 @ mame0289`). The firmware ProDOS calls strobes TIME_READ
  (`$18`) and then SHIFT (`$08`) before its first CLK (`$C951` in the U9 v1.3 EPROM), as does the synthetic ROM.
  `testShiftOnlyInShiftMode`, `testTimeReadDataOutIsSecondsLsb`.
- Under TEST, SHIFT, TIME SET and TIME READ also give TP = 32 Hz (p. 798).
- **A Time Set holds the counter** (p. 797: it does "hold the Time Counter. By setting other command of group '0', the
  Time Counter is released"). The set instant is stored, and the offset to the host clock is taken only at the next Hold,
  Shift or Time Read.
- **The written weekday and a Feb 29 are honoured** (p. 792, the chip "counts independently the month, date, day of the
  week"; p. 795 "it is possible to set calendar FEB. 29"). `chipFieldsToTime` picks the year nearest the host's in which
  the written date exists and falls on the written weekday. Trap: `mktime` with the host year would rewrite the weekday
  and turn Feb 29 into Mar 1, and ProDOS derives the year from the weekday. The chip has no year counter; the guest never
  sees the year picked.
- **A Register Hold leaves TP alone** (p. 796, "the command of the group '0' can change the group '0' function mode
  only"); TP goes back to 64 Hz only "when TEST MODE is released by Register Hold" (p. 797).

**Two stated divergences.**

1. The power-on TP rate is **not in the data sheet**; POM2 takes MAME's (`device_start`: `m_c = 0`, REGISTER_HOLD
   divider). A guest that cares must latch a TP command.
2. POM2's calendar is **Gregorian where the chip's is not**: *"the correction for length of the month is automatically
   performed and leap year is not automatically performed. But it is possible to set calendar FEB. 29, and the day after,
   it will be Mar. 1."* POM2 synthesises the nibbles from the host clock on every read, which is what makes its clock
   survive a rewind.

## TP interrupts

POM2-original: MAME's `a2thunderclock.cpp` never binds `tp_callback`. Wiring per the manual ch. V: `$C0n0` bit 6 (`$40`)
is the enable latch; a TP rising edge sets the request FF → `assertIrq(true)` while enabled.

[B] A schematic traced from a real rev. 880-02 board (markadev/AppleII-RevEng @ c98d14e8) says what clears it:

| Access | Effect |
|---|---|
| `LDA $C088,Y` (a status read latches A3) | clears the request and holds it clear |
| `LDA $C080,Y` | re-arms the card, clears nothing |
| a write, at any `$C0nX` | loads the enable, clears nothing |
| dummy read of `STA $C080,Y` | re-arms (hence the manual's "always … indexed-Y", p. 5-2) |
| RESET | disables and holds clear |

The manual's listing C-2 makes those two reads in that order, and A2osX does the same.

Interval timers (1/10/30/60 s, commands 8-11, with their controls 12-14) need the uPD4990A's 4-bit serial, unreachable on
a parallel uPD1990AC: not modelled.

**Rate and clock.** Dividers 512/128/16 against the 32.768 kHz XTAL.

- **The half-period is held in 1/256ths of a cycle**: it is fractional (249.69 cycles at 2048 Hz on NTSC) and TP is a
  real-time reference. `tpHalfPeriodQ8For` is the one derivation for `setTpRate`, `setCpuClock` and the snapshot loader.
  The pin's tolerance is one pulse per emulated second, NTSC and PAL.
- **TP and DATA_OUT count the video standard's crystal clock, not the accelerator's** (`setStandardClock`: 1 022 727 NTSC /
  1 015 625 PAL). CPU cycles reach it at the machine's rate (`toStandard_`, 1 on a stock machine, where nothing is
  converted), the fraction of a standard cycle carried (`standardCarry_`). [B] NEC p. 792: the chip "employs the
  oscillation of a 32.768 kHz crystal as a reference", so nothing the 6502's speed does reaches it. Trap: a half-period
  recorded in accelerated cycles differs from the one the session validator (a detached card at the standard clock)
  re-derives, and the session is refused ("invalid session card state").
- A card never given a standard clock (a hand-built one in a test) counts the CPU clock.

## Snapshot record

- `SessionSnapshot.cpp` accepts four sizes: 36, 45, 54 and 62 bytes. The held Time Set instant is a 9-byte tail; the
  standard-clock carry, non-zero only under an accelerator, is `CLK1`'s third optional tail (62). The two int32
  half-period slots keep their size and position.
- The record is `CLK2` once a guest has set the clock; its fields then ignore the host's time zone, and a set `CLK1` keeps
  counting in it.
- The request byte is 2 while the request is held clear.

## Tests

`clock_card_smoke`: TP rates, IRQ enable, bit-5 flag, reset, the tests named above, and `testTpUnderAnAccelerator` (2048
pulses a second at 0.4x-3.9x, NTSC and PAL, the stock card's half-period, a validator's canonical round trip, a twin in
step). `session_catalog`: the clock under each accelerator. `c800_release`: the expansion window.
