# The 5.25" surface under the head: flux, angle, weak bits, writes

What the Disk II head reads and writes on each kind of image: cells and flux events, the
platter's angle, blank media, noise, and how a write burst lands.

Files: `src/DiskImage.{h,cpp}`, `src/DiskImageWozFlux.cpp`, `src/DiskIICard_Cycles.cpp`,
`src/DiskIICard_Sequencer.cpp`, `src/DisketteFile.h` · card and read paths:
[card-disk2.md](card-disk2.md) · WOZ tracks: [storage-woz.md](storage-woz.md)

## Cells from nibbles

`DiskImage::bitAt(track, idx)` lazily walks the nibble buffer: 8 cells per non-FF byte, plus 2
trailing zero cells per `$FF` inside a run of at least `kSyncMinRun = 5` consecutive `$FF`. The
padding lets the LSS lose alignment in sync gaps and resync on the next prologue. The threshold
avoids the naturally occurring 2-byte in-field `$FF` pairs (4-and-4 address checksum when
`vol ^ track ^ sector == $FF`, or 6-and-2 data XOR producing disk `$FF` from source
`$FF $00 $FF`). A `.nib` pads only the `$FF`s of a run that ends on `$D5`, as MAME's
`a2_nib_format` does (`computeNibSyncWidths`, STORAGE-010). The cache invalidates on
`writeNibbleAt`, which refuses a WOZ: its surface is the bit stream, and `expandTrackBits` will
not rebuild `bitStream[qt]` for one (`woz_nibble_write`).

## Flux events and the revolution anchor

`fluxEvents(track)` + `trackPeriod(track)`: one event per "1" cell at LSS cycle
`cellIdx*8 + 4`. `getNextTransition` follows [D] MAME `floppy_image_device::get_next_transition`
and wraps across revolutions. `writeFlux(track, start, end, count, transitions)` splices a window
back into the nibble buffer. **Unlike MAME, the anchor moves**, because MAME's period is a constant
`m_rev_time` and POM2's is per track.

**Rolled forward before every reduction.** `find_position` is `(t − anchor) mod period`, and a
non-WOZ period is the track's PADDED cell count (2 cells per sync `$FF`), so every write that lays
a sync run down changes it. An anchor set once at motor-on drifts by revolutions × ΔP, enough to
break a DOS 3.3 INIT. `lssSync` advances `revolutionStartLssCycle` by whole periods so `t − anchor`
stays inside one revolution; the flushes and `control()` case `$E` read the corrected value.
Companion rule in `writeFlux`: a burst re-armed within 8 nibble-times of the last one (`resumes`)
is the same pass of the head (DOS drops Q7 for ~50 CPU cycles between address and data fields) and
carries the nibble cursor forward instead of re-deriving the angle from a cell-width map the
previous burst just rewrote. Pinned: `diskii_format_smoke`, `disk_writeflux_framing`.

**Re-based on every head step.** A disk turns as one piece, so a head that moves keeps its FRACTION
of the turn, not its offset in cycles: between WOZ tracks of 50,000 and 52,000 cells that is 3.5 %
of a revolution, some 220 nibbles. `DiskIICard::carryAngleAcrossStep` scales the position by
`new period / old period` at each quarter-track step, the formula [B] the WOZ 2.1 reference gives
under "Cross-Track Synchronization", with its stand-in of 51,200 cells for an empty quarter-track
so the angle survives a TMAP `$FF` on the way.

- Rounded to nearest: a seek is up to 160 steps, and a floor would walk the platter back half a
  cycle each.
- With the spindle stopped the remembered position is scaled instead. No extra state in snapshots.
- Tracks of one length are left alone, as on a sector image as loaded; after guest writes its
  padded periods drift by a few cells and the carry applies, by ratios within 0.1 % of 1. That can
  move a DOS SAVE's rotational waits by a revolution: a test must wait for the save before it
  flushes (`diskii_unformatted_disk`), or the whole-track rule refuses the half-written sector.
- Limit: in the first revolution after power-on the anchor would have to go negative (`-1` is
  "never spun"), so the step leaves it alone.
