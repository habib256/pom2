# Bug hunt of 2026-12-30, fifth round

Ten passes over the code left by the [fourth round](bug-hunt-2026-12-30-round4.md), aimed first at what it had not
read. Every defect below was checked in the code before it was changed.

## Defects corrected

| Where | What was wrong | Source | Pinned by |
|---|---|---|---|
| Workstation Card | It never interrupted the Apple II: an asynchronous AppleTalk call never ended, and the card's 65C02 waited for ever | [A] trace of the board, U11 pin 47 to /IRQ; [C] 341-0358-A `$C51D`, `$CE6F`; the two bits are inferred | `workstation_card_smoke` |
| SSI 263, formant voice | No note above 400 Hz; the transitioned mode jumped to its pitch, and its speed bits shifted the pitch | [B] SSI 263A data sheet p. 2 | `ssi263_formant` |
| Sound/Speech I | In the handshake mode a store during a phone started another at once | [B] W65C22 § 2.4 | `mockingboard_smoke` |
| Built-in network | IPv6 forms that carry an IPv4 address (NAT64, 6to4, `::ffff:0:0:0/96`) passed by the loopback fence | [B] RFC 6052, 8215, 3056 | `builtin_nat` |
| Built-in network | A guest's RST closed the host's connection politely; a bad ACK while connecting got no RST; an ACK did not restart the resend timer | [B] RFC 9293, RFC 6298 | `builtin_nat` |
| Uthernet II | A UDP SEND above 1472 bytes left as one datagram | Inferred from the W5100's sibling chips | `w5100_socket_seam` |
| Paddles | The pulse started at the instruction's first cycle, not at the access | [B] Sather IIe; the same rule as the video reads | `input_io_smoke` |
| CP/M Plus disks | A rename lost a file's password, a delete left it behind; a new file took the dates of the deleted one | [B] CP/M 3 Programmer's Guide, function 19; DRI `BDOS30.ASM` | `cpm_disk_fs` |
| Hayes modem | `A/` repeated a refused line; `ATZ` answered after its reset; `ATH2` was refused | [B] Smartmodem 300 pp. 4-1, 7-5, ch. 7 (text) | `ssc_keyboard_bridge` |
| //c family's 5.25" write | Stopping and restarting the motor cleared an underrun | [B] IWM specification rev 19 pp. 3, 7, 9 | `iicplus_rom_blockwrite` |
| SuperDrive card | Setup, the carried phases and MotorOn read as constants; the Sony drives heard the traffic meant for the SmartPort bus | [B] SWIM User's Reference pp. 12, 21, 22, 25; [C] 341-0438-A `$D7B0`, `$D7CC` | `superdrive_gcr_firmware` |
| E-Z Color | An access just inside the vertical retrace could be counted as too early | Reproduced against the model's own rule | `ezcolor_card` |
| Videoterm | In an even slot `$CnXX` showed the page of the odd ones | [B] Videx schematic V8010; [C] firmware 2.1 | `videx_videoterm_bus` |
| SDK guide | It let a program write to the E-Z Color 60 cycles too long in the retrace | [B] TI Data Manual § 2.1.5: 4.3 ms | none (a figure) |

## Grades raised

- [A] How the Sound/Speech I's speech chip is wired, from photos of both sides of the board.
- [A by report] The Z80s of the SoftCard II and the Applicard are the SGS part whose SCF/CCF rule was measured.
- [B] The soft video switch of the Videoterm, from its schematic: TEXT and AN0, a Revision 0 ][ included.
- [B] The rev B IWM's pulse filter (5 or 6 FCLK, twice that in slow mode), from Apple's drawing 343S0061-A.
- [B] The Applicard's two ports; the FASTChip's speaker default; black for a transparent TMS9918 backdrop, and no collision
  for a fifth sprite; five TI citations read on the page.
- [C] The double lo-res phases, against the //e's video ROM; the Workstation Card's Pascal entries, which appear four
  seconds after power-on; the SuperDrive card's clock.
- [D] Four national character sets match the dumps MAME lists. The "improved" German one is not Apple's, and says so now.

## Corrected downwards

- The Workstation Card's board carries 16 KB of RAM, not 28: POM2 models the larger of the two sizes its ROM accepts.
- The address of the 65C02's extra decimal cycle is inferred from the captures, not read on them.

## The open points, corrected the same day

| Was open | Now | Source | Pinned by |
|---|---|---|---|
| A name the host could not resolve was always "no such name" to the guest | The DNS server is asked, and its answer passed on: no such name, no IPv4 address, or a failure when nobody answers | [B] RFC 1035 § 4.1.1 | `builtin_nat` |
| The Enhanced German set was not offered | Built from the unenhanced one and the US MouseText; the pair has the CRC32 of Apple's 342-0275-A | [C] the dumps; [D] MAME's checksum | `char_rom_catalog` |
| Videoterm: 8-dot cells were not modelled | An access with A1 set gives 640 dots a line at 9/8 the frame rate | [B] schematic V8010, manual p. 5-9 | `videx_videoterm_render` |
| The Sound/Speech I's handshake mode had no test | It has one, which fails on the old code | [B] W65C22 § 2.4 | `mockingboard_smoke` |

## Not changed

- ProFile: A4-A7 of the slot page. Apple's schematic of the Apple /// card says they do not count; it is another card.
- The IWM's half window is longer than the filter of rev B: nothing says what an edge between the two gives.

## Unknown

- Whether a program can count its own pulses on PB6 of a Mockingboard; ten lines on a real card would tell.
- What a deselected Sony drive does with the lines on the SuperDrive card, and what clears an 800K drive's eject latch.
- Which jumper the Applicard shipped with: inferred in the [sixth round](bug-hunt-2026-12-30-round6.md).
- The Videoterm blanks the picture while the Apple writes to its memory (manual p. 6-3, OCR): for how long. Not modelled.
- The UltraTerm's logic chips; the HD6845S with a cursor that starts below its end.

## Not covered

Nothing was measured on a machine. Not read: the 6551 and Super Serial Card documents, the Liron, the Video-7 and Féline
manuals, the SCSI card's ROM, the ATA-1 standard. bitsavers.org refused the automated downloads of this round; the documents came
from other archives.
