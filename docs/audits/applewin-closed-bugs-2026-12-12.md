# AppleWin's closed bugs, asked of POM2 — 2026-12-12

[AppleWin](https://github.com/AppleWin/AppleWin) has 342 closed issues labelled
`bug`. Each one that touches the emulation names a program, or a contract of
the hardware, and often what a real machine does: somebody has already found the
case. This page sorts them, says what POM2 does in the ones tried, and lists the
ones that are left. Grades are those of [CLAUDE.md](../../CLAUDE.md).

## The sort

| Group | Issues | How it was decided |
|---|---:|---|
| Windows, the user interface, AppleWin's debugger, its save-state files, its help | 191 | By label, else **by title only**: a hardware case may hide there |
| Already cited in POM2's sources or docs | 27 | Search for the issue number |
| Held by a test that runs: Tom Harte's vectors | 7 | Instruction results, bus cycles, `JSR` order |
| Held by a test that runs: `mb_audit` | 13 | 6522 timers and IRQs, AY registers, several cards |
| Tried for this page | 30 | Below |
| Left | 74 | Below |

## What it found: four defects of POM2, fixed

Three show only **without Apple's Disk II PROMs**, which is every fresh install
and the browser build. The same 16 titles were booted with and without them; the
pictures now match, animations aside.

| Issue | Defect | Evidence | Pinned |
|---|---|---|---|
| [#672](https://github.com/AppleWin/AppleWin/issues/672), [#673](https://github.com/AppleWin/AppleWin/issues/673) (open there) | With no P6 PROM, a sector image answered at `$C0nC` only; the card does at every even address | [B] Sather, *Understanding the Apple II*, Table 9.1 | `diskii_motor_coast` |
| [#149](https://github.com/AppleWin/AppleWin/issues/149), *Mabel's Mansion* | POM2's boot PROM left every phase off. Apple's leaves phase 0 on, and this loader steps without checking its track | [C] 341-0027-A `$Cn3D-$Cn51` | `diskii_pom2_boot_prom` |
| [#29](https://github.com/AppleWin/AppleWin/issues/29), *Ultima I* | An earlier ProDOS block 0 replaces `$Cn63-$Cn70` of its copy of the PROM and runs on at `$Cn71`, where POM2's had the middle of an instruction: `ERR` | [C] `u1boot.dsk` | `diskii_pom2_boot_prom` |
| [#728](https://github.com/AppleWin/AppleWin/issues/728), "emulator killer" | A 65C02 reads the byte after a one-byte instruction; POM2's did not | [D] SingleStepTests/65x02, WDC and Rockwell | `vapor_lock` |

[#1128](https://github.com/AppleWin/AppleWin/issues/1128) (*Learning with
Leeper*) and [#1110](https://github.com/AppleWin/AppleWin/issues/1110) (quarter
tracks) were fixed the same day, from AppleWin's workarounds.

## Tried, and right

- **Contracts**: #1285 (an operand across `$FFFF`), #395 (`STA $C083` keeps the
  language card write-enabled), #190 (writes open and close `$C800`), #418 (a
  card with no ROM floats at `$C300`), #330 and #116 (any-key-down, and none on a
  ][+), #525 (no step with the drive off, steps while it coasts), #319 (SmartPort
  parameters across a page), #1520 and #1495 (an idle Saturn, `saturn_card`).
- **#728**, first program: `BRK` shown at `$0316`, X=`$34`, Y=`$44`, as Peter
  Ferrie reports from hardware, on a ][+, a //e and an Enhanced //e. The second
  ends as reported on the two //e's. On a ][+ it runs on past `$C010`, which has
  no any-key-down flag there; no hardware result is given for that machine.
- **Programs**, to a title, a menu or the first seconds of play, not further:
  Aztec (#55), Infiltrator (#51), Maniac Mansion (#16), Moon Patrol (#5), Raster
  Blaster's menu (#131), Willy Byte with a Mockingboard and a Phasor (#52),
  Gemstone Warrior, Lancaster with one Mockingboard (#765: its second game not
  played), Rescue Raiders with a Phasor (#698), Platoon side 1 (#138: its disk
  change not reached), Spy vs. Spy (#670), Wrath of Denethenor (#204), Ultima V
  (#599), Boulder Dash II (#164), Pooyan and Copy II Plus 5.0 (#206, #222).

Not tried although counted above: Chessmaster 2000 (#133), no image found.

## Left

- **Held elsewhere, to confirm**: #1315, #1078, #938, #921, #745, #669, #668
  (titles of the [three-way WOZ round](protected-woz-three-way-2026-11-23.md)),
  #392 (`a2audit`), #303 (`diskii_drives_off`), #1113.
- **A program and a sequence are given**: #1020 What's My Logic, #1023 The Toy
  Shop, #952 Ape Escape, #753 and #422 Bejeweled, #748 Wizardry IV's scenario
  disks, #705 The Crack of Doom, #704 Castle Wolfenstein writing to its WOZ, #686
  Star Fleet I side B, #662 Wizardry III, #608 Broadsides, #582 character creation
  in Curse of the Azure Bonds, #309 Silent Service, #236 Ultima III's Mockingboard
  search, #929, #777, #1260, #1138.
- **Formatting and system disks**: #537 DOS 3.2 `INIT`, #533 DOS 4.4, #196 and
  #125 Pascal and ProDOS formatters that time the drive, #88 OzDOS, #61, #70.
- **Mouse**: #514, #400, #182, #154.
- **Display**: #1308, #1143, #1018, #516, #409, #382, #371, #297, #82, #37, #6.
- **The rest**: #1469, #1444, #1428, #1412, #1402, #1321, #1319, #1262, #1240,
  #1157, #1086, #711, #699, #695, #677, #659, #486, #389, #308, #290, #38, #22,
  #21, #19.

The programs came from the Asimov archive and were played from copies outside the
tree.
