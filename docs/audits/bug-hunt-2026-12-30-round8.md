# Bug hunt of 2026-12-30, eighth round

Ten passes on what the [seventh round](bug-hunt-2026-12-30-round7.md) left, its own corrections first.
Every defect was checked in the code before it was changed.

## Defects corrected

| Where | What was wrong | Source | Pinned by |
|---|---|---|---|
| WOZ | **A defect of the seventh round, never released**: genuine Applesauce images with a wide track (The Bilestoad, Hard Hat Mack) were called damaged and mounted read-only | [B] WOZ 2.1 reference; reproduced on Applesauce's own set | `woz_writeback_smoke` |
| ImageWriter I | **Idem**: a refused `ESC V` left bit 7 passing, so `$8D` no longer returned the carriage | Reproduced | `imagewriter_residue` |
| Diablo 630 | A half line feed lost the last line by rounding | Reproduced | By reading |
| Hard disk card | STATUS did not say a medium is write-protected: ProDOS then leaves the file open | [B] UniDisk 3.5 Technical Note #3 | `hdv_driver_result` |
| CFFA | After a session, the card's menu settings went to the other firmware's key | [B] CFFA manual p. 54 | By reading |
| Built-in network | A guest that refused the one-byte window probe waited a second for its stream | Reproduced | `builtin_nat` |
| E-Z Color | A line ending inside a register store was scanned with the new registers: a sprite collision was lost. The last cycle of line 191 counted as after it | Reproduced against the model's own rule | `ezcolor_card` |
| Apple SCSI card | After a rewind, REQUEST SENSE named a bad block of the timeline left behind | Reproduced | `apple_scsi_firmware` |
| Disk Commander | A 48 KB zip of members that fail to inflate held it for 22 seconds, and in the browser the whole page | Reproduced; new in 1.3.5 | `disk_catalog_media` |
| Host folder | A guest file whose new host name belonged to another entry went to the hidden `.pom2-conflicts/` with nobody at fault | Reproduced | `prodos_host_sync` |
| 6522 | T1 underflowing twice in one step held /IRQ off one step too long | Reproduced: `advance(n)` and n × `advance(1)` differed | `via_t1_continuous_period` |
| 6502, 65C02 | The undocumented NOPs of one and two bytes skipped their dropped or operand read | [D] SingleStepTests, 10 000 vectors a file | `m6502_undoc_access_timing` |
| Cassette | F12 dropped the output's level and put an edge in a recording under way: only power-on clears it | [B] Apple's IOU drawing SK3518-00; ][+ schematic, J13 | `debugger` |

## Grades raised

- [B] The mouse card's wiring, on Apple's schematic 050-0101-A: port B, the EPROM's bank lines, the PIA's unconnected interrupts.
- [B] RESET leaves the cassette output alone: [F] this morning.
- [A] by report: writing T1L-H clears the 6522's T1 flag, and a reset keeps its T1 latch (mb-audit, on real cards).
- [B] The CFFA's settings version and signature, on the page image of its listing.
- [C] The W5100's receive pointer starts at 0 after a reset and an OPEN: two players written for the Uthernet II need it.
- [B] Colours 0 and 1 of a TMS9918A have the same level: a composite key cannot tell them apart.

## Corrected downwards

- Writes too fast for a TMS9918A were measured on a TMS9928A, not on the 9918A: [F] for the latter.
- That the E-Z Color's memory survives RESET is [D]: TI says it is not refreshed while RESET is low.
- "Some Apple II drivers" mask the W5100's transmit pointer: none is known, [E].
- The release notes said six things too strongly; they are corrected.

- ADTPro's Java server is another program, [D], not [C]: five comments.

## Not changed

- A driver that masks the W5100's receive pointer would stay on a full ring. The data sheet adds the plain length, and so does every driver read.
- A save blocks if the image's name has become a named pipe. No one does that by accident; it can wait.

## Unknown

- What a write at one edge of a wide track leaves at the other, and the widest track a real image holds.
- What the SuperDrive card's STATUS answers on a protected disk: its 341-0438-A ROM would tell.
- TransWarp's factory switches; the FASTChip's delay lengths; the RVB Graph's register at power-on.

## Not covered

Nothing was measured on a machine. Not read: the Video-7 manual, the Technical References of the //e and //c, the NE558 and
AY-5-3600 sheets, the Zip Chip, the storage coordinator, the SuperSprite manual.
Outside this repository, 51 NMOS and 42 65C02 files of SingleStepTests were run with the bus compared, and a million random
instructions through the TMS9918: nothing else came out. So were
227 600 damaged archives and 4 500 sessions on a shared host folder.
