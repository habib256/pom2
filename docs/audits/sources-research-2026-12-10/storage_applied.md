# Storage — applied 2026-12-10

## Behaviour changes (2)

1. **WOZ INFO version > 3 loads** — `src/DiskImage.cpp:1108` (the check that
   used to be `infoVersion < 1 || infoVersion > 3` is now `infoVersion < 1`).
   [B] WOZ 2.1 reference § INFO Chunk, re-read in the raw HTML
   (`downloads/storage/woz/woz2.html`): "use >= when checking the INFO Version
   field. The INFO chunk will always be upgraded in a safe way for older
   consumers." Every INFO field was already read with `>=`, so a v4+ INFO
   loads with its v3 fields. Version 0 is still refused. [D] MAME
   as_dsk.cpp:337-339 @ mame0289 rejects anything above 3: do not follow.
   Pinned by `woz_load_smoke` (new `testWozInfoVersionAboveThree`: versions 4
   and 9 load and their v2 boot_sector_format is read; version 0 is refused).
   PASS. The 3.5" WOZ loader (`Disk35Image.cpp`) never had an upper bound.
   No DIX/French Touch effect: no version-4 file exists.

2. **Sony /READY (sense reg $E) needs a medium AND the motor** —
   `src/Sony35Drive.cpp:1111` (`return !(image_ && image_->isLoaded() && motorOn_);`).
   - [B] Apple 699-0452-A 800K Double-Sided Drive ERS (1986), re-read in its
     OCR text (`downloads/storage/ers800k/ers86.txt`). § 3.2.4.12: "/READY is
     a zero when the head position is settled on desired track, motor is at
     the desired speed, and a diskette is in the drive". Table 1 puts /READY
     at SEL CA2 CA1 CA0 = 1110, which is this register.
   - [C] I traced the //c+ ROM myself (`roms/apple2cp.rom` bank 1, da65).
     Its only /READY waits are `$E4C7` (BMI loop, no timeout), called from
     `$E7C4` and from the seek at `$EA7A`. Both come after `$E9C5`, which
     reads /MOTORON (reg 2) and strobes MotorOn (reg 2, CA2 = 0) when it
     reads 1. Bug hunt #9 read this as "strobes MotorOff then waits". That
     sequence is not in the ROM: `$E89C`'s MotorOff + Eject is followed by a
     disk-present poll, not by a /READY wait.
   - Proof that the //c+ still boots: `iicplus_boot35` passes and boots both
     the write-protected copy and the writable one.
   - Pinned by `smartport_35_smoke`: `testSony35MotorStrobe` checks
     not-ready with the motor off, ready after MotorOn, and not-ready again
     after MotorOff.
   - Spin-up (≤ 600 ms, ERS § 3.4.4) and step settle (§ 3.4.3.3) still take
     no time. That stays [F], settled by a /READY capture.
   - DEV.md § "/READY needs a medium AND the spindle" was rewritten (it was
     "/READY does not wait for the spindle"), and so was the spin-up
     sentence near "Each mechanism keeps its own". The comment in
     `tests/iicplus_boot35_test.cpp` was corrected too.
   - No DIX effect: DIX runs on the //e `smartport35` HLE card and the //c
     PAL bus responder, not on a Sony mechanism.
   - **The coordinator should add a CHANGELOG line for this one**: it
     reverses part of the 2026-09-08 bug hunt #9 entry.

## Citation / comment changes (28)

