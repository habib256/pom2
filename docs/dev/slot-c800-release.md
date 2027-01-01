# `$C800` release, card by card

Which addresses make each card let go of `$C800-$CFFF`, does RESET, what does the releasing read return, and on what evidence?

Files: `src/SlotPeripheral.h` (`releasesC800At`, `releasesC800OnReset`, `releasingRead`), `src/SlotBus.cpp`, each card's header

Claiming the window, and two cards at once: [slot-bus.md](slot-bus.md).

The bus owns the claim; a card only describes its own latch. Defaults: released at `$CFFF` only, kept across RESET.
[B] Apple II Reference Manual (1979) p. 85, Fig. 8 "Expansion ROM Enable Circuit": the latch Apple recommends has
S = I/O SELECT and R = `$CFFF`, **no RESET input**; Fig. 9 lets a card decode less than the full address. So both
facts are per card, read off each schematic:

| Card | Lets go on | RESET clears | Source |
|---|---|---|---|
| (the convention) | `$CFFF` | no | Apple's Fig. 8 |
| Super Serial Card | `$CF00-$CFFF` | yes | its manual p. 46, "Addressing and Control Logic" (page image, archive.org `Apple_II_Super_Serial_Card_1981_Apple`): "set by an access to the `$Csxx` space, and … reset by access to the `$CFxx` space or by a reset" |
| Grappler (1981) | `$CFF0-$CFFF` | no | its manual's schematic (74LS30 over A4-A10) |
| Grappler+ | `$CFF0-$CFFF` | no | its manual's schematic (U8 over A4-A10; /RST to U2A, U2C only) |
| Liron | `$CFFE-$CFFF` | yes | board schematic, reverse-engineered (BMOW `liron.sch`); the RESET half is [F] on that one reading |
| CFFA 2.0 | `$CFEF`, `$CFFF` | no | its manual's CPLD source (A4 not wired; flip-flops with CLRN = PRN = VCC) |
| Videoterm | `$CE00-$CFFF` | no | its schematic V8010 (74LS139 over A9-A10; RESET to the 6845 only) |
| ThunderClock Plus | `$CC00-$CFFF` | yes | a third party's tracing of a rev 880-02 board (markadev/AppleII-RevEng); the EPROM answers `$C800-$CBFF` only, then the bus floats |
| UltraTerm | `$CFE0-$CFFF` | no [F] | its manual: the schematic (App. S) gives its decoders A5-A10 but no A2-A4, § Y.2 ends the firmware window at `$CFE0`; [C] two PAL fuse dumps have the same term |

- [C] Every ROM agrees with its decode; the bytes the card cannot serve are unused: filler on the Grappler+, a
  copyright string on the Grappler, `$FF` at `$CFFE`/`$CFFF` on the Liron, a lone `$FF` at `$CFEF` on the CFFA between
  a table and a routine that runs `$CFF0-$CFFE`.
- [D] MAME releases every card at `$CFFF` only.
- [F] Not read: Slinky, Workstation Card.

## What the releasing access reads (`releasingRead`)

| Card | Byte | Evidence |
|---|---|---|
| SSC (`$CF00`), Grappler+ (`$CFF0`) | `$FF` | [A by report] one ][+ (@retro-mike, MAME PR #15619, 2026-06-30, screen photo) |
| Grappler (`$CFF0`), Liron (`$CFFE`) | floating bus | [A by report] the same photo |
| CFFA 2.0 (`$CFEF` / `$CFFF`) | floating bus | [B] its CPLD never enables the EEPROM there |
| every other | its own byte | [D] MAME |

The SSC's agrees with its schematic: the ROM's chip select and the bus buffer are gated by the latch being clear,
which leaves them on for some 40-50 ns of an access that needs 120 (SY2316B tCO).

Pinned by `c800_release`; the SSC beside a plain card that must keep the convention,
`ssc_acia_smoke::testC800LatchFollowsTheManual`.
