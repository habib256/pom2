# Resumable sessions: how they are built

Which code captures, encodes, validates and reconstructs a `.pom2session`, and why it is done that way?

Files: `src/SessionArchive.*` (envelope, kinds), `src/ZlibStream.*`, `src/SessionSnapshot.*`, `src/SessionMachine.*`, `src/SessionCards.*`, `src/SessionCardsCpu.*`, `src/SessionCardsNet.cpp`, `src/SessionIIc.*`, `src/SessionLoadQueue.*`, `src/SessionFiles.*`, `src/SessionFilePicker.*`, `src/MainWindow_SessionFiles.cpp`, `src/*_Session.cpp`, `src/DiskImage_SessionWritable.cpp`, `src/SlotCardFactory.*`.

[session-format.md](../session-format.md) is the home of the contract: supported
configuration, user options, wire layout, refusals. This page holds the
implementation rules. CPU/RAM snapshots: [state-snapshot.md](state-snapshot.md).

## Load and save path

- `SessionArchive` bounds and decodes the envelope. `SessionSnapshot` checks
  configuration, slot topology and firmware, then stages detached cards and
  media before the core restore. `SessionMachine` builds an isolated candidate
  from the embedded firmware, profile, CPU/memory and slot records before
  replacing the live machine; `SessionCards` constructs, validates and wires the
  additional cards.
- Clocks and counters (Disk II, VIA) get semantic bounds: canonical
  serialization alone cannot reject pathological timer values.
- `SessionFiles` copies under the controller lock and does CRC and file I/O
  outside it.
- `SessionLoadQueue` routes desktop and API replacement through the UI owner
  thread, so display, audio and media panels are rebound together. CLI and
  browser use the same reconstruction contract. Startup media and slot settings
  stay separate from the session's topology.
- Desktop actions (`SessionFilePicker`, `MainWindow_SessionFiles`): selection and
  overwrite confirmation run without the machine lock. Cancelling the native
  dialog does not open the manual path fallback; an error keeps the dialog and
  path. Browser builds upload and download instead, with optional IndexedDB
  automatic resume.

## Container (file version 8)

`encodeSessionArchive` DEFLATEs the version-7 records as one zlib stream.
`ZlibStream.h` is POM2's own, in the foundation layer: the core library had no
inflater, and a file format should not hang on stb's image code.

| Machine | Stored | Compressed |
|---|---|---|
| Fresh-install //e + DOS 3.3 disk | 684 KB | 110 KB |
| Same, RamWorks 1 MB | 1.9 MB | 115 KB |
| Same, RamWorks 8 MB | 11.1 MB | 125 KB |

(Before the single Disk II copy below; mostly zeros and the power-on `00 FF` fill.)

- Deterministic by construction: pinned matcher parameters, ties broken on the
  symbol number.
- Bounded on the way in: the stated length is checked against the 32 MiB content
  budget before the one allocation, which is the inflater's bound. Adler-32 and
  the file's CRC32 are both checked.
- It runs outside `stateMutex`. The rewind ring and the SDK snapshot never touch
  it (`captureMachineState` straight into a `SnapshotWriter`).
- Version 7 files still load. `SessionContainer::Stored` still writes one; it is
  test-only and writes the records it is given.

Pinned by `session_container`.

## Cards

`kLastCard` (`SessionArchive.h`) is the one place the format's kind bound lives.
The session form of a card is its rewind blob plus what the blob leaves out.

| Kinds | Cards | Implementation notes |
|---|---|---|
| (v7) | Zip Chip, TransWarp, CFFA/ATA, Phasor, both Echo+, S.A.M., 4play | host-folder volumes resume as detached block images; `CassetteDevice_Session` embeds program-tape pulses, cursor and recordings; streamed audio is refused |
| 22-26 | `MouseCardAppleWin`, `MouseCard` (68705), `GrapplerCard`, `GrapplerClassicCard`, `AppleParallelCard` | `SessionCards`; each identity embeds its firmware |
| 27-32 | `PrinterCard`, `VidHDCard`, `SaturnCard`, `VidexVideotermCard`, `VidexUltratermCard`, `EzColorCard` | the rewind blob is the whole bus state; the Videx cards carry firmware and character sets through `appendSessionIdentity` / `installSessionIdentity`, the E-Z Color its JP2 jumper |
| 33-41 | `SoftCardZ80`, `SoftCardIICard`, `AlsCpmCard`, `ApplicardCard`, `PremiumSoftCard`, `WorkstationCard`, `LironCard`, `Dan2Card`, `Ccs7710Card` | `SessionCardsCpu.cpp`, with its own header so the shared dispatch points (`SessionIIc.cpp`, `SessionMachine.cpp`, `SessionSnapshot.cpp`) gain one call each |

Kinds 42-48 (network, A.L.F., SCSI, MusicSystem):
[session-format.md](../session-format.md).