- Pinned by `diskii_track_reach_weak` case 3. Not done for the 3.5" drive.

## The head's reach

POM2 caps the stepper at `kQuarterTrackMax = kQuarterTracks - 1`: quarter-track 159, track 39.75. A
Disk II may stop sooner: at track 34 its head is "almost to its limit" ([B] Apple, *Disk ][
Technical Procedures*, 1982, p. 3.13), while the SA400 manual of May 1981 (39028-0, p. 34) checks
that the cam still clears its stop at track 39. [F] Which cam a given Disk II has. The cap is not
the image's 35 tracks either, so every TMAP slot `loadWozBytes` fills is reachable; past a 35-track
`.dsk`'s data the expander yields an empty stream and the position reads as amplifier noise. Pinned:
`diskii_track_reach_weak`.

**Off-track positions on non-WOZ images** serve the whole track under the head,
`DiskImage::wholeTrackOf`: 4k..4k+2 are track k and 4k+3 is track k+1, AppleWin's `PhaseToTrack`
(`ceil(phase) >> 1` on half-track phases; MAME leaves them empty). Rounding 4k+3 down would put
fields naming k+1 into track k's buffer. A write midway between two tracks of such an image is
dropped and both keep their data; on the drive it changes about 73 % of the width of each ([B]
Shugart ES 30172-0, the head's track and erase widths; derivation at `DiskImage::betweenTracks`).

## Noise: blank tracks and weak bits

**Weak bits are a 30 % draw, placed as the WOZ reference says.** [B] WOZ 2.1 reference, "Freaking
Out Like a MC3470": while the head's 4-cell window is all zeros, the read channel outputs a random
bit, *"roughly 30%"* of them 1 (`kWeakOnes`).

- A run of 4 zeros (20 µs between transitions) is already weak: `kWeakGapLss = 36` LSS cycles, to
  tolerate drift. An ordinary GCR surface never reaches it (24 LSS cycles at the standard 4 µs
  cell), so normal tracks stay byte-repeatable.
- The fake bits fall on the cell grid from the 3rd zero (12 µs, `kWeakFirstLss`) to the
  second-to-last zero before the next transition, one candidate a cell, re-drawn per revolution,
  **off the platter's drift**.
- Placement measured on the woz-a-day corpus (2026-11-24), each title under several hash salts (a
  test-only build): drifted with the surface, Fighter Command's loader hung; jittered ±1.5 µs around
  the cell, Vortex failed under 2 salts of 6 (a fake bit too near a real one broke an ordinary
  sector); on the grid and undrifted, the 107 most weak-bit-heavy titles and Vortex booted under
  every salt.
- [D] MAME @ `mame0289` waits 16 µs (`m_amplifier_freakout_time`) and puts its candidates in the
  middle of 4 µs intervals from there (18 µs, 22 µs…), at 50 % (`floppy.cpp:1180-1200`). **Do not
  align on it**: a 4-zero run then has one candidate half a cell before the real pulse and always
  frames the same way. *Decimal and Percent Word Problems* looks for `BF DA EF AF` behind such runs
  and needs a turn that frames them differently: it boots in AppleWin, which follows the reference
  (`Disk.cpp` `DataLatchReadWriteWOZ` @ 6e6df2cb), not in MAME, nor in POM2 with MAME's placement.
- [B] The MC3470 data sheet shows a fixed-gain amplifier, no AGC, so the usual "the amplifier hunts"
  story is not supported by the chip. [A] No measurement found, and no known protection counts the
  ones.
- Deterministic in (revolution, zone, interval), so a rewind re-reads the same surface. The
  revolution term is `base / period`, not `fullRevs`, because `lssSync` re-bases the anchor every
  revolution and pins `fullRevs` at 0.

Pinned: `diskii_lss_smoke` (repeatable normal tracks, weak-zone angles), `diskii_track_reach_weak`
(the train).

**A surface with no flux must still make noise.** A track with no events at all (a TMAP `$FF`, a
35-track image seeked past 34, the gap between half-tracks) returns `kFluxNever`; without a stand-in
PULSE never fires and `LDA $C08C,X / BPL` spins for ever. MAME's read amplifier picks up noise off
unwritten oxide. The substitution is in the **controller**, not the image: `DiskIICard::lssSync`
takes `DiskImage::blankTrackPulse` when the next transition is `kFluxNever`, in **read mode only**
(Q6 low):

- a write must not be fed invented transitions;
- with Q6 high the guest is sensing write-protect, and noise there makes a writable blank disk read
  as protected.

It draws the same 30 % on the same 4 µs grid ([B] WOZ 2.1, same section: the random buffer "should
also be used for empty tracks"). The sequencer frames those pulses itself, so the register is seen
shifting and a byte takes about 41 µs; a byte-level stand-in with bit 7 never clear makes RWTS give up
early (a wait loop over an unformatted track never waits). The **legacy gate** works in whole bytes: `legacyAdvance` serves `legacyNoiseNibble()`, the
same hash-of-the-clock shape for the same rewind-determinism reason, wherever the slot is `$00`; the bare `$00` would leave
`LDA $C08C,X / BPL` waiting for ever instead of reaching I/O ERROR.
Pinned: `diskii_lss_smoke`.

## Unformatted diskettes

**A zero-filled `.dsk` is not an unformatted disk.** Every loader NIBBLIZES on insert, so 143 360
bytes of zeros mount as a perfectly formatted disk whose 560 sectors hold zeros: RWTS finds every
address field and `CATALOG` works. A diskette out of its wrapper has no address fields at all.

`DiskImage::eraseSurface()` is that medium: every nibble `$00`, zero flux events. Reads take
`blankTrackPulse` while a track is wholly blank, then the weak-zone train (`kWeakGapLss`) over
whatever is still blank once a format has started on it. RWTS answers I/O ERROR to every read, and a
real DOS 3.3 `INIT` writes its fields through `writeFlux` onto virgin surface; the result CATALOGs,
SAVEs and writes back as an ordinary image. `DiskIICard::insertBlankDisk(drive, path)` mounts one,
and refuses rather than hand back a formatted disk if the medium declines the erase.

- A blank **`.nib`** formats too, on both read gates: the `$FF` runs that end on `$D5` read back as
  10-cell sync (`computeNibSyncWidths`).
- **The unformatted state is not persistable** in a `.dsk`/`.do`/`.po`, which cannot say "no address
  field here": it lives from the mount until the guest formats. WOZ says it with a TMAP `$FF`, and
  `eraseSurface` leaves a WOZ alone, its surface being `bitStream`/`wozRaw`.
- **Files**: `DiskImage::createBlankFile` and `pom2::createDiskette` share the exclusive writer in
  `DisketteFile.h`. Only a name collision triggers another generated name under `disks_5.4/`; an
  explicit path is never replaced. DOS 3.3 and ProDOS images are written and flushed with their final
  bytes through the original descriptor. For unformatted media, `MainWindow::insertBlankDiskette`
  calls `pom2::mountBlankDiskII`, which erases the surface between `prepareDisk` and `installDisk`,
  outside `stateMutex`. A failed mount removes the newly created file.
- **UI and CLI**: the Disk Library's **New Blank** (drive 2 by default: drive 1 holds what you booted,
  and `INIT HELLO,D2` formats the other) and `--blank-disk [1|2:]<path>`. The CLI form runs in the same
  deferred step as the positional boot disk and AFTER it, so `POM2 dos33.dsk --blank-disk new.dsk`
  comes up booted with a virgin diskette in drive 2. `cli_kiosk` pins that a Windows path
  (`C:\disks\new.dsk`) is not eaten as a drive prefix and that a bare `2:` is refused.

Pinned: `diskii_unformatted_disk`. Its companion `diskii_format_smoke` only proves a RE-format.

## Write bursts

**The write head follows the ENABLE line, not the motor latch**, on the Disk II card and on the IWM it
stands in for on a //c. IWM spec rev 19 p. 7 ("The combination of L7 and Motor-On and /underrun
enables /WRREQ low") and p. 8 ("Motor-On is synonomous with either /ENBL1 or /ENBL2 being low", held
about a second after the latch drops). MAME's `iwm.cpp` gates its write state on the latch bit;
POM2's `control()` case `$F` does not, and **must not be "aligned"**. The //c firmware never arms a
write in that window: `iic_diskii_after_smartport` counts the write bursts across a read-only copy with
SmartPort calls inside every coast, and finds zero.

