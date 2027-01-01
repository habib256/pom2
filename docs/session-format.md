# Resumable sessions (file version 8; versions 1–7 still load)

`.pom2session` bundles CPU/RAM state, supported card state and embedded
floppy/block contents and program tapes, including unsaved writes. Opening a
bundle reconstructs its machine profile, firmware, CPU, memory and supported
card topology automatically; the original ROM and media files are not needed. It complements `.pom2snap`, whose contract remains
CPU/RAM without slot restoration. Both formats deliberately have different
magic bytes: loading a session as a snapshot must fail rather than silently
dropping its cards and disks.

## Supported configuration

- All nine [machine profiles](USER-GUIDE.md#choose-your-apple-ii), including
  the unenhanced/enhanced IIe and PAL variants, with RamWorks where applicable. The profile,
  motherboard/character ROMs, memory configuration and No-Slot Clock settings
  are recorded in the bundle. These replace the active machine when needed.
- Any combination of Disk II, Mockingboard A/C, Sound/Speech I, Mockingboard Sound II,
  SNES MAX, Slinky RAM expansion and ThunderClock+ in their recorded slots. Disk
  II's four PROM images and configuration, Slinky's 4 KB firmware, and the
  clock card's slot/expansion ROM bytes are embedded. Empty slots are
  reconstructed as well. Slinky's sparse 1 MB RAM and the clock's in-progress serial and
  timer state are included; host wall-clock time continues advancing (the
  calendar is the real date, the one part of the card outside the machine's
  time — DEV.md § Clock & threading, the host-pacing law). The
  clock counts its TP and DATA_OUT phases on the video standard's clock, never
  an accelerator's (the uPD1990AC has its own crystal), so its record is the
  same with a Zip Chip, a FASTChip or a TransWarp running; under one, the
  fraction of a standard-clock cycle not yet counted follows as an IEEE double
  (`CLK1` grows from 54 to 62 bytes). Until 2026-11-30 the record held a TP
  period in accelerated cycles and such a session was refused by its own
  loader. A clock the guest has set is written as `CLK2`, and a set No-Slot
  Clock as version 4 (since 2026-12-30): their offset is in no time zone. An
  older POM2 refuses both; a clock never set keeps the older record.
- Read-only or writable 5.25-inch media: DOS/ProDOS
  sector images, 13-sector images and nibble images, including normalized
  supported wrappers. Both drives of every Disk II are embedded as nibble
  tracks, preserving their guest-visible bytes and sector geometry.
- WOZ1 and WOZ2, including WOZ 2.1 FLUX captures, retain the canonical WOZ
  payload instead of becoming nibble tracks. Quarter-track maps, bit-cell
  lengths, nonstandard bit timing and sub-cell flux transitions survive.
  Supported MacBinary wrappers are stripped during the original mount.

- On //c-class machines, both built-in serial ACIAs, the IOU mouse,
  Mockingboard 4c and Le Chat Mauve adapter are included. A serial port saves
  with its listener, telnet peer or VSDrive host live: it is restored as if
  its cable had been pulled ([The cable is unplugged](#the-cable-is-unplugged-kinds-42-44-serial-kind-7)).
- Read-only or writable 400K/800K media in the onboard Sony mechanisms
  and SmartPort 3.5-inch units are embedded, including WOZ/MOOF captures,
  and 1.44 MB media (raw or MOOF) on a SuperDrive-mode unit.
  The SmartPort chain geometry and unit types are reconstructed; transfer buffers,
  partially consumed reads and the external-port transaction are restored.

- Version 6 adds both drives of ProDOS HDV cards and HDV units in mixed
  SmartPort chains. Raw and 2IMG block contents, protection flags, dirty
  blocks and partial transfers survive without reopening source files.
  The ProDOS card's built-in slot ROM is checked. (A SmartPort card running
  Apple's Liron dump joined in v7 — see below.)

- Version 7 adds Zip Chip socket state, TransWarp firmware/shadow/timers,
  CFFA 2.0 EEPROM/ATA state and embedded block media, Phasor, SSI263 Echo+,
  TMS5220C Echo+, S.A.M. and 4play. CFFA preserves partial READ, WRITE and
  IDENTIFY transfers, including whether completing the buffer advances the
  ATA taskfile. S.A.M. retains its existing audio-only snapshot contract:
  its next CPU write supplies the DAC level. The Porte Parole (kind 20) saves
  its MEA8000 whole — frame buffer, interpolation origins, resonator history,
  noise/saw phase — so an utterance resumes mid-word; its host-rate audio
  queue is not saved. The Passport MIDI card (kind 21) saves both chips: the
  MC6840's latches, counters, control registers, flags and timer 3's
  prescaler phase, and the MC6850's registers with the time left on the
  character being shifted out — since 2026-11-30 also, flagged by status
  bit 4, the chip's bus time and that character's end as IEEE doubles
  (`ACI1` grows from 13 to 29 bytes), restored bit for bit so the character
  ends on the cycle it would have: the 1/16-tick remainder alone truncated,
  and a character ending less than 1/16 tick past a whole tick (from the
  334th back-to-back MIDI byte on NTSC) ended one tick early. A record
  without the times loads as before. In the flags at `ACI1` offset 8,
  bit 5 marks an overrun waiting for the valid receive byte to be read.
  Bit 3 marks an overrun already visible to software. They are mutually
  exclusive and require RDRF (bit 2) outside master reset. Older builds
  cannot preserve a pending loss. Bits 6 and 7 store parity and framing
  errors respectively for an unread character. They require RDRF outside
  reset and are incompatible with visible overrun. Old records have both
  bits clear. Older readers ignore them. The host input queue is excluded.
  Bytes already sent are host output and are
  not replayed; the byte being shifted out is machine state and is delivered
  after the load. On the desktop a load first silences the host MIDI port
  (all notes off) and drops what was drained and not yet played, so no
  note hangs and no message cut by the load is completed by another
  moment's bytes.
- Since 2026-11-29, still v7: both Mouse Cards, the AppleWin-model `mouseaw`
  (kind 22) and the 68705 `mouse` (kind 23); the Grappler+ (kind 24), the
  Grappler of 1981 (kind 25) and the Apple Parallel Interface (kind 26); and
  the SmartPort 3.5" card running Apple's Liron dump (`roms/liron.rom`). Each
  card's firmware is embedded, so the restore needs none of `roms/`. The mice
  keep everything the guest can see — mode, position, clamp window, buttons
  and their history, pending interrupt causes and the IRQ line, the PIA, the
  command cursor; the AppleWin model also its TIMEDATA rate and the next
  VBL edge as a CPU-cycle stamp (its own 60 Hz timer is not on the PAL beam),
  the 68705 model its whole MCU. The host pointer is not in a session: on
  load every mouse takes the counters the host last sent as its baseline, so
  the next host motion moves the cursor by exactly that motion, and the
  button the host holds now. The parallel cards keep their latches, ACK and
  IRQ state, ROM bank and DIP switches. The core records the first `$C800`
  slot at offset 9 in the memory section holding `intC8Rom`. When the SSC
  and Liron both drive the window, offset 85 holds the second slot.
  A shorter record restores one owner. An older build can lose the second
  selection. The printer and its paper are the host's: nothing
  printed is replayed, and a restored card prints onto the printer as the
  host has it. A card holding a byte its printer has not taken refuses the
  capture until the printer takes it.
- Also since 2026-11-29: POM2's synthetic `printer` card (kind 27, no state:
  it takes every byte at once), VidHD (28), Saturn 128K (29, its 128 KB and
  bank latches), Videx Videoterm (30) and UltraTerm (31, CRTC, control
  registers, VRAM, and in blob version 2 a video switch that differs from
  control 1's bit 6; firmware and character ROMs embedded), E-Z Color (32, the
  TMS9918A with its 16 KB VRAM; the JP2 interrupt jumper in the identity),
  the expansion Super Serial Card (serial identity 2, Apple's EPROM embedded
  when it runs it) and the CFFA3000 rebuilt as itself
  (SmartPort identity 3, fixed bays). Their rewind blob was already the whole
  bus state; the session adds the identity that rebuilds the card.
- Also since 2026-11-29, the cards wired to the outside world: Uthernet I
  (kind 42, the CS8900A with the frames in its buffer), Uthernet II (43, the
  W5100's registers, Sn_IR and both 8 KB buffers) and the FujiNet relay (44);
  and every Super Serial Card saves with its link live. None of them carries
  its host side: [the cable is unplugged](#the-cable-is-unplugged-kinds-42-44-serial-kind-7)
  at a restore.
- Also since 2026-11-29, the cards with a processor or a bus protocol of
  their own ([kinds 33-41](#cards-with-their-own-processor-kinds-33-41)):
  the Microsoft SoftCard (33), SoftCard II (34), ALS CP/M Card (35), PCPI
  Applicard (36), the Premium SoftCard //e in the //e auxiliary slot (37),
  the Apple II Workstation Card (38), the `liron` card at silicon level (39,
  its IWM, its SmartPort bus responder and its bays' 3.5-inch and hard-disk
  media), the DAN ][ (40, both SD images) and the CCS 7710 (41). Each card's
  second processor resumes on the instruction and the cycle it was at; the
  card RAM, the firmware and the pacing remainders the rewind blob leaves out
  are in the record.
- The machine snapshot's Memory trailer carries an optional beam-clock
  section (24 bytes: CPU anchor, video anchor, video cycles per CPU cycle as
  an IEEE double), followed by the 5-byte joyport section. Under an
  accelerator the beam no longer follows the CPU counter, so a restore without
  it lands on another scanline. Older blobs end before it and restore with the
  beam on the CPU counter, as they always did. A section whose ratio is
  outside [1/64, 64], whose CPU anchor lies past the blob's own cycle counter,
  or whose cycles since the anchor times the ratio reach 2^63 is refused
  (2026-12-22): no capture writes one, and the beam's arithmetic would cast an
  out-of-range value.
  **The clock a load starts at** (2026-11-30). Every card record is counted
  in the clock its card ran at, so a machine taking a session goes on the
  saved accelerator multiplier (the `BUSCLOCK` section) once its core is
  restored and before any card takes its record — the same order whether
  the load rebuilds the machine or loads in place over the running one.
  Without it a rebuilt machine started on the stock clock until its first
  chunk, and one loaded in place on whatever its accelerator was doing (a Zip
  Chip, FASTChip or TransWarp in another state than at the save, the //c
  Plus's 4x slowed by a slot access): a card that rescales a remainder to its
  clock (the Porte Parole) or checks one against it (the Workstation Card)
  lost the record's exactness or refused it, and the ALS CP/M Card, the
  AppleWin mouse and the SSI263s ran off the saved timeline. The records
  checked against the clock before anything is replaced (the Workstation
  Card's remainders) are checked against the one the load will apply, not
  the one the live card happens to run at. **Only the accelerator comes from
  the session**: it is machine state (the Zip Chip's, the FASTChip's and the
  //c Plus's registers travel in the core, the TransWarp's in its record).
  The speed menu, slow motion and MAX (`--cpu-max`, the speed slider) are the
  host's pacing and stay as the user has them — through a load in place and
  through a rebuild alike, where they are kept as the factor of a video frame
  they are (x2 of an NTSC frame becomes x2 of a PAL session's; MAX stays MAX;
  a rebuild used to reset them to the profile's 1x); the cards are put on the
  clock the two make together, as every chunk computes it. No card record
  depends on the pacing: the chips with a time base of their own (the speech
  chips, DEV.md § Clock sources) count the machine's time, never the paced
  clock, since 2026-11-30. A recording or a playback of host input running
  at the load ends there ("the machine jumped in time"), before the clock
  moves: a playback pins the clock to its recording's, and the load is exact. The video standard needs
  nothing: a load in place is the same profile (the machine identity is the
  profile's key, and the ENV section the firmware and geometry). A load
  refused at any step never reaches that point, so it leaves the running
  machine's clock as it was. When the running machine could not take the
  session in place and the rebuild refuses too, the refusal names both
  reasons, the in-place one first.
- A ProDOS host-folder volume is captured as its current block image. It
  resumes as a detached disk, without the directory path or host syncing.
- Program tapes embed their pulse source, cursor, comparator/output state,
  rewind/pause state and recording buffer. Recording can continue after a
  restore without reopening the source. Streamed audio decks remain excluded.

Le Chat Mauve cards are also supported on slotted machines. SmartPort-based
cards, including CFFA3000 and SuperDrive, preserve their unit topology and
SuperDrive mode through the SmartPort record, on POM2's built-in firmware or
(a `smartport35` card on a slotted machine) on Apple's Liron dump, which the record
then embeds. CFFA 2.0 uses its separate ATA record.

Restored disks are detached from host files; the drive label is `(session disk)`.
Version 5 writable media retain their guest-visible protection/write-enable
state and accept further writes in RAM. Save another session (or keep browser
automatic resume enabled) to retain these changes. Autosave, flush and eject
never write a detached disk to the original file or to the private label.
The drive panels identify this mode. Read-only records from older formats
remain permanently protected. No original disk filename is reopened by the
session decoder.
Reopen the bundle explicitly on subsequent launches, or enable the browser
automatic-resume option described below. The loader recreates the machine configuration automatically.
Host gamepad input, mixer settings and window layout stay live.

Every catalog card is supported (see [Preparing a machine](#preparing-a-machine-and-resolving-refusals),
which lists the only refusals left: transient states, streamed audio decks
and the size limit); a live network or serial link never refuses. No
unsupported device is silently omitted. A session can capture unsaved floppy writes without
flushing them. Before loading, outgoing dirty host-backed media must still
be flushed or saved; outgoing detached session media can be rolled back.
Outgoing host cassette recordings must be saved/cleared before replacement;
detached session recordings may be rolled back. A load that replaces the
machine first joins the outgoing cards' host workers — a Super Serial Card's
listener or VSDrive host, a FujiNet link — with no lock held, once every other
check has passed, as Slot Config does; it never joins one under the machine
lock. The Workstation Card has no host worker (POM2 attaches no LocalTalk
network) and is replaced like any card.

## Using it

On desktop, choose **File > Save session...** or **File > Open session...**.
The command palette exposes the same actions. POM2 uses the platform file
selector where available and offers a path field otherwise. Save appends
`.pom2session` when no suffix is given, and asks before replacing an existing
file. Cancelling leaves the machine and destination untouched. A failed
operation keeps the path and error visible for correction. Opening validates an isolated candidate before replacing the active machine.
It comes back running or stopped as it was saved (the `RUNSTATE` section, below); a session without that section leaves the current mode as it is. The desktop publishes the new
profile, drive panels, display and audio inventory together; HTTP loads are
serviced by the same owner-thread queue, including in kiosk mode. Session
media paths and reconstructed slots do not overwrite the usual startup
media/slot settings. An explicit profile or slot rebuild leaves session mode.

In the browser, **File > Save session...** downloads a `.pom2session` archive;
**File > Open session...** opens the browser file selector. The same supported-device restrictions apply, with automatic reconstruction. Imports are bounded
at 32 MiB and validated before live state is replaced.

[Direct disk-image import](USER-GUIDE.md#browser-disk-import) is a separate
workflow: **File > Import disk and boot...** starts the imported image;
an empty drive's Insert action mounts it without rebooting. Uploaded files
selected through the file picker live under unique `/uploads/disk-N/` paths
in MEMFS. Canvas file drops instead use GLFW's `/.glfw_dropped_files/` paths.
Guest writes update that virtual copy, leaving the original local file unchanged. Saving a supported
session embeds the media, and Automatic resume checkpoints it to IndexedDB.
Saving settings or flushing a virtual disk alone does not retain the uploaded
file across reloads. The disk file selector limits uploads to 64 MiB per
file; GLFW drops retain the normal loader bounds. Session archives still
have their own 32 MiB bound and supported-device restrictions.

**File > Automatic resume > Resume this machine on reload** opts the current
supported configuration into checkpoints every ten seconds and on page hide.
The archive and running/stopped mode are stored under the existing IndexedDB
mount. Startup restores after the initial boot actions have settled. Hiding a
running tab saves its intended running mode in the archive and in the marker.
Disabling the option removes its enable marker and attempts to remove both
archives. A checkpoint the machine refuses at capture time (an
unsupported card, or a moment such as a printer byte not yet taken,
§ Preparing a machine) is skipped: the previous checkpoint stays, the menu
says why, and the next ten-second checkpoint tries again by itself. An
unreadable pair of archives, or a failed write of an archive or of the
marker, suspends checkpointing and leaves an error in the menu. Retry
explicitly after correcting the cause. The default browser //c
topology and writable floppy images are supported. IndexedDB flushes are asynchronous: an
abrupt browser termination may lose changes since the last completed flush.

Checkpoint files alternate between `browser-resume.pom2session` and
`browser-resume-next.pom2session` under `/persistent`. The
`browser-resume.enabled` marker records the active file and intended
running/stopped mode. A checkpoint writes the inactive file before atomically
publishing the marker, so a failed capture/write does not replace the active
checkpoint. This publication happens in the mounted filesystem; IndexedDB
durability still depends on the asynchronous flush. If the marked archive
cannot be loaded, POM2 tries the other archive. It restores that archive's
own run state, defaulting to stopped if the section is absent. POM2 repairs
the marker to point at the restored archive before writing another checkpoint.
A corrupt marker suspends resume. Visits from a setup link or an embed read
the marker without loading a saved machine. A later **Retry with current
configuration** still writes to the inactive generation first.

After selecting a supported configuration, use:

```sh
POM2 --session-save game.pom2session
POM2 --session-load game.pom2session
```

These are deferred actions: like `--snapshot-save/load`, they execute in CLI
order after startup. A load selects the recorded configuration automatically.
The CLI thread waits for the owner-thread queue, so the restore is complete
before the next action starts, and from a `--session-load` to the `--run` or
`--step` after it the CPU worker is parked: `--session-load s --load 6000:p.bin
--run 6000` restores, overwrites and jumps with nothing executed in between
([USER-GUIDE § A cross-development loop](USER-GUIDE.md#a-cross-development-loop);
`POST /program/load` is the same gesture over HTTP). The restored drives hold
the session's embedded copies, never the image files as they are now; to read
a disk rebuilt since, name it AFTER the load — `--session-load s --mount
s6d1:demo.dsk --load … --run …` swaps it into the restored drive (head,
motor, phases and sequencer kept, the new file's write-protect), in order and
held, and drops the embedded copy without writing it anywhere (`"mount"` in
`POST /program/load`). It serves every drive the drive rack mounts into;
`--35-disk1/2/3` after the load do the same for the //c Plus's on-board 3.5"
drives. A `--mount` written before the `--session-load` is a startup mount,
which the session then replaces.

### Source paths and reopening the disks

A session saved by a person — **File > Save session…**, `--session-save`,
HTTP `/session/save` — records, for each drive holding a FILE, that file's
absolute path. It is the optional `HOSTPATH` record (below); the disks stay
embedded exactly as before, so the session still loads alone when the files
are gone or on another computer. **A path discloses the user name and the
folder tree of the computer that saved it**: for a session given to someone,
save without — untick *Record disk paths in saved sessions* (**File > Session options**, and
the session window), `--session-save-no-paths file.pom2session`, or
`"omit_paths":true`. Nothing is recorded for a session's own detached copy, a
ProDOS host-folder volume, or a medium whose file is gone; a disk opened
from a URL, a `.zip`/`.7z`/`.gz` or TNFS records its LOCAL cache file, never
the source, and reopening never fetches anything. Browser automatic resume,
input recordings and every test save record no path.

Reopening is on request only, so the same file gives the same machine:
`--session-reopen-disks` after the `--session-load` (it modifies the latest
one), `"reopen_disks":true` on `POST /session/load` and `/program/load`, or
the *Reopen the source disks* tick. Inside the same hold as the load, each
recorded file is swapped back into its drive like a `--mount` (all drive
kinds above, the //c Plus's Sony drives included). An explicit `--mount` /
`--35-diskN` for a drive later in the same line (or `"mount"` in the same
request) wins for that drive. A file that is missing, not a path on this
computer (a session saved on another OS), unreadable or of a kind the drive
does not take, leaves that drive with the session's copy (a 5.25" drive the
restored program is writing to takes the file all the same: the write ends on
the session's copy and the file never takes the rest of that sector,
`DiskIICard::endWriteForMediaChange`); the load succeeds
and the drive and the reason are logged, shown on the status line and
returned in the HTTP reply's `"kept"` list. Every drive that WAS reopened is
named too — logged, and on the desktop shown on the status line — before the
machine runs on it ("s6d1 reopened /path (the guest's writes go to that
file)"): the path came from the session, which anyone can hand over, and the
file is now an ordinary writable mount.

**Writes.** On the session's embedded copy, guest writes stay in memory and
reach no file. On a reopened (or swapped-in) file the drive is an ordinary
mounted disk: writes go to that file under the normal policy — writable by
default, the write-protect notch being the file's host read-only bit — and
reach it about a second after the drive goes quiet (block devices on their
own autosave). The external-change guard applies as to any mount: the
baseline is the file as read at the reopen, so a disk image rebuilt between
two runs is simply read fresh, never treated as changed; if another program
rewrites the file WHILE it is mounted, the next guest write goes to
`<name>.guest-<timestamp><ext>` beside it and the file is left as the other
program wrote it.

A drive swapped while the restored machine was mid-way through a block
transfer fails that transfer: the bytes still to come read `$FF`, a write
still streaming reaches neither disk, and the card's error is raised (the
SmartPort card's `$C0n4` bit 0, the HDV card's status bit 5, the CFFA's ATA
ERR/ABRT); the next call reads the new disk. A path recorded on the other system (`C:\dev\x.dsk` read on macOS or Linux,
`/home/u/x.dsk` read on Windows) is recognised from its text alone
(`hostPathShape`, `SessionMedia.h`) and kept as the session's copy with
"not a path on this computer": no file call is made on it.

### The debugger's working state

A session a person saves (File > Save session…, `--session-save`, HTTP,
quick save, the Debugger's *Save state here*) and the browser's automatic
checkpoints also carry the debugger's working state, when there is any:

- every breakpoint — on the PC (BP), on a read (BPMR) or a write (BPMW) —
  with its physical bank qualifier (`main`, `auxN`, `lcN`, `auxNlcN`, `romN`,
  `slotN`, `io`, `flat`…, [debugger-banks.md](debugger-banks.md)), its
  register condition and its gate (beam window, byte value, passes to let go
  by). A gate's pass **counter** is not saved: it restarts at zero, so "let 3
  passes go" counts from the restored point;
- the Watch window's list (address, bank, format) and the cycle counter's
  mark;
- the **paths** of the symbol files (up to 16, in order, each with its on/off
  state) and of the source map, never their tables:
  the assembler rewrites them at every build, so they are re-read from the
  files at the restore. They follow the disk-path privacy choice (the same
  tick, `--session-save-no-paths`, `"omit_paths"`). A file that is missing or
  not a path on this computer is noted; the machine's built-in names need
  nothing. A file named with `--symbols` / `--source-map` is never replaced
  by the session's.

**Restoring.** By default (File > Open session…, `--session-load`,
`POST /session/load`, `/program/load`, quick load) the session's state
replaces the debugger's **only when the running debugger holds nothing** — no
breakpoint, no watchpoint, an empty Watch list. A debugger that holds some
keeps them, and the load says so (status line, log, the HTTP reply's
`"notes"`): reloading the same state while moving breakpoints around never
loses them. To take the session's anyway: `--session-replace-debugger` after
the `--session-load`, the *Session breakpoints replace mine* tick, or
`"debugger":"replace"`; to never touch the debugger:
`--session-keep-debugger` or `"debugger":"keep"`. Unless told to keep it,
the load holds the machine from before the swap until the session's
breakpoints are in, then gives it back as it was (as saved, below): no
instruction of the restored machine runs without them *(2026-12-22)*.

**Running or stopped** *(2026-11-30)*. A session saved by a person also
records whether the machine was running or stopped (the `RUNSTATE` section).
A session saved **stopped comes back stopped** at its PC — the CPU is parked
before the machine is replaced, so not one instruction of it runs — and one
saved **running comes back running**, whichever way it is loaded (File >
Open session…, `--session-load`, `/session/load`, `/program/load`, quick
load). In a scripted load the state applies at the END of the sequence, so
a `--load` or `--mount` after the session still lands on a machine standing
still. A session with no record (an older one) leaves the machine's mode as
it was. `--stop` on the command line, or `"stopped":true|false` over HTTP,
decides instead.

Input recordings (`.pom2rec`) carry no debugger state and no run state, so
they stay byte-stable; window layout is never in a session. A machine whose
debugger holds nothing writes no `DEBUGGER` section (the `RUNSTATE` section
is written with every save a person makes).

### Quick save / quick load (desktop)

`Ctrl+Alt+Shift+1`…`9` saves slot N, `Ctrl+Alt+1`…`9` loads it,
`Ctrl+Alt+Shift+0` saves to a new file named by the time, `Ctrl+Alt+0` undoes
the last load (a second press redoes it); also File > Quick save / load, the
command palette (`session.quicksave.N`, `session.quickload.N`,
`session.quicksave.new`, `session.undoload`) and the Debugger's *Save state
here* (a new file, while stopped). Each slot is an ordinary `.pom2session`
written by the same save path, debugger state included, the disk paths
following the File-menu tick. **Where:** beside the session last loaded by
name in this run (command line, File > Open session…, HTTP) —
`part4.pom2session` gives `part4-slot1.pom2session` … and
`part4-20261129-213000.pom2session` — and before any such load in
`<user data>/quicksaves/` (`slot1.pom2session` …). A quick load first saves
the machine as it stands to a uniquely named session in `<user data>/quicksaves/` (`undo-last-load.<pid>-<n>.pom2session`, one per window, removed when the next load replaces it and when the window closes)
(a session load drops the rewind ring, so this is the undo). An empty slot
does nothing and says so; the status line names the file, the time and the
size, or the refusal. The keys are inactive while a text field is being
edited, and Windows AltGr never triggers them. Not in the browser build (its
automatic resume is the equivalent).

For a machine already running with its optional
local AI-control server enabled:

```sh
curl -X POST http://127.0.0.1:6503/session/save \
  -H 'Content-Type: application/json' -d '{"path":"game.pom2session"}'
curl -X POST http://127.0.0.1:6503/session/load \
  -H 'Content-Type: application/json' -d '{"path":"game.pom2session"}'
```

Use the configured port; add `-H 'X-POM2-Token: YOUR_TOKEN'` when a token is
configured. These routes
inherit the server's working-directory path fence and request protections.
Save paths must resolve to `.pom2session`; filesystem writes publish atomically.
Unknown profile IDs and unsupported devices are refused without replacing the machine.

### Preparing a machine and resolving refusals

**No preparation is needed** (since 2026-11-30). Every card of the slot
catalog saves, in every slot and on every machine that can hold it — the ][,
the ][+, the four //e models, and on the //c family the built-in ports, the
Mockingboard 4c and the Le Chat Mauve adapter — together with the machine's
own options: the No-Slot Clock, a Zip Chip or a FASTChip //e, RamWorks up to
8 MB and the Premium SoftCard //e in the //e auxiliary slot. A card's
configuration travels with it (a model, DIP switches, a jumper, its
firmware), so the machine rebuilt from a session is the one that was saved,
on a computer with none of the ROM dumps. (A Sound/Speech I saved before
2026-12-22 carries no SC-01A ROM: it takes the loading computer's.)

What a session still refuses is a moment, not a card: something is half-way
between the machine and the host, and saving now would either lose it or
replay it. Wait for it to finish, then save.

| Refusal | What to wait for |
|---|---|
| Printer card holds a byte | A Grappler+, Grappler (1981) or Apple Parallel Interface strobed a byte its printer has not taken (off line, out of paper, disconnected — or, for the last two, a full input buffer). Let the printer take it (back on line, `--printer-port`, or a moment), then save. |
| Liron disk ejected by the guest | A UniDisk EJECT the host has not carried out yet: the guest already sees the drive empty, and a session cannot say so. Wait the moment it takes the drive panel to take the disk out. |
| Medium with pending writes or a pending eject | A 3.5-inch, Disk II, block (HDV, CFFA, SmartPort, DAN ][, Liron) or host-folder medium whose write-back or eject is in flight. The autosave lands about a second after the drive goes quiet (`POST /disk/sync` waits for it). A Disk II caught in the middle of an unusually long write burst refuses the same way: wait for the write to end. |
| UniDisk processor without its ROM | Not a moment: the session was saved while a Liron's UniDisk 3.5 ran its own 65C02 (a program sent it EXECUTE), and that ROM is not in the file. Install `roms/unidisk.bin`; the log names it. |
| Streamed audio deck | Not a moment but a host feature: eject it; program tapes are embedded. |
| Archive exceeds 32 MiB | Not a moment either: the limit is on the session's content before compression. Reduce the mounted media or their contents. Sparse HDVs omit clean zero blocks, but a dense 32 MiB disk plus machine state exceeds it. |
| Session path suffix | Desktop save dialogs append a missing suffix; CLI and HTTP saves require an explicit `.pom2session` destination, including after symlink resolution. |

Before a LOAD replaces the running machine, the same rule applies to what
is going: an outgoing medium with unsaved changes or pending writes must be
synced first (detached session disks can be rolled back without writing their
contents to a host file), and an outgoing host cassette recording must be
saved or cleared. A Disk II drive the program is writing to does not refuse
by itself: the write ends with the load, as at any change of disk. Its disk
follows the same rule, but since the timed autosave keeps a disk being
written until the write ends, the load saves that disk itself, first, as the
load leaves it: every sector the program finished, and the one it is in the
middle of as it was before the write (a sector image; a WOZ or `.nib` keeps
the part-written sector, as the diskette would). The capture is taken under
the lock and the file written with none held; if another program changed
the file meanwhile, the guest's disk goes to a `.guest-…` copy beside it, as
any save does then, the drive saves there from then on and the log says so. A save that fails refuses the
load with its reason, the running machine as it was; a program that went on
writing between that save and the load (the machine running) refuses it too,
saying so — let the write end, stop the machine or press RESET, then load
again.

A card refused as unsupported can only reach a slot by hand, never through
Slot Config, a profile or the command line: a Workstation Card, a silicon
`liron`, a Mouse Card or a 1981 Grappler without its firmware (the factory
leaves the slot empty instead), a card other than the Premium SoftCard in the
//e auxiliary slot, a socket accelerator other than the Zip Chip and the
FASTChip.

A session's slot plan must be one its machine can hold (2026-12-22): a load
that rebuilds the machine refuses a file that names a card its profile could
not carry there — a //c IOU mouse or a //c built-in serial port on a slotted
machine, anything but the port's own card in a //c's built-in ports (an
empty one is accepted), anything but the Mockingboard 4c on the //c's internal
connector or the Le Chat Mauve adapter on its video connector, a Videoterm on
a //e, a VidHD off a //e, a SmartPort card in SuperDrive mode off a //e. These
are the rules Slot Config's plan follows (`SlotConfigurationCoordinator::resolve`),
restated in `SessionMachine.cpp` (`slotPlanFits`); no POM2 writes such a file,
so the check only stops a crafted one. The rule Slot Config adds on top —
one card of a kind per machine — is not a property of the machine, and a
session keeps two Phasors in a //e.

**The ratchet.** `session_catalog` (`tests/session_catalog_test.cpp`) walks
every key of the slot catalog (`kCardTypes`, SlotCardCatalog.h) on every
profile, so a card added to the catalog is walked with no edit to the test.
Each machine is built the way the application builds it — the profile's slot
plan through `SlotConfigurationCoordinator::resolve`, every card through
`SlotCardFactory::create` with its configuration read from the settings (the
factory builds every catalog key since 2026-11-30; Slot Config only wires),
the media through `StorageCoordinator::restoreMediaFromSettings` — then run a
few frames, saved, loaded into a fresh machine of another profile, saved
again (byte-identical), and run on side by side with the original
(byte-identical). It also walks every Chat Mauve model, configured cards
(E-Z Color's jumper, the CCS 7710 and DAN ][ firmware choice, the Grappler+
and SSC switches, the TransWarp's DIP banks), every bay's write-back opt-in
flipped away from the process default, the machine options above and the
fresh-install slot maps; and, since 2026-11-30, the ThunderClock+ with its TP
interrupt armed under each accelerator (Zip Chip fast and slow, FASTChip //e,
TransWarp) on an NTSC //e, a PAL //e and a ][+, and every media-less card
once more on an accelerated //e (Zip Chip) and ][+ (TransWarp), each capture
asserted to be taken while the machine runs fast; each of those cards is also
saved with its accelerator fast and loaded IN PLACE into the same machine
running slow, and the other way round — the load must be the in-place one
(`EmulationController::lastSessionLoadPath`), recapture to the saved bytes
and run on in step with a machine rebuilt from the same file — and one
machine holding every speech chip keeps the speed menu at x2, slow motion at
50 % and 0.1 % and MAX through such a load with its recapture byte for byte,
keeps them as a factor through a rebuild from NTSC to PAL, ends a recording
and a playback of host input at the load, and refuses a malformed `BUSCLOCK`
with its bytes and its clock unchanged. The stimuli are checked at
the capture: the Porte Parole speaking, the clock's TP armed, the Passport's
6850 shifting a character out. A capture or a load that refuses fails the test with
the card's name and the refusal; so does a catalog key the factory cannot
build or that no profile could round-trip. The only tolerated outcomes are
success, a card the catalog says cannot exist on that machine (resolve()
drops it), and, in the second pass with no dumps, a ROM-gated card the factory
does not plug. ROMs come from `roms/` when the dump is there and from a
deterministic pattern otherwise, through the factory's resource locator; a
second pass gives the factory no dump at all. It runs under the suite's
protected media default like every test, and walks the media-carrying cards
again under the product's writable default inside the same process, through
the test seam `ScopedMediaWriteDefault` (`MediaWritePolicy.h`) — safe because
the only media it mounts are temporary files of its own.

Automatic resume uses the same capture restrictions. A refused capture is
retried at the next checkpoint by itself; **File > Automatic resume > Retry
with current configuration** is needed only when checkpointing is suspended
(a failed write, an unreadable pair of archives, a corrupt marker). A refused load leaves the active machine intact;
it does not replace an unsupported device with an empty slot. The one
exception is a rebuild whose final install fails after the running machine
has been taken down (an allocation failure while the session's media are
copied in): the session's configuration is then started from a cold boot, and
the error says so (a quick load keeps the machine you had as its undo,
`QuickSlots.h`).

## Wire layout and restoration

All integers are little-endian; maximum file size is 32 MiB, and maximum
CONTENT (the records below, uncompressed) is 32 MiB minus the 24-byte frame.

### The container (file version 8, 2026-11-30)

A save writes file version 8: the version-7 records below, compressed as one
zlib stream. The frame is the one every version has:

| Field | Encoding |
|---|---|
| Magic | Eight bytes, `POM2SESS` |
| Version | u32: 8 for every save; 1 through 8 accepted |
| Machine identity | Nonzero u32 profile identity |
| Payload size | u32, exactly file size minus 24 |
| Payload | version 8: encoding u8 (1 = zlib), the records' length once inflated u32, then a zlib stream (RFC 1950 header, RFC 1951 DEFLATE blocks, Adler-32). Versions 1-7: the records themselves, uncompressed |
| CRC32 | u32 IEEE reversed-polynomial CRC over all preceding bytes |

**Compatibility.** Every file of versions 1-7 still loads, unchanged. A POM2
older than the container refuses a version-8 file with "unsupported session
version" — it checks the version before anything else, so it never misreads
compressed bytes as records; a POM2 that meets a version above 8 says the file
was "saved by a newer POM2". The records inside are version 7's — kinds,
identities, states and the optional core sections `BUSCLOCK`, `PREWRITE`, `SSIPACE`, `WSKPOLL`, `D2STEP`, `D35FMT`, `HOSTPATH`, `DEBUGGER`, `DEBUGEXP`, `DEBUGEXT` and `RUNSTATE`,
which ride inside the compressed core exactly as before (an older reader's
"skip a section it does not know" no longer matters: it refuses the whole
file).

**Limits and checks, in order.** The CRC32 over the file (damage), the
encoding byte (only 1), the stated length against the content budget of
32 MiB − 24 BEFORE the one allocation the inflater makes — which is also its
bound: a stream that would write past it is refused on the byte that would
— then the inflate itself (block types, code completeness as zlib's
reference decoder `puff` requires, distances inside the output and inside the
window the header declares, stored-block
lengths), no byte after the stream, the inflated length equal to the stated
one, and the Adler-32 of the inflated bytes. Only then are the records
parsed, with every bound they always had (17 MiB core, 16 KiB identity, the
128 MiB media expansion across slots — a sparse block record is counted from
its header before its image is allocated, so 14 bytes claiming 32 MiB are
refused at the cap, not after the allocation). A session a user is handed cannot make
POM2 allocate more than a version-7 file of the same limit could.

**Determinism.** The compressor is POM2's own (`ZlibStream.h`, no library):
the same machine gives the same bytes on every platform and compiler — no
randomness, no floating point, ties in the Huffman build broken on the
symbol number, matcher parameters pinned. Round-trip tests compare
encodings byte for byte, and a decoded file re-encodes to itself. Any zlib
reads the stream (`python3 -c "import zlib…"`), and POM2 reads any
conforming zlib stream without a preset dictionary: one whose distances stay
inside the window its header declares (CINFO, RFC 1950 § 2.2). POM2 refuses
a distance past that window; zlib checks it only when built with
`INFLATE_STRICT`, and its reference decoder `puff` not at all.

**Where it runs.** Capture copies the machine under the controller lock;
encoding — the compression with it — runs after the lock is released
(`saveSessionFile`, `startInputRecording`), as the CRC always did. The
rewind ring and the SDK snapshot use `captureMachineState` directly and are
not compressed: rewind captures every frame.

**Sizes** (measured 2026-11-30 with `POM2 --ai-control` and
`/session/save` on the 1.2.7 tree, the fresh-install //e Enhanced PAL with
`A2FILECMD-DOS3.3-1.0.dsk` in drive 1, compressed with `ZlibStream`; times
on an Apple M-series, encode + CRC, before file I/O, for the compressed
container before the Disk II surface was stored once). "Version 8" is the
container alone; "v8, one copy" adds the Disk II record that keeps a writable
floppy once (below):

| Machine | Version 7 | Version 8 | v8, one copy | Save | Load |
|---|---|---|---|---|---|
| Fresh-install //e Enhanced PAL + DOS 3.3 disk | 684 454 | 110 420 | 77 882 | 1.8 → 6.6 ms | 1.8 → 3.0 ms |
| The same, DOS 3.3 disks in both drives | 1 152 673 | 175 436 | 110 456 | | |
| The same, RamWorks 1 MB | 1 913 258 | 115 210 | 82 319 | 5.1 → 8.7 ms | 4.9 → 5.1 ms |
| The same, RamWorks 8 MB | 11 088 298 | 124 619 | 92 265 | 29.4 → 24.3 ms | 28.9 → 20.7 ms |
| ][+ with a SoftCard (and the default map) | 680 307 | 107 084 | 74 586 | 1.8 → 6.5 ms | 1.8 → 2.9 ms |
| //e with Saturn 128K + Uthernet II + Workstation | 921 243 | 142 951 | 110 461 | 2.4 → 8.5 ms | 2.4 → 4.0 ms |

Where the bytes were: the core's MEX (aux RAM, language cards, every
RamWorks bank — 10.5 MB at 8 MB) compresses to 0.1 %; MEM to 37 %; ENV (the
machine ROMs) to 56 %; the Saturn's 128 KB to 157 bytes, the W5100's buffers
to 84, the Workstation Card's 64 KiB dump to about a third. A mounted
writable 5.25" disk was stored twice — the nibble capture inside the Disk II
runtime blob (the rewind's copy) and its media record, about 32 KB each once
compressed and farther apart than DEFLATE's 32 KiB window — until the record
kept it once (2026-11-30, below).

### The records

| Field | Encoding |
|---|---|
| Controller configuration | u32 length + bytes (up to 64) |
| Core snapshot | u32 length + existing ENV/CPU/MEM/MEX snapshot, plus a 1-byte NMI section while an /NMI edge is pending (1, or 2 = held for one more instruction), plus the optional 1-byte `IRQP` section for an IRQ boundary masked (1) or accepted (2) before an I flag change, plus the optional 1-byte `NOP1` section right after a 65C02's one-cycle NOP (these three follow MEX since 2026-12-14, and stood before MEM until then; a reader takes them anywhere), plus the optional `BUSCLOCK` section, plus the optional `PREWRITE` section, plus the optional `SSIPACE` section, plus the optional `WSKPOLL` section (a Workstation Card whose CPU stands right after a CLI, SEI, PLP or one-cycle NOP: u8 version 1, u8 count, then per card u8 slot and u8 decision, 1 masked, 2 accepted, +4 after the NOP; an older POM2 skips it), plus the optional `D2STEP` section, the optional `D35FMT` section (//c-class on-board 3.5" media), plus the optional `HOSTPATH` section (at most 128 entries of up to 4096 bytes; the whole core is up to 17 MiB), plus the optional `DEBUGGER` section, plus the optional `DEBUGEXP` and `DEBUGEXT` sections, plus the optional `RUNSTATE` section |
| Cassette (v7+) | u32 length + CTS state (magic `CTS` + byte 1) (up to 9 MiB); empty means no tape |
| Eight slot records | u8 kind + length-prefixed identity (up to 16 KiB) + state (within the 32 MiB content limit; 1 MiB in v1) |

Slot kinds are 0 empty, 1 Disk II, 2 Mockingboard A/C, 3 Sound II, 4 SNES MAX,
5 Slinky and 6 ThunderClock+ (v3+), 7 built-in serial, 8 IOU mouse,
9 Le Chat Mauve, 10 SmartPort and 11 onboard Sony media (v4+),
and 12 ProDOS HDV (v6+). Version 7 adds 13 CFFA, 14 TransWarp, 15 Phasor,
16 SSI263 Echo+, 17 S.A.M., 18 4play and 19 TMS5220C Echo+; 20 Porte Parole
(MEA8000) joined v7 on 2026-11-07 — a build older than that refuses a session
that carries it, with "invalid session card record", rather than misreading it
— and 21 Passport MIDI (MC6840 + MC6850) joined it later the same way, as
did 22 Mouse Card (AppleWin model), 23 Mouse Card (68705), 24 Grappler+,
25 Grappler (1981), 26 Apple Parallel Interface, 27 the synthetic printer
card, 28 VidHD, 29 Saturn 128K, 30 Videx Videoterm, 31 Videx UltraTerm and
32 E-Z Color on 2026-11-29; 33 Microsoft SoftCard, 34 SoftCard II, 35 ALS
CP/M Card, 36 Applicard, 37 Premium SoftCard //e, 38 Workstation Card,
39 Liron, 40 DAN ][ and 41 CCS 7710 joined the same day, and so did 42
Uthernet I, 43 Uthernet II and 44 FujiNet, numbered explicitly after them.
45 is the A.L.F. Apple Music II (2026-11-29) and 46 the Apple SCSI Rev C
(2026-12-11). 47 and 48 are the two Mountain Computer MusicSystem cards
(2026-12-28).
New kinds
are appended, never renumbered; an older reader's kind bound refuses them
with that message before any record is decoded, so the version stays 7.
Kind 2's identity is empty for a Mockingboard A/C and `02` for one of the
two Mockingboards a MEGA Audio emulates (2026-11-29; its state is the same
MBS2 blob with variant byte 2, and its T1 counter may hold -1, the `$FFFE`
cycle that card spends before reloading). A build older than it rebuilds an
A/C and refuses the record ("session card type/firmware differs").
With an optional MEGA Audio panel ROM, kind 2 identity is `02` followed
by exactly 2,048 bytes from the physical slot's $C800 window. The one-byte
form remains valid and restores without a panel even if a local dump has
since been installed. Older readers reject the extended identity.
Kind 2 identity `00 01` selects the optional held-byte readback on a
//c-class machine's internal connector. An empty identity keeps the
default readback. The register bytes retain the value until relatch.
Kind 2 identity `03` represents Sound/Speech I, followed by the card's
512-byte SC-01A phoneme ROM when it runs one, or by `00` when it runs none
(2026-12-22: the phoneme lengths come from that ROM, and without it each
phoneme ends one tick after its strobe, so the rebuilt card must run what the
saved one ran). `03` alone, as every session written before wrote it, still
loads and takes the loading computer's `roms/sc01a.bin`, as it always did;
any other length, or 512 bytes that are not the SC-01A (CRC), is refused. A
build older than this refuses the 2- and 513-byte identities ("invalid
session card identity"). Its MBS2 variant is 3. The state ends on the
SC-01A's input latch, waiting flag and 32-bit countdown (chip clocks, 720 kHz),
then, only when it is not zero, the 32-bit remainder of the bus-to-chip clock
division: 1.3.3 wrote none and refuses it. The first AY's registers are those
of a socket the card does not fit; 1.3.3 filled them, and they stay silent.
Six bytes after the two AY records hold the port byte, a pending-commit
flag and the remaining clocks (u32 little-endian). Restore resumes the
handshake. The analog filter history and queued samples start fresh.
Kind 17's identity is empty for the original S.A.M. (state empty: its next
write supplies the level) and `01` for the MEGA Audio's four-DAC S.A.M.
(2026-11-29; state `SAM4` + version 1 + the four DAC latches, 9 bytes, each
DAC re-held on its latch at load). Kind 45 (2026-11-29) is the A.L.F. Apple
Music II. Its default identity is empty. With a physical MEGA Audio
panel dump, the 2,048 bytes follow `01` for kind 17 or form the entire
identity for kind 45. The A.L.F. state is `ALF1` + version 1 + for each of the three
SN76489s its R0-R7 (u16 little-endian: dividers up to `$3FF`, attenuators
and the noise control up to `$F` / `$7`) and the register a data byte would
go to (0-7), 56 bytes, refused whole if any field is out of range. The chips'
counters and noise register are audio-side state, as the AY's are, and run on
after a load. A build older than either refuses the record.
Kinds 47 and 48 (2026-12-28) are the MusicSystem's card 1 and card 2, both
with an empty identity. Card 2's state is empty. Card 1's is `MCMS` + version 1
+ for each of the sixteen oscillators its frequency and pointer (u16
little-endian), waveform page and amplitude + the overall volume, the random
number, DMA on, interrupts on, the cycles left to the second enable, the
interrupt and fetch phases (u16 each), the next oscillator and the two partial
sums (i32): 120 bytes, refused whole if any field is out of range.
The Mockingboard 4c on a //c's internal connector is kind 2 with an empty
identity (`00 01` with the held-byte readback): its one-6522 wiring is
derived from the profile and slot.
Kind 9 (Le Chat Mauve)'s identity is its model (0 Féline, 1 Adaptateur //c,
2 Eve, 3 Video-7, 4 RVB Graph); a Video-7 whose DIP switches select a text
colour other than white adds that colour's lo-res index (6 blue, 9 amber,
12 green) as a second byte (2026-11-30). A build older than it refuses the
2-byte identity ("invalid session card identity"). The invert-bit-7 option is
a display preference and stays out.
Kind 28 (VidHD) has no identity; its state is the card's rewind blob
(`VidHDCard.cpp`). `VDHD` version 3 (2026-12-05) is 14 bytes: the magic,
the version, `$C022` SCREENCOLOR, `$C029` NEWVIDEO, `$C034` BORDERCOLOR,
`$C035` SHADOW, then `$C021` MONOCOLOR, `$C02B`, `$C068`, `$C06E` (the pause
mask, bit 0 always set) and the Control Panel's text phosphor (`$FF` none,
16 Green P31, 17 Amber P3); a record with a pause mask lacking bit 0 or any
other phosphor value is refused. A version-2 record (9 bytes: the first four
registers, written from 2026-11-29) still loads, the rest at power-on, and
is canonical in its own form. The card's Control Panel PREFERENCES (Video
Mode, Monochrome, scan-lines, borders: `vidhd_*` settings) are POM2's and
stay out, like the Chat Mauve's invert-bit-7; so does the card's per-frame
record of `$C022` / `$C034` stores along the beam, which a load restarts
from the restored registers. A build older than version 3 refuses the
14-byte record ("invalid session expansion card state").
Configuration v1 is four bytes: version, No-Slot Clock present, enabled and
slot (255 means no slot). Configuration v2 appends a socket-accelerator kind byte and one
parameter: 1 = Zip Chip + its boot-fast flag, 2 = FASTChip //e + its power-on speed
(0-40, the speed register's scale; FastChip.h). The chip's live registers travel in the
machine snapshot like the Zip Chip's. The Zip's record gains 32 16-bit addresses (version 3,
2027-01-01) once its program has used `$C05A-$C05F` unlocked; 1.3.5 refuses a session with them.
The ENV section carries the exact firmware and geometry used to build the
candidate; standalone `.pom2snap` loads continue comparing ENV without
installing it.
Slot 0 carries kind 11 on //c-class machines. On a slotted //e it is the
auxiliary slot, and carries kind 37 when a Premium SoftCard //e sits there
(2026-11-29); it is empty otherwise, and no other kind may occupy it — a
build older than kind 37 refused any card there. The language card lives in the core
memory snapshot. The Sony record contains three presence bytes followed by
three media blobs, one for each wired mechanism (v4). Version 5 follows
each media blob with a Sony write-state blob. SmartPort records contain
runtime state followed by fourteen media blobs; the identity binds the unit
count, controller mode and empty/3.5-inch/HDV bay topology (HDV requires v6).
Its first byte is the firmware: 1 = POM2's own, 2 = Apple's Liron dump, whose
4096 bytes follow the bay types (2026-11-29). The dump supplies only the slot
page's identity bytes and the `$C800` bank under the same HLE service
overlays, so the runtime record is identical. Identity 2 is refused on a
//c-class machine and in SuperDrive mode (the factory never builds either),
and by a build older than it ("invalid session card identity"). 3 is the
CFFA3000: POM2's firmware, no Liron dump, no SuperDrive mode, its eight
devices on fixed bays (no chain compaction) — rebuilt as a CFFA3000.
Built-in serial (kind 7) identity 1 is a //c port: 1, cable, DIP 1, DIP 2,
printer tap, modem lines tied, IRQ DIP, raw mode. Identity 2 is the expansion
card on a slotted machine: the same seven bytes, then a firmware flag and,
when set, Apple's 2 KB 341-0065-A EPROM. Its runtime record is the same:
the 17-byte `SSC1` blob, then — since 2026-11-29, only while a received byte
waits in the RDR — `01` and that byte (19 bytes; a build older than it refuses
those with "invalid session serial register state"). See [The cable is
unplugged](#the-cable-is-unplugged-kinds-42-44-serial-kind-7).

Since 2026-12-28, byte 13 of `SSC1` can preserve the pair of modem levels
held by a pending line interrupt. Bits 0–3 remain the four IRQ sources,
bit 4 the IIc keyboard strobe. With bit 7 set, bits 5–6 give DCD and DSR
in STATUS polarity, even when both are zero. Otherwise the loader takes
the levels from the restored wiring. Ordinary sessions with implicit levels
keep the earlier encoding. Older session validators reject records carrying
an explicit pair because they mask those bits and compare the result
byte for byte. The record length stays 17 or 19 bytes.

CRC detects damage, not intentional forgery. The loader still validates all
lengths, type/firmware matches and nested state after checksum verification.
Disk II timelines and VIA counters receive semantic bounds as well, so an
otherwise canonical blob cannot request an unbounded clock catch-up or
overflow a signed timer on the next advance.

In the 25-byte 6522 record, byte 21 keeps T2 armed in bit 0. Bits 2–1
encode the next T2 clock when the shift register uses T2. Value 0 counts,
1 reloads the low latch after a borrow and 2 completes the initial transfer
over a byte boundary. The last two require a stored counter low byte of
0 and 1 respectively. Old records use only bit 0. Older readers cannot
reproduce a save made on either of those transitional cycles.

Disk II state contains its existing runtime blob followed by two embedded
media blobs. Bit 3 of the blob's sequencer byte (since 2026-12-12: the CPU has
written since Q6 rose) is set only without Apple's P6 and between a byte's
store and the `$C08C` after it; 1.3.2 and older refuse a record carrying it. **The surface is stored once** (since 2026-11-30): the runtime
blob is the rewind's `D2S1` form, whose per-drive capture flag is followed,
for a loaded writable nibble disk, by an 8-byte identity and the drive's
whole surface (35 × 6656 nibbles and 35 owed-to-the-file flags) — the copy a
rewind rolls a nibble write back with. The drive's media record (`DMS`
around `DRO1`) carries the very same tracks, so a session writes flag **2**,
the identity and no surface; the loader rebuilds the flag-1 form from the
drive's media record (owed flags clear) before any check, so every check and
the restore read exactly what they read before. A flag 2 on a drive whose
media record holds no writable nibble surface (empty, WOZ, protected) is
refused ("invalid session Disk II surface reference"). Files written before
carry flag 1 and both copies and load as they did; their two copies are equal
by construction, and a file whose copies differ was, and still is, refused by
the canonical round trip (the changed track comes out owed). The in-flight
write burst and the write framing stay in the runtime blob; a WOZ never had
the runtime copy. The SDK state (libretro save states) keeps writing both
copies. A build older than this refuses a flag 2 (its length check fails and
the canonical round trip refuses the record) — and it refuses version 8
files outright anyway. A media blob is `DRO1`, a presence byte, then (when present)
sectors-per-track, sector order and nibble-format bytes plus 35 × 6656 raw
nibbles (since 2026-12-13 a sector image's last slots are `$00`, past one
revolution; a file with sync bytes there loads with its longer track). Empty blobs are exactly five bytes. No host paths or write-back jobs enter the media records (a source path, when recorded, is the separate `HOSTPATH` section below).

The `BUSCLOCK` section (2026-11-30) follows the machine's sections: nine
IEEE doubles, little-endian (72 bytes). The first is the accelerator
multiplier the cards were last fanned out at (`SlotBus::cardClockMultiplier`,
set by every clock fan-out), put back before any card takes its record (see
"The clock a load starts at" above). The other eight, one per slot 0-7, are
the fraction of a slot-bus tick each card's divider carries (`SlotBusClock`,
`busClockFraction`: the Mockingboards, the Phasor, the Passport MIDI, the
68705 mouse, the //c IOU mouse, the E-Z Color, the Disk II's motor clock), applied after every
card has taken its record. The section is written only when the multiplier
is not 1 or a carry is not 0, which only an accelerator makes. Before it the
carries were left out, and a 6522, 6840, 68705 or VDP restored under an
accelerator ran one tick off the saved timeline. **Compatibility:** an older
POM2 skips it and restores as before (stock clock, carries at 0); a file
without it loads on the multiplier 1 — right for every file this POM2
writes, and what a file from an older POM2 always loaded on. A reader that
knows it refuses the whole session ("invalid session bus clock section"),
with the machine and its clock untouched, when it appears twice, is not 72
bytes, holds a multiplier outside [1/64, 64] or a carry outside [0, 1) (a NaN
fails both), or holds only the stock values.

The `PREWRITE` section (2026-12-02) follows `BUSCLOCK` and is written only
while a Disk II controller is writing to a sector image (`.dsk`/`.do`/`.po`:
selected, turning, Q7 high): the copy of each track that write reached, as
the write found it, so a disk restored mid-sector and then saved or ejected
keeps the sector being written as it was before the write, instead of a
save refused on a sector that does not decode (`DiskIICard_Cycles.cpp` has
the model). The SDK state (libretro save states, run-ahead and rewind) carries
the same section at the end of its machine snapshot, its format version
unchanged at 4. Payload, little-endian: version u8 (2), entry count u8
(1-7), then per entry slot u8 (1-7, ascending, each once), length u32 and the
card's record: drive u8 (the one being written), track count u8 (1-35), then
per track, in the order the write reached them, track u8 (0-34), the card
time of the copy u64 (not decreasing, not past the restored card's), and the
stretch of the copy that differs from the track as the state holds it —
start u16 (0-6655), length u16 (0-6656; 0 when they are equal) and that many
nibbles from start on, across the index (the track's own last slot); then, in version 2 (2026-12-02),
the last slot the write laid on that track through the legacy nibble gate,
u16 (0-6655; 0xFFFF unknown — the bit-level sequencer reads it off the write
framing the state carries). Version 1 has no such field and still loads,
the last changed nibble standing in. Only tracks the image has are recorded
(0-34): a write with the head past track 34 carries none, and the count
stays within 35. The restored track with that
stretch laid over it is the copy, so a sector costs a few hundred bytes and
an idle drive nothing. A write cut while its disk stays in the drive — the
drive deselected with Q7 high, the spindle stopping under it — has already
put the unfinished sector back in the image when it was cut, so a state
saved after that needs no record and carries none for that drive (the drive
selected instead, if the write goes on there, carries its own). **Compatibility:** an older POM2 skips it and restores
as before, with no copy (a sector image then refuses the part-written sector
until the program rewrites it); a file without it loads the same way. A
reader that knows it refuses the whole session ("invalid session PREWRITE
section", "invalid session Disk II pre-write record"), the machine
untouched, when it appears twice, has a version other than 1 or 2, a slot out of order,
out of range or holding no Disk II, an entry for a drive that is not being
written or holds no sector image, a track out of range or twice, a time out
of order, a stretch past the end, a byte after the last entry, or an entry
that does not come back out byte for byte from the drive it restores.

The `SSIPACE` section (2026-12-12) follows `PREWRITE` and is written only
while an SSI263 (a Sound II, an SSI263 speech card, a Phasor) is inside a phoneme
whose rate a program changed: where that change left the period, which no
card record holds. Without it the restored chip asked for its next phoneme
early (55 ms in the measured case) when a program changed the phone or the
rate again before the period ended. The SDK state carries the same section at
the end of its machine snapshot. Payload, little-endian: version u8 (1),
entry count u8 (1-7), then per entry slot u8 (1-7, ascending, each once),
length u8, and the card's record: its 4-byte tag (`MBA`, `EPA` or `PHA` and a
NUL) and five u64 per chip (a Phasor has two) — uniform flag, period ticks,
running slot, slots after it, slot length. **Compatibility:** an older POM2
skips it and restores as before. A reader that knows it refuses the whole
session ("invalid session SSIPACE section"), the machine untouched, for
another version, a slot out of order or holding no such card, a value the chip
cannot produce, chips that are all uniform, or a byte after the last entry.
Pinned by `ssi263_smoke` and `session_catalog`.

The `D2STEP` section (2026-12-24) follows `WSKPOLL` and is written only while
a Disk II has a head step that a magnet pattern may still cancel (within 256
cycles: `DiskIICard::seekPhaseW`), or whose click has not sounded yet, or
while a drive's phase lines are not what the controller's latch gives back.
Without it a session saved between the two magnets of the //c firmware's
addressing pattern came back with the head half a track off. The SDK state
holds the same in its Disk II timing record. Payload, little-endian: version
u8 (1), entry count u8 (1-7), then per entry slot u8 (1-7, ascending, each
once) and the 20 bytes a rewind frame carries: the tag `D2P` and a NUL, the
card time of the step u64, and a u64 holding, a byte each from the lowest,
the drive (1-2, 0 none), the quarter-tracks it left and reached, whether its
click is due, and the phase lines of drives 1 and 2. **Compatibility:** an
older POM2 skips it and restores as before, without the cancellation; a file
without it loads the same way; a version other than 1 is read as "not
recorded". A reader that knows it refuses the whole session ("invalid session
D2STEP section", "invalid session Disk II head step"), the machine untouched,
for a slot out of order or holding no Disk II, a length that does not match
the count, a value the card cannot hold, or a step later than the card's own
time. Pinned by `session_writable_media`.

**A recorded path on another machine is never followed** *(2026-12-01)*: a
path in `HOSTPATH`, or a symbol / source-map path in `DEBUGGER`, that is
network-shaped — UNC (`\\host\share`), `\\?\`, `//host/…`, `/net/…` (on
a Mac also `/System/Volumes/Data/net/…`, the data-volume spelling),
including a relative spelling that normalises to one — is recognised from
its text, before any file call, and reported as not opened; the drive keeps
its embedded copy. A local path whose symbolic links (on Windows, links and
junctions) lead to one is refused the same way: each link is read, never
followed. On macOS and Linux the walk goes from directory descriptors, and
it also stops before any lookup in an automounter map that takes any host,
however the path got there: on a Mac the map the directory's own `fstatfs`
names (`-hosts`, behind `/net`); on Linux the map `/proc/self/mountinfo`
names for the directory's device — an indirect `-hosts` map or a program
map such as `auto.net` or `auto.smb` (named by its path, or by a bare name
the automounter finds in `/etc/autofs` or `/etc`), a map file this process
cannot read (a sandbox whose `/etc` is not the automounter's, or a bare
name in no map folder while `nsswitch.conf` names files only), and the FUSE
automounters smbnetfs and afuse — whatever folder it is mounted on or bound
to, while a map of home folders (a file of entries, or one from NIS, LDAP
or SSS), a direct trigger and the mounts below a host already chosen pass.
A link's target is read into a fixed 64 KiB buffer, whatever size its file
system reports. On Linux a `/proc` link with an absolute
target (`/proc/<pid>/root`, `cwd`, `fd/<n>`) is not followed either: the
kernel follows the object it names, perhaps in another mount namespace, not
its text. A folder on the way that the walk cannot look up is reported
missing and not followed (the kernel may read the text otherwise:
`/.nofollow/…`). On Windows it walks the text as Win32 normalises it
(`GetFullPathNameW`), reads each symbolic link and junction (a volume's own
`\\?\Volume{…}` name included) without following it, and compares names
regardless of ASCII case — then, for the working directory's own link, the
entries themselves (volume and file ID), so in a folder made case-sensitive
a `PROJ` link beside the working directory `proj` is not taken for it. A drive letter the user mapped to a share is the
user's own choice and is not refused; a link to that letter passes with it,
while a link naming the share itself (`\\host\share`) is refused even from a
working directory on the letter (the walk does not ask which share a letter
names). Both rules run against the real thing in CI: the Linux job mounts a
live `-hosts` map and a program map at folders not called `net`, and
`session_machine` shows a refused path was never looked up (the program map
logs every key it is asked for); the Windows job maps a drive letter to a
share of its own and checks the letter, the share's spelling, both links and
the HTTP fence end to end. Over HTTP
(`/session/load`, `/program/load`) only the text is screened first; every
recorded path must then pass the same fence as a path given directly in
the request, which walks its links, and a refused one is "outside the
allowed folder" whether it exists, or where its links go, or not.

The `HOSTPATH` section (name padded to the snapshot format's 8 bytes) comes
after the machine's sections, `BUSCLOCK`, `PREWRITE`, `SSIPACE`, `WSKPOLL`, `D2STEP` and `D35FMT` (only `DEBUGGER`, `DEBUGEXP`, `DEBUGEXT` and `RUNSTATE` may follow it). Payload, little-endian: version u8 (1), count u8
(1-128), then per entry slot u8 (1-7 a card's drive or bay, 0 the //c-class
on-board Sony drives), drive u8 (0-based: 0-13, 0-2 for slot 0), length u16
(1-4096) and that many bytes of UTF-8 with no control byte. **Compatibility:**
every snapshot reader skips a section it does not know, so a POM2 that reads the file's version but
not this record restores the session and ignores the paths; adding it changed
no format version. A reader that knows it refuses the WHOLE session when the record is
malformed — a second `HOSTPATH`, another version, a zero count, a drive out of
range, a duplicate drive, an empty or overlong path, invalid UTF-8, a NUL or
other control byte, a length past the end or a byte after the last entry —
and no byte of a path ever reaches a file call before that check.

The `DEBUGGER` section (`SessionDebugger.h`) is the last section of the core except `DEBUGEXP`, `DEBUGEXT` and `RUNSTATE`,
written only when the debugger holds something. Payload, little-endian:
version u8 (1); u16 breakpoint count, each u16 address, u8 bank kind, u8
index, u8 segment, u8 flags (bit 0 condition, bit 1 gate), then the condition
when flagged (u8 register A/X/Y/P/SP/PC, u8 compare = ≠ < ≤ > ≥, u16 value,
u16 mask) and the gate when flagged; u16 watchpoint count, each the same
address and bank, u8 access (1 read, 2 write, 3 both), u8 flags (bit 1 gate),
the gate when flagged; u32 length + the Watch list's text (at most 64 KiB, no
NUL); u8 mark present + u64 cycle mark; u16 length + UTF-8 symbol-file path,
u16 length + UTF-8 source-map path (empty, or the `HOSTPATH` path rules).
The writer preserves watchpoint order up to 65,535 entries. Above that limit
it takes unqualified watches first, preserves order within each group and
logs how many entries it omitted. Disabled indices refer to the saved order.
Only version 1 is written, and never bit 2: v1.3.2 refuses a session over
anything else here. Version 2 (which added what `DEBUGEXT` holds for the
symbol files) and bit 2 were written by development builds of 2026-12-13 and
14, and are still read. A
gate is u8 beam window on, u16 V min, u16 V max, u8 H min, u8 H max, u8 value
test on, u8 compare, u8 value, u32 passes to let go by. **Compatibility:** as
`HOSTPATH` — an older POM2 skips it; a reader that knows it refuses the whole
session when it is malformed (another version, a bank qualifier the debugger
cannot write — its text form must round-trip — a register, compare, access or
flag out of range, a NUL in the Watch text, an invalid path, a length past
the end, a byte after the last field), before any state is replaced. The
bank kind written is always a physical one (0-9). Kind 10, the A15-inverted
access `aux0a15`, is read for the files of the first build that knew the
Premium SoftCard //e's flip, which wrote it for an address no such access
reaches: an entry of that kind is filed under the cell it reaches, or left
out when it reaches none, and the session loads.

The optional `DEBUGEXP` section immediately after `DEBUGGER` contains
version u8 (1), followed until the end by increasing breakpoint indices
(u16, zero based), expression lengths (u16, up to 512) and expression
bytes with symbol references resolved to decimal addresses. Earlier
readers skip this section and apply the simple register condition. A reader
that knows it refuses the whole session ("invalid session debugger record")
when an index is not increasing or not below the
`DEBUGGER` record's breakpoint count, an expression is longer than 512 bytes or
does not compile, or the breakpoint it names carries no condition. An entry for
a breakpoint the reader left out (one that names no cell, or a second entry
for a cell already listed) is skipped. A version other than 1 is not guessed:
the section is ignored (since the build after v1.3.3, which refuses the
session there).

The `DEBUGEXT` section follows `DEBUGGER` and any `DEBUGEXP`, and is written only when there is
something to say: the breakpoints and watchpoints switched off, and the symbol
files past the first. Payload: u8 version (1); u16 count and that many u16
indexes, ascending, into `DEBUGGER`'s breakpoints; the same for its
watchpoints; u8 first symbol file on; u8 count (0-15), then per extra file u8
on and a u16-length path under the same rules, in priority order.
**Compatibility:** v1.3.2 skips it and has those breakpoints switched on; a
reader that knows it refuses the whole session when it is malformed, and
ignores a later version (a first byte other than 1).

The `RUNSTATE` section (`SessionDebugger.h`) follows `DEBUGGER` when there is
one, written with every `DEBUGGER`-enabled save (the saves a person makes:
File > Save session, `--session-save`, `/session/save`, quick saves, the
browser's checkpoints), whether or not the debugger holds anything. Payload:
u8 version (1), u8 state (0 running, 1 stopped). Its own section rather than
a field of `DEBUGGER`, because that record is refused whole when its length
changes. **Compatibility:** an older POM2 skips it and keeps its own run
state; a reader that knows it refuses the whole session when it is malformed
(empty, version 1 with a length other than 2, a state above 1); a later
version (a first byte other than 1, the section at most 4 KiB: a longer one refuses the session) is read as "not recorded", its state not
guessed.

Version 2 adds `DWO1` followed by the original canonical WOZ bytes, bounded
at 16 MiB per WOZ payload. The normal WOZ decoder validates these in memory,
including its own CRC when nonzero, without opening a host path. The full
file still has a 32 MiB cap; larger sessions are refused, not truncated.
Decoded media storage across slots is limited to 128 MiB. Version 1 keeps
its original limits and rejects WOZ records; old read-only nibble sessions
remain loadable. Version 2 WOZ sessions also remain loadable. New saves use
records of version 7 in a file of version 8 (above). Version 3 binds Slinky state to the exact 4 KB ROM image and the
clock to its slot/expansion ROM bytes. Version 4 adds //c-class devices and
protected 3.5-inch media. Version 5 adds writable/dirty media and their
write framing. Older readers refuse the new version.

A 3.5-inch media blob starts with `D35` and byte 1, a type byte (0 empty,
1 raw 400K, 2 raw 800K, 3 raw 1.44M, 4 WOZ2, 5 MOOF), then a u32-length
payload. Captures retain their canonical container, bounded at 16 MiB;
raw/2IMG images store their decoded blocks without host paths or wrappers.
All restored media acquire a private `(session disk)` name and host notch.
SmartPort runtime media hashes are rebased to that name so an in-progress
transfer survives without referring to the source path.


Version 5 writable/modified media use `DMS` + byte 1, a protection byte,
then a u32-length legacy media payload (`DRO1` / `DWO1` / `D35` + byte 1).
Protection bits 0, 1 and 2 preserve the container lock, host notch and
write-enable policy. Unknown bits and attempts to clear a capture's own
header lock are rejected. Disk II appends a u32-length framing blob:
35 records of 32 bytes (next cycle u64, nibble index i32, shift byte u8,
shift count u8, origin u64, next cell i32, held-valid/bit u8/u8, held cell i32).
The decoder bounds clocks, indices and shift counts before applying them.
This retains partial nibble/cell writes across controller flush boundaries.
Sony write state (`SWS` + byte 1) carries the active write gate, latched
track/head, write cursor tick/cell, cached track/head/revolution period and
length-prefixed 0/1 cells. Raw GCR blocks do not yet contain an incomplete
written sector; this cache and cursor let the next IWM window continue it.
Byte 2 adds, after the cells, the start tick i64 and the bit count i64 of the
write, and is written only while its first 65536 bits or more are on the track
and a whole turn is not: 1.3.3 refuses that record, and only that one.
Only write-related caches are included, with a 1 MiB cap per mechanism.
The cache is restored after the core MEX and media commit without issuing
mechanical events. Legacy v4 records retain the prior mechanism contract.
The Sony MECHANISM record inside the memory snapshot (`SONY`, the head, side,
motor, latches and strobe cycle) stays **version 1**. Since 2026-12-02 it may
carry an optional 8-byte tail after the 18 bytes 1.3.0 knows: the revolution
anchor i64 (the CPU cycle cell 0 was under the head), written only while a
disk is in the drive and turning, so a restored drive reads the same cells at
the same cycles. A record without it (a stopped or empty drive, an older
build) has none, and the drive
adopts the IWM's restored attach cycle at its next read — what every read used
before. POM2 1.3.0 and older read the record (they check `version <= 1` and a
minimum length, and ignore the tail); the build of 2026-12-02 that wrote
version 2 (main 8c6b8892) made every session and snapshot unreadable to them,
and its version-2 records still load here. Pinned by `smartport_35_smoke`.
**The one exception:** a Liron session (kind 39) saved while one of the
card's own Sony mechanisms is turning (bus responder off, motor on). 1.3.0
compares the Liron's first record byte for byte with what it writes back
(the canonical round trip), and that record holds the mechanisms: the tail
makes them differ, so 1.3.0 refuses that session. With the bus responder on
(the default) the Liron writes its mechanisms without the tail, and the record
is 1.3.0's: the mechanisms DO turn there — the firmware's presence probe
(PH1 + LSTRB) strobes MotorOn into them at every boot scan, and the IWM's
walker anchors a disk mounted later — but their angle is not the chain's, and
a restore re-seeds it from the IWM's attach cycle as every restore did before
(`LironCard::appendSnapshotState`; pinned by `smartport_bus_handshake`).

The IWM's own record (`IWM2`, inside the //c-class memory snapshot and the
Liron's `LIR2`/`LIR3`) may end in two optional tails. The first is 17 bytes:
the CPU count it last converted from, the cycles an accelerator above stock ran
past the 7M crystal, and an anchored flag. The second, since 2026-12-22, is 8
bytes: the crystal cycles a CPU set below stock (a Zip Chip at `$C05D = $84`)
did not count. It is written only while non-zero, so any other state is the
1.3.3 record byte for byte; 1.3.3 refuses a record that carries it.

**UniDisk capacity history** (2026-12-20). A bus that remembers a
400K disk writes `SPB4`, adding a little-endian u16 bay mask before the
final eight-byte medium identity. Older readers cannot decode this variant.
With all bays at the 800K default the writer still emits `SPB3`. Readers
accept `SPB1` through `SPB3` with that default. The HLE SmartPort card
stores the same flag in bit 15 of each stream offset. Readers already
take that offset modulo 512. The flag changes STATUS only.

Optional core section `D35FMT` (2026-12-02): the DiskCopy format byte each
//c-class on-board Sony medium declares (`Disk35Image::declaredFormatByte`: a
POM2 2IMG's creator chunk), which the session's raw block record drops with
the 2IMG envelope — the 3.5" drive lays a $24-declared disk out 4:1 whatever
its volume says. u8 version (1), u8 count (1-3), count × { u8 drive (0-2,
ascending), u8 byte }; written only when a medium declares one, in sessions and
in SDK states. The `D35`/`DMS` records themselves are unchanged: their 1.3.0
reader is strict (`r.done()`), so a trailing byte there would refuse the
session. An older POM2 skips the section and lays such a disk out from its
volume. Pinned by `session_iic`.

Disk II's nibble runtime path hashes are rebased to the private medium name,
like SmartPort hashes, so the embedded write state can resume.

Capture serializes current WOZ/MOOF tracks using a private copy; it neither
changes the source's dirty flags nor submits file I/O or advances its
irreversible-write epoch. Restored writable disks carry an explicit RAM-only
persistence mode, which gates every take-writeback/autosave path regardless of
future write-enable or notch changes. Their data enter subsequent checkpoints.

Version 6 block media use `BMS` + byte 1, flags u8 (header lock, host notch,
write-enable in bits 0–2), loaded u8, block count u32 and record count u32.
Each record is block index u32, dirty u8 and 512 payload bytes. Records must
be strictly increasing, within geometry, and either dirty or nonzero. Omitted
blocks are zero; dirty zero blocks remain explicit. Geometry is bounded at
65536 blocks (32 MiB), with the same aggregate 128 MiB expansion limit.
2IMG container metadata is omitted after decoding; its protection flag is
preserved. ProDOS HDV records contain a runtime blob and two media blobs.
The runtime blob is 9 bytes, or 521 (`HDV3`) when the session was saved inside a
block write; builds before 2026-12-30 refuse the second.
Their identity is the card's slot ROM. The loader ignores `$CnFC-$CnFD` in
the saved identity because some builds captured the mounted size there.
The guest reads the size from the restored media. A machine rebuilt for the
session gets the saved page: the one of v1.3.2 differs from today's, and the
CPU may stand in it. The other way does not work: v1.3.2 builds the card with
its own page and refuses a session saved since (`session card type/firmware
differs`; checked 2026-12-17 with the published v1.3.2).
SmartPort uses these block records in HDV bays and existing floppy records
elsewhere. The complete archive still has a 32 MiB ceiling: dense HDVs or
large combinations can exceed it and are refused without truncation.
v6 did not capture host-folder volumes. v7 captures their current block
contents as detached media: directory paths and synchronization policy are
not serialized, and restoration never reopens or syncs the original folder.
Pending background or captured host commits
prevent capture/replacement until their payloads are released. Restored block
volumes suppress autosave, explicit flush, detach commits and destructor
write-back even if the write-enable policy is subsequently changed.

Capture copies state under the controller lock; encoding, CRC and file I/O
run unlocked. Load reads/checksums/decodes unlocked, then rechecks the live
configuration under the lock. Every card/media record is prepared and checked
using detached decoders before the core's existing non-mutating preflight.
Only a successful core restore is followed by card/media commit. Disk II's
IWM rebinding stays in restore mode, avoiding a sync or write flush over the
new media. Successful controller loads clear the abandoned rewind/debug/audio
timeline. Rejected loads preserve it.

`session_snapshot` also saves a Disk II mid-read and mid-write on a .dsk (both
drives), a .nib and a WOZ, loads it into a fresh machine and runs both cards
on through the same accesses: the same bytes read, the same tracks written,
the same record recaptured; the one-copy record is exactly the released one
less the surfaces, the released form prepares to the same state, copies that
disagree are refused, and a flag 2 with no surface behind it is refused.

`session_snapshot`, `session_file_picker`, CLI parser/runner tests and the HTTP server smoke test
exercise the path. The session test removes the original floppy before load,
compares resumed Disk II reads, resumes CPU execution, checks 13-sector/nibble
media and verifies corruption/type/firmware/dirty-media refusals. WOZ checks
cover both drives, sparse quarter-tracks, non-byte-aligned bit lengths,
nonstandard timing, FLUX transitions, host-notch protection, records above
1 MiB, unchanged recapture, legacy v1 restore and invalid nested WOZ data.

`session_iic` covers NTSC/PAL //c and //c+, built-in ACIA/IOU/4c/RGB state,
SmartPort partial reads, onboard media, missing source files, checkpoint
reloads, capture media and non-mutating rejection of malformed records.

`session_writable_media` covers dirty Disk II and raw/captured 3.5-inch media,
partial nibble writes, absent host writes, repeated checkpoint rollback and
legacy refusal. Writable WOZ/FLUX and combined //c+ media are covered by
`session_snapshot` and `session_iic`. The Chrome smoke mounts a writable nibble
image, checkpoints it, deletes its source and compares the complete archive
after IndexedDB reload.

`session_block_media` additionally checks sparse 32 MiB HDVs, both ProDOS
HDV drives, mixed SmartPort chains, partial transfers, source independence,
2IMG locks, dirty zero blocks, malformed-record atomicity and dense-image
refusal. The Chrome persistence smoke compares whole archives after deleting
both floppy and HDV source files and reloading their IndexedDB checkpoints.


## Version 7 device records

CFFA identity is a loaded flag followed by its complete 4096-byte EEPROM.
Its state is a length-prefixed CFA1/ATA runtime (the rewind blob's CFA2
form adds the EEPROM, which a session already carries in its identity), one taskfile-advance flag,
and a length-prefixed block medium (magic `BMS` + byte 1). This extra flag distinguishes
IDENTIFY from READ/WRITE without changing the rewind format.
Bit 3 of the ATA phase byte records a rejected CHS translation. Older
sessions have this bit clear. Older readers cannot restore a session
with the bit set because the runtime fails their canonical encoding check.
TransWarp identity is empty or its 4096-byte firmware; volatile state uses
the existing versioned snapshot, including displaced motherboard ROM.
Its slow-window count reaches half a second since 2026-12-25; 1.3.4 clamps it
near 2,900 cycles and refuses a session saved with more. Version 3 (2027-01-01)
appends nine bytes: the 16ths of a cycle left over and the 6502 cycle its last
1 MHz access ended on. 1.3.5 refuses any session with the card fitted since.
Sound II (MBS3), Echo (EP2) and Phasor (PHS3) retain their record sizes.
In each trailing SSI-263 record, sessions encode the latched phoneme in
the playback field and zero the PCM offset and fractional resampler.
Loading a session written with a live cursor validates its card record and
restarts host playback using the same rule. Rewind keeps the live cursor.

Other v7 cards use their existing snapshot formats; their identities are
empty except where this file says otherwise (the MEGA Audio's S.A.M. `01`,
and a MEGA Audio panel dump on kinds 17 and 45).
Each is decoded on a detached validator and must round-trip canonically;
Phasor timers are range-checked before loading.

The cards added on 2026-11-29 carry a version byte (1), their configuration
and their firmware verbatim in the identity, and are rebuilt from it alone:

| Kind | Identity | State |
|---|---|---|
| 22 Mouse Card, AppleWin model (`mouseaw`) | 1, //c-host flag, the 2 KB 341-0270-C EPROM | the `MAW1` rewind blob (91 bytes: PIA latches, command buffer and cursor, mode/status, position, clamp window, buttons and their previous values, frame length, TIMEDATA rate, IRQ level, the MC6821) + the next VBL edge, u64 CPU cycle (all ones = not phased) |
| 23 Mouse Card, 68705 (`mouse`) | 1, the 2 KB EPROM, the 2 KB 341-0269 MCU image | the `MSE1` blob (181 bytes: ROM bank, PIA↔MCU port shadows, quadrature counters, MCU pacing, the whole M68705P3, the MC6821) |
| 24 Grappler+ | 1, ROM-present flag, S1 printer-type DIPs (0-7), S1:1, then the 4 KB EPROM when present | `GP` 1: `$C800` bank, ACK latch, IRQ disable, held-byte flag + value (8 bytes) |
| 25 Grappler (1981) | 1, the 2 KB EPROM | `GPC` 1: data latch, /STROBE, ACK latch, held flag + value (9 bytes) |
| 26 Apple Parallel Interface | 1, SW1:6, the 512-byte PROM | `PIC` 1: data latch, autostrobe, ACK latch, IRQ enable, firmware page, held flag + value (11 bytes) |

A mouse or 1981 card whose firmware is absent never reaches a slot, so one
has no record (refused as unsupported); a Grappler+ without its dump runs
POM2's stub page and records the ROM-present flag 0. The loader requires the
exact length and a canonical round trip on a detached card, the frame length
the machine's beam gives (20280 PAL, 17030 NTSC), mouse positions in
0-$FFFF and a VBL stamp below 2^61; the held-byte flag must be 0 — a held
byte is refused at capture, and loading one would print it at once. Not
saved, deliberately: the host pointer (the mice's host counters and button;
the `MSE1` blob keeps a `lastAxis` trace of the counter, which nothing reads
back) and the whole printer side of the
cable — the ImageWriter's paper, buffer, escape-sequence parser and the BUSY,
SELECT, paper-out and connected lines. A restored parallel card talks to the
printer as the host has it now; a capture taken mid-escape-sequence sends its
tail to that printer's current state, as moving a real Apple to a printer
already powered on would.

### The cable is unplugged (kinds 42-44, serial kind 7)

The cards wired to the outside world save their bus-visible state; the host
side of their cable — TCP connections and listening sockets, the NAT's flows
and DHCP lease, a telnet peer, a VSDrive host, a host serial port, the FujiNet
relay — is not in a session and is never put back as though nothing had
happened. **A loaded card is what the guest would find had the cable been
pulled at the save and plugged back in at the load**, and "pulled" is what
each device already shows when its link goes: no register value is invented
for it. The transform is applied at capture, so the file is exactly what a
load gives (a recapture is byte-identical) and a record claiming a state no
unplugged card can be in is refused. A live link never refuses a save.

What the cable is plugged back INTO is the host's: the restored card takes
the Ethernet backend (`ethernet_backend`), the loopback fence
(`uthernet_allow_loopback`), virtual DNS, the FujiNet transport and an SSC
listener or VSDrive host from the settings of the computer that loads it, as
Slot Config gives them (`NetworkCardSettings.h`), and links and listeners
start after the load with no lock held. A frontend with no settings (the
headless runner, the libretro core) gives the card what no setting has
touched: host sockets for the W5100, the "none" backend, closed fences, an
SSC transport that is not listening, no FujiNet link. Loading in place over
the same machine keeps the live card's host side as it is — whatever its
accelerator is doing at the time (see "The clock a load starts at").

| Kind | Identity | State | At the load |
|---|---|---|---|
| 42 Uthernet I | 1, the configured MAC (6) | `C8S` 1, the CS8900A rewind blob (`A098`, 4194 bytes, v3 normally or v4 with a pending counter report. The last byte contains the staged-frame flag in bit 0. In v4 bits 1 and 2 mark RxMISS and TxCOL reports. Older readers reject v4. A session saved before 2026-12-22 holds `A098` v2, 4193 bytes, then that flag — the same bytes, the version aside, and it still loads), frame count u16, per frame: length u16 (1-1518), flags (hashed, IA match, broadcast, multicast, buffer CRC, IAHash override, reserved, explicit FCS), hash index (0-63), the bytes — at most 4096 bytes in all; then the poll phase u16 (< 2048) | The frames the chip took off the wire before the save are in its 4 KB buffer memory and are read on. LineST is not saved: the chip derives it at each read from the backend attached at that moment (`Cs8900aDevice::lineStatus`), so a restored card reads "link failed" until the loading host attaches a backend that moves frames, then LinkOK. |
| 43 Uthernet II | 1 | `W5S` 1, 2 or 3, MR, the indirect address u16, the common registers ($0000-$002F), the four socket banks ($0400-$07FF), the TX and RX buffers ($4000-$7FFF), per socket: RX write cursor u16, RX size u16, Sn_SR, Sn_IR; then the poll phase u16 (< 2048) — 17 489 bytes | A socket that had a peer (SYN_SENT, ESTABLISHED, CLOSE_WAIT, FIN_WAIT, LAST_ACK) is SOCK_CLOSED with Sn_IR TIMEOUT, the datasheet's lost-peer answer; the bytes already in its RX ring still read. UDP, INIT and LISTEN sockets get their host socket back on the card's first access, through the guest's own OPEN / LISTEN path; IPRAW and MACRAW go on through the backend. |
| 44 FujiNet | 1 | `FNS` 1 | Every call answers $28 "no device" — the dropped-link answer — until a transport reconnects and enumerates; the built-in N:'s channel is closed. |
| 7 Super Serial Card | as above | the `SSC1` blob, then `01` + the RDR's byte while one waits | A connected peer is a DCD/DSR (and, with a full transmit ring, TDRE) interrupt source, raised as a hang-up raises it, per the cable, tied lines and printer tap. An earlier unread DCD/DSR sample appears first, followed by the levels with no peer. The bytes behind the RDR's were still on the wire; the transmit ring went out on the pulled cable. |

In `C8S` frame flags, bit 5 (`0x20`) inverts the saved RxCTL.IAHashA
for this frame only. It is valid only on a hashed unicast with a complete
destination address. POM2 sets it when the enable changed between receipt
and save. Old files have this bit clear and use the saved register as
before. Older readers reject a record containing the override. The record
size is unchanged.

Bit 7 (`0x80`) means the stored frame includes its four explicit FCS
bytes from internal loopback. Its length must be at least eight.
BufferCRC determines whether the driver sees these bytes. Older readers
reject a queued frame carrying bit 7. Bit 6 remains reserved.

In `W5S` 1 the PTIMER byte at `$0028` doubled as the virtual DNS marker.
There is no way to distinguish a programmed zero in an old file from
that marker. Both recover the stock default `$28`. New sessions store
the underlying register. Only an explicit zero uses `W5S` 2, the same
layout with version byte 2. Readers reject version 2 with nonzero PTIMER.
The DNS preference remains the host's. Enabling it masks the timer
with zero until the host turns it off again.

`W5S` 3 uses the same layout when at least one RX write counter has
advanced beyond its physical ring (counter ≥ capacity). The 16-bit
counter distinguishes a full turn from an empty ring between a write
to Sn_RX_RD and the RECV command. PTIMER is literal, including zero.
Readers without version 3 support reject these records. Versions 1
and 2 still require every cursor to lie inside its ring.

The loader requires the exact form, the statuses above (MACRAW on socket 0
only), Sn_IR bits 0-4, MR bit 7 clear, RX lengths within the RMSR
allocation (zero length and cursor for an unallocated socket), an RxEvent read mask of two
bits and a decoded filter that is RxCTL's, and a canonical round trip on a
detached card. The guest's own 16-bit pointers (Sn_RX_RD, Sn_TX_RD/WR) are
legal at any value and masked where used.

**The loopback perimeter holds across a session.** No record can carry a TCP
connection, so none can be "already connected" to 127.0.0.1 or anywhere. A
socket left OPEN connects through `checkDestination` like a fresh card's;
a UDP socket's every datagram is checked; a LISTEN socket listens again only
through `listenSocket`, which needs the LOADING host's
`uthernet_allow_loopback`, a port outside the privileged and POM2-owned ones
and no other listener on it — refused, it reads SOCK_CLOSED + TIMEOUT, the
answer LISTEN always gives. The fence itself is a setting and never in a
session. Pinned by `session_cards_net`.

**Threads.** Capture and restore run under the state lock, the lock every
register access of these cards takes; the W5100's and the NAT's other threads
are detached DNS lookups that post to mailboxes the CPU thread drains, so
nothing else touches chip state. The SSC's transport worker delivers bytes and
connection edges under the card's own buffer mutex, so its capture reads the
registers, the RDR byte and the edge in one hold of that mutex. Every FujiNet
SmartPort call is a whole round trip inside one bus write, so no packet is in
flight at a capture. A capture opens, closes, joins and waits on nothing; a
restore closes the replaced card's host sockets (non-blocking) and the W5100
reopens what a guest would have open from its own register path, on the CPU
thread.

### Cards with their own processor (kinds 33-41)

A capture runs under the machine lock between two of the worker's CPU
slices: the 6502 stands on an instruction boundary, and so does every card
processor, because each runs whole instructions inside a call (`Z80::step`,
`M6502::run`). What it carries from one call to the next is in the record:
the rewind blob, which holds the full register file — for a Z80 the main
and alternate sets, IX, IY, SP, PC, I, R, IFF1/IFF2, IM, HALT, the EI delay,
the latched NMI, the INT line and its data byte, MEMPTR (WZ), a DD/FD
prefix retired but not yet followed, and whether the last instruction was
`LD A,I` / `LD A,R` (an INT accepted on the next step clears P/V; bit 6 of
the blob's flag byte since 2026-12-17 — an older blob reads it as 0, an
older POM2 refuses a blob with it set) and whether it wrote no flag (the Q
register that SCF / CCF read; bit 7 since 2026-12-24, set only when an SCF or
CCF next would show it, refused by an older POM2) —
plus what that blob leaves out, which a rewind can afford to restart and a
session cannot. Every absolute stamp a card keeps is a CPU cycle, and the
session restores the CPU counter as saved, so none is rebased. The 64 KB of
the Z80 cards' own RAM is stored whole (compressed with the rest of the file since version 8); the Premium SoftCard's Z80 memory IS the //e's aux RAM, carried once
in the core's MEX section.

| Kind | Identity | State |
|---|---|---|
| 33 Microsoft SoftCard (`softcard`) | 1 | blob(`SFZ2`, 37 bytes: bus owner, first-grant latch, odd T-state carried, the Z80) + the accelerated-cycle carry (IEEE double, 0 ≤ x < 1) |
| 34 SoftCard II (`softcard2`) | 1 | blob(`SC2a`: boot mode, both Am2950 latches and their full flags, the Z80, the boot-mode replay buffer — at most 8 bytes of an instruction undone while the 6502 had not fed its next byte — the 64 KB) + the T-states owed (double, −64 < x ≤ 0) |
| 35 ALS CP/M Card (`alscpm`) | 1 | blob(`ALS1`: bus owner, first grant, bank, tick pending, the Z80, the next tick deadline as a CPU cycle < 2^62, the 64 KB) + where in the Apple bus cycle the Z80 stands + the accelerated carry (doubles, 0 ≤ x < 1) |
| 36 PCPI Applicard (`applicard`) | 1, the 2 KB boot ROM | blob(`APC1`: ROM overlay, both latches, the Z80, the 64 KB) + the T-states owed |
| 37 Premium SoftCard //e (`premium_softcard`, slot 0) | 1 | blob(`PSC1`: the `$C07E` register, call pending, I bit 7 last seen, the Z80, the 1 KB DRAM under the text page) + the T-states owed |
| 38 Workstation Card (`workstation`) | 1 | blob(the 64 KiB dump — an identity holds 16 KiB, so the dump leads the state and must equal the live card's) + blob(`WSK1` v2: 28 KiB RAM, the 65C02's registers and halt latch, the latches, ROM half, timer, entropy, the Z8530 SCC whole) + card-CPU debt (u32 ≤ 64) + host→card clock remainder (u64, below the machine CPU clock it is divided by) + the card bus's cycle counter (u64) |
| 39 Liron (`liron`) | 1, unit count (2-14, even), bus-responder switch, the 4 KB dump | blob(R) then each loaded bay's medium; R = blob(`LIR2`: the IWM whole, the SmartPort bus transaction, both Sony mechanisms, the card clock, the media mask, or `LIR3`, written only while a drive runs its own processor, extending that record with a bay mask, head positions and the UniDisk processor/drive states; 1.3.2 and older refuse `LIR3`) + u16 bays that still answer as a UniDisk when empty + blob(Sony write state) × 2 + 14 bay tags (0 empty, 1 3.5-inch `D35`/`DMS`, 2 hard disk `BMS`) + 14 bytes: the write-back opt-in each bay keeps for the kind it does not hold (bit 0 its empty 3.5-inch image, bit 1 its empty hard disk; 0 for a loaded medium, whose own record carries it) |
| 40 DAN ][ (`dan2`) | 1, EPROM flag, the 512-byte EPROM when set (POM2's page is rebuilt from the slot) | blob(`DAN1`: port C, the command being received, the WRITE streaming in and its bytes, the reply queue) + blob(`BMS` SD A) + blob(`BMS` SD B) |
| 41 CCS 7710 (`ccs7710`) | 1, PROM flag, the 256-byte page the two nibble PROMs make when set | blob(`C771`: control, RDR, RDRF and overrun, a line queue of length 0) |

Where each processor stands, and what resumes it exactly:

* **SoftCard, ALS** — bus masters: the record says which CPU owns the bus;
  when it is the Z80, the 6502 stays parked and the next slice is the Z80's,
  as before the save. The odd T-state (SoftCard) or the position inside the
  Apple bus cycle (ALS) and the fraction of an accelerated cycle are the
  only things between two instructions; all are carried. The ALS's tick
  deadline survives the load's time jump (`AlsCpmCard::onTimeJump` drops only
  a deadline more than one period ahead of the counter: until 2026-11-29 it
  dropped every one, so a rewind or a session moved the next tick by up to a
  period). The tick is phase 1 / 16384 since 2026-12-04 (the card's
  schematic; 60 Hz before), with the record unchanged: a session saved
  before holds a deadline up to a 60 Hz period ahead, which the time jump
  re-arms when it is more than the new period away — that one tick comes up
  to a period late, the record still loads.
* **SoftCard II, Applicard, Premium SoftCard** — 6 MHz Z80s paced against the
  elapsed CPU cycles: each advance ends owing a fraction of its last
  instruction, which is carried. The SoftCard II's boot-mode hold (an
  instruction undone while its next byte is not in the latch) is its replay
  buffer, in the blob.
* **Workstation Card** — its 65C02 in the existing CPU form (PC, A, X, Y, P,
  S, the halt latch); its /IRQ is a level re-derived from the timer flag and
  the SCC's output. The debt against the next slice and the clock remainder
  are carried, so the card resumes on the same cycle of its own clock. An
  interrupt its CPU had just masked or accepted around a CLI, SEI or PLP is in
  the `WSKPOLL` section. The inner `SCC1` v5 trailer stores CRC activity
  in bits 0–1 and the difference between the loaded and currently decoded
  transmit widths modulo eight in bits 2–4 (A) and 5–7 (B). This preserves
  short words and WR5 changes during transmission. A zero trailer is
  omitted (v4). Older snapshots have zero differences and cannot recover
  a discarded short-word tag.
* **Liron** — no processor of its own (the 6502 runs its EPROM); a bus
  transaction in flight resumes where it was: the frame being received, a
  reply part read, a WRITE whose data packet has not come. Its medium travels
  as its bay, not as its process-local mount id, so the data packet lands on
  the session's copy of that disk (and a disk swapped there later still fails
  it, `$27`). A reply in progress is the drive's buffer, read before the
  swap: it completes with the old disk's bytes. An empty bay keeps its
  write-back opt-in, and the empty 3.5-inch image behind a Sony mechanism
  decides that mechanism's write-protect sense, which the runtime carries:
  the opt-in travels too, so a bay whose opt-in differs from the process
  default (`POM2_MEDIA_WRITE_DEFAULT`, a settings restore) loads back as
  saved — before 2026-11-29's fix such a session was refused by its own
  loader. A protected unit (its notch) round-trips protected; a WRITE to it
  pending at the save is answered `$2B` after the load, as before it.
* **DAN ][** — the ATmega is modelled at its protocol: a READ's reply queue
  is its buffer, a WRITE streaming in keeps its bytes. A disk swapped under
  that WRITE after a load (`--mount`, reopened source disks) takes the rest
  of the block and drops it: [C] the protocol answers the status before the
  data (Apple2Arduino.ino `do_command`, as izapple2 models it), so there is no
  later status for the driver to find an error in.

Wiring at a rebuild is Slot Config's: the SoftCard and the ALS get the
machine's bus and 6502, the Premium SoftCard the machine's aux RAM before it
is seated (its `$C07E` decode and A15 flip are then this machine's), the
Liron the 3.5-inch sound bank; the Z80 trace observer and the card trace are
hung by the plug, the clocks by the video standard (slot 0 included). On a
//c-class machine none of kinds 33-41 nor 46 is admitted (no slot), and kind 37
only in slot 0 of a slotted //e.

**The cable is unplugged here too.** The CCS 7710's queue is the far end's
bytes not yet in the receive register: none arrives after a load, the byte
in the RDR does. [B] The 7710 manual § 5.2 and schematic A.3, with the SN75154
data sheet (fail-safe receivers), read /DCD and /CTS HIGH with nothing on the
DB-25; POM2's card ties both low and keeps them so. [F] Unsettled: the scan
hides the 75154's threshold pins. Settled by those pins on a real card or a
clean scan, or a status read with the cable pulled (Ccs7710Card.h). What it sent went to the printer spool, which, as for the printer
cards, is the host's and is not replayed. POM2 attaches no LocalTalk network
to the Workstation Card: its SCC sees a silent line before and after a load,
so there is no link to drop.

Not saved, deliberately: the SoftCard II's decoder of 6502 BIOS calls for the
OS-call trace (an observer's state, restarted at the next call), the
Workstation Card's log of host `$C0nX` strobes (diagnostics), and the
derived pacing ratios each card recomputes at its next slice.

The CTS block (`CTS` + byte 1) stores flags, cassette cycle stamps, the current segment remainder,
playback index, rewind carry, and bounded loaded/recorded duration vectors
(maximum 1,048,576 transitions each). It contains no host path. Hardware
state resumes exactly; host mixer settings and audio output queues remain
host policy. Echo+ resamples to the active device's rate on restoration.

`session_machine` covers all nine profiles, cross-profile firmware/card
reconstruction, Zip/TransWarp, split ATA transfers, detached folder volumes,
program-tape playback/recording continuation, malformed payload refusal and
the owner-thread load queue; a session saved during a Disk II write carries
its `PREWRITE` section through a load and a recapture, one without it loads
with no copy, and one naming a slot without a Disk II is refused; a load over
a drive being written saves its disk first (the finished track kept, the
unfinished sector as before the write) and is refused, untouched, when that
save fails. `pom2_core_hdd` restores an SDK state taken mid-write onto the
disk's file and flushes and ejects it there. The lower-level `restoreSession` remains a
strict same-configuration primitive used by reconstruction preflight.

Kind 46 stores the Apple SCSI Rev C’s 16 KiB firmware as its identity.
The state contains a length-prefixed controller record followed by
two length-prefixed block media records (IDs 6 and 5). It preserves the RAM
banks, the NCR registers, the selected ID, the REQ/ACK phase, transfer bytes
and cursor, and each target’s pending WRITE and sense data. A pending WRITE
remembers whether the medium present at capture still matched the command.
The controller record's version is 1, plus 2 with a message state (identify
byte, resume phase, message), plus 4 with a stopped disk (one byte, bits 0-1),
plus 1 with a pending UNIT ATTENTION (one sense code per target, `$29`, `$28`
or 0). The extras follow the RAM in that order. 1.3.4 refuses versions 5-8.

`alf_music_card` covers kind 45 and `sam_megaaudio` kind 17 identity `01`:
byte-identical recapture into a fresh machine, the two machines continuing
identically (the A.L.F.'s latched register awaiting its data byte included),
and malformed records — an identity, a truncated or extended state, an
out-of-range register, an unknown version — refused with the machine untouched.

`session_cards` covers kinds 22-32, SmartPort identities 2 and 3 and serial
identity 2 (the last two machines run side by side with the original after
the load and stay byte-identical): byte-identical
recapture after a load into a fresh machine, the guest continuing on the
restored card exactly as on the original (VBL interrupts on the same cycle,
68705 state, a half-streamed READ BLOCK, strobes reaching the printer), no
cursor jump from the host's counters, the held-byte refusal, malformed
records refused with the machine untouched and no printer output, and the
fresh-install //e saved and reloaded as it is. It uses `roms/` dumps when
present and a pattern otherwise, so it never skips.

`session_cards_cpu` covers kinds 33-41: each card's processor runs a
hand-assembled loop that writes a changing value the 6502 reads (the SoftCard
handing the bus back and being granted it again, the SoftCard II fed its
loader through the latch and saved with an instruction undone, the ALS's
tick interrupt, the Applicard's NMI, the Workstation Card's timer IRQ);
save, load into a fresh machine of another profile, byte-identical
recapture, then the original and the restored machine run side by side and
stay byte-identical; a Liron WRITE whose data packet arrives after the load
and a READ reply half read, a DAN ][ READ and WRITE mid-block and its
interrupted-transfer rule, the CCS 7710's line unplugged, the Premium
SoftCard seated on the loading machine's aux RAM; and malformed records
refused with the machine untouched. Synthetic ROMs: it never skips.

`session_cards_net` covers kinds 42-44 and the Super Serial Card saved with
its link up, with no network (a fake W5100 socket factory, in-process
loopback backends, a fake SSC transport, no FujiNet link): byte-identical
recapture; a W5100 connection read on after the load (its unread bytes, then
SOCK_CLOSED + TIMEOUT, then a new connection), its UDP socket reopened, its
LISTEN refused on a host that keeps loopback closed and restored on one that
opted in, a record "ESTABLISHED to 127.0.0.1" refused and an OPEN socket's
CONNECT to it stopped by the fence; MACRAW and the CS8900A (a frame half read,
one queued) running on side by side with the original; the SSC's RDR byte and
unplug edge, its in-place load keeping the live transport, and a replacing
load joining the outgoing listener first; the FujiNet answering "no device";
and malformed records refused with the machine untouched.

`session_container` covers the container: a save is version 8, smaller, and
re-encodes to the same bytes; a version-7 file as a released POM2 wrote it
(the kept uncompressed writer `SessionContainer::Stored`, test-only, given a
Disk II record with both copies of its surface) loads into the same machine
and re-saves to the same version-8 bytes; `HOSTPATH` and `DEBUGGER` are found
in the inflated core; a truncated or corrupted stream, a wrong Adler-32, a
stated length over the budget (or of 4 GiB), one the stream falls short of or
runs past, a byte after the stream, an unknown encoding, a newer version,
valid zlib holding invalid records and a damaged file are refused — each with
a valid CRC so the inflater is what refuses — and a refused file leaves the
machine as it was; the zlib pair round-trips empty, one-byte, long-run,
random, text-like and `00 FF` inputs and refuses every truncation. It prints
the sizes and times it measured.

`session_catalog` is the ratchet described in [Preparing a
machine](#preparing-a-machine-and-resolving-refusals).
