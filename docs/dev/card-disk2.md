# Disk II card (`DiskIICard`)

Boot PROM, sequencer, soft switches, drive selection, RESET and DRIVES OFF, and
which of the two read paths runs.

Files: `src/DiskIICard.{h,cpp}`, `src/DiskIICard_Cycles.cpp`,
`src/DiskIICard_Sequencer.cpp`, `src/DiskIICard_Session.cpp`, `src/DiskIICard_Trace.cpp`,
`src/DiskIIBootRom.h`, `src/DiskIIBootRom13.h` · the surface under the head (flux, weak
bits, blank media, write framing): [storage-disk2-surface.md](storage-disk2-surface.md)

## Two read paths

| Path | Runs when | How |
|---|---|---|
| **Bit-level LSS** | explicitly loaded P6 dump, any mounted WOZ, or a 13-sector disk in either drive | sequencer stepped twice per CPU cycle |
| **Legacy 32-cycle gate** | none of these: a fresh install (packages carry no ROM) and the browser, on a `.dsk`/`.po`/`.nib` | `kCyclesPerNibble = 32`, `byteReady` toggles for BPL spins; 2–3× faster in stock boots |

**LSS.** A port of MAME `machine/wozfdc.cpp` and the flux-event subset of
`imagedev/floppy.cpp`, not verbatim: the write head follows ENABLE, every flush site
re-bases the burst, the revolution anchor moves, and with no P6 dump `ownSequencerStep`
replaces the table lookup. MAME `cycles` = 2× CPU clock. `lssSync(extra)` catches up from
`lssCycle` to `cyclesLimit = cpuCycleTotal*2 + extra`. PULSE comes from
`DiskImage::getNextTransition(track, lssCycle)` (event at `cellIdx*8 + 4`, cell centre).
Reads of `$C0EC` pass `extra=1` after `control()` (read-pipe latency). The P6 PROM
(341-0028-A) is indexed by MAME's address layout: state in bits 7/6/5/0 (scrambled),
`!PULSE` bit 4, Q7 bit 3, Q6 bit 2, QA bit 1. Pinned: `diskii_lss_smoke`,
`mame_lss_parity_smoke`.

**The IWM's asynchronous mode** (mode bit 1, which the //c+ ROM sets for its 5.25" drives;
`iwmHoldsNibble`, `DiskIICard_Cycles.cpp`). Read: a whole byte stays in the register until
it is read, then the register is 0 until the next; the P6 lets go of it some eight cycles
after it is whole. The byte is kept in the legacy gate's fields (`dataLatch`, `byteReady`,
`cycleAccum`), unused on this path and already in every state. Write (`iwmAsyncWriteStep`):
a byte buffer ahead of the shift register, the handshake at `$C0nC` (bit 7 empty, bit 6 no
underrun), and the write current off from the underrun to Q7's fall (`writeCurrentOn`). With
no disk turning the handshake is `$BF`: the //c's ROM waits for bit 6 to fall.

**An empty drive keeps its register; the sequencer is not frozen.** Every multi-disk game
polls `LDA $C08C,X / BPL -3` on a drive 2 with nothing in it. The legacy gate returns `$FF`
(`deviceSelectRead`). The LSS steps with no read pulse (`stepEmptyDrive`): a byte in progress
shifts on until bit 7 comes up and the register then holds, so the poll exits and the guest
reaches its own timeout (Ultima V's *Save Music Configuration*), while a register that does
not change is what Anti-M reads as "no disk in drive 2" (a random byte makes it wait for a
`$D5`). An empty spinning drive is caught up on every `advanceCycles`, like a loaded one:
otherwise its clock lags as long as the guest is quiet, and selecting the other drive runs
that gap through the flux walker under the state lock. A long catch-up (a state an older POM2
saved that way) skips whole periods of the sequencer's pulse-less loop, measured, and lands
on the same state for a few hundred cycles of work. Pinned: `diskii_empty_drive`, `diskii_write_window`.

## Boot PROM

`loadBootRom("roms/disk2.rom")`: 256-byte P5A, Apple 341-0027-A (CRC `ce7144f6`).
`loadLssRom("roms/diskii_p6.rom")`: the P6. Both are Apple's, so neither is embedded. Apple's
PROM finds its slot with `JSR $FF58 / TSX / LDA $0100,X`.

Without `disk2.rom` the card boots with **POM2's own PROM** (`DiskIIBootRom.h`,
`usingPom2BootRom()`), assembled per slot with `SlotRomAsm` from the boot protocol, not
Apple's bytes. It boots DOS 3.3 and ProDOS.

