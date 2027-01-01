# A Disk II write cut short: disk change, deselect, motor stop, session load

What happens to the sector being written when the head is taken away from it, on each image format and in each saved state?

Files: `src/DiskIICard.h/.cpp`, `src/DiskIICard_Cycles.cpp` (the model and its grades), `src/DiskImage.h`, `src/DiskImage_WriteBack.cpp`, `src/SessionMachine.cpp`

Related: [storage-disk2-surface.md](storage-disk2-surface.md), [storage-autosave.md](storage-autosave.md), [state-rewind.md](state-rewind.md).

## The rule

**What removes the head from the write cuts it; what the program's write logic does is the program's.** Q7 dropped mid-sector,
or a sector written whole but wrong, belongs to the program: a sector image still refuses such a track and saves the surface
beside it (`.recovered.woz`, rule 2 of `DiskImage_WriteBack.cpp`).

A drive the controller is writing to (`writeSessionOpen`: selected, turning, Q7 high) takes a change of medium, as a person's
hands would find it, seconds after RWTS dropped Q7.

| What cuts the write | Where |
|---|---|
| Any install: `--mount`, the reopen, `/program/load`, `/disk/mount`, drive rack, drop, SDK and libretro insert, Floppy Emu | `installPreparedLocked` → `endWriteForMediaChange` |
| Any eject | `takeEjectWriteBack` → `endWriteForMediaChange` |
| The drive deselected with Q7 high (the write goes on over the drive selected, which takes its own record) | `notePreWriteSelect`, `cutPreWrite` |
| The spindle really stopping (the 556 coast run out), or a RESET | `stopSpindle`, `onReset` |
| Another session loaded over the drive | `endWritesForReplacement`, before the cards are torn down |

The write ends as if Q7 had dropped, minus the splice: the **incoming** disk never takes the rest of the sector. The
**outgoing** disk keeps what the head laid down:

- WOZ or `.nib`: the part-written sector, as the diskette would.
- Sector image, which cannot store a sector that does not decode: the unfinished sector as it was when the write reached its
  track; every sector the write completed stays (`restoreUnfinishedSector`).

When the disk stays in the drive (a deselect, the motor stopping, a RESET), the unfinished sector gets its pre-write contents back
at that moment, in the image itself.

A burst on the *other* drive is untouched and committed to that drive's own image (`commitInFlightWrite`).

## Finding the unfinished sector

The pre-write copy (`preWrite_`) is taken at the Q7 rising edge, or after a head step with Q7 still high when the head arrived
(`notePreWriteStep`). Each drive keeps its own record, taken when a write starts on it: a Q7 rise, or the drive selected
while Q7 is high. Tracks the image does not have (35 and on) are never recorded; `preWriteOpen_` keeps a write recorded from
there on.

- The sector is read off the WRITE, **never off what decodes**: a torn 6-and-2 field passes its checksum about one time in 64.
- It is the one whose data field holds the last slot the write laid, unless the write ran through that field's DE AA. Source
  of the last slot, in order:
  1. the legacy gate's own count (`PreWriteTrack::end`, `noteLegacyWriteEnd`; a restore back in time keeps it when it was last
     set at or before the restored time, `endAt`);
  2. the LSS burst's framing (`DiskImage::lastFramedSlot`);
  3. the last nibble changed, when neither is known. That stand-in reads a completed sector whose last bytes equal the old
     ones as unfinished.
- The copy's bytes come back from the end of its address field, which RWTS never rewrites, to that slot.
- **A write that laid address fields too** (any address field differs from the copy or moved: a format, a nibble copier) takes
  the whole track back as the write found it when that decodes, and is left and refused otherwise: an old data field under a
  new label would decode as another sector.

## Saving while the write goes on

A save of a disk that stays in the drive (`flushDrive`, the libretro flush) takes those pre-write sectors and gives the live
tracks back (`usePreWriteTracks`, `keepLiveTracks`). The libretro autosave also waits for the write to end
(`Core::diskBeingWritten`).

## Rewind

