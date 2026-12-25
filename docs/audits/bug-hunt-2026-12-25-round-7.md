# Bug hunt of 2026-12-25, round 7: more primary sources

Ten read-only passes on `d98e7cb0` (v1.3.4) plus the Video-7 change of the same
day. Nine took what [round 6](bug-hunt-2026-12-25-sources.md) had not reached; the
tenth tried to break round 6's corrections. Five searches then took up the open
points again. The rules are those of
[conventions.md](../conventions.md) § Evidence: a source had to be opened during
the pass, and a figure that decides something was read on the page image. The full
references are at the code.

## Corrected in the code

| Where | Evidence | What changed |
|---|---|---|
| Speaker, II / II+ / //e | [A] scope on a //e (Kennaway, KansasFest 2022); [B] Gayler Fig. C-12, Sams CC10 | The amplifier holds a level about 30 ms, then lets go: isolated `$C030` accesses click one time in two. Tones above about 17 Hz do not change. [F] The //c, left as it was |
| ProFile card | [B] Apple's PROM listing, 16 Feb 1984; [C] three dumps | The interface lines are a 9334 latch, on by a write to `$C0n3`, off by a read. A second PR#7 or boot always failed |
| SCSI bus | [B] X3.131-1986 § 5.1.3.3 | More than two ID bits select nobody |
| Apple SCSI card | [B] two schematics traced from real cards | `$C0nE` reads `$7F` / `$FF`; reads of `$C0nA` and `$C0nB` act like writes |
| UniDisk 3.5 | [B] Apple memo, 2 May 1988; [C] its ROM | 7.8336 MHz, not 8; a bus reset keeps the drive's RAM; a CONTROL list longer than needed is served |
| Microsoft SoftCard | [B] manual p. 2-30 and rev E schematic; derived, not measured | One Z80 access can be two Apple cycles; the grant restarts the Z80 on an odd T-state |
| Uthernet (CS8900A) | [B] DS271F4 | Reading the ISQ clears RxEvent; TxEvent is the last packet's; `$0108` is read-only; the broadcast hashing exception |
| SNES MAX | [B] the designer's schematic | No latch delay, and any `$C0nX` read answers. In the designer's own Mario Bros, B did nothing and A read as B |
| 4play | [B] the designer's schematic, rev B | `$C0n4-$C0nF` repeat the four players |
| Saturn 128K | [A] both sides of one board | RESET does not reach the card: its jumper P2 is open. Ctrl-Reset can hang while the card's RAM is read, as on the card; F12 recovers |
| ImageWriter I, Apple DMP, 8510A | [B] their manuals | The form is counted in lines; the DMP has the vertical format unit |
| The four older heads | [B] their manuals; Grappler+ manual p. 21 | Ten line feeds a second, not the ImageWriter II's speed; a full line feeds the paper; DC1 / DC3 and the slashed zero where the manual gives them |

## Checked, and POM2 was right

- **Z80 flags**: a test that ran on real chips gives the same 60 F values and 390
  H records in `Z80.cpp`.
- **Round 6**: no correction found wrong. Two texts were: file offsets in the
  Workstation Card comments, and an SSI 263 case its source mentions and we did
  not. Of 40 citations drawn at random, 30 were opened again, some in part, and
  none disagreed.
- **PAL frame**: the French //e manual gives 312 lines, 50 Hz and 14.25045 MHz.
  It misprints phase 0; 1 015 625 Hz stands.
- **//c memory profile**: no error in the claims checked against Apple's manual.

## Open points taken up again

Five more searches, the same day, on what the rounds had left open. A behaviour
changed only where the sources settle it.

| Point | Verdict |
|---|---|
| TransWarp | Changed: about half a second at 1 MHz after a slot access, not 20 µs. [B] Apple Assembly Line 6:6 and two data sheets, [A] the board's parts; 0.42 to 0.50 s. That those two parts time it is read from their place |
| //c mouse | Changed: reading `$C015` / `$C017` does not release the interrupt; `$C048-$C04F` and RESET do. [B] Apple's IOU drawing (preliminary) and ROM listing, against the manuals' tables. Not measured |
| Accented keys of a French, Canadian, German or British set | Added: typed and pasted, dead keys and Ctrl included. [B] Apple's tables, [C] the ROMs |
| Epson codes 160-254 | Changed: italics, but only through a Grappler with its ROM after `CTRL-I H`, or after `ESC >`. The other cards ground bit 7, so a listing stays upright |
| Apple DMP | Changed: its foreign letters, `ESC T00` ignored. [B] its 1983 manual |
| Unknown ESC codes, ImageWriter I and DMP | Changed: only ESC and its letter go away; the parameters print. [B] both manuals |
| Uthernet II (W5100): DISCON with no connection | Changed: ignored, only CLOSE frees the socket. [C] the Spectranet's ROM, on a real W5100, and WIZnet's library; AppleWin closes |
| UniDisk 3.5: CONTROL `$00`, Reset | Changed: no answer, and the host waits until Ctrl-Reset. [B] IIc Technical Reference, 2nd ed., p. 228; [C] the real ROMs run together. No program that sends it was found on the ProDOS disks looked at. Not seen on a real drive |
| DOS 3.3 catalog | Changed: the first entry never used ends it. [C] DOS 3.3, `$ADD4` and `$B1EE` |
| Saturn 128K, INH' on a write | POM2 was right. [A] traced on the board photos, two joins inferred |
| //c speaker | POM2 was right: it clicks at every access. [B] //c Plus schematic, "the equivalent discrete circuit" |

## Still unknown

- **Video-7**: which rule its plain hi-res follows. [A] A sharp photo of a later
  card, the Enhancer IIe, contradicts MAME's table; the card modelled has no such
  photo, and two rival rules fit its film as well.
- **Eve**: whether a read loads CPREG, and whether HR1 + HR2 touch 80-column text.
- **//c**: in Apple's drawing `$C05A` does not clear a latched VBL interrupt;
  POM2 clears it. One source, and a wrong change could hang programs.
- **//c Plus**: what a read of `$CCC0`, which its ROM makes, does.
- **Uthernet**: what a read of RxEvent's low byte alone does (CS8900A), and where
  the pointer goes after `$DFFF` (W5100).
- **Slinky**: the carry on an address write.
- **AY-3-8910** after RESET: no recording of its pins was found.
- **Apple DMP**: its full-line switch as shipped; two documents against one.
- **Speaker**: how much of its hold a short low half gives back.

## Not reached

WOZ, MOOF and A2R readers; Alps and ProFile manuals; the 3.5" drive schematic
beyond a look; ThunderClock, 6821, 6850, 68705 and the Mouse Technical Notes;
Videoterm and UltraTerm unknowns, HD6845, CFFA; Diablo 630, colour ribbon,
Silentype, ImageWriter LQ; SC-01 application note, Phasor and Echo II manuals;
Tremplin Micro, Golden, the French Nibble and eleven issues of Pom's. Finding
nothing there is not a check.