- Contract: the `$Cn01/03/05/07` signature, `$CnFF=$00`, the `$Cn5C` read entry (sector `$3D`
  into `($26)`, then INC `$27`/`$3D` while `$3D < ($0800)`, then `JMP $0801` with A = `$3D`,
  X = slot×16), `$2B` = slot×16.
- Being per-slot it reads `$C0nC` absolute, which frees X to decode 6-and-2 during the read
  (21 of the 32 cycles a nibble takes).
- **ProDOS's block 0 is the hard client.** It COPIES `$Cn63-$CnEA` into `$09F7` as its own
  sector reader, enters at `$63` with a nibble in A, the mode pushed and X = slot×16, rewrites
  the branch operands at `$66 $7C $82 $9D $A3 $A5`, writes `$AC` at `$D4`, appends its return
  at `$EB`, and reads back `$40` (the track last seen) to re-seek. So `$5C-$EA` sits on that
  grid, which `buildDiskIIBootRom()` verifies after assembling. The grid makes `$5C-$A5`
  resemble Apple's routine in shape (every operand ProDOS rewrites, and the zero page it
  reads, are fixed); the decode inside it is POM2's own.

Pinned: `diskii_pom2_boot_prom` (Apple's PROM as the control). 13-sector PROM:
[formats](storage-image-formats.md#13-sector-5-and-3-before-dos-33).

**Boot signature** ([B] ProDOS 8 Technical Note #20, "Mirrored Devices and SmartPort": the
block-device signature ProDOS checks at boot; not the 1979 Apple II Reference Manual, which
predates ProDOS). `$Cn00` starts with `$20 ?? $00 $03` at offsets 1/3/5 (JSR dispatch trio).

| `$Cn07` | Device |
|---|---|
| `$3C` | Disk II (and the HDV card, like AppleWin's) |
| `$00` | SmartPort |
| anything else | plain ProDOS block interface (the synthetic SmartPort stub reads `$01`) |

II+/unenhanced IIe autostart requires `$Cn07=$3C`; the Enhanced IIe checks only the first
three signature bytes. The scan runs from slot 7 down to slot 1, independently of the Drive
Rack's order. `bootFromSlot()` validates the JSR trio, so "Boot" on a non-bootable card warns
and falls back to `coldBoot`; `$Cn07=$3C` is NOT validated, which would reject a SmartPort
card.

## POM2's own sequencer (`ownSequencerStep`)

Called per LSS cycle in place of the table lookup while `lssTable_` is false: without the P6,
a 13-sector image, and every image while a WOZ is mounted in either drive
(`refreshMediaDerivedState`). It is a data separator, not a re-encoded table.

- **Read**: a pulse marks its cell as a 1 and re-times the cell clock (decision 4 LSS cycles
  later, a 0 every 8 after); bits shift in until bit 7; the finished byte is held (zeros
  ignored, the first 1 folded in at the next decision) for 8 CPU cycles, 16 after a sync byte:
  the windows `lss_window_probe` measured on Apple's P6.
- **Write**, on the same cell clock (which sensing resets, as it does the P6): the register
  takes the CPU's byte every cycle from its write until Q6 goes low, shifts once per cell
  otherwise, and the bit 7 it held at the decision point goes out 5 LSS cycles later as a
  write-line flip. **The load counts from the CPU's write, not from Q6 alone**: `STA $C0nD,X`
  reads the switch one cycle before it writes, so Q6 is high for five CPU cycles, longer than a
  cell; loading for all of them loses each byte's last bit in one write phase of four. Where in
  the cell the flip falls is not observable: a WOZ track keeps transitions per bit cell.
- Its counters are in the snapshot (`D2S1` v5, two bytes after the v4 write burst; older blobs
  start it fresh), because `session_snapshot` restores a WOZ mid-read and demands the same
  nibbles after.

Pinned: `diskii_own_sequencer` (same stream hash, hold windows and 12 M-cycle boot as Apple's
P6, the same flux from 32 RWTS-shaped write bursts, the same bit cells at every phase).

## Soft switches, drive select, RESET

`$C0E0-$C0EF`: phases, motor, drive_select, Q6L/Q6H, Q7L/Q7H.

**Drive switching** (`selectDrive(int)`) mirrors MAME `machine/wozfdc.cpp:264-291 @
mame0289`. With the motor active: flush the in-flight write on the old drive (MAME
`mon_w(true)`), clear the OLD drive's `revolutionStartLssCycle` to `kNeverRev`, remember its
angle (`rememberStoppedPosition`), anchor the NEW drive at `lssCycle - stoppedPosition[new]` so
it resumes where it stopped (MAME `mon_w(false)` after `bc9aec5a`). The per-drive
`revolutionStartLssCycle[2]` matches MAME `floppy_image_device::m_revolution_start_time`;
angular position = `(lssCycle - revolutionStartLssCycle[drive]) mod track_period`. Pinned:
`disk_drive2_smoke`, `mame_lss_parity_smoke`.

**Q6 and Q7 survive the drive being off.** The eight soft switches are an LS259 and the
sequencer ROM's A2/A3 ARE its `$C08C/$C08D` and `$C08E/$C08F` latches ([B] Sather pp. 9-11,
9-14; the 9334 C2's Q6/Q7, pins 11/12, on the P6's A2/A3 in Apple's drawing 050-0005-01). So
`lssStart` puts `loadMode`/`writeMode` in the address, a deliberate divergence from [D] MAME
`wozfdc.cpp:346-355 @ f34f0250`, which clears them: a Q7 set with the drive off would leave
Apple's P6 running read states with the write gate open (a periodic garbage pattern on the
disk), and POM2's own sequencer writing nothing.

**RESET forces every switch off, drive 1 included** ([B] Sather Table 9.1 note 1, p. 9-11; [D]
AppleWin `Disk.cpp:1797-1830 @ d3c98bae`, MAME `diskii_fdc_device::device_reset @ f34f0250`).
It splices the burst in flight before it clears it. Pinned: `diskii_write_window`.

## What DRIVES OFF clears: the sequencer's six flip-flops, nothing else

Read on page images: Apple's drawing 050-0005-01 rev 01 (4/78, the Apple II Documentation
Project's scan) and Sather's Fig. 9.8 with p. 9-13 (archive.org `utaii`).

- The 556's delay output (pin 9, MOTOR ON) is the common clear (pin 1) of the 74LS174 A3: the
  four sequencer-state flip-flops (to P6 A7, also WR DATA, A6, A5, A0) and the two that
  synchronise the read pulse (to A4, "no pulse" when clear).
- It also gates the sequencer clock (74LS132 A2 pin 2: no edge to the LS174 nor to the 74LS323
  data register) and switches the +5 V of the P6 and the LS174. So Sather's "DRIVES OFF forces
  the control flip-flops to clear" (item 2) is the sequencer state, and "forces the data
  register to hold its present state" (item 4) is the gated clock.
- The 9334's phase outputs go straight to the cable and its clear is RES only: DRIVES OFF does
  not touch the stepper magnets. [A] Measured with a logic analyser on a real card's drive
  connector, AppleWin issue #926 (2024-09-22/28), against the clear AppleWin
  `Disk.cpp:507-514 @ d3c98bae` does on `$C0E8`.

`clearSequencerFlipFlops` runs when the 556 times out (`stopSpindle`), at RESET (which clears
the 556) and at enable (`lssStart`): state 0, no pulse, WR DATA low, POM2's own sequencer's
counters at zero, Q6/Q7 as latched. MAME's `lss_start` keeps the state bits: a deliberate
divergence.

**One known divergence from the card is kept**: `lssStart` and `onReset` still zero the data
register, as MAME does, where the card holds it into the enable. Holding it passed every disk
test but moved the corpus's `deater-hectic` raster frames (the demo runs; its disk timing shifts
a few cycles), and recorded frames are not re-recorded without the owner: the decision is
VALIDATION-008's. Pinned: `diskii_drives_off`.

**Sense after the timeout.** [A] [A2M00003 measurements](https://github.com/AppleWin/AppleWin/issues/1433#issuecomment-3367337556),
[B] [controller schematic](https://mirrors.apple2.org.za/ftp.apple.asimov.net/documentation/hardware/schematics/disk_2_card_050-0005-01_schematic.pdf#page=2).
The byte path also keeps the last register value in `lssData` across motor timeout and media
changes. During sense, eight shifts fill it with `$FF` or `$00` in four bus cycles. After the
556 expires, even reads including `$C0nE` return the stored byte. The //c IWM uses its own
status register. Pinned: `diskii_drives_off`.

The legacy gate answers `$C0nE` with Q6 high as the second half of the write-protect sense, not 0
(DOS branches on that read; `diskii_write_integrity`). The motor countdown is shared by both gates, and a read-gate switch must
not zero or promote it (`diskii_motor_coast`).

## Several cards

Card keys that may sit in more than one slot (`SlotConfigurationCoordinator::isMultiInstance`,
also what the Slot Config panel asks); every other key is red-flagged as a duplicate:

- storage: `diskii`, `cffa`, `cffa3`, `smartport35`, `superdrive`, `liron`;
- sound (TRIBU uses two Mockingboards): `mockingboard`, `mockingboard_i`, `mockingboard_c`,
  `megaaudio` (its two Mockingboards, each a card of its own), `phasor`, `echoplus`.

Two Disk II cards load the same `disk2.rom` and `diskii_p6.rom`; each has 2 drives and its own
LSS state. There is no cached card list: `MainWindow::diskIICards()` queries the SlotBus live in
slot-ascending order, and `primaryDiskII()` is the lowest-slot one.

**Persistence**: `disk_path_slotN[_drive2]` / `disk_writeback_slotN`, spelled in one place
(`pom2::diskIIPathSettingKey`, `StorageCoordinator.h`). The primary also writes the legacy
unsuffixed keys for older builds. A profile switch rebuilds every card, so it captures
`StorageCoordinator::captureRebuildSnapshot(bus)` → `RebuildSnapshot` from the live cards before
tear-down.

**Write-back setting**: an absent key restores a WRITABLE drive (pinned `storage_coordinator`).
`disk_writeback[_slotN]` is re-applied by `StorageCoordinator::restoreMediaFromSettings` once the
whole topology exists (`plugDiskII` builds empty hardware) *and* carried through
`pom2::switchProfile`'s `RebuildSnapshot` (`restoreRebuildSnapshot`). Miss either and the guest
sees a write-protected disk (`isWriteProtected() == fileWriteProtected || hostReadOnly_ ||
!writeBackEnabled`): DOS 3.3 answers WRITE PROTECTED. A legacy `false` is migrated to the notch
(docs/dev/storage-notch.md § The notch: write-protect belongs to the disk; persisted media paths).

**IWM wiring** (desktop and headless session): only the slot-6 card calls
`card->setIWM(&controller->iwm())`. `Pom2Core` wires its own IWM when it has one (`impl_->plus`).

## Further reading

sbabcoc's ReplicApple2Plus keeps a 32-step log of a DOS 3.3 boot failure
(`DOS33-BOOT-INVESTIGATION.md`): every hypothesis tested against real hardware (Virtual ][
breakpoints on a real boot), dead ends recorded as "do not re-investigate". Its two root causes
were in the stepper: the head moved half the distance per phase change, and a remembered "current
phase" drifted away from the head (a magnet opposite the head moves nothing). POM2's stepper is
MAME's and has neither; the log is the model for the next disk hunt that resists.