| file:line (now) | was → now | note |
|---|---|---|
| src/LironCard.h:33 | stale [F] → [C] + narrowed [F] | $FABA on the old Monitor is XJSR's `JSR PCADJ2`, an instruction boundary. Verified in roms/apple2o.rom: `$FAB9 18 20 54 F9`. |
| DEV.md Liron table row | same fix | |
| src/DiskImage.cpp:1108 | [D] → [B] | INFO version (behaviour change 1) |
| src/DiskImage.cpp:973 | [B] + quote | the CRC "is not necessary to process the file": why a mismatch mounts read-only |
| src/DiskImage.cpp:1289 | [D] → [B] + [D] | FLUX wins over TMAP, quoted from the spec |
| src/DiskImage.cpp:1047 | stale comment fixed | optimal_bit_timing: it said "log", but nothing is logged; the range is [8, 64] |
| src/Sony35Drive.cpp:1111 | rewritten [B][C][F] | /READY (behaviour change 2) |
| src/Sony35Drive.cpp:45-48 | stale table fixed | "tachometer (unmodelled → 1)" → 60 pulses a turn; /READY row |
| src/Sony35Drive.cpp:81 | [D] → [B] | kRpm 394/429/472/525/590, ERS § 2.16 |
| src/Sony35Drive.cpp:1095 | [D] → [B] | tach 60 pulses per turn: ERS § 3.2.4.11 and Inside Macintosh 1985 p. 27 |
| src/Sony35Drive.cpp:407 | [F] → [B] bound + [F] | zone change ≤ 152 ms (ERS § 2.3.3c, § 3.4.3.3) |
| src/Sony35Gcr.h:47 | [D] → [B] + [D] | 12/11/10/9/8 zones (ERS format table, SWIM ref) |
| src/Sony35Gcr.h:170 | [D] → [B] + [D] | block order by cylinder (ERS format section, quoted) |
| src/SmartPortCard.cpp:187 | [F] → [B] ×2 | no RESET pin: IIc TRM Tables 11-33/34 (OCR re-read) and liron.sch J6 |
| src/SmartPortCard.cpp:497 | + [B] | Init $05 "on system startup or forced cold reset" (IIc TRM p. 230, OCR re-read) |
| src/LironCard.cpp:326 | [F] → [B] + [C] + inferred [F] | $C9E5 bus reset re-read in disasm.asm |
| src/DiskIICard.cpp:635 | [F] → [B] + narrower [F] | IWM spec p. 7/8 and IIc TRM Table 11-14: /RESET clears state and mode. [B] 2026-12-20 follow-up, [Apple 050-0093-A sheet 3](https://downloads.reactivemicro.com/Apple%20II%20Items/Hardware/IIc/Technical/Apple-IIc-Schematic-Page-3.jpg) connects RESET* to UD2 pin 23. |
| src/DiskIICard.h:600, :609 | [D] → [B] + [D] | mode register 0 after /RESET (IWM spec p. 8, OCR) |
| src/DiskIICard.h:1173 | + [B] | status register bits 7/5/0-4 (IWM spec p. 9, OCR) |
| src/IWMDevice.h:58 | + [B] | Q3 only for synchronous-mode writes (IWM spec p. 4, p. 11 note 7) |
| src/DiskIICard.cpp:2013 | + [B] (research's page-image reading) + narrowed [F] | 050-0007-H: WPROT/RDDATA float with the drive off. Not re-read: the TIF was deleted. |
| src/ProDOSDiskFs.cpp:~650 | [F] → [B] | Pascal area contiguous (TN #25, re-read via pdftotext p. 674-675) |
| src/ProDOSDiskFs.cpp:71-83 | [F] → [C] + [F] | subdirectory header access $C3 from 2.0.3 CREATE (XDOS.B cmvpass / XDOS.F:629, re-read). The report's "offset 0x4004" is wrong: the template sits at image offset 0x3FF8 of ProDOS_2_4_3.po (verified). The volume header stays [F]. |
| src/BlockVolumeMap.cpp:222 | [F] → [B] | TN #25 |
| src/ProDOSVolume.cpp:685 | [F] → [C] | boot blocks $08E3-$08FC, re-disassembled with da65: a $0000 entry → JMP $2000 |
| src/DiskBuilder.cpp:349 | [F] → [C] | DOS 3.3 INIT bytes verified in the System Master (image offset 0x1D96); VTOC byte $00 = $04 |
| src/Dan2Card.cpp:193 | [F] → [C] + narrowed [F] | the firmware's IBF/OBF handshake (re-read a2a.ino :133-151, :741-744) |
| src/SmartPortBusDevice.h:106 | [F] kept + [C] lead | Liron $CCCF $28 / $CD5C $06, re-read in disasm.asm |

DEV.md also changed: the ProDOS bullets (header access; Pascal area /
extended are now followed — the old "(a Pascal area, say) refuses all writes"
was stale) and the two Sony /READY passages.

## Items NOT changed

### Needs the owner's decision
- **SmartPortBusDevice: answering $11 BADUNIT for a vanished unit.** The
  Liron firmware would report $06 BUSERR after a failed exchange, or
  possibly re-boot via $CDED. It reports $28 only for a unit past the count.
  Proposed change: answer nothing, or have the HLE return $06. This needs a
  step-through of $CA67 with a silent unit first.
- **DAN ][: queuing a second reply behind an unread one.** The real card
  would stall or overwrite the 8255 latch. POM2's drop is a safe stand-in;
  modelling the stall changes guest-visible behaviour.
- **ProDOS Pascal area:** TN #25 implies the area ends at TOTAL_BLOCKS-1.
  A check could be added to `ProDOSDiskFs::fileBlocks`. Not added: it would
  refuse volumes that today pass `verify`.

### Needs a real-hardware measurement
- Sony /READY spin-up and step-settle times. A /READY capture on an Apple
  3.5 Drive.
- Sony zone-change settle. A tach capture across a zone boundary.
- //c+ MIG IWMRES* level during keyboard reset, before the ROM writes $CC40.
- The //c IWM SENSE sample on the exact drive-disable cycle and the
  enabled empty-drive level. [Settled idle and discrete Disk II results](../bug-hunt-2026-12-20.md#hardware-follow-up).
- Liron `JMP $FABA` on an original ][. A Liron boot with no disk on the ][
  profile.
- UniDisk keeps its number across Ctrl-Reset. Real //e + Liron + two
  UniDisks.
- ProDOS volume-header access byte ($C3 vs $E3). A disk fresh from Apple's
  System Utilities.

### Confidence too low / not re-read
- 050-0007-H (Disk II analog board): cited as the research's page-image
  reading. The TIF was deleted and I did not re-fetch it.
- The 8255A mode-2 latch overwrite: recalled, not re-read (the [F] says so).

### Outside my files
- None needed.
- CHANGELOG.md: an entry for both behaviour changes (coordinator).
- `tools/check_file_sizes.sh` once showed `src/Scc8530Device.cpp` at 824920
  lines (another agent's file, probably mid-write) and ImageWriter.cpp over
  budget. A later run was clean.

## Headers touched (comments only, wide rebuild)
DiskIICard.h, IWMDevice.h, SmartPortBusDevice.h, Sony35Gcr.h, LironCard.h.

## Tests run
- woz_load_smoke: PASS (new case printed OK).
- iicplus_boot35 with the /READY gate: PASS (both the protected and the
  writable boot, and the rotation case).
- First full run after the behaviour changes, 17 tests: smartport_35_smoke,
  iicplus_boot35, iic_plus_boot_write, iic_mig_hub_sync,
  sony_seek_direction, sony35_iwm_read_path, sony35_write_head,
  disk35_flux_write, liron_boot35, iic_external_smartport,
  session_writable_media, iwm_mig_snapshot, iwm_stale_sony,
  smartport_hub_warm_reset, disk35_eject_pending, iwm_underrun_diagnostic,
  woz_load_smoke — 17/17 PASS.
- Re-run after the final comment-only edits (rebuild rc=0): the same 17 tests, 17/17 PASS.

## Guards
- check_file_sizes: clean after shortening comments. DiskImage.cpp is 3187
  lines against a ceiling of 3188; ProDOSVolume.cpp is 2186 against 2188.
  On the way, the stale "log so abnormal images are visible" sentence was
  removed.
- check_includes: clean.
- check_doc_refs: passed (0 errors).
