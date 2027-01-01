# AppleWin's closed bugs, asked of POM2 — 2026-12-12 and 13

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
| Tried for this page, first round | 30 | Below |
| The last 74 | 74 | Below |

## What it found: ten defects of POM2, fixed

Four show only **without Apple's Disk II PROMs**, which is every fresh install
and the browser build. The 16 titles of the first round were booted with and
without them; the pictures now match, animations aside.

| Issue | Defect | Evidence | Pinned |
|---|---|---|---|
| [#672](https://github.com/AppleWin/AppleWin/issues/672), [#673](https://github.com/AppleWin/AppleWin/issues/673) (open there) | With no P6 PROM, a sector image answered at `$C0nC` only; the card does at every even address | [B] Sather, *Understanding the Apple II*, Table 9.1 | `diskii_motor_coast` |
| [#149](https://github.com/AppleWin/AppleWin/issues/149), *Mabel's Mansion* | POM2's boot PROM left every phase off. Apple's leaves phase 0 on, and this loader steps without checking its track | [C] 341-0027-A `$Cn3D-$Cn51` | `diskii_pom2_boot_prom` |
| [#29](https://github.com/AppleWin/AppleWin/issues/29), *Ultima I* | An earlier ProDOS block 0 replaces `$Cn63-$Cn70` of its copy of the PROM and runs on at `$Cn71`, where POM2's had the middle of an instruction: `ERR` | [C] `u1boot.dsk` | `diskii_pom2_boot_prom` |
| [#728](https://github.com/AppleWin/AppleWin/issues/728), "emulator killer" | A 65C02 reads the byte after a one-byte instruction; POM2's did not | [D] SingleStepTests/65x02, WDC and Rockwell | `vapor_lock` |
| [#125](https://github.com/AppleWin/AppleWin/issues/125), [#196](https://github.com/AppleWin/AppleWin/issues/196) | A sector image's track took 215 ms to go round, not 200: Apple's Filer answered `DISK II DRIVE TOO SLOW` | [B] 300 rpm, Sather ch. 9; [C] the formatter's gap limits, `$79C1` | `disk_writeflux_anchor` |
| [#537](https://github.com/AppleWin/AppleWin/issues/537) | DOS 3.2's `INIT` ended in `I/O ERROR`: the head of a nibble image fell back three sectors as the write ended. (AppleWin's cause was another: the write-protect sense, right in POM2) | [C] DOS 3.2.1 `$BEA0-$BFB7` | `diskii_boot13` |
| [#61](https://github.com/AppleWin/AppleWin/issues/61) | The `hdv` card had no driver entry at `$Cn0A`, which a DOS.MASTER volume calls | [C] the Liron's and the CFFA 2.0's `$CnFF` = `$0A` | `hdv_driver_result` |
| [#748](https://github.com/AppleWin/AppleWin/issues/748), *Wizardry V* | With no P6 PROM the data register stood still between two nibbles, and the game's test for a second drive failed 5306 times in 5308 | [B] Sather ch. 9; [C] `$BEBE-$BECD` | `diskii_motor_coast` |
| [#1086](https://github.com/AppleWin/AppleWin/issues/1086) | A WOZ with an empty track map was refused, so no program could format it | [B] WOZ 2.1 reference, TMAP: `$FF` is "no track" | `woz_unmapped_track_write` |
| [#88](https://github.com/AppleWin/AppleWin/issues/88), OzDOS | Without `roms/liron.rom` the SmartPort card said `$Cn07` = `$01`, a plain block device | [C] the Liron's page: `$00` | `smartport_card_smoke` |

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

- **Chessmaster 2000** (#133), its WOZ, a `.nib` and two cracks: each plays a first
  move. AppleWin lost it to a seek that fell short.

## The last 74

**Tried, and right.** To the point named, not further:

- *Games on their own disks*: What's My Logic, Forbidden Quest and The Isle of Mem
  (#1020), The Toy Shop to its save screen (#1023: the data disk of the report not
  read), Ape Escape with a Mockingboard (#952), Wizardry III past its check (#662),
  Wizardry IV's scenario disk, copied byte for byte (#748), Castle Wolfenstein's
  save on its WOZ (#704), Star Fleet I's side B (#686), The Crack of Doom (#705),
  Broadsides to its options (#608), Silent Service to its scenarios (#309).
- *Sound cards*: Bejeweled 2.3 and 2.7 and Berzap! with a Phasor (#753, #422,
  #777), the Adventure with speech (#929), Werewolf's question (#1260: `$C400` reads
  `$FF` after power-on and follows DDRB), the SSI263's CTL (#1412, `ssi263_smoke`).
- *Systems*: OzDOS to its menu (#88), with Apple's ROM and without; DOS 4.4 boots
  (#533, below);
  SuperCalc 3a (#1428), Jeeves with a ThunderClock (#1138), AppleWorks 5.1 (#409),
  the AE ProDrive (#297), MACHID on a ][+ (#1321).
- *Mouse*: GEOS (#514, the two reboots not tried), Quark Catalyst (#400), ProTERM
  3.1 (#182), Copy II Plus 9.1 (#154), A2DeskTop (#1143).
- *Display*: the double lo-res glitch of real hardware shows, as reported (#516);
  `GR` after a reset is 40 columns (#382).
- *French Touch*: MAD EFFECT and MAD EFFECT 2 on a PAL Enhanced //e with a
  Mockingboard (#699, #711), the published disks, 40 seconds of each: steady, no
  tearing seen on the frames taken. Both Apple keys held at once read pressed (#22).
- *Disks and states*: a WOZ with no `TRKS` is refused (#1402), one of 905 KB boots
  (#1240), a state saved mid-game goes on (#677), `IN#`/`PR#` (#486), the stack
  (#1262), the 6551's bit 7 (#308). Images are saved a second after the drive stops
  (#1444, `floppy_autosave`).
- *Azure Bonds* (#582): its test that the disk turns, 8192 times over a whole track,
  never failed. The character creation itself was not reached (a code wheel).

- *Protection*: the ticket's own Taipan (#695), past the title screen where AppleWin
  hung, to the name of the firm. Passport 2024-09-13 (#1086) copies Run For It onto a
  WOZ that was blank, then formatted (4am's rule), and the copy plays like the disk.
- *Phasor*: Toccata.Fugue played twice running from Applied Engineering's player
  (#659). Both recordings last as long, are as loud, and have a median spectral
  flatness of 0.003 to 0.008, where white noise has about 0.56. The report's second
  play was noise.

**Not a defect of POM2:**

- #236, *Ultima III* with Mockingboards in 4 **and** 5: POM2 finds slot 5, AppleWin and
  MAME 0.288 find 4. [A] tomcw's TestMegaAudio (AppleWin #796, 2020-07-04) runs the same
  `CLI` / `LDA` after a timer of 1 on a real Phasor: the interrupt comes during the
  `LDA`, the flag two cycles after the count (mb-audit). The game then reads its own 0
  and blames the next slot. MAME schedules the interrupt for the same cycle, but runs
  its 6522 at 1 022 727 Hz and its 6502 slightly slower, and takes it an instruction
  early by 0.004 cycle.
- #533, DOS 4.4's `INIT` ends in `ERR=$08`, on a WOZ too, and in MAME 0.288 as well. [C]
  `$B953` gives up after 772 nibbles; at 300 rpm some 920 pass between the last sector
  written and sector 0. AppleWin closed it "won't fix".

**Held by a test or a page that exists**: #1315, #1078, #938, #921, #745, #669, #668
(the [three-way WOZ round](../archive/protected-woz-three-way-2026-11-23.md)), #392 (`a2audit`),
#303 (`diskii_drives_off`), #1113 (DEV § Uthernet II), #389 and #164 (first round).

**About AppleWin's own code, nothing to ask of POM2**: #1469, #1319, #1308, #1157,
#1018, #371, #290, #82, #70, #38, #37, #21, #19, #6.

The programs came from the issues, archive.org and the Asimov archive, and were
played from copies outside the tree.
