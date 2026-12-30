# Bug hunt — 2026-12-30, second round

Corrected after the [third round](bug-hunt-2026-12-30-round3.md), which found two of
these fixes wrong and some of these cells claiming more than their test holds.

Ten read-only passes on `6eeb8d7f`, after the [first round](bug-hunt-2026-12-30.md).
Nine took what that round had listed as not covered; the tenth attacked the
round's own commits. Findings were checked again in the code before a fix.
What changed is in the [CHANGELOG](../../CHANGELOG.md) entry of the day.

## Defects fixed

| Where | What was wrong | Source | Pinned by |
|---|---|---|---|
| ProDOS hard disk card | A reset, eject or quit inside a block write left half a block on the user's disk (424 bytes of 512) | Reproduced; the other block cards write whole blocks | `hdv_register_contract` |
| Disk Commander | A ProDOS file with holes was copied with every hole written out, so a file that fitted no longer did | [B] ProDOS 8 Technical Note #30 | `prodos_disk_fs`, `disk_catalog_media` |
| Disk Commander | A file taken from a Zip, 7z or gzip arrived with access `$00`, unreadable by ProDOS, and its text with the host's line ends | [B] ProDOS 8 Technical Reference, access byte | `disk_catalog_media` (access and mark only) |
| Disk Commander | Some files copied to DOS 3.3 were reported "Verification failed": DOS keeps no length for them | [B] *Beneath Apple DOS* ch. 4 | `disk_catalog_media` (the rule in `CopyRules.h`, not the copy itself) |
| CFFA | An image of exactly 32 MB was announced to ProDOS as 0 blocks | [B] CFFA Manual 2.11 p. 63 | `ata_block_device` |
| FujiNet | A READ passed any length to the peer, which reads into 767 bytes without a check | [C] fujinet-firmware @ a42569f, `iwm.h` | `fujinet_card` |
| FujiNet | `http://host?x` put the query in the host name; a printer or network unit was a disk of 0 blocks | [B] RFC 3986 § 3.2; [C] `iwm.h:63` | `fujinet_net_device`, `fujinet_card` |
| Uthernet II | DISCON could send a reset instead of a FIN; raw sockets with a 1 KB ring were never served | [B] W5100 data sheet 1.2.8 | `w5100_socket_seam`, `uthernet2_w5100_smoke` |
| Super Serial, telnet | After `IN#2` each key arrived twice, from the card and from the keyboard | Reproduced on Apple's EPROM | `ssc_keyboard_bridge` |
| Super Serial | Arming the receive interrupt with a byte waiting never interrupted; on a //c, echo mode looked like a hang-up | [D] MAME mos6551.cpp @ mame0289, [F] for a single waiting byte; echo mode [B] WDC W65C51N p. 13, a later part | `ssc_acia_smoke` |
| ADTPro | Get could send the image of another folder | Reproduced | `adt_engine` |
| ThunderClock | The TEST command left TP at its old rate (32 Hz); a repeated rate command held the pulse still | [B] NEC uPD1990AC app. note p. 1112, data sheet p. 793 | `clock_card_smoke` |
| Printers | A full line returned the carriage before the next character came: on the ImageWriter I, DMP, 8510A and NEC, 80 columns and a CR LF fed twice; the Epson heads never fed on overflow with auto LF on | [F] the moment, on the older C. Itoh heads; [B] MX-80 Type II manual p. 57 for the Epson feed | `imagewriter_escape`, `imagewriter_residue` |
| Printers | RX-80 and FX-80 obeyed codes they lack; Graftrax tabs were fixed inches; impossible margins were taken; the 630 moved on a tab with no stop | [B] Epson FX vol. 1 and 2, MX-80 Type II, Diablo 630 | `imagewriter_escape` |
| Phasor | Echo+ mode dropped the first VIA's two AYs from the left speaker | [A], cited in `PhasorCard.h` | `phasor_timeline` |
| Echo+ (TMS5220) | A read with both AYs selected returned one chip only | [F], as the Phasor's | none |
| UniDisk, Workstation card | Their 65C02 had Rockwell instructions the NCR part lacks | [B] the part numbers | `unidisk_control` (UniDisk; the Workstation card's setting is not tested) |
| Apple SCSI card | REQUEST SENSE omitted the block that was out of range; link and flag bits were ignored | [B] SCSI-1 | `apple_scsi_firmware` |
| SoftCard II, FASTChip | Undriven registers answered with invented values | [B] / [F], in the code | `softcard2_card`, `fast_chip` |
| 65C02 | A taken `BBRn`/`BBSn` dropped no read; page-crossing `abs,X` loads neither | [B] Sather IIe Table 4.3 | `m6502_undoc_access_timing` |

## What the tenth pass corrected in the first round

- The first round said every 65C02 change was pinned by a test. Most were not:
  undone one by one, the pulls, JSR, interrupt entry, crossing branches and zero
  page left the suite green. `m6502_undoc_access_timing` now holds each.
- `woz_write_cells` did not hold a write cut into slices, a session saved in the
  middle, nor the edge of the erased zone. It does now.

The clock and rename points below were corrected with the [third round](bug-hunt-2026-12-30-round3.md).

## Left open

- **A CP/M disk whose name gives the wrong sector order**, and whose first file
  begins with 128 zeros, still opens writable in that wrong order. Refusing it would
  also make some rightly named disks read-only. Owner's choice.
- **Clock cards**: a time the guest sets at or across the host's daylight-saving
  change is moved by an hour. The fix changes what a session stores
  ([TODO](../../TODO.md)). Register 0 of the No-Slot Clock, hundredths of a second, is always 0.
- **CFFA**: settings saved with the card's own S)AVE menu do not outlive POM2.
- **Disk Commander**: a renamed file keeps the old name's upper and lower case;
  parent folders keep their modification date.
- **CS8900A**: a write of one lone byte to a register takes its other half from the
  last register seen. The data sheet does not say what the chip does.

## Unknown, and what would settle it

- When an ImageWriter I or a DMP returns on a full line: print 80 characters, CR
  LF and a second line on one, and look for a blank line.
- Whether a 6551 interrupts when the interrupt is armed on a waiting byte (the data
  sheets describe a level): a scope on /IRQ.
- Which speaker is the Phasor's channel B, and how two AYs read together answer:
  a real card.
- UltraTerm writes at `$CE00`, the TMS5220C's last ramp, ProFile address bits 4-7,
  the SoftCard II's undriven registers: each needs the board.
- Z8530: whether enabling WR1 D0 on a latch already closed interrupts at once.
