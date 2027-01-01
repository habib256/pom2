# //c IWM and the slot-6 Disk II: who owns the drive

On a //c-class machine, which controller answers `$C0E0-$C0EF`, and how do the phase latch, drive selection and the rear SmartPort interact with the 5.25" drives?

Files: `src/MemoryProfile_IIcClass.cpp` (`ioReadIWM` / `ioWriteIWM`), `src/DiskIICard.h/.cpp`, `src/IWMDevice.h/.cpp`, `src/SmartPortHub.h/.cpp`, `src/SmartPortBusDevice.h/.cpp`, `src/SlotCardFactory.cpp`

See also [card-disk2.md](card-disk2.md), [storage-smartport-iic.md](storage-smartport-iic.md).

## One controller per drive

- `$C0E0-$C0EF` is mirrored into the on-board IWM **only on the //c+** (`isPlus_`), and that gate is load-bearing. A 32 KB
  plain //c routes the same switches to `IIcExternalSmartPort`'s own register tracker
  (docs/dev/storage-iic-external-port.md § The //c and //c+ external 3.5" port (`IIcExternalSmartPort`)), never to the `IWMDevice`.
- MAME wires `A2BUS_IWM` at sl6 for 32 KB //c-class machines as *the* controller, replacing the Disk II. POM2 does not:
  `iwmAuthoritative` leaves the slot-6 `DiskIICard` (the MAME-parity LSS) answering for 5.25" media.
- **Trap**: on a plain //c the mirror would give no data path, yet still run the IWM's own phase/motor handling. Two
  controllers stepping one drive drift the head, and DOS 3.3 RWTS loops in seek/retry (`$B948-$B956`, head
  oscillating between the target track and 0). The symptom can surface elsewhere (Print Shop on a //c printing nothing).

Pinned by `iic_diskii_no_iwm_conflict`: a plain //c must not claim, or even tick, the IWM; a //c+ must still route to it.

## IWM hooks on the Disk II card (`DiskIICard::setIwmHost`)

Three hooks exist only because //c-class machines put an IWM behind the same soft switches: `$C0nE` returning
`wpt | iwmMode`, the `$C0nF` mode latch, and the `$C0nC` write-handshake read. A real Disk II controller has no mode
register (nor has MAME's `wozfdc`), so on a ][+ or //e a `STA $C08F,X` would latch guest data and the next `$C0nE` read
hand it back. `setIwmHost(bool)` gates all three.

- `SlotCardFactory.cpp` sets it from `profileConfig(request.profile).noPhysicalSlots` (the //c and //c+ are exactly the
  IWM-host class); the SDK's `Core::attachDiskII` (`Pom2Core.cpp`) narrows it too.
- **It defaults to true**, so a hand-built card in a test keeps the hooks; `iicplus_boot35` relies on that.

## Drive selection, phases and the write interlock

- **Motor-on starts the sequencer if the drive EXISTS, media or not.** The //c firmware talks to the rear port as DRIVE 2
  of the IWM and leaves drive 2 selected, and ProDOS's Disk II driver turns the motor on BEFORE it re-selects drive 1
  (`$D05F`, then `$D065`). So `DiskIICard::control` runs `lssStart()` on that motor-on, as MAME does (`wozfdc.cpp` case
  0x9, `if(floppy) lss_start();`, `floppy` being the drive device). Gated on media, drive 1 keeps a stale sequencer state
  and ProDOS answers $28 NO DEVICE CONNECTED. Pinned by `iic_diskii_after_smartport`: real //c firmware, ProDOS 2.4.3 +
  BASIC.SYSTEM, drive 2 empty, the copied file compared byte for byte, and a check that ProDOS lists slot 5 at all
  (without it the copy fails with PATH NOT FOUND and proves nothing).
- **The `$C0nC` read in write mode runs `lssSync(1)`** like every other even offset (`wozfdc.cpp:204-215` @ f34f0250,
  `lss_sync(1)` at 212).
- **Phase-1 write interlock**: `writingInhibited()` is MAME's `floppy_image_device::writing_disabled`,
  `m_wpt || (m_phases & 2)` (`floppy.cpp:1202-1207` @ f34f0250, the same lines at mame0289). A drive whose phase-1 coil is
  energised cannot write, which is how the //c's firmware parks a head safely.
- **An enabled drive acts on the live phase latch.** On Apple's schematics (050-0005-01, 050-0007-H, page images) the latch
  goes straight to both drives' coil drivers, and the enable switches the coils' +12 V. A phase toggled with the motor off
  moves nothing then, but counts as soon as the drive is enabled or selected: `driveSeesPhases()` hands the latch to
  `seekPhaseW`. A phase already on pulls the head to its well, unless the head is there or two phases away.
  - `drivePhases_` is what each drive last saw; `writingInhibited()` and `senseWriteProtect()` read it, because phase 1 is
    the write-protect switch's return. A load takes the enabled drive's from the latch.
  - Deliberately unlike MAME's `wozfdc`, which forwards a phase only on the phase's own access; its IWM does as POM2
    (`iwm.cpp:114`, `applefdintf.cpp:96-100` @ mame0289). Not one of the `setIwmHost` hooks.
  - Why it matters: the //c+ ROM's slot-6 block driver drops the four phases with the other drive selected (bank 1
    `$EAAD`), then selects drive 1 and reads the sense at `$F485`; without this it sees phases 1+3 left over from its
    drive-type probe and answers STATUS `$2B` on a writable disk.
  - Pinned by `diskii_drives_off` (part E), `diskii_empty_drive`, and `pom2_core_api` (`testIIcPlus`).
- **A step cancelled by its opposing magnet**, the one deliberate divergence from MAME's `seek_phase_w`, which moves the
  head the instant a pattern is energised. `seekPhaseW` remembers the last move (`lastStep_`); when 0x5 or 0xA (opposing
  magnets), or 0x0 (every magnet released), arrives on the same drive less than `kStepperResponseCycles` (256 CPU cycles,
  a quarter of a millisecond) later, the rotor never left: the head goes back and the click is never sent (the sound is
  emitted when the next pattern confirms the step).
  - The //c's SmartPort firmware needs it: its addressing routine (`$CA80`) raises PH1, then PH3 four cycles later, and
    with drive 1 still coasting that would walk the internal head two quarter-tracks every call. Real seeks never energise
    opposing magnets.
  - Whether iron agrees is the one open question (`docs/backlog/validation.md` § VALIDATION-001).
  - Pinned in `diskii_motor_coast`.
- **The //c's port claims only with drive 2 selected** (`IIcExternalSmartPort::addressed`, the rear connector being the
  drive-2 enable), so a 5.25" program on drive 1 that energises PH1+PH3 keeps its reads.

## The hub releases a deselected 3.5" drive

MAME's `recalc_active_device` ends with an unconditional `set_floppy(...)`, nullptr included; POM2 splits the two form
factors across `setFloppy` / `setSony35`. So `SmartPortHub::recalcActiveDevice` calls `IWMDevice::releaseSony35()` when the
MIG routes away from a Sony: it flushes the burst in flight to the drive it belongs to, then detaches, leaving `disk_`
(DiskIICard's) alone. Pinned by `iwm_stale_sony`: the same burst changes 1 513 cells of a selected drive and none of a
deselected one.

## A media change does not interrupt the SmartPort bus

Shared by the //c port and LironCard.

- `SmartPortBusDevice::mediaChanged` refuses only a WRITE whose data packet arrives after its unit changed medium (an
  error reply, never silence). Everything else is served against the units as they are, and a drive whose disk left
  answers "offline".
- **Trap**: aborting the transaction would hang the firmware's receive loop (`$CA02: LDA $C08C,X / BPL`), which waits for a
  bit-7 byte before it counts its timeout.
- `readDataRegister` gives the host $FF, an idle bus, when no reply exists at all, so a deliberate no-reply path (an
  unexpected packet) ends in the firmware's own receive timeout. A frame with a bad checksum, end mark or odd count is not
  even acknowledged, so the SENDER's timeout fires and it sends the packet again.
- The port stays live while a transaction is in flight even after the last disk leaves.

Pinned by `iic_diskii_after_smartport` (a mount in the other bay mid-WRITE, an eject of the bay being written) and
`smartport_bus_device`.
