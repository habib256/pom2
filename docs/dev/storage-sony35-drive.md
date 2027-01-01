# Sony 3.5" mechanism (`Sony35Drive`, `SmartPortHub`)

How the Apple 3.5 (Sony) drive behaves under the IWM: disk angle, sense lines,
/ENBL preset, resets, write-back, and the //c+ drives.

Files: `src/Sony35Drive.{h,cpp}`, `src/SmartPortHub.{h,cpp}`,
`src/Disk35Controller_ImGui.{h,cpp}`. Related:
[IWM](storage-iwm.md), [track layout and format byte](storage-sony35-gcr.md),
[3.5" images](storage-disk35-image.md).

## Command bus and selection

`Sony35Drive` answers the IWM phase-as-command bus (MAME
`mac_floppy.cpp::seek_phase_w` + Apple //gs HW ref). The MIG drives
`m_35sel/m_intdrive/m_hdsel` (MAME `apple2e.cpp:743-784 @ mame0289
recalc_active_device`), modelled by `SmartPortHub`. `senseR()` returns the
active-low register file (`/INSERTED`, `/TRACK0`, `/READY`, `/MOTOR ON`, the EJECT
latch, …).

## The angle is the disk's

Where the head is on the turning track is `Sony35Drive::revolutionAnchor`, the CPU
cycle at which cell 0 was under the head. The bit-cell walker
(`IWMDevice::nextTransition`) and the write splice (`flushWrite` →
`Sony35Drive::writeFlux`) both read it. Each mechanism keeps its own (the //c
Plus's three, a Liron's two).

| Event | Anchor |
|---|---|
| MotorOn from off (spin-up) | the strobe's cycle, unless the disk still coasts from a disable ([D] MAME `floppy.cpp:809-839` @ mame0289 `mon_w` anchors there) |
| MotorOff, a reset, a medium change | dropped |
| Deselect | carried: the motor latch is preset off, the platter coasts ([F]) |
| Head step | carried |
| Step into another speed zone | re-based so the ANGLE is continuous. MAME's `set_rpm` (`:476-483`) changes only the period, so its angle jumps. [F] the speed change is instantaneous in POM2; settled by a tachometer capture across a zone boundary |

Trap: never re-anchor on a drive select. The //c Plus firmware deselects after
every block, so every READ would start at the index, and the interleave would have
no effect on speed ([timing](storage-sony35-gcr.md#timing-measured)).

A write window keeps the anchor it was aimed with (`writeAnchorTick_`, latched at
`writeStart` with the track and the side), so a MotorOff or a zone-crossing step
before the flush does not move the bits it already holds.

Snapshots: `revStart35_` is the SEED a drive with no anchor adopts (the attach
cycle); it travels in the IWM's snapshot, so a mechanism restored from a Sony
snapshot v1 without the anchor reads as it did. The anchor is an optional tail of
the **version-1** Sony snapshot, written only while a disk is in the drive and
turning, and never by a Liron with its bus responder on (the record 1.3.0 compares
byte for byte, `docs/session-format.md`). POM2 1.3.0 and older read and ignore it.
Do not raise the version: a version 2 made them refuse every session.

## Sense lines

**/TACH** uses the same disk angle, divided into 120 half-periods so the remainder
of a turn is spread across the pulses. [B] Apple 699-0452-A sheet 20 and 699-0321
sheet 21 give 60 pulses per turn. [A] The A2M2053 M2 log reports 48.9% duty on one
mechanism at track 0. [F] POM2 uses 50% in all zones; the phase relative to an
address mark is unknown. The
[zone tests](../audits/sources-research-2026-12-28/decisions.md#sony-800k-tachometer)
check spacing across revolution boundaries and phase after steps.

**/READY needs a medium AND the spindle.** [B] Apple 699-0452-A *800K Double-Sided
Drive ERS* (1986) § 3.2.4.12: "/READY is a zero when the head position is settled
on desired track, motor is at the desired speed, and a diskette is in the drive".
[C] The //c+ ROM agrees: its three waits (bank 1, `$E4C7` from `$E0C1`
(address-field search), `$E7C4` and the seek at `$EA7A`) follow `$E9C5`, which
strobes MotorOn whenever `/MOTORON` reads 1; it does not strobe MotorOff and then
poll register `$E`. Pinned by `smartport_35_smoke` (the gate) and `iicplus_boot35`
(a write-protected and a writable copy).

**Register `$9`, write protect.** 0 = write protected, confirmed at `$E997`. A
protected disk reaches the waits on a READ: the `$E974` gate skips register `$9`
for command 1 (`$E98E-$E992`) and refuses the other commands. MAME's register
(`!m_wpt`, `floppy.cpp:3288` @ mame0289) agrees with the ROM for a disk in the
drive but reads 1 for an EMPTY drive (`call_unload` leaves `m_wpt = 0`, `:735`),
where the ERS § 3.2.4.9 and the A2M2053 captures read 0; POM2 reads 0.

**Register 3 is the EJECT latch**, not MAME's disk change ([B] ERS 699-0452-A
§ 3.2.4.4, [A] a2m2053_controller): low but for 2 s at most after an eject strobe.

**Spin-up, spin-down and step settle take no time** ([F]): at speed on the MotorOn
strobe, stopped on MotorOff and on a disable. A stopped motor passes no flux ([D]
MAME `floppy.cpp:1177-1178` @ mame0289) and the IWM then shifts its noise, pinned
`sony35_iwm_read_path`. Settled by a /READY capture: [B] ERS 699-0452-A § 3.4.4
bounds the spin-up at 600 ms, § 2.3.3c a zone change at 152 ms.

## A disable presets the drive

`Sony35Drive::monW(true)` stops the motor and sets /DIRTN to zero. The IWM calls it
on every loss of the enable: its reset, the timer's end, timer-off disable, a drive
switch or release by the hub, the Liron or the SuperDrive card. A disabled drive
follows the address lines but takes no LSTRB (`seekPhaseW(..., enabled)`).

- [B] ERS 699-0452-A, page images: sheet 18 § 3.2.2 "When the /ENBL is high (drive
  disabled) ... the control latches are preset to their indicated state"; § 3.2.4.1
  "When /ENBL is high /DIRTN is set to zero"; sheet 19 § 3.2.4.3 "When /ENBL is
  high, /MOTORON is set to high"; sheet 16 § 3.1 "For any communication with the
  drive, the /ENBL line must be low".
- [C] The //c Plus ROM relies on it: mode `$0F` (timer off, bank 1 `$E4FB`); every
  call ends with `BIT $C0E8` (`$E4A7`, so /ENBL rises at once); the next reads
  /MOTORON and strobes MotorOn (`$E9C5-$EA02`) then waits 16 × `$EE2D`; MotorOff is
  strobed only by the eject routine (`$E8A8`). The 341-0438-A card does the same
  (MotorOn at card `$D582`, MotorOff only before EjectOn at `$ED15-$ED25`).
- [D] MAME's `mac_floppy_device::mon_w` (`floppy.cpp:3417-3420` @ mame0289) ignores
  /ENBL. Following it leaves a //c Plus drive turning for good after its first
  access (motor sound, Disk Inspector, /MOTORON, /READY, /TACH).

**The UniDisk 3.5's private mechanism opts out** (`setEnablePresets(false)`): [C]
`unidisk.bin` strobes MotorOn (`$E61C-$E623`, when /MOTORON reads 1) only from its
start-up with a disk in and before a transfer, so a preset could leave a downloaded
routine with a stopped motor; [F] how the board gates enable and motor. For the same
reason `UniDiskProcessor::control` turns the motor on before an EXECUTE when a disk
is in and it is stopped (the processor started on an empty bay and the disk came
later). [A] A real mechanism spins for about 0.5 s on its own at an insertion
(robertrico/a2m2053_controller @ 9eb1d0f7); [B] ERS 699-0452-A sheet 36 § 3.6, page
image: "for 2 seconds maximum". [F] Whether an EXECUTE after that finds it turning;
settled by that EXECUTE on the iron.

Pinned by `smartport_hub_warm_reset` and `unidisk_control`.

## Resets

The drive keeps its track and its eject latch through a reset ([B] the Apple drive
connector has no RESET line). The IWM's reset raises /ENBL, which stops the motor
and presets the step direction toward the center ([B] ERS 699-0452-A § 3.2.2,
§ 3.2.4.1): the direction latch does not survive F12. A cold boot initializes the
mechanism. `smartport_hub_warm_reset` distinguishes Ctrl-Reset, F12 and a power
cycle.

## The //c+ and its drives

The real //c+ firmware drives all of it: `iicplus_boot35` cold-boots the ROM with an
800K image in the internal bay and asserts that ProDOS reaches the text page, the
motor ran and the head left track 0.

Harness trap: plug a `DiskIICard` into slot 6 even with no 5.25" media.
`IIcClassProfile::ioReadIWM` falls through to that card whenever a 3.5" drive is not
selected, and an unclaimed slot answers with open bus: `$FF` on a bare `SlotBus`
with no floating-bus source (docs/dev/slot-bus.md § Slot bus, IRQ and NMI), and often enough
on a real floating bus. **Bit 5 of `$FF` reads as "drive enabled"** and sends the
firmware down a branch the real machine never takes.

The internal Sony and two external ones occupy S5D1, S5D2 and S2D1. The real ROM
selects the external 3.5" path with `STA $CE40` and the 5.25" path with
`STA $CE60`; this differs from MAME's `mig_w` levels. Sony motor commands are
latched by LSTRB, not by the IWM enable. Real-ROM ProDOS MLI OPEN/READ/CLOSE tests
verify each external Sony; a DOS 3.3 write/read verifies the 5.25" path. A third
Sony snapshot section is appended after the historical mouse section.

External mechanisms start disconnected: mounting attaches them, ejecting only
removes the medium. Connection settings persist separately and change in the Sony
panel once the affected disks are ejected, so that a ghost empty Sony never precedes
an intelligent UniDisk.

UI: `Disk35Controller_ImGui`, three Sony slots (internal = on-board //c+; external 1
and 2 = the daisy-chain), Mount/Eject, last error; its scanner picks up
`.po`/`.2mg`/`.woz` of the right size under `disks_3.5/`. Toggle `show_disk35_panel`.
CLI `--35-disk1/--35-disk2/--35-disk3`; settings `disk35_path_1/_2/_3` and
`disk35_connected_2/_3` for the external drives.

## Flux write-back

`writeFlux` splices flux into the cached cell buffer, then runs the GCR→blocks
decoder ([D] MAME `flopimg.cpp:2109 @ mame0289
extract_sectors_from_track_mac_gcr6`; the nibbliser is a port of `flopimg.cpp:1530
generate_nibbles_from_bitstream`). Recovered sectors that differ go through
`writeBlock`. The image reaches its file through the floppy autosave
(`takeWriteBack`, ~1 s after the drive goes quiet) and on eject or shutdown. Write
protect is honoured.

- A write of a whole turn or more, as every ROM FORMAT is, sets the track's cell
  count to the controller's bits per turn, and its later lap replaces the earlier
  (`iicplus_format35`). On a capture, a transition in the last half cell of the turn
  belongs to cell 0 (`disk35_flux_write`).
- **Gotcha**: cycle↔cell conversion rounds to nearest on the decode side, while the
  encoder floors `cycleForCell = i × period / n`. Without the nearest rounding an
  integer-truncated `2.024 → 2` pushes every transition one cell early and loses the
  first sector's address marker.
- **A clean image is not evidence of a dead write path.** ProDOS 8's boot-time write
  is idempotent, so `decodeAndCommit`'s "only write a block that differs" guard
  correctly commits nothing. `sectorsDecoded()` counts the sectors the decoder
  ACCEPTED out of the cells the head wrote, `sectorsCommitted()` the subset that
  changed a block. The test asserts the first on a writable medium and **zero** on a
  write-protected one (`writeFlux` returns early on `isWriteProtected()`).

`smartport_35_smoke` pins load and size guard, SENSE empty/in-slot, motor strobe, hub
recalc (devsel=1 + 35sel=true AND devsel=2 + intdrive=true), phase forwarding, marker
placement (12+12 on track 0), the order and format byte on every zone and side
(ProDOS 800K at 4:1 with $24, HFS at 2:1 with $22), the full
encode→flux→splice→decode→block-readback round trip and the write-protect
short-circuit.
