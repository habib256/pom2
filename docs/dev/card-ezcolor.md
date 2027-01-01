# E-Z Color Graphics Interface (TMS9918A)

How the card is decoded and interrupts, and what POM2's TMS9918A does with sprites, the access window, resets and time.

Files: `src/EzColorCard.h`, `src/EzColorCard.cpp`, `src/TMS9918.h`, `src/TMS9918.cpp`, `src/Tms9918BeamClock.h`, `src/Tms9918Diagnostics.h`, `src/SlotBusClock.h`, `src/CardVideoSource.h`

Catalog `ezcolor`, any slot, no ROM. Steve Ciarcia's card from BYTE, August 1982: a
TMS9918A with 16 KB of VRAM on a 10.738635 MHz crystal and its own video output.

## Card decode, interrupt, reset

- **Ports.** [B] BYTE's Fig. 4 (p. 65) decodes /DS, R/W and **A0 only**: every even
  `$C0nX` is the data port, every odd one the register port. [D] MAME
  `a2bus/ezcgi.cpp:234-260` @ mame0289 reads `$FF` above `$C0n1`; not followed.
- **/INT goes where jumper JP2 takes it** (`EzColorCard::setInterruptWiring`, setting
  `ezcolor_interrupt`, Card Monitor ▸ "E-Z Color /INT (JP2)", SDK `setEzColorInterrupt`):

| Value | Wiring |
|---|---|
| `nmi` (default) | pin 29, **/NMI**, as the schematic wires it (at pom2games' request, 2026-11-16) |
| `irq` | the card rewired to pin 30 (MAME's wiring) |
| `open` | the card built without JP2 |

- Trap: an NMI arrives at `$03FB` with nothing saved, where the ][ / ][+ Monitor's IRQ path
  stores A at `$45` first ([C] `$FA40`) and the enhanced //e's pushes it ([C] `$C3FA` →
  `$C400`): a handler shared by both vectors opens `$03FB` with `STA $45`.
- `/NMI` is a wire-OR of the slots (`SlotPeripheral::assertNmi`) that calls `M6502::setNMI`
  on its falling edge only: a card holding it low gets one NMI, and a snapshot restores the
  level with no edge (`restoreNmiLevel`).
- **Bus reset** (jumper JP1) pulls the VDP's /RESET (`TMS9918::resetPin`): it keeps VRAM and
  clears **R0 and R1 only** ([B] TI Data Manual § 2.1.7, «clears VDP registers 0 and 1»), so the
  table bases and the backdrop survive. [D] MAME's `device_reset` (`tms9928a.cpp:766-769` @
  mame0289) clears all eight; not followed.
- **Power cycle** (`onPowerCycle`, the cold boot) gives VRAM its power-on pattern and clears every
  register (R7 = $0F, the white backdrop).

## Access window

Access is judged at the access's own cycle: a data-port access or a read-address prefetch is
scheduled from it, and a pending access whose slot falls before it fires first
(`TMS9918::fireDueAccess`). [D] openMSX schedules from the access time; [F] no capture of a real E-Z
Color, settled by a logic-analyser trace of /CSW against the VDP's RAS.

- An NMOS `STA $C0n0,X` reaches the card twice, read then write. With the window on, the write merges
  into the access the read scheduled: the byte lands at the unmoved pointer and counts as a drop. With
  it off it lands one further. [D] openMSX's model; [F] no capture of the real chip (pinned
  `ezcolor_card`).
- Two writes (or two reads, when the first is about to be served) closer than the window share one slot
  and the pointer advances for both: a stream that is too fast loses a few bytes and stays in step. [A]
  second-hand, araubi's `vramtest4` and `vramtest5` on a Toshiba HX-21 and HX-10D, published 2026-12-19;
  numbers and links at `TMS9918::owedIncrements`.
- The window is the display's on VBlank's last line too, except in Text (`kSpritePickCycles`, inferred
  from two [B]).