Other identities: a `SmartPortCard` on `roms/liron.rom` is SmartPort identity 2
with the 4 KB dump (the dump is only the slot page's identity bytes and the
`$C800` bank under the same HLE overlays, so the runtime record does not
change); `Cffa3000Card` is identity 3 (restored as a plain `SmartPortCard` it
would compact its fixed bays); the expansion `SuperSerialCard` is serial
identity 2 with its EPROM embedded.

Wiring: `wireAdditionalSessionCard` seats the Saturn on the INH line and gives
the E-Z Color its CPU. The desktop's session publish hook puts a card with a
picture of its own on the display seam (`plugCardVideoSource`), as Slot Config
does.

### Mice and parallel cards

- The AppleWin mouse's session form is its `MAW1` blob plus the next VBL edge as
  a CPU-cycle stamp (`appendSessionState`): its own 60 Hz timer is not on the
  PAL beam, and a re-phase moves the interrupt. The rewind blob, which the SDK
  state embeds, does not carry it; a rewind frame has the edge in its `PACEn`.
- The host pointer is not machine state. `reconstructSession` seeds every mouse
  with the counters the host last routed
  (`EmulationController::lastHostMouseLocked`, `SlotPeripheral::seedHostMouse`).
  Left at 0, the next host update lands as a jump of up to 128 units.
- The parallel cards refuse a capture while a byte waits for its printer
  (`captureAdditionalSessionCard`). The printer, its paper and its line levels
  stay host-side.

Pinned by `session_cards`.

### Cards with their own processor

- Slot 0 is the //e auxiliary slot: `captureSession` / `restoreSession` /
  `reconstructSession` carry it on a slotted //e, and the outgoing check refuses
  only a card there that is not a `PremiumSoftCard`.
- Added to the blob because a rewind restarts it: a Z80's T-state debt
  (`sessionTOwed`), the SoftCard's and ALS's accelerated carry and the ALS's bus
  phase, the Workstation 65C02's debt, clock remainder and bus counter
  (`sessionPacing`).
- The Workstation dump (64 KiB, over the 16 KiB identity bound) leads its STATE
  and is checked against the live card's. The card has no host worker.
