# Storage — applied 2026-12-10

What the pass after [storage_report.md](storage_report.md) changed and left. The
raised citations (28) are in the code comments.

## Behaviour changed

1. **WOZ INFO version > 3 loads** (`src/DiskImage.cpp`; only version 0 is
   refused). [B] WOZ 2.1 reference § INFO Chunk, raw HTML: "use >= when checking
   the INFO Version field. The INFO chunk will always be upgraded in a safe way
   for older consumers." Every INFO field is read with `>=`. [D] MAME
   as_dsk.cpp:337-339 @ mame0289 rejects anything above 3: do not follow.
   Pinned by `woz_load_smoke` (`testWozInfoVersionAboveThree`). The 3.5" WOZ
   loader (`Disk35Image.cpp`) has no upper bound either. No version-4 file exists.

2. **Sony /READY (sense reg $E) needs a medium AND the motor** (`src/Sony35Drive.cpp`).
   - [B] Apple 699-0452-A 800K Double-Sided Drive ERS (1986, OCR) § 3.2.4.12:
     "/READY is a zero when the head position is settled on desired track, motor
     is at the desired speed, and a diskette is in the drive". Table 1 puts
     /READY at SEL CA2 CA1 CA0 = 1110, this register.
   - [C] //c+ ROM (`roms/apple2cp.rom` bank 1, da65): its only /READY waits are
     `$E4C7` (BMI loop, no timeout), called from `$E7C4` and from the seek at
     `$EA7A`. Both come after `$E9C5`, which reads /MOTORON (reg 2) and strobes
     MotorOn (reg 2, CA2 = 0) when it reads 1. A "MotorOff then wait on /READY"
     sequence is not in the ROM: `$E89C`'s MotorOff + Eject is followed by a
     disk-present poll. docs/dev/storage-sony35-drive.md § Sony 3.5" mechanism (`Sony35Drive`, `SmartPortHub`)
     adds a third caller, `$E0C1` (address-field search).
   - Pinned by `smartport_35_smoke` (`testSony35MotorStrobe`); `iicplus_boot35`
     boots a write-protected and a writable copy.
   - Spin-up (≤ 600 ms, ERS § 3.4.4) and step settle (§ 3.4.3.3) take no time:
     [F], settled by a /READY capture.

DIX is untouched by both: it runs on the //e `smartport35` HLE card and the //c
PAL bus responder, not on a Sony mechanism.

## Corrections to the report

- ProDOS subdirectory header template: the report's "offset 0x4004" is wrong, it
  sits at image offset 0x3FF8 of `ProDOS_2_4_3.po`.
- DOS 3.3 INIT bytes: verified in the System Master at image offset 0x1D96.
- //c IWM reset: [B] [Apple 050-0093-A sheet 3](https://downloads.reactivemicro.com/Apple%20II%20Items/Hardware/IIc/Technical/Apple-IIc-Schematic-Page-3.jpg)
  connects RESET* to UD2 pin 23.
- 050-0007-H (Disk II analog board) is the report's page-image reading, not
  re-read; the 8255A mode-2 latch overwrite is recalled, not re-read ([F]).

## Not changed: the owner's decision

- **SmartPortBusDevice answering $11 BADUNIT for a vanished unit.** The Liron
  firmware would report $06 BUSERR after a failed exchange, or possibly re-boot
  via $CDED; $28 only for a unit past the count. Current state: TODO.md,
  "SmartPort: the bus responder's `$11`".
- **DAN ][: queuing a second reply behind an unread one.** The real card would
  stall or overwrite the 8255 latch. POM2's drop is a safe stand-in; modelling
  the stall changes guest-visible behaviour.

## Not changed: needs a real-hardware measurement

- Sony /READY spin-up and step-settle times: a /READY capture on an Apple 3.5 Drive.
- Sony zone-change settle: a tach capture across a zone boundary.
- //c+ MIG IWMRES* level during keyboard reset, before the ROM writes $CC40.
- The //c IWM SENSE sample on the exact drive-disable cycle and the enabled
  empty-drive level. [Settled idle and discrete Disk II results](../bug-hunt-2026-12-20.md#hardware-follow-up).
- Liron `JMP $FABA` on an original ][: a Liron boot with no disk on the ][ profile.
- UniDisk keeps its number across Ctrl-Reset: real //e + Liron + two UniDisks.
- ProDOS volume-header access byte ($C3 vs $E3): a disk fresh from Apple's
  System Utilities.