- With the window on, R1 bit 7 selects the 4K / 16K DRAM mapping, and a flip moves VRAM's 64-byte blocks
  so each byte keeps its DRAM cell: 4K `$1234` is 16K `$0474` ([D] openMSX `VDPVRAM.cc:290-355` @
  a0a4f24199, whose two branch comments are swapped, and meisei; [A] second-hand, C. MacDonald's test of a
  TMS9929A on eight 16K×1 DRAMs, as on this card, in S. Young's TMS9918A notes 0.4.2 § 2.1).

## Tables and sprites

[B] The [TMS9918A checks](../audits/sources-research-2026-12-28/decisions.md#tms9918a-ports-and-sprites)
cover CPU transfers, F and IE, sprite layout, coincidence and the fifth sprite. TI Fig. 2-21 gives 32
bytes for a large sprite, including `$1F`.

- Graphics II on a TMS9918A / 9929A: the colour mask R3 b0-b4 also masks the pattern table
  (`TMS9918::gfxIIPatternMask`; [D] MAME and openMSX, the latter citing a capture of the chip). The
  undocumented M3 + M1 / M3 + M2 modes keep Graphics II's per-third pattern table (`hybridLineR4`; [D]
  meisei, openMSX, MAME agree). `ezcolor_card` § 6.
- Sprite cloning (M3 with R4 bits 0-1 not both set) follows [D] meisei `vdp.c:584-670` (pipagerardo @
  1f0c777a46be) in `TMS9918::spriteRow`, shared by the picture and the status scan, so clones count for the
  4-a-line limit, 5S and collisions.

## Status flags

| Flag | When | Evidence |
|---|---|---|
| 5S and its number | as the beam enters the line the sprites are drawn on (`scanSpritesForLine`) | [B] US 4,243,984: a row's sprites are picked during the row above. [F] that the flag rises with the pick is inferred: no timing of it inside the line was found for this chip |
| collision | once that line is done (`scanSpritesForLine`) | — |
| F and /INT | as line 193 starts, one line after the picture, not at line 192 | [A] second-hand: hap on a Canon V-20 and dvik on a VG8020 and three CX5M, msx.org, January 2009; Overflow's IO demo of 2015, whose MSX1 test finds 5S for line 0 120 lines after F on a PAL chip. [B] TI's 4300 µs free after the interrupt. Sources at `TMS9918::kFrameFlagCycles` |

- Line 192, which TI's manual includes in the sprite scan, is not scanned.
- A pending F inhibits a fresh fifth-sprite flag until the program reads status (TI § 2.3.3).
- A status read never loses F, where a real TMS9918A does for about 0.28 µs a frame ([A] second-hand, at
  `setFrameFlagHostile`).
- A status read past F's instant sees it, and the end of the instruction does not raise it again
  (`syncFrameFlagToBeam`).
- An advance across frame rollover scans and paints the elapsed lines of the new frame before returning.

## Time

- Frame: 262 lines of 342 clocks on the 10.738635 MHz crystal, 17067 nominal CPU cycles, 59.92 Hz (POM1
  `989d019b`); not the 59.94 Hz broadcast field, 17062, which the VDP does not draw.
- Writes call `renderBeamCatchUp` and a status read `syncSpriteScanToBeam` and `syncFrameFlagToBeam` with the
  CPU's in-flight cycles, so mid-line register writes split the raster where the beam is (a blanked screen's
  backdrop included).
- Those 17067 cycles are nominal-NTSC: the card converts the Apple's CPU cycles through a `SlotBusClock`
  (`setCpuClock`), so a TransWarp, a Zip or a PAL machine leaves the VDP on its 59.92 Hz frame and its
  access-window timing at the nominal crystals.
- [B] On the hardware a VDP line and an NTSC Apple line both last 912 periods of 14.31818 MHz (Sather,
  *Understanding the Apple IIe*, Table 3.1 p. 3-5), so a VDP frame is 17030 CPU cycles. POM2's NTSC clock
  leaves out the long cycle (`CpuClock.h`), so on NTSC the card adds it back (`setStandardClock`, ratio
  17067 / 17030). A PAL clock is an average already and needs nothing.

## Provenance and monitor

- The VDP is **POM1's** (`TMS9918.h/.cpp`, the same author's Apple-1 emulator, P-LAB Graphic Card), kept
  syncable: namespace `pom2::tms`, no `pom1::Peripheral` base, byte-vector state (`appendState` / `loadState` =
  POM1's serialize / deserialize field for field), the VDP's own frame defined in the header. The beam catch-up
  is POM1's Étapes 0/1.
- The 288 × 216 picture is a `CardVideoSource` whose `ownsScreen` is always false: Display ▸ Card Monitor shows
  it next to the Apple's (two monitors, as the card was used), or the main screen with the switch at "Card
  video". With another picture card plugged (Videoterm, UltraTerm, VidHD), that card gets the Apple II Screen
  and the E-Z Color the Card Monitor, whatever the slot order (`pom2::preferScreenSource` /
  `preferPanelSource`, `CardVideoSource.h`, pinned by `card_video_source`).

## Tests

`ezcolor_card` (ports, read-ahead, a Graphics I screen and its R7 border, the frame IRQ, reset, snapshot),
`card_snapshot_contract`, `card_video_source`.
