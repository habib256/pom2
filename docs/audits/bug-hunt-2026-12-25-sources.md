# Bug hunt of 2026-12-25, round 6: primary sources from the net

Twenty read-only passes on commit `3fed90c1` plus the work that became
`caf0357c`, in two waves of ten: the second took only what the first said it had
not reached. The rules are those of [conventions.md](../conventions.md)
§ Evidence. A source had to be opened during the pass; a figure that decides
something was read on the page image. Each proved defect came with a test that
fails on the old code. The full references are at the code.

## Corrected in the code

| Where | Evidence | What changed |
|---|---|---|
| Workstation Card | [C] 341-0358-A, code of both CPUs | `$C800-$CBFF` is a 1 KB window on the card's memory, paged by `$C0n0`; `$7A00` picks the page at `$Cn00`. An AppleTalk call could carry no parameters or result: GetInfo returned error `$88` |
| 3.5" tracks | [B] Apple memo, 2 May 1988; [A] ten flux captures | 2.0425 µs a cell and 762 nybbles a sector, not MAME's figures |
| Blank 5.25" track | [B] WOZ 2.1 | Random bits, about 30 % ones, not finished bytes with bit 7 set |
| CFFA | [B] manual 2.11; ATA-2 | `$C0n6` is connected (device control, alternate status); a held soft reset shows BSY; `$CFEF` / `$CFFF` float |
| TMS9918 | [A] second-hand, measured on MSX1 machines | F and the interrupt rise at line 193, not 192 |
| TransWarp | [A] board photo, v1.4 | The processor is a Rockwell R65C02: RMB, SMB, BBR, BBS execute |
| 65C02 `JMP (abs)`, `JMP (abs,X)` | [A] bus captures; [B] Sather Table 4.3 | Cycle 4 reads the high operand byte again |
| AY-3-8910 | [B] die netlist; [A] a relative, the Sunsoft 5B | A tone period lowered below the count toggles at once |
| SSI 263 | [A] timed on a real Phasor (AppleWin issue #1302), RATE and DUR assumed 0 | A CTL pulse alone does not restart the duration |
| Votrax SC-01 | [B] data sheet p. 4 | I1/I2 are not latched: the pitch moves without a strobe |
| Passport MIDI card | [A] photos of Yamaha's version: no crystal | The 6850 is clocked from phase 0. [F] Divided by two, and the same on Passport's own board |
| RVB Graph | [B] patent FR 2 509 560, Fig. 2 | Where bit 7 changes between two bytes, a run keeps its first dot's bank |
| Féline colours | [A] board photos, colour bands and joins; [B] patent FR 2 509 560, Fig. 5 | The sixteen colours come from its seven resistors, as on the RVB Graph, not from a borrowed capture. The Eve, the //c adapter and the Video-7 keep the capture: no proof for them |
| DAN ][ | [B] 82C55A data sheet | The control word reads back; INTRA |
| UltraTerm | [B] schematic, § Y.2; [C] two fuse dumps | The window is released by `$CFE0-$CFFF`. [F] A0 and A1: the drawing is incomplete and § Y.1 names `$CFFF` alone |
| Epson FX-80, MX-80, RX-80 | [B] their manuals | `ESC A` starts again at 128; `ESC K` modulo 8 on the MX and RX; scripts of the MX Graftrax+, printed in double strike |
| LaserWriter, Diablo mode | [B] LaserWriter Reference, 1988 | `ESC W` shadow print; `ESC .` takes no parameter |
| ADTPro server | the clients' own code, run | No NAK to the serial and cassette clients: they resend without resetting their count, and the cassette one overwrites itself. ADTPro's server does send it: a deliberate difference |
| Restart on a rebuilt disk | read, then a test | A loaded session forgets the slot booted before it |

## Checked, and POM2 was right

- **//c I/O page**: two photos of a real French //c (MAME PR #14388), replayed
  address by address in `iic_ioudis_dhgr`. They close the `$C041` polarity.
- **//e MMU**: Apple's logic sheets, the chip's schematic and photos of a real //e
  (MAME PR #16814).
- **Eve**: Purplesoft disassembled and run; all 48 PLA terms. Three comments were
  wrong, one a test for owners that would have shown nothing.
- **PAL encoder**: Sather and drawing 050-0054-A give the code's alignment.
  `DEV.md` said they disagreed.
- **Video-7**, 160 columns: low nibble first.
- **8530**: the fourth unread character overruns ([F] to [B]).

## Real-software corpus

`pom2_corpus`: 16 of 17 titles unchanged. `service-disk-1` showed two other
frames, and does so before this round too (same frames on `caf0357c` and on
`7e5f65fc`). The menu is right: the recorded frame is still drawn, half a flash
of the cursor away, because the boot no longer ends at the same instant as on
2026-11-07. Which change moved it was not looked for. Both frames re-recorded.

## Left as it is

| Point | Why |
|---|---|
| Video-7, plain hi-res | A film of a real card shows POM2's rule was wrong: lone dots touch. MAME's table fits better, but the film cannot prove it dot by dot. Changed later the same day, on the owner's decision: MAME's rule [D] for this card only. Still [F]: a sharp photo of bytes 00-FF |
| Slinky, carry on an address write | Documented for a clone, inferred for Apple's card. [F] |
| AY-3-8910 after RESET | The netlist differs from POM2; no real chip was recorded, and the cards carry 8913s |
| Eve, a read loading CPREG | Inferred from photos, two joints hidden |
| Epson codes 160-254 in italics | True of the printers; it would put many Apple listings in italics. Settled in [round 7](bug-hunt-2026-12-25-round-7.md): the cards stop bit 7 |
| DOS 3.3 files after the catalog's end mark | POM2 lists them, DOS does not. Settled in [round 7](bug-hunt-2026-12-25-round-7.md): POM2 follows DOS |

## Grade audit of the same day

72 of the 219 [A], [B] and [C] claims eligible for the draw among those added in
`caf0357c`, drawn at random (seed 20261225), were opened again: 2 wrong, 2
imprecise, all corrected.

## Not reached

SSI 263 and SC-01: the Phasor manual v1.1, the SC-01 application note. TMS5220
coding tables, Philips TP101, the speaker circuit, drive sounds. Z80 flags and
block instructions, SoftCard II, the ALS card. FujiNet and the Uthernet cards
(skimmed), the CS8900A sheet. Clock and mouse cards, 6821, 6850, joysticks, the
ImageWriter's heads. The CFFA schematic. No PAL //c schematic was found.

Reached on 2026-12-30: the Phasor manual v1.1, the SC-01 application note, the
TMS5220 patents, Philips TP101.