**Framing (non-WOZ).** A nibble store has no angular length, so the flux is FRAMED back into nibbles
exactly as the read sequencer frames it: skip 0-cells until a 1, then that 1 plus the next seven cells
are one nibble (the two 0-cells trailing a sync `$FF` are skipped, which is what makes them sync).
Nibbles are laid down sequentially from the slot the head is over; a mid-nibble splice leaves that
nibble's old value, as a real splice leaves a stub, and frames into the following slot.

- `DiskImage::writeFraming[track]` carries the shift accumulator and destination slot across flushes:
  `DiskIICard` flushes every ~30 transitions and a nibble straddles chunks constantly.
- **The cell grid comes from the write clock** (`fr.origin = burst start`), not the revolution anchor:
  the head emits one cell every `lssCyclesPerCell()` LSS cycles, whereas the revolution phase puts the
  grid at an arbitrary sub-cell offset and rounds adjacent transitions into the same cell. The anchor is
  consulted once, to pick the nibble the head is over. Aligning on the OLD track's padded grid mangles
  345 of a data field's 353 nibbles once the new content pads its sync run differently.
- Pinned: `disk_writeflux_framing`; `POM2_TRACE_WRITEFLUX=1` dumps each splice window.
  `disk_write_controller_smoke` exercises the **legacy** gate (it never calls `loadLssRom`) and cannot
  cover this path.