- The Liron writes its pending WRITE's medium as a bay (`appendSessionRuntime`
  patches the last eight bytes of the bus blob,
  `SmartPortBusDevice::pendingMediaIdentity`), since a session's media get new
  mount ids. Its media and the DAN ]['s use the `D35`/`DMS`/`BMS` records,
  swapped into the live card; a canonical round trip covers everything but them
  (a restored medium may encode differently).
- `AlsCpmCard::onTimeJump` keeps a deadline the counter can still be heading for,
  so a session load does not re-arm its 60 Hz tick.
- DAN ][ `transferInFlight` / `failInterruptedTransfer`: a WRITE whose disk is
  swapped after a load is dropped (`kDiscardWrite`).

Pinned by `session_cards_cpu` (all nine).

### Every catalog card: the `session_catalog` ratchet

`SlotCardFactory::create` builds EVERY key of `kCardTypes`, each with the
configuration its settings give it (`Request::settings`: Chat Mauve model and
Video-7 switches, Grappler+ and SSC DIPs, E-Z Color jumper, CCS 7710 / DAN ][
firmware choice, TransWarp DIPs and ROM, the Liron dump; the last two through the
factory's locator, not the card's own `findResource`).
`MainWindow_SlotConfig.cpp` keeps only the wiring (CPU, Memory, audio, host
transports, display seams).

`session_catalog` builds every key on every profile through
`SlotConfigurationCoordinator::resolve` + `buildResolvedPlan` with that factory
and `wireSessionCard` (the session rebuild's own wiring, `SessionMachine.h`). It
starts every sound engine first (a tone and timers on every 6522/AY card, an
utterance on each speech chip, a byte on each ACIA, the clock's TP interrupt, the
E-Z Color's frame interrupt), saves, loads into a fresh machine of another
profile, recaptures and runs both side by side. Also covered: each Chat Mauve
model, configured cards, flipped write-back opt-ins, the No-Slot Clock, Zip Chip,
FASTChip, RamWorks to 8 MB, the Premium SoftCard and the fresh-install maps.
→ [the ratchet](../session-format.md#preparing-a-machine-and-resolving-refusals)

The Video-7's text-colour switches are in the session (identity byte 2, written
only off white); the desktop's session publish does not overwrite them from the
settings.

### Trap: a record that carries a clock is validated at its own clock

A detached validator built at the NTSC nominal rescales a PAL record on load and
rewrites it at 1 022 727 Hz, which is never canonical, so the loader refuses its
own file. The validator takes the record's clock before the round trip; the live
card then rescales to the loading machine's clock, as a rewind across a clock
change does (exact when the clocks agree).

| Record | Its clock |
|---|---|
| Porte Parole PPA v3 | ends with the CPU frequency its quartz remainder is counted in |
| ThunderClock `CLK1` | standard-clock fraction (62 bytes), so TP armed under an accelerator reloads |
| MC6850 `ACI1` | bus time and the character's end (29 bytes); 1/16 bus ticks alone can end a character one tick early |

Byte layouts: [session-format.md](../session-format.md).

## Media records

| Record | Holds |
|---|---|
| `DRO1` | nibble representation |
| `DWO1` | canonical WOZ bytes: sparse quarter-tracks, bit timing, native FLUX transitions |
| `DMS` | current media with the original protection and write-enable flags (`DiskImage_SessionWritable`, `Disk35Image_Session`) |
| `BMS` | nonzero or dirty 512-byte blocks in strictly increasing order (`Block512Backing_Session`): max 65536 blocks per medium, 128 MiB expanded across a session |

- `DiskImage::loadWozBytes` is shared with the ordinary image loader; neither a
  nested restore nor the canonical payload needs a host filename. File and slot
  lengths and expanded media storage are bounded.
- v1/v2 records restore as physically protected, including protection inherited
  from the host notch. v5 and later writable records keep the guest's protection
  while enforcing detached persistence.
- **Detached-media state is separate from guest write protection.** All
  take-writeback and autosave paths refuse a detached image; new writes enter
  later session captures. Explicit save, detach, background polling and card
  destruction cannot write the source files, whatever the future write policy.
- Dirty capture is allowed without touching the source: the WOZ repack runs on a
  deep copy, and the 3.5-inch serializer already works on immutable backing.
  Restore refuses outgoing dirty host media.
- Disk II also carries 35 write-framing records and normalizes runtime path
  hashes.

**The Disk II record keeps a floppy once.** `appendSessionState` writes capture
flag 2 + identity and no surface. `prepareSessionState` rebuilds the flag-1 form
from the drive's restored media record (owed flags clear) before the rewind
loader and the canonical check see it (`expandSessionSurfaces`), so the restore
path is the same byte for byte. The rewind blob is untouched; the SDK state
passes `compactSurfaces = false` and keeps both copies. Flag-1 files load: their
copies are equal by construction, and differing copies are refused by the round
trip. Why: the two copies are 32 KB each compressed and beyond DEFLATE's window.
110 KB → 78 KB for the fresh install, 175 KB → 110 KB with both drives full. The
write framing (35 × 32 bytes) is still in both the runtime tail and the `DMS`
record, too small to matter. Other media records carry their medium once (Sony
mechanism blobs hold no surface, block cards' runtimes a sector buffer at most).

**Block devices.** `SessionIIc` embeds HDV units in mixed SmartPort chains and
both backings of ProDOS HDV cards. Slot ROM identity and canonical runtime replay
validate the card before any live state changes. Background operations and
outstanding captured payloads prevent capture and replacement. Dense archives
above the 32 MiB envelope are refused.

**//c machines.** `SessionIIc` stages built-in serial, IOU mouse, RGB and
SmartPort state on detached devices. Onboard Sony media occupy a virtual archive
record, never a physical slot. The MEX sections hold IWM, MIG routing/RAM, ROM
bank and external bus transactions. SmartPort transfer hashes are rebased to the
private media name, so partial reads and WRITE buffers survive. Pending storage
work is refused; a serial port saves as if its cable had been pulled
(docs/dev/card-super-serial.md § Super Serial Card: ACIA, firmware, switches, line interrupts, Sessions).

## MFM writes into a capture

`Disk35Mfm` shares the CRC-checked MFM decoder between load, projection refresh
and write-field discovery. A SuperDrive write replaces the 512-byte data field,
its CRC and the following clock bit for every valid copy of a sector, including
index-crossing ID/data pairs; other transitions keep their exact 125 ns times.
A missing sector fails without synthesizing a track. This is a block-service
write into a capture, not a SWIM implementation.

`moof35_load` checks deleted-data marks, both heads, inner tracks, FLUX reload,
clock continuity, metadata and protection; `disk35_flux_write` the native
GCR/atomic persistence.

## Tests

| Test | Covers |
|---|---|
| `session_machine` | reconstruction (portable core subset) |
| `session_snapshot`, `session_writable_media` | read-only and writable floppies |
| `session_block_media` | sparse 32 MiB geometry, dirty zero/nonzero blocks, 2IMG locks, malformed records, partial byte/block transfers, rollback |
| `session_iic` | the three //c profiles, source-file removal, byte-identical recapture, failed-restore atomicity |
| `session_cards`, `session_cards_cpu`, `session_catalog` | cards (above) |
| `session_container` | the container |
| browser persistence smoke (Chrome) | writable floppies, and a source-free HDV from IndexedDB |
