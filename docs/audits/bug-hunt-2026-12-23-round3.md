# Bug hunt — 2026-12-23, third round

Ten passes more the same day, on the result of
[the second round](bug-hunt-2026-12-23-round2.md): two against its own
changes, eight on the parts the first two had listed as not read. Same method:
read and probe first, fix after a second reading of the code. What changed is
in the [CHANGELOG](../../CHANGELOG.md) entry of 2026-12-23, "Third series of
ten passes".

One finding could cost a user data: in the libretro core, the second load of
an archive holding one title in two forms replaced a disk by another and
deleted the player's copy. A second one lost the last second of disk writes
when the terminal POM2 was started from was closed.

## Passes

| Pass | Slice | Result |
|---|---|---|
| 1 | The second round's storage changes | 3 regressions, fixed before that round was committed. |
| 2 | Its other changes | 4 omissions, fixed before that round was committed; the proxy rule and the network fences hold. One of the four: the new guard on the release job's packages compared nothing on the real files. |
| 3 | SmartPort, Liron, UniDisk, Disk II | 3 defects, about 13 texts. |
| 4 | SCSI, Z8530, Workstation Card, Z80 cards | 5 defects in the Z8530, 1 in the SCSI target; 1 clock difference left in TODO. |
| 5 | Sessions, rewind, recording, resets | 4 small defects fixed, 3 left in TODO, 6 texts. Every catalog card, six machines, with and without the Zip Chip: each accepted session came back byte-identical. |
| 6 | Editors, Disk Commander, creative tools | 9 defects, 8 texts. |
| 7 | Debugger, traces, symbols, heatmap | 11 small defects, 12 texts. |
| 8 | The picture and its documents | 2 defects, 12 texts. |
| 9 | libretro, SDK, browser, command line, packaging | 7 defects, 11 texts; the end of a Windows session designed, not built. |
| 10 | DEV.md and the backlog documents | 1 small defect, 29 texts. |

## Read against the source this time

- **As page images:** Zilog SCC User's Manual 1992 (the pages cited),
  X3.131-1986 pp. 44, 70 and X3.131-1994 pp. 75, 123, TI TMS9918A Data Manual
  Table 2-3, FR 2 509 560 (Figs. 2, 3 and 5, traced and run against the RVB
  Graph painter), Sather *Understanding the Apple IIe* p. 8-22, Apple IIc
  Technical Reference Tables 9-2, B-6, B-7 and p. 131, Apple IIGS Firmware
  Reference pp. 143 and 148, Epson RX manual App. H, the ALS card's schematic
  sheet 2 and Guide Fig. 5-1.
- **As text or OCR**, which the citations say: X3.131-1986 and -1994 (the
  rest), the IIGS Firmware Reference ch. 7, WDC W65C02S Table 5-2 (212
  opcodes compared by script), ProDOS 8 Technical Reference ch. 4, Apple's
  File Type Notes for NuFX and AppleSingle, the VidHD manual, US 4,631,692,
  Microsoft's pages on the end of a session.
- **As a dump:** the ALS card's map PROM U26, published by a third party
  (named in `AlsCpmCard.h`); it confirms the bank-0 map, not where the window
  ends.
- **Not reached:** BYTE August 1982, the HD6845S data book.

## Declined

- UNIT ATTENTION in the SCSI target: right by the standard, but it costs one
  ProDOS error after a power cycle. Owner's choice; the values are in TODO.
  (Done later the same day: the error came from POM2 keeping the card's RAM
  through a power cycle, not from the standard. See the CHANGELOG.)
- The macOS logout, which GLFW cancels while POM2 saves and quits: nothing is
  lost.
- The CRC of NuFX version 2 records: no such archive was found to test with.

## Not verified

- Nothing was checked on a real card, and no window was opened: the editors
  were tested without a screen.
- The Linux window class on a desktop, the audio buffer on an iPad, the Copy
  link message in a browser, SIGHUP on POM2's own window (`pom2_headless` was
  run).

## Open

In [TODO](../../TODO.md): the end of a Windows session, the SCSI-1 gaps with
the values read, the ALS card's clock in bank 0, the polarity of the //c's
`$C040` / `$C041`, two readings of the Z8530. For the owner: whether the macOS
package should call POM2 an editor of the disks it opens (it says viewer), and
whether the SFX editor should ask before a bank cue replaces unsaved edits.
