# Mockingboard 4c and 4c+ (one 6522)

How the //c's and //c Plus's Mockingboard differs from an A/C, and which measurements would settle its steering.

Files: `src/Mockingboard.{h,cpp}` (`setMockingboard4c`), `src/Ay3_8910.h`, `src/Memory.h` (`iicExpansionAwake_`)

The 4c (//c) and 4c+ (//c Plus), by Ian Kim, sit in the 65C02 socket; POM2 virtual slot 3. They are **not** a Mockingboard A/C on another connector: they have **one** 6522. `MockingboardCard::setMockingboard4c(true)` seats that model. Slot Config, `Pom2Core::attachMockingboard` on a //c and a session restore onto the //c's connector call it (configuration derived from the seating, not in the blob). It also defaults both sockets to the AY-3-8912 readback. General 6522 and bus rules: [audio-mockingboard.md](audio-mockingboard.md).

## The model

- `via_[0]` answers both halves (reads, writes, the diagnostic peek); `via_[1]` is inert (not advanced, not an IRQ source). Port A is the one AY data bus.
- A store to ORB or DDRB through half `h` (A7) hands PB0-PB2 to AY `h` and holds the other AY INACTIVE, out of reset; an AY sees an edge only when its own lines move. A port-A change reaches whichever AY holds a function open (the level-sensitive AY of `Ay3_8910.h`).
- No extra state: the steering is each AY's `prevCommand`, already in the snapshot.
- **The reset pin is independent of the two command bits.** Releasing reset into INACTIVE, or steering the VIA to the other AY, must rearm the audio event even though both command bits remain zero.

What it reproduces:

| Program | Result |
|---|---|
| Sequential programming (DIGIDREAM, DIX's `player_fym6.a`, `player_vgm.a`) | reaches each AY |
| "Open both, send both, close both", two different bytes | both AYs hold the last one: mono |
| The same with one byte for both (DIX's `player_fym.a`, MAD EFFECT 3's player as shipped) | both AYs set; the DIX menu keeps its music on a //c |
| Both ORAs loaded before either strobe (TRIBU's `pts.a` register 8) | AY1 gets AY2's byte. TRIBU needs two cards anyway and does not run on a //c |

Nothing in DIX reads or arms the second 6522's timers except DIGIDREAM's //e branch.

Pinned by `mockingboard_4c_bus` (falling edges and both read sequences on both sockets); `iic_mockingboard_4c` boots DIGIDREAM on the model.

## Evidence

| Grade | Source | What it establishes |
|---|---|---|
| A | tomcw/mb-audit `chip-6522.a` `DetectMB4CorEchoPlusorSDM` @ 3b6eb43f; issue #39 (2025-08-10, Jeff Mazur's real MB4c+) | DDRB/DDRA written through `$C48x` read back through `$C40x`: one 6522 behind both halves. tomcw: "the real MB4c only has 1"; MAME's two-VIA 4c identifies as a "C" |
| A | French Touch DIGIDREAM v0.06 (03/2020), AppleWin #770 | the //c player uses "Timer1 and Timer2 from the first (and only on the MB4C) 6522" and programs the AYs "sequentially because there's only one 6522" |
| A | French Touch DIX `MENU/player_fym.a` (fenarinarsa) | poking `$CF0x` then `$CF8x` with both AYs open "does not [work] on Mockingboard 4c ... only one AY is actually set up with the right data, resulting in a mono sound" |
| A | Grouik (French Touch), e-mail of 2026-11-29 | players that open both AYs' ports, send the data to both, then close both, do not work on an MB4c; one AY must be opened, written and closed before the other. Asked whether the 4c+ behaves the same: not known |
| B | *Mockingboard 4c User Manual* (Ian Kim) | any write into `$C400-$C4FF` makes the CPLD take slot 4 from the mouse firmware (`Memory::iicExpansionAwake_`) |
| D | AppleWin @ d3c98bae `CT_SDMusic` (Ian Kim's single-6522 SD Music) | one 6522; ORB through A7 drives that AY; both AYs' functions held independently; a function executes only on entry from INACTIVE |
| D | MAME @ da83f4c8 `apple2e.cpp:5558` | the 4c as `A2BUS_MOCKINGBOARD`: two 6522s |
| F | POM2 | the CPLD's steering (undocumented: no schematic, no equations) |

[Ian Kim](https://groups.google.com/g/comp.sys.apple2/c/xn6sxoO6pOY) confirms that the CPLD generates the signals. The [mb-audit probe](https://github.com/tomcw/mb-audit/blob/3b6eb43f/chip-6522.a#L158-L169) explicitly assumes A7 selects the AY. The [September 2026 detection fix proposed for the IIc](https://github.com/tomcw/mb-audit/issues/39#issuecomment-5683763213) changes ROM visibility before identifying the machine. An SDM label from that probe therefore cannot establish how the inactive AY is driven.

## Board populations and register probes

- [A] Different examples exist: the [Microchip pair removed from one 4c](https://github.com/tomcw/mb-audit/issues/22#issuecomment-5084228982) and [French Touch's Yamaha-equipped 4c](https://www.fenarinarsa.com/?p=3183).
- [A] On a [hybrid board with a YM2149F](https://github.com/tomcw/mb-audit/issues/22#issuecomment-4534842505), writing R1, R3 or R5 and reading without reselecting returned the full byte; reselecting returned the low nibble. A [GI 8912 dated 8048](https://github.com/tomcw/mb-audit/issues/22#issuecomment-5347227447) also passed the immediate-read probe, so it cannot identify a manufacturer uniquely.
- The optional `iic_psg_held_readback` applies this bus behaviour to both sockets; off by default. [F] The transfer of that bench result through the 4c and 4c+ CPLD remains unmeasured. No Yamaha envelope or analogue curve is implied.

## What would settle the [F]

Two short sequences on a real MB4c, each AY register read back with the AY READ function (latch R, DDRA = $00, ORB = $05, `LDA $C401`, ORB = $04, DDRA = $FF, through the AY's own half):

1. AY1: latch R1, close; `ORA = $05`, ORB `$C400 = $06` (WRITE) and leave it OPEN; then AY2 in full through `$C48x`: R2 = $0C; then `$C400 = $04`. Read AY1 R1:
   - `$0C` → each AY keeps its port open while the other is driven, and the AY follows the bus while open (AppleWin's steering, with a transparent AY);
   - `$02` → a store to the other half closes it, but the bus was moved first (POM2's model);
   - `$05` → the AY latched the byte on entry to WRITE (edge-triggered AY, either steering).
2. Reset AY1 alone (`$C400 = $00`, `$04`) after setting AY2 R1 = $0A. AY2 R1 still `$0A` → per-AY /RESET (POM2, AppleWin); `$00` → one shared /RESET.

The same two sequences on a 4c+ answer Grouik's question about the //c Plus.
