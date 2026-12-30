# Bug hunt of 2026-12-30, third round

Ten passes over the code left by the [second round](bug-hunt-2026-12-30-round2.md) and
over the grades of the tree, with the documents looked up on the web. Every defect below was
checked in the code before it was changed.

## Defects corrected

| Where | What was wrong | Source | Pinned by |
|---|---|---|---|
| Hard disk card, round 2 | A session saved inside a block write was refused whole if the image had since become read-only | Reproduced | `hdv_register_contract` |
| Super Serial, round 2 | A telnet key could take the first letter of the user's own paste | Reproduced | `ssc_keyboard_bridge` |
| Super Serial | `IN#2` ran every line typed over telnet before it a second time | [B] SSC manual 1981 p. 54: nothing is received until DTR is on | `ssc_keyboard_bridge` |
| //c Plus | Reads of `$CC00-$CDFF` in ROM bank 1 gave the floating bus: Apple's own self-test failed on its ROM | [C] the ROM's checksum, `B2 E6 60`; [D] MAME has the same defect | `iwm_mig_snapshot` |
| //c Plus | The MIG had no mirror at `$CDxx` / `$CFxx`; the chip has no A8 | [B] IIc Technical Reference 2nd ed. Fig. 11-58 | `iwm_mig_snapshot` |
| Disk II without Apple's P6 | `$C08D` did not restart the sequencer, so protections that rely on it read another stream | [C] 341-0028-A; [B] WOZ 2.1 reference | `diskii_own_sequencer` (needs the P6) |
| AY-3-8910 / 8912 | With no register selected a read gave `$FF`; two real chips give `$00` | [A] tomcw, mb-audit issue 38 | `ay_mame_parity` |
| Z80 | A push wrote its low byte first | [D] SingleStepTests z80 v1 @ ebe1875d; [B] Zilog's PUSH, high byte then low | `softcard2_card` |
| DOS 3.3 disks | A catalog chain ended only on track 0 and sector 0; DOS tests the track alone | [B] *Beneath Apple DOS* ch. 4 | `disk_catalog_media` |
| DiskCopy 4.2 | An image whose tag sum counts the first twelve bytes was called damaged | Two readings of Apple's note, both met | `exchange_media` |
| 3.5" WOZ | A track shared by two map entries was marked changed on one side only | Read in the code | `disk35_flux_write` |
| ShrinkIt, AppleSingle | A resource fork was left out without a word | Read in the code | `disk_archive` |

The sequencer without the P6, against Apple's on the same track after `$C08D`: 130 streams of 160
are identical, 51 before. A write that follows a sense lays down the P6's flux at all 32 phases tried.

## Grades raised

- [A] Cursor blink of the 6845: films of real BBC Micros give 32 fields for light plus dark.
- [A] by report: unclaimed `$C800-$CFFE` floats (a real //e, MAME PR 16814); a Z80 RESET keeps its registers.
- [B] Squeezed threads in ShrinkIt; BinSCII's format, from its author's posts of 1989; the 68705P3's stack
  and clock; the SoftCard's RESET wiring; `$C060` on a //c Plus; the Eurapple's own crystal; the Mountain card's interrupts.
- Lowered: ST-Sound is an emulator, [D]; the SN76489N's taps are [F], the BBC Micro having the A part in MAME.
- The PAL line rate was counted again on the public copy of the captures (1 015 650 Hz). Their repository is gone from GitLab.

## The open points, corrected the same day

| Was open | Now | Source | Pinned by |
|---|---|---|---|
| //c Plus, the ROM's own 5.25" block write: the track did not decode | The IWM's asynchronous write: it times the nibbles and its handshake tells when the buffer is free | [B] IWM specification rev 19 pp. 7, 9; [C] apple2cp.rom `$CBE5-$CC7E` | `iicplus_rom_blockwrite` |
| Clock cards: a time set across the host's daylight-saving change moved by an hour | The chip's counters are in no zone. A session with a set clock has a new record; older ones load | [B] Dallas DS1215, NEC uPD1990AC p. 795 | `no_slot_clock` |
| The AY-3-8910's tones started low | They start high after a reset | [B] die netlist, lvd2 @ cf8d14db | `ay8913_voicing` |
| A Z80 RESET cleared every register | It clears PC, I, R, IM and the interrupt flags | [A] by report; [B] Zilog UM008011 | `z80_core` |
| A renamed ProDOS file kept the old name's lower-case bits | Cleared | [B] GS/OS Technical Note 8 | `prodos_disk_fs` |
| Parent directories kept their date | A write, a removal or a new directory dates each one above | [C] ProDOS 8 `XDOS.B` | `prodos_disk_fs` |

## Decided, not changed

- **CP/M disk with a misleading name**: refusing writes there would also make rightly named disks read-only, and
  no rightly named disk is read wrong.
- **AppleColor at 3.8 MHz in PAL**: the decoder must cancel the colour carrier at 3.58 MHz, so it
  cannot pass 3.8.

## Unknown

- The byte a //e reads at `$CFFF` with its internal ROM in: MAME gives the ROM's, two MMU drawings the slot's, followed since the [sixth round](bug-hunt-2026-12-30-round6.md).
- `BBR` / `BBS`: Sather's table is about plain branches; that these behave alike is inferred.
- What an IWM does with a cell cut by L7 falling in the middle of a byte. (At an underrun the last cell is
  whole: [B] US 4,742,448 col. 10, and a real Liron's /WRREQ, [sixth round](bug-hunt-2026-12-30-round6.md).)
- The No-Slot Clock's hundredths and the CFFA's saved settings, open here, were corrected in the [fourth round](bug-hunt-2026-12-30-round4.md).

## Not covered

Nothing was measured on a machine. Pages behind a lending library or a bot wall stayed closed; each
is marked in the code where it matters.