**Every flush site re-bases the burst, and a stepper pulse is a flush site.** A burst is spliced as
`[writeStartTime, lssCycle)` onto `headQuarterTrack[activeDrive]` **at flush time**.
`commitInFlightWrite()` is behind `flushPendingWrites`, which `StorageCoordinator::flushAll` and an
insert/eject on the *other* drive run mid-burst, so it re-bases `writeStartTime` along with
`writePosition`. `control()`'s phase branch commits before the head moves, and before `phaseOn` changes,
so `writingInhibited()` still sees the pre-step magnets; otherwise a write to track 0 lands on track 1.
MAME has that shape (`write_flux` targets the floppy's current cylinder and `seek_phase_w` never
flushes): a deliberate improvement. Pinned: `diskii_write_burst` (real LSS through `diskii_p6.rom`).

**The write window.**

- Longer than one revolution, it keeps only its LAST revolution on a WOZ bit track
  (`DiskImage::writeWozBits`) as on a FLUX one (`writeWozFlux`). Do not recurse per revolution: at ~7 KB
  of stack a level, a write left on for ~15 s with the motor running overflows the CPU worker's 512 KiB
  stack on macOS.
- With NO transition it is spliced on a WOZ too: an erase, as the head writes a constant field ([B]
  Sather, *Understanding the Apple II*, p. 9-8; [D] MAME `wozfdc.cpp:306-314 @ f34f0250` splices on Q7
  falling whatever it holds). A nibble image has no cell to erase.
- A stepper access with Q7 high always splices and re-bases the window (`commitInFlightWrite(true)`), so a
  window opened on one track never runs onto the next.
- The legacy gate honours the phase-1 write inhibit like the sequencer ([B] Sather p. 9-13).

Pinned: `diskii_write_window`.

**A SAVE must survive the host** (MAME has none of these resets):

- `commitInFlightWrite` keeps `writeLineActive`: the burst continues after a commit, and a lost level
  inverts a bit of the sector in flight;
- `installPreparedLocked` and `takeEjectWriteBack` touch only the changed DRIVE, never the sequencer
  address, the data register, the write latch or the burst, so a mount or eject on drive 2 cannot corrupt
  a write on drive 1.

Pinned: `diskii_write_integrity`, on both read gates.