- A frame taken during a write carries the record of the drive being written beside the card's blob (`appendReplayPacing`),
  never onto a drive that now holds another disk. Without it, a write that was not the last on its drive, resumed from that frame and then
  cut by a deselect or the motor stopping, would leave its sector torn and the track refused at the save (`rewind_disk_write` 6 and 7).
- A restore keeps the card's own record (`keepPreWriteAcrossRestore`) when **both** hold: it lands between the write's start on
  that drive and the furthest point the card has reached since, with no other write started on it there (so that write is
  the one in progress); and each kept track differs from the restored one only along the arc the write could have covered.
- That covers a Step Back or Run Back into the middle of a write, even one that has since ended, and the present put back by an
  abandoned Step Back (unless its replay passed another write's start first).

## Sessions and SDK states (`PREWRITE`)

- A state saved mid-write carries the record of the drive being written in the optional `PREWRITE` core section
  (`appendPreWriteRecord`; in the SDK state, a section of the machine snapshot).
- For each track, only the stretch of the copy that differs from the track as saved: a few hundred bytes for a sector, nothing
  when no write is open. The libretro core serialises every frame for run-ahead and rewind, within its fixed
  `retro_serialize_size`.
- `applySessionState` puts it on the restored drive (another timeline's copy would not be its own), so a disk restored
  mid-write and flushed or ejected keeps that sector as it was. A state without the
  section restores with no record.

**Loading a session over a drive being written.** The disk's unsaved changes are saved first, as the load leaves it: finished
sectors, and the unfinished one as it was (`saveDisksBeingWritten`, `SessionMachine.cpp`):

1. `captureWriteForLoad` under the lock;
2. `DiskImage::commitWriteBack` with none held;
3. `noteWriteSavedForLoad` under the lock the load checks in.

The drive then owes nothing (`owesWriteBack`) for as long as the controller writes nothing more, and its disk is detached from
the file at the replacement, so the teardown neither saves the unfinished sector nor refuses it. A save that fails refuses
the load with its reason and the machine as it was; a program that went on writing meanwhile refuses it too
(`diskWriteFinished`).

## Tests

`two_phase_mount` cases 7-14 (12 the program's own torn sector, still refused; 13 a format; 14 a torn field that decodes),
`session_machine`, `session_writable_media`, `rewind_disk_write` (6, 7).

## DiskIICard_Cycles: a disk changed in the middle of a sector write
Source: src/DiskIICard_Cycles.cpp (preWrite_, cutPreWrite, usePreWriteTracks, restoreUnfinishedSector, endWriteForMediaChange)

**Evidence.**

- [C] DOS 3.3 RWTS WRITE16 (`$B82A`): Q7 goes high for one sector, some 350
  nibbles at 32 us, about 11 ms, and drops at its end; ProDOS's write has the
  same shape.
- [B] Sather, *Understanding the Apple II*, ch. 9: the drive buffers nothing,
  the controller shifts each bit straight to the head, so a diskette pulled in
  the middle of that write keeps the part of the sector laid down so far, and
  the rest of the old one after it.

A person needs seconds to change a floppy: on the machine, the write that was
running has long ended, on the disk that was in the drive, when the next one
goes in. A mount here lands between two bus cycles, and a session restored
mid-sector holds the machine still in the middle of a data field, so POM2 makes
that true itself, at every change of medium (insert, eject, the swap of a
session's copy, the card's teardown):

- **The write ends with the change**, as if Q7 had dropped: the incoming disk
  never takes the rest of the sector. Doing otherwise tears the sector on both
  disks. [F] What a disk slid in with the write current on would take is not
  measured; a hand is not that fast.
- **The outgoing disk keeps what the head laid down.** A WOZ or a `.nib` stores
  the part-written sector, as the diskette would. A sector image
  (`.dsk`/`.do`/`.po`) cannot hold a sector that does not decode: its save would
  be refused until the guest rewrote that sector, which DOS never does on its
  own. So it gets the sector being written back as it was when the write began
  (from `preWrite_`, the track as the write found it): that one sector's new
  contents are lost, as on the diskette, and every other write the guest made
  is kept.
- **A head stepped while Q7 is high** carries the write onto the next track and
  leaves the first one torn: each track the write reaches is kept as the head
  first found it (`notePreWriteStep`), and each torn one gets its unfinished
  sector back.
- **States.** A Step Back or a rewind that lands inside the write keeps the
  record (`keepPreWriteAcrossRestore`), and a rewind frame taken during a write
  carries it (`appendReplayPacing`). A session or an SDK state (the libretro
  core's save states, its run-ahead and rewind included) saved during a write
  carries the record of the drive being written in its `PREWRITE` section
  (`appendPreWriteRecord`): for each track the write reached, only the stretch
  of the copy that differs from the track as saved, the arc the write has laid
  down, a few hundred bytes for a sector. A disk restored mid-write, then saved
  or ejected, so keeps that sector as it was before the write. A copy taken on
  this timeline is not the restored one's: `applySessionState` replaces it by
  the state's, or by none for a state without the section (an older POM2's),
  whose sector image then refuses the part-written sector. The core's autosave
  waits for the write to end (`Core::diskBeingWritten`).
- **The head taken away from a write whose disk stays in the drive** follows
  the same rule (`cutPreWrite`): the drive deselected with Q7 still high
  (`selectDrive`; the write goes on over the drive selected, which takes a
  record as at a Q7 rise, `notePreWriteSelect`), or the spindle stopping under
  an open write, when it really stops, the 556's coast run out, or at a RESET,
  which stops it at once ([B] Sather, *Understanding the Apple II*, p. 9-13:
  RESET "turns off the drive almost immediately"). The write ends there; a
  sector image gets the sector it was in the middle of back as the write found
  it, at that moment, and keeps every sector it completed. Each drive keeps its
  own record, so a Step Back into the write on the first drive still finds its
  copy.
- **Where the line is.** What removes the head from the write (a change of disk,
  a session load, a deselect, the spindle stopping) cuts it, and the host cannot
  store what is left. What the program's own write logic does is the program's:
  Q7 dropped in the middle of a sector, a sector written whole but wrong. A
  sector image still refuses such a track and saves the surface beside it as
  `.recovered.woz` (rule 2 of `DiskImage_WriteBack.cpp`). So does a track the
  cut write never reached, or whose copy does not decode either.
- **Sector by sector, not track by track.** [C] DOS 3.3 RWTS: each sector is an
  address field (D5 AA 96, D5 AA B5 on 13 sectors; eight 4-and-4 nibbles;
  DE AA EB) that WRITE16 (`$B82A`) never rewrites, then the gap and data field
  it lays down once it has read it. The unfinished sector is the one whose data
  field holds the last slot the write laid (the legacy gate's own count, the
  LSS burst's framing; the last nibble it changed when neither is known),
  unless the write ran through that field's DE AA; from the end of its address
  field to that slot the copy's bytes come back (`restoreUnfinishedSector`).
  It is read off the WRITE, never off what decodes: a torn 6-and-2 field passes
  its checksum when the value at the cut is the old one, about one time in 64.
- **A write that laid address fields too** (a format, a nibble copier: any
  address field of the track differs from the copy, or moved) need not line up
  with the old layout, and an old data field under a new label would decode as
  another sector: that track goes back whole, as the write found it (completed
  sectors on it with it), when that decodes; else it stays and is refused.
- **Tracks the image does not have** (35 and on: a 40-track DOS, a copier
  stepping beyond 34) are never recorded: no write reaches them, and a state
  must never carry what this build would refuse to load.

A save of a disk that stays in the drive while the write goes on takes the same
pre-write tracks and gives the live ones back (`flushOutgoingForSwap`). So does
the save a session load makes before it replaces the machine
(`captureWriteForLoad`, SessionMachine.cpp): the load then ends the write, and
goes through only while nothing has been written since that save.

The program in the middle of its write goes on storing to the latch, now in read
mode, and drops Q7 itself; it could only notice through the data register its
loop reads for timing ([C] RWTS's `ORA $C08C,X`), whose value it throws away.
