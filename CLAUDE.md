# CLAUDE.md

Orientation **always-loaded index** — keep terse, defer detail to other docs.

- `README.md` — user walkthrough (build, profiles, ROM/disk placement, keys, CLI).
- `DEV.md` — implementation deep-dives (MAME-parity ports, internals, gotchas, pinned tests).
- `TODO.md` — the action queue (planning index) for the domain tasks in
  `docs/backlog/`. Scope decisions → `docs/decisions/project-scope.md`;
  parity and dated evidence → `docs/audits/`. Reproduce historical reports
  on current main before implementing them; archive completions in CHANGELOG.
- `docs/session-format.md` — current resumable-machine contract (file v8: the v7 records, DEFLATE-compressed), every catalog card supported (ratchet `session_catalog`), detached media and browser automatic resume.
- `docs/debugger-banks.md` — physical bank qualifiers, symbols, profiling and `.p2map` source correspondence.
- `docs/test_corpus.md` — edge-case integration corpus; **[DIX](https://github.com/Fr3nchT0uch/DIX/)** (French Touch anthology) is the priority gold-standard benchmark.
- `docs/lle_vs_hle.md` — abstraction level per subsystem (silicon vs contract), the HLE seams, and the rule POM2 follows when picking a level.
- `docs/printer_plan.md` — dot-matrix printer gap analysis vs `web-a2e` + phased plan (character ROMs, screen dump, more heads).
- `docs/measurement_disk_plan.md` — ONE disk for volunteers with a real Apple II: what it measures (the F/E/D inventory of 2026-11-27), what is out or already settled, the QR + text photo return, volunteer instructions. Not built yet; three owner decisions open (§ 8).
- `docs/calibration_disk.md` — the calibration disk for a real //e on a composite monitor (`tools/calibration/`, built by `build.sh` into `build/calibration/calib.dsk`, payload committed, ctest `calibration_disk`): 85 beam-locked screens in seven groups (A-F, and G with its fifteen-screen quick test), the cycle of every access, what each settles, how to photograph.
- `docs/calibration_disk_iic.md` — its //c twin (`tools/calibration/*_iic*`, `build/calibration/calib_iic.dsk`, payload `calib_iic_payload.bin`, ctest `calibration_disk_iic`): 78 screens in sections M (Chat Mauve adapter) P N G F R, the reel, a results page with check digits, the hazards it must not commit.
- `docs/adt_server_plan.md` — POM2's ADTPro Server (`src/adtpro/`): what exists, how the Apple's side is started (Speediboot, the ADTPro disk), one image one writer, and what is still to do (a first try on real hardware).
- `docs/chatmauve_plan.md` — Le Chat Mauve at the silicon: what the RVB Graph / Eve / Féline / //c adapter really do (manuals, the Video-7 patent, the Eve's PLA fuse map, real-hardware measurements), what POM2 models today, and the phased plan to a dot-level model — mixed DHGR (Extasie) first.
- `docs/printer-detection.md` — what a program can READ from each printer/serial card (SSC DIP banks, 6551 lines, //c ports, Grappler/Grappler+/PIC status, signature table, IIgs) without side effects, and POM2's controls for it: `--slot`, `--printer-port`, `/printer-port`, `/slot-log`, `/printer/spool`, `PrinterPortControl.h`, `PrinterRender.h`.
- `docs/printer_plan_2.md` — round two: the Epson generations, the C. Itoh cousins, and the LaserWriter (Diablo 630, then PostScript by delegation). § 5 is the Apple II Workstation Card: the dump's memory map, and what the card still needs.
- `tools/coverage.sh` — line coverage over the code the tests link, with a
  floor that may rise and may not fall (`tools/coverage_floor.txt`). Run it
  before claiming something is untested: the 2026-08-28 plan named three such
  subsystems and all three had suites. **Two** ratchets: the
  percentage is blind to code no test binary links and goes *up* when you drop
  a source from a test's link line, so the set of linked `src/**.cpp` is
  recorded in `tools/coverage_linked_sources.txt` and may grow but not shrink.
  `--self-test` exercises that guard's logic with no build tree (it runs in CI
  before the instrumented rebuild). The same ratchet for **test names**:
  `tools/ctest_registered.txt` (`tools/check_ctest_inventory.sh`, Linux +
  macOS CI) — a test registered under a condition (a download, a ROM at
  configure, a target) goes in it in the same commit.
- `docs/PERFORMANCE.md` — core profile (callgrind recipe + `pom2_bench`), the optimisations already done and **why**, and the PGO/LTO build recipe. Read before "optimising" anything on the hot path.
- `CHANGELOG.md` — resolved items + the **why** behind non-obvious fixes.
- `docs/releases/v<x.y.z>.md` (or `v<x.y>.md`) — the release notes for that tag, written by hand. The publish job tries both conventions and uses the first hit as the GitHub Release body (generated commit list only as fallback, and it says so loudly).

**Conventions**:

- **One concern per file** — each `.cpp/.h` pair owns one subsystem.
- **THE SILICON IS THE REFERENCE — and every claim about it is GRADED.**
  POM2's goal is to behave exactly like the real machine. MAME is *not* the
  oracle: it is one reading of the hardware among several, and it is wrong
  often enough to matter (its own `A2PAL_1M_CLOCK` carries a `FIXME` — on master since 6676d572, after the mame0289 tag; the
  2026-11-01 IWM audit found two places where POM2 is right and MAME is not).
  Evidence ranks, and the rank is written in the code:

  | Grade | Evidence |
  |---|---|
  | **A** | Measured on **real hardware** — scope, capture, run on the iron. This includes **code whose cycle timings were tuned on the iron**: French Touch's DIX (Grouik, fenarinarsa), whose rasters only line up on a real PAL machine, is the silicon reference for beam and 6522 timing (ruling of 2026-11-08). Where its comments are stale, its code wins: `loader.a`'s "IRL" T1CL/T2CL ranges predate its own prologue. **The iron is a REAL Mockingboard**: French Touch time their code on real Mockingboards (AY-3-8910 or 8913) — the author's own statement (Grouik, e-mail of 2026-11-29), so their 6522 and beam timing is real-6522 timing. The MegaAudio (an FPGA card whose T1 interrupt is one cycle late) is history, not the reference: it was the author's first card, the discrepancy was found and fixed in June 2020 (AppleWin issue #796), and POM2 models it separately as the `megaaudio` card. The one practical consequence: use the CURRENT published build of a title (the DIX anthology), not a disk image dated before that fix. |
  | **B** | **Primary document** — chip datasheet, Sather, Apple technical reference, a specification (IWM rev 19, WOZ/MOOF/2IMG), a patent, an Apple TIL note. |
  | **C** | **ROM disassembly** — //c/+ firmware, RWTS, a card ROM. Proof of what the software *expects*: the contract, not the silicon. |
  | **D** | **Another emulator** — MAME, AppleWin, izapple2, OpenEmulator, Virtual ][, all equal. Useful, fallible. |
  | **E** | **Asserted with no source.** |
  | **F** | **Admitted unknown** — guessed, tuned, approximate, unverified. |

  **Every citation carries its grade and its source**, in one bracket at the
  head of the comment, so a reader and a `grep` agree on what backs the code
  (the five lines show the FORM; their sections and line numbers are made up):

  ```
  // [B] MC6845 datasheet (Motorola) § 4.2 — R1 reloads at the line end.
  // [D] MAME mc6845.cpp:237-252 @ mame0287 — same, as MAME reads it.
  // [C] //c+ ROM $E603 — the firmware expects CE40/CE60 INVERTED vs MAME.
  // [A] Measured on a European //e: 1.0153 MHz (DEV.md § PAL clock).
  // [F] Unknown: tuned until DIX's raster lined up. Settled by: a scope
  //     capture of PH0 on a real //c.
  ```

  Three rules follow. **A grade-D citation names its revision** (tag or
  commit) — upstream line numbers move on every commit, so `iwm.cpp:248-253`
  alone designates nothing; the IWM audit found 48 of 55 citations wrong
  because POM2's mix **at least three** upstream revisions with no pin. A pin
  also **ages**, and a stale one is worse than none because it inspires
  confidence: `z80scc`'s named a commit two months behind the code. So a
  subsystem's pin is a *table* — what is taken, and what is deliberately not,
  upstream commit by upstream commit (model: `DEV.md` § Zilog Z8530 SCC).
  **A higher grade is presumed right, not proved right** *(owner,
  2026-12-03)*: where POM2 diverges from MAME because a datasheet, a ROM or
  a measurement says otherwise, that is correct, and the comment says so —
  it protects the code from a future "alignment on MAME" that would be a
  regression. But a primary document can be wrong (a typo, a bad table, an
  erratum) or misread (a poor scan, OCR): when grades conflict, read the
  page image, look for a second source, check the document against itself,
  and write both readings down — the evidence settles it, not the letter.
  A citation read from OCR or a transcription says so. **An F is kept, not
  hidden**: state what would settle it. **Grades rise a little at a time**:
  any pass over the code fetches the source of a claim it can raise.
  **The documentation describes the code that exists**: a comment or a doc
  that describes code no longer there is a defect, and the next bug's cause —
  a fix updates its comment and its doc in the same change, and any pass
  corrects the stale sentence it meets (the code is the fact, the sentence
  the claim; `BRIEF-bug-hunt.md` § 5). Pin every port with a smoke test
  under `tests/`. Standing audits:
  `docs/audits/BRIEF-parite-amont.md` (citations),
  `docs/audits/BRIEF-provenance.md` (claims with no citation) and
  `docs/audits/BRIEF-bug-hunt.md` (defects: the reviewers' brief).
- **`emuCycles` everywhere** — CPU → audio/UI events carry a CPU-cycle stamp, not wall-clock. Disk-turbo (~60× budget while a drive streams; invisible to the guest, never handed to the device clocks) collapses wall-clock gaps to zero across an audio-buffer tick. Example: `FloppySoundDevice::drainCommands` consumes the stamp from `DiskIICard::seekPhaseW`.
- **Seen from inside the machine, nothing distinguishes a ×2 universe from a normal one** *(owner's ruling, 2026-11-30)*. **Host pacing** — the speed menu, `--speed`, slow motion, MAX / `--cpu-max`, pause — scales (or stops) the time of the whole emulated universe: the 6502, every card, timer and crystal, the drives, the beam, the printer, every sound in tempo AND pitch (a tape played fast); the same program reaches the same state after the same emulated cycles at any pacing, and nothing saved depends on it. An **accelerator** (Zip Chip, FASTChip, TransWarp, the //c Plus's 4×) is machine state and speeds the 6502 only; the two multiply (×4 inside ×2: a 6502 at ×8, everything else at ×2). Guest-visible timers count the MACHINE clock (`setMachineCpuClock`), never the paced one; a sound source renders emulated time and k enters only at the conversion to host samples, through `pom2::hostPacing(setCpuClock, setMachineCpuClock)` (`HostPacing.h`) and nowhere else. A host-side peripheral the guest can see runs on the machine's time too: the ImageWriter is a `MachineTimeDevice` (`PrinterMechanism.h`) the CPU thread advances by beam cycles, the keyboard repeats a held key itself on the beam's clock (`Keyboard.h`; never `GLFW_REPEAT`), VSDrive is a `SerialMachinePeer` paced by the SSC in machine cycles, the tape counts beam cycles; an accelerator's change of speed ends the CPU slice at the instruction that makes it (`Memory::requestSliceEnd`), so it takes effect there whatever the tick. A card's SESSION record holds no host-sample state (the Echo+'s PSG synthesis: `appendSessionState`). Host time only for what lies outside the machine (the real calendar date, a real network peer, a host synth's pitch, the hand) and host-side plumbing (DC blockers, ramps, backlog leads, autosave delays; under MAX — and past x16, `kHostPacingSoundCeiling` — k is 1.0, the disk turbo never reaches k, and sound drops what it cannot play). Pinned by `host_pacing_law` and `pacing_invisible` (every card, the same program, the same cycles at every pacing: byte-identical). → [DEV § Clock & threading](DEV.md#clock--threading)
- **A path held as text is UTF-8, and crosses to the OS only through
  `src/Utf8Path.h`** *(2026-11-29)* — `pom2::fsPath(text)`, `pom2::utf8(path)`
  (never `path.string()`), `pom2::fopenUtf8`, `pom2::envPath`; every `main`
  starts with `pom2::Utf8Args` (`Utf8Args.h`). On Windows the narrow forms read
  the ANSI code page, which the libretro core (RetroArch's process), the host
  tools and the tests do not control — POM2.exe's UTF-8 manifest is not the
  fix. Never call `u8path`/`u8string` yourself: on Windows they throw on text
  that is not UTF-8 or on a lone surrogate; the helpers never do. Guard
  `tools/check_utf8_paths.sh`; proof `utf8_paths` (Windows CI) and
  `pom2_libretro_utf8`. → [DEV § Paths are UTF-8](DEV.md#paths-are-utf-8-utf8pathh)
- **Never hold `stateMutex` across file I/O** — the lock is taken by the CPU
  worker every 4096-cycle chunk *and* by the UI thread to paint every frame, so
  slow work inside it freezes the machine and the window together, cancel
  button included. Mount media through the two-phase form (`MediaMount.h`:
  read + decode unlocked, take the lock only to swap the finished object in).
  Measured floor for the naive form: 12.8 ms to read a 32 MB image on a warm
  cache, 30.1 ms for a 4 MB write + one `fsync`, against a 20 ms PAL frame.
  Block devices go through the same shape (`Block512Backing::readImageFile` +
  `adoptImage`, wrapped by `pom2::mountBlockCard`): 32 MiB HDV mounts hold the
  lock for **0 ms**. A few cases still read under the lock (the Disk II swap
  whose unlocked save failed or that re-inserts the disk in the drive, the
  one-phase fallbacks listed in `MediaFileLock.h`), and by design
  the two machine rebuilds do: the profile switch (`pom2::switchProfile`, `ProfileSwitch.cpp`, steps 6-8: the character ROM, the cards' firmware and startup media, the remount) and the slot rebuild (`pom2::restartSlots`, `SlotRestart.cpp`, its `plugSlots` step: the cards' firmware and the startup media of `StorageCoordinator::restoreMediaFromSettings`), where atomicity against the
  AI server outranks latency and the CPU worker is stopped anyway.
  **Eject and flush have the same shape**: phase 1 takes
  the lock and *captures* the payload (`MountableMediaCard::prepareEjectBay` /
  `prepareFlushBay`), phase 2 commits the file unlocked, phase 3 takes the lock
  again to finish — either retiring the bay or, on failure, putting the medium
  back (`DiskIICard::restoreEjected`, `restoreFlushBayDirty`). A failed commit
  therefore leaves the disk **loaded and dirty** instead of gone. A phase 0
  before it sizes and *touches* the capture buffer with no lock held
  (`pom2::prefaultCaptureBuffer`, `MediaMount.h`): the page faults of a
  fresh 30 MiB payload were 33 ms of the lock on a CI runner. The firmware
  3.5" eject (`Sony35Drive::ejectPending_`) hands its payload to
  `EmulationController`'s `WriteBackQueue` and only retires the medium when the
  sink reports the file landed. `StorageCoordinator::ejectAllMedia`, the Liron
  `flushAll` and the host-folder mount all use it.
  **A medium that dies dirty is rescued, not dropped** *(2026-12-03)*: when
  the last save before a medium is destroyed fails (quit, headless end,
  libretro unload, SDK `Core`), its last owner calls `rescueUnsaved()` and the
  guest's whole disk goes to `<name>.guest-<timestamp><ext>` beside the image
  or under `<user data>/unsaved-media/` (`MediaRescue.h`, never over an
  existing file, never into the image), and the next desktop launch says
  where (`UnsavedMediaNotice_ImGui.cpp`); a rebuild, profile switch or session
  load still refuses instead. Pinned by `media_rescue`.
- **Media write by default; the write-protect is the notch ON THE DISK**
  *(2026-09-08)*. Every disk image — 5.25", 3.5", HDV, CFFA, SmartPort unit
  — comes up writable. Write-protect is a property of the disk, as on the
  real thing (a sticker over the sleeve's notch, a 3.5" tab): POM2 models it
  as the image file's **host read-only bit** (`MediaNotch.h`), which every
  loader already mounted as protected. The "Write-protected" tick in each
  media panel, the Slot Config media rows and the Disk Library's right-click
  menu (any image, mounted or not, with a lock glyph on the row) flips that
  bit through `StorageCoordinator::setMediaNotch` (the Disk Library's
  right-click, given a file) or `setDriveMediaNotch` (a drive's tick, and the
  Disk Library's "Mounted" header lock: the file that drive saves into, a
  diverted mount's copy) — file first, unlocked,
  then every mounted copy under the lock — so the protection follows the
  disk into any drive and any emulator, and nothing is persisted in
  `state.cfg`. A WOZ or a 2IMG whose header says protected stays protected
  whatever the bit says. There is **no per-drive or per-card toggle in the
  UI**: the `writeBackEnabled` flags under the leaves are only the process
  default from `MediaWritePolicy.h` (`POM2_MEDIA_WRITE_DEFAULT=protected`
  flips it, and **ctest sets it for every test** because dozens of tests boot
  the tracked images and the cards commit dirty media in their destructors —
  a test or probe that boots a tracked image must copy it first if it wants
  writes — and CI checks it: `tools/check_tracked_unchanged.sh` records the
  tree before ctest and fails the job if the run changed a tracked file or
  left an untracked file that git does not ignore — git-ignored paths, the fetched ROMs and media included, are not looked at). A legacy `*_writeback = false` key is migrated once at restore:
  the disk it protected gets the notch and the flag reverts. The one opt-in
  left is the ProDOS host folder sync (a real directory, a different hazard).
  Pinned by `media_notch`, `media_write_default` and `storage_coordinator`.
- **A file leaving a guest volume says its own type** *(2026-11-01)*. One
  convention, `HostFileTag.h`: `NAME[#TTAAAA]` (CiderPress / SD-CARD-OS —
  `TT` the ProDOS type, `AAAA` the aux / load address), used only when an
  extension cannot carry the same pair back. It lives in its own file
  because three paths exchange files with the host and all three must spell
  a type the same way — the ProDOS host folder, `pom2_dos33` and the HGR
  Paint editor's `PIC#062000`. **The convention does not change**: files
  already exported must keep importing faithfully. Drift is the hazard
  `SettingRebuild.h` records, and it had already happened —
  `pom2_dos33 get` dropped a B file's load address and `put` guessed
  `$2000`, silently relocating a file that round-tripped. CP/M is the
  exception the convention names: a CP/M file carries NO type, so the
  extension decides and only the `.TXT` text marker appears
  (`CpmDiskFs.h`). One escape rides on it, CiderPress's own `%xx`: a
  guest name that starts with a period (A2osX's `.PROFILE`) leaves the
  ProDOS host folder as `%2ePROFILE#040000` — never a host dotfile — and
  comes back intact; only a leading dot, only on a tagged file name or a
  directory. **Attributes are NOT in the name** — write-protection is
  the host read-only bit, the same rule as the notch above, one level down:
  the host folder maps it both ways, so a guest `LOCK` follows the file out
  of POM2. Pinned by `host_file_tag`, `cpm_disk_fs` and
  `prodos_volume_smoke`.
- **HDV/CFFA/SmartPort block images autosave** *(2026-09-10)*. The controller
  injects `Block512Backing::WriteBackExecutor` (`pom2::blockWriteBackExecutor()`) and polls even when paused; media captures
  immutable batches, the runtime commits off `stateMutex`. Per-block versions
  and ordered commit tickets protect concurrent writes and ejects. Errors stay
  dirty and retry. `POST /disk/sync` waits outside the lock; `/status` reports
  `block_storage`. Host-folder policy is separate. → DEV §
  Background block-image persistence; tests `block_autosave`,
  `ai_control_server_smoke`.
- **Floppies autosave too** *(2026-09-19)* — every mounted 5.25" and 3.5"
  image (Disk II, SmartPort/Liron 3.5", //c+ on-board) reaches its file ~1 s
  after the drive goes quiet, **without an eject**, so a check of an image's
  bytes may read the file directly (after `POST /disk/sync` for certainty).
  `MediaAutosave.h` (media layer: state machine + per-mount commit ordering)
  + `mediaCommitExecutor()` (runtime, one worker). Every floppy save goes
  through `takeWriteBack`/`commitWriteBack`, so an older capture can never
  overwrite a newer one. The capture bumps the rewind epoch; the poll pauses
  during a scrub. `/status` adds `floppy_storage`. → DEV § Background floppy
  persistence; test `floppy_autosave`.
- **A commit never replaces a file it does not recognise, and never saves
  half a track** *(2026-11-05)*. Before writing, `commitMediaInOrder` checks
  the image file against what the mount read or what this process last wrote
  there (`MediaFileStamp`: time and size, then the contents). Changed by
  another program → the file is left alone and the guest's whole disk goes to
  `<name>.guest-<timestamp><ext>` for the rest of the mount (state
  `diverted`; `POST /disk/sync` fails, naming the copy). A sector image
  (`.dsk`/`.do`/`.po`) takes a dirty track only when **every** sector decodes;
  otherwise the commit fails and the surface is first saved as
  `<image>.recovered.woz`. A WOZ that loads damaged (bad CRC, unreadable track
  record) mounts **read-only** — `DiskImage::integrityWarning()` — and a save
  writes a real CRC. So a test that dirties a track must not break a sector
  (write in a sync gap), and one that rewrites a mounted image from outside
  will find its bytes intact and POM2's in the sibling. File work:
  `DiskImage_WriteBack.cpp`. Pinned by `media_external_change`.
- **A rewind may never cross an irreversible write** — the rewind ring never
  captures block-device (up to 32 MiB), 3.5" (800 KB) or writable-WOZ media, so
  rolling RAM back over a ProDOS SAVE would cross-link the volume. Instead every
  such write path bumps `pom2::mediaWriteEpoch()` at the storage leaf
  (`Block512Backing.h`) and `EmulationController::noteMediaWrite` drops the ring
  at its capture point. Printed output counts as irreversible too. Non-WOZ Disk II
  nibble writes deliberately do NOT bump — those *are* captured and a rewind is
  expected to undo them — but the floppy autosave's capture does. The cassette
  recording does not bump either: it follows the rewind, cut to each frame's
  `sideMark` (CASSETTE-002, DEV § Rewind).
- **A setting the MACHINE has to take leaves nothing behind on a refusal**
  — write it, ask for the rebuild, and put the key back EXACTLY as it was if
  the rebuild is refused: **absent stays absent** (`Settings::capture` /
  `restore`; `getString(key, "")` collapses the two cases `has()` exists to
  tell apart, and a refused Apply on a fresh install wrote `slot_1_card=""` …
  `slot_7_card=""`, so the next launch had no Disk II, no mouse and no sound
  card). The rule lives in `SettingRebuild.h`
  (`pom2::applySettingWithRebuild`), whose callers save only once the machine took
  it — saving first left the next launch running a level the user was told
  could not be applied. Same shape and same reason as `MouseGrab.h` /
  `KeyChord.h`: it was policy inside an ImGui callback that no test could
  reach, and two of the five call sites had drifted. A wrapper that takes the
  key as an ARGUMENT must name its shape in `tools/check_settings_keys.sh`,
  which reads the writes statically. Pinned by `settings_roundtrip`.
- **Every long-lived thread wears an exception barrier** — an exception
  escaping a `std::thread` callable calls `std::terminate()`, killing the
  process with no log line: a crash the user cannot report and you cannot
  diagnose. Spawn through `pom2::guardedThread(tag, fn)` or wrap the body in
  `pom2::runGuarded` (`ThreadGuard.h`). Pinned by `thread_guard`, which forks a
  child so the regression fails a test instead of killing the runner.
- **A card CPU gets a `Memory::ForeignBus`, never a branch in `M6502`** — POM2 has one 6502 core and it reaches memory through `Memory`. A coprocessor card (`WorkstationCard`) runs that core over its own map by putting a private `Memory` in foreign-bus mode. The rule this obeys is `docs/PERFORMANCE.md` §§ 8.2/8.5: a branch on the bus path costs 13-16 %, testing a flag there 7.2 %. So nothing was added — `flatBus_` *replaces* the `testMode` test both slow paths already made, and `foreignBus_` folds into the derived read gates the way `readDivert_` does. Measured at no cost, hashes identical (§ 9). → [DEV § Foreign bus](DEV.md#foreign-bus-memoryforeignbus)
- **Reach the emulated state through the lock** — `controller->lockState()` returns a `pom2::StateAccess` RAII handle that hands back `Memory` and the CPU, so `st.memory()` cannot be written without having taken `stateMutex`. Bare `stateMutex()` is reserved for mutual exclusion that touches neither (serialising a card pointer against a profile switch, say). It is **non-recursive** — a helper called from both locked and unlocked callers takes a `const pom2::StateAccess&` and lets the caller prove ownership (`MainWindow::plugSlotsFromSettings`). Only three things may reach `memory()`/`cpu()` unlocked: code running before the CPU worker starts, the keyboard latch / paste queue (own mutex, `Keyboard::mtx_`) and atomics, and UI-thread-confined SlotBus *topology* reads.
- **The guest is inside the loopback perimeter** — an emulated program is not
  outside the machine's trust boundary just because it runs on a 6502. The
  Uthernet II's sockets are *host* sockets and libslirp's router re-opens
  `10.0.2.2` as `127.0.0.1`, so a guest could drive POM2's own AI control
  server, which reads a loopback peer with no `Origin` as native. Both are
  fenced by default: `checkDestination` (a free function in `W5100Device.cpp`; 127/8, 0/8, 169.254/16,
  the cloud services 100.100.100.200 and 168.63.129.16, 224/4, 240/4 refused: a CONNECT as `SOCK_CLOSED` + `TIMEOUT`, a UDP datagram as `TIMEOUT` with the socket left open; no privileged local
  port, nor one of POM2's listener ports as configured —
  `W5100Device::setOwnListenerPorts`), `nat::routeDestination` for the built-in NAT (the
  gateway 10.0.2.2 is an alias for 127.0.0.1 only under the opt-in below —
  in Casso's design, which this NAT follows, it always is) and `SlirpOptions::allowHostLoopback` — which
  also drops, in `SlirpBackend::transmit`, any guest frame
  naming 127/8 directly (and 0/8, 169.254/16, 100.100.100.200, 168.63.129.16, 224/4, 240/4 — but a DHCP broadcast to 255.255.255.255:67 — whatever the
  opt-in; the built-in NAT also refuses the IPv6 metadata services
  fd00:ec2::254, fd20:ce::254, fd00:c1::a9fe:a9fe, fd00:42::42 and the EKS Pod
  Identity Agent's credentials service fd00:ec2::23), because libslirp's own
  `disable_host_loopback` only refuses the `10.0.2.2` alias route (libslirp
  ≥ 4.9.6 also rejects 127/8 and 0.0.0.0 itself — not the rest of 0/8, nor
  169.254/16 or 224/4 — so the opt-in then reaches the host through
  `10.0.2.2` only). One opt-in
  drives all three — settings key **`uthernet_allow_loopback`** (default false;
  **`uthernet_slirp_restricted`** additionally locks either NAT — libslirp
  or the built-in one — to DHCP, ping to 10.0.2.2/.3 and the published
  forwards (no DNS, as libslirp's restricted mode), and gives the Uthernet II no
  host sockets of its own: OPEN leaves them CLOSED). Opting one card out only moves the escape to the other.
  The FujiNet relay's peer can dial from the host too: the same key, false,
  closes the peer's MODEM unit, any unit whose DIB went unread, and — while
  the chain is unknown (no peer when the card looked, or one being
  enumerated) — every unit to OPEN/WRITE/CONTROL (`FujiNetCard`), while
  the peer's own `N:` (POM2's built-in `N:` off) and its TNFS host slots
  stay an open exposure (DEV § FujiNet).
  → [DEV § Uthernet II](DEV.md#uthernet-ii-w5100)
- **`--ai-control` honours the configured token** — `ai_control_token`, or
  `$POM2_AI_CONTROL_TOKEN`, which beats it wherever the server starts (the
  flag, the panel's Start, the launch that re-arms `ai_control_enable`:
  `AiControlServer::environmentToken`, 2026-12-04 — it used to reach the flag
  only); with neither set it runs the way the panel does,
  token-less on loopback behind the DNS-rebinding `Host` fence, and logs that
  it did. The fence applies in **both** branches (setting a token used to
  disable it), no CORS header is emitted anywhere, the compare is
  constant-time, five token guesses that fail within five seconds arm a 429
  (a refusal that carried no token is not a guess).
  → [DEV § AI control server](DEV.md#ai-control-server-aicontrolserver)
- **A Disk II only grows IWM hooks on an IWM machine** — `$C0nE`/`$C0nF`
  (mode register) and the `$C0nC` write handshake exist because the //c and
  //c+ put an IWM behind those switches; a real Disk II controller has no mode
  register. `DiskIICard::setIwmHost(bool)` gates them and `SlotCardFactory`
  sets it from `profileConfig(...).noPhysicalSlots`. It **defaults to true**,
  so a hand-built card in a test keeps the old behaviour (`iicplus_boot35`
  relies on that); only the factory path (and the SDK's `Core::attachDiskII`,
  Pom2Core.cpp:287) narrows it.
- **`cmake --build build --target probes` builds the manual tools** deliberately excluded from
  ctest tests (`EXCLUDE_FROM_ALL`; they assert nothing reproducible and some
  need untracked media). Run it before concluding a capability is missing —
  the 2026-09-07 sweep said "no built binary can boot an HDV" while
  `hdv_boot_dump` compiled fine. Probes write under `pom2test::probeOutDir()`
  (`tests/ProbeOutDir.h`: `--out` → `$POM2_PROBE_OUT` →
  `$TMPDIR/pom2_probes`), never the cwd.
- **Docs in English** — English is the reference language for all Markdown docs (README, CLAUDE, DEV, TODO, CHANGELOG, `docs/`). Write new docs and edits in English; the historical snapshots under `docs/archive/` are unmaintained and may still be French.

## Table of contents

- [Build & run](#build--run)
- [Subsystem map](#subsystem-map)
- [Memory map](#memory-map)
- [System profiles](#system-profiles)
- [Reset architecture](#reset-architecture)
- [CLI](#cli)
- [Version string locations](#version-string-locations)
- [Package payload](#package-payload)

## Build & run

```bash
./setup_imgui.sh             # one-time deps + clones imgui/ at the pinned commit
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 3 # → build/POM2
./run_emulator.sh            # cwd = repo root so roms/ probes resolve
```

**Dear ImGui is pinned** — `imgui_pin.env` is the single source of truth (repo + branch + commit), shared by `setup_imgui.sh`, `tools/fetch_imgui_pinned.sh` (the release + packaging path) and CI build jobs. POM2 requires the **`docking`** branch: the DockSpace that hosts the panels in `PanelCatalog.h` needs `ImGuiConfigFlags_DockingEnable`, which does not exist on `master`. The branch is force-pushed on every upstream rebase, hence the commit pin. Multi-viewport stays off. → [DEV § Docking](DEV.md#docking--layout-presets)

`POM2_CPU_CLOCK_HZ = 1 022 727` (14.31818 MHz / 14). The UI draws at the display's refresh (vsync, `glfwSwapInterval(1)`); the CPU worker's `cyclesPerFrame` comes from the active profile (`CpuClock.h`: **one video frame**, 17030 NTSC / **20280 PAL — the default profile is PAL**), paced at `pom2FrameIntervalNs` = frame / clock (16.652 / 19.968 ms, so 60.054 / 50.080 Hz and the exact clock; a real NTSC machine gives 59.92 Hz, its long-cycle average clock being 1 020 484 Hz — `CpuClock.h`), each tick ending on a frame boundary; `EmulationController`'s bare initialiser (NTSC) only holds until the first `applyProfile`. Until 2026-11-07 the budget was 17045 / 20313 per 16.667 / 20 ms: the tick end walked through the frame and dropped one frame per 19 s / 12.3 s lap (CHANGELOG). Single `stateMutex` guards CPU + Memory.

**No copyrighted firmware or third-party disk in the repo or a desktop package** *(2026-10-29)* — **except system software the owner chose to ship** *(2026-12-08)*: ProDOS 8 2.4.3, the DOS 3.3 System Master and ADTPro 2.1.0's disks in `packaging/disks/` (→ `bundled_disks/`), ADTPro's Speediboot files in `packaging/adtpro/` (→ `adtpro/`); sources and licences in THIRD-PARTY.md. `roms/` tracks only `floppy_samples/` (MAME's, CC0 1.0: `samples/LICENSE` @ mame0289) and `printer_samples/` (CC BY, no version named upstream); the disk folders track only the author's own GPL software (A2FILECMD 1.0, pom2games titles incl. `DIRTBIKE.dsk`) and French Touch's GPL DIX (`DIX-fix.po` in `disks_3.5/`, and the same file in `floppyemu/` for the browser) — the demos left `disks_5.4/` (the two ctest opens, `DD.dsk` + `fastloader.woz`, are in the test-media archive); `pic/` is the author's own photos + MIT drive art + the pictures of Help ▸ Thank you (`pic/credits/`, each credited in the window, licences in THIRD-PARTY.md) and two logos: French Touch's (`french_touch_logo.png`, theirs: the group's original logo, sent by Grouik for the credits on 2026-11-29 — it replaced the DIX repository's 280x64 one) and the Apple II logo of 1977 (`apple_ii_logo.png`, Wikimedia Commons `File:Apple_II.png`, PD-textlogo there — and a trademark of Apple). Every dump and third-party disk the tests open is in **archive.org `pom2_media_20261119_1827`** — `tools/fetch_test_media.py` downloads it and checks each file against `tools/test_media.sha256` (CI runs it in every build/test job; run it once in a fresh clone). The scenario disks and card firmware of the guest-peripheral tests (UniDisk, SCSI Rev C, ProFile ROMs, several WOZ titles) are a second list, `tools/peripheral_test_media.json`, fetched by `tools/fetch_peripheral_test_media.py` from their own hosts (hash-pinned) into a cache and handed to the tests through `POM2_*` environment variables. Four dumps come from the ROM archive below instead of the media one (SC-01A, SSI-263A, UniDisk 3.5, SCSI Rev C: `tools/test_firmware.sha256`, read by the same `fetch_test_media.py` since 2026-12-23). `.gitignore` covers `roms/*`, `disks_5.4/`, `disks_3.5/`, `hdv/`, `floppyemu/`, `cassettes/`: a new disk of your own goes in with `git add -f` after checking its licence. Apple's Disk II boot + P6 PROMs are no longer embedded in `DiskIICard.cpp`: without `roms/disk2.rom` a card boots with **POM2's own boot PROM** (`DiskIIBootRom.h`, written from the boot protocol; its read routine sits on the grid ProDOS's block 0 copies and patches, so DOS 3.3 and ProDOS both boot; pinned `diskii_pom2_boot_prom`), and a test that needs Apple's loads it (`tests/DiskIIRoms.h`). Without `diskii_p6.rom`, .dsk/.po/.nib run the legacy gate (except a 13-sector image, and any image while a WOZ is mounted in either drive) and a WOZ is read by **POM2's own sequencer** (`DiskIICard::ownSequencerStep`, a data separator written from observable behaviour — the same nibble stream and hold windows as Apple's P6, and for RWTS-shaped writes the same flux; pinned `diskii_own_sequencer`). Desktop packages carry **no** ROM (`stage_data.sh --verify` fails one that does); the WASM bundle alone keeps the //c + //e base (`apple2c-32Kv0.rom`, `apple2e.rom`, `apple2e_char.rom`, `mouse_341-0270-c.bin` as `wasm` entries — neither Disk II PROM: POM2's own boot PROM and sequencer replace them) because a browser cannot fetch from archive.org (no CORS). A desktop install asks once, at the first launch that finds catalogued dumps missing, to download the rest (`MainWindow_RomOffer.cpp`, setting `rom_download_offered`; any time later: ROM Status → Download missing ROMs, or drop a dump on the window, `RomImport.h`). **Source order** (`RomFetch.h`): POM2's archive on archive.org (`pom2_firm_202612/pom2_firm.zip`, one download), then — per entry it cannot supply — RetroBIOS at a **pinned** commit (`441d4129` since 2026-11-06, the merge of RetroBIOS PR #86: its `main` serves the whole catalogue again, after three weeks in which 22 dumps existed only at the old pin — `docs/audits/retrobios-gap-2026-10-29.md`; a pin all the same, because `main` has moved under the catalogue once). Every file SHA-256-gated whatever its source. Default profile is **`Apple //e Enhanced PAL`**, then `Apple ][+` when no //e ROM is found, then **`Apple //c PAL`** when only the //c firmware is (a tree with a //c dump and no //e one — a desktop package ships no ROM at all, the browser bundle carries both); see [System profiles](#system-profiles) for ROM probe order and the default slot map.

## Subsystem map

Detail lives in `DEV.md`. This map is the index — file pair + one-line note + DEV anchor.

| Subsystem | Files | DEV anchor |
|---|---|---|
| 6502 / 65C02 / Rockwell / WDC | `M6502.h/.cpp` | [§ CPU](DEV.md#cpu) |
| Z80 core (standalone, zexall-clean) | `Z80.h/.cpp` | [§ Z80 core](DEV.md#z80-core-z80hcpp--softcardcpm-phase-1) |
| Microsoft SoftCard (Z80 DMA bus master) — catalog `softcard` | `SoftCardZ80.h/.cpp` | [§ SoftCard Z80](DEV.md#softcard-z80-softcardz80hcpp--cpm-phase-2) |
| ALS "The CP/M Card" (Z80B, own 64 KB, CP/M Plus; map read off ALS's software) — catalog `alscpm` | `AlsCpmCard.h/.cpp` | [§ ALS CP/M Card](DEV.md#als-the-cpm-card-alscpmcard) |
| Microsoft SoftCard II (6 MHz Z80, own 64 KB, Am2950 latch at `$C0n0`; not a bus master; izapple2 port) — catalog `softcard2`; its 17 "6502 BIOS calls" decoded into the OS-call trace | `SoftCardIICard.h/.cpp`, `SoftCard2Protocol.h/.cpp` | [§ SoftCard II](DEV.md#softcard-ii-softcardiicard) |
| PCPI Applicard (6 MHz Z80, own 64 KB, 2 KB boot ROM `roms/applicard_v9.bin`; MAME `a2applicard` port) — catalog `applicard` | `ApplicardCard.h/.cpp` | [§ Z80 cards with their own RAM](DEV.md#z80-cards-with-their-own-ram-applicard-premium-softcard) |
| Premium SoftCard //e — the AUX-slot card (aux 64 KB + 80 col + Z80 on that RAM), seated on SlotBus **slot 0**; setting `premium_softcard`, Devices ▸ Z80 / CP/M cards; `$C07E` register, A15 flip and status hooks in `Memory::AuxSlotPort` | `PremiumSoftCard.h/.cpp` | [§ Z80 cards with their own RAM](DEV.md#z80-cards-with-their-own-ram-applicard-premium-softcard) |
| CCS 7710 serial — a 6850 ACIA in any slot (the SoftCard II CP/M's "type 3" card; slot 1 = its printer, spooled to the ImageWriter); CCS's 7710-03 PROMs execute when in roms/ (LLE reference), else POM2's own page, compared against them by `ccs7710_card`; switch `ccs7710_firmware` — catalog `ccs7710` | `Ccs7710Card.h/.cpp` | [§ CCS 7710](DEV.md#ccs-7710-ccs7710card) |
| E-Z Color Graphics Interface (BYTE 1982) — a TMS9918A VDP, 16 KB VRAM, its own monitor (Display ▸ Card Monitor); every even `$C0nX` data, odd register (A0 only, BYTE Fig. 4); /INT via jumper JP2 (`ezcolor_interrupt`): /NMI by default as published (the bus /NMI line, edge-triggered, `SlotPeripheral::assertNmi`; nothing saved, the ROM jumps to $03FB), slot IRQ, or open; the VDP's access window ENFORCED (silicon-strict, drops counted; 8 nominal cycles safe in the [D] openMSX slot model — [B] TI Table 2-2 allows up to 8 µs, so a program for the real card leaves 9) — catalog `ezcolor`, SDK `attachEzColor`. The VDP is POM1's (`TMS9918.*`, imported, namespace `pom2::tms`) | `EzColorCard.h/.cpp`, `TMS9918.h/.cpp` | [§ E-Z Color](DEV.md#e-z-color-graphics-interface-ezcolorcard) |
| DAN ][ Controller (8255 + ATmega serving two SD images as ProDOS volumes; izapple2 `cardDan2Controller.go`) — its EPROM `roms/dan2_eprom.bin` when present (LLE reference), else POM2's page; switch `dan2_firmware` — catalog `dan2` | `Dan2Card.h/.cpp` | [§ DAN ][](DEV.md#dan--controller-dan2card) |
| Saturn 128K — eight language cards in any slot, over the bus INH line (`Memory::LcInhibitor`) — catalog `saturn` | `SaturnCard.h/.cpp` | [§ Saturn 128K](DEV.md#saturn-128k-saturncard) |
| Videx UltraTerm (80-160 col, own video switch, ROM-gated; MAME `a2ultraterm`) — catalog `ultraterm` | `VidexUltratermCard.h/.cpp` | [§ Videx UltraTerm](DEV.md#videx-ultraterm-videxultratermcard) |
| CP/M file system on a 140 KB image + host tool `pom2_cpm` (ls/get/put/rm). **Text is converted** — CP/M text is CR LF, ends at `^Z` and fills whole 128-byte records; a CP/M file carries no type, so the extension decides (`--text`/`--binary` override) and a file taken off as text is named `.TXT`. **The sector order is read, not assumed**: a disk whose directory reads in two orders refuses writes until `--order dos|prodos|cpm` | `CpmDiskFs.h/.cpp`, `pom2_cpm.cpp` | — |
| DOS 3.3 file system on a 140 KB image + host tool `pom2_dos33` (ls/get/put/rm, `list` = an **A or I** program as text); File ▸ Save BASIC listing (the **Applesoft or Integer BASIC** program in RAM, as text — Applesoft from TXTTAB `$67/$68`, Integer from PP `$CA/$CB` up to HIMEM `$4C/$4D`, gated on `looksLikeProgram`) | `Dos33DiskFs.h/.cpp`, `ApplesoftListing.h/.cpp`, `IntegerBasicListing.h/.cpp`, `pom2_dos33.cpp`, `basiclisting/BasicListing.*`, `MainWindow_BasicListing.cpp` | — |
| ProDOS volume edited **in place** + host tool `pom2_prodos` (ls/get/put/rm/mkdir/list; `.po`/`.hdv` any size, 140 KB `.dsk`/`.do`, `.2mg` with its header kept). All-or-nothing: a refused change leaves the image byte-identical | `ProDOSDiskFs.h/.cpp`, `ProDOSImageFile.h/.cpp`, `pom2_prodos.cpp` | [§ Host disk tools](DEV.md#host-disk-tools-pom2_disk-pom2_prodos-pom2_dos33-pom2_cpm) |
| Disk builder + host tool `pom2_disk` (new: formatted empty DOS 3.3 / ProDOS data disk; boot: a disk that starts a binary with no OS; info / recover: a WOZ's own account, and a healthy copy of a damaged one; inspect / compare / extract: a volume's files; import-trackstar: Trackstar records to WOZ). **No Apple code**: a blank disk booted by mistake prints `NOT A STARTUP DISK`. Also behind the Disk Library's New Blank | `DiskBuilder.h/.cpp`, `WozRecover.h/.cpp`, `WozCompat.h`, `pom2_disk.cpp` | [§ Host disk tools](DEV.md#host-disk-tools-pom2_disk-pom2_prodos-pom2_dos33-pom2_cpm) |
| What a host file becomes on `put` — AppleSingle unwrapped, type from the name, an Applesoft **listing tokenized** (rules from the ROM's PARSE `$D559`); shared by `pom2_dos33` and `pom2_prodos` | `HostFileImport.h/.cpp`, `ApplesoftTokenizer.h/.cpp`, `AppleSingle.h/.cpp` | [§ Host disk tools](DEV.md#host-disk-tools-pom2_disk-pom2_prodos-pom2_dos33-pom2_cpm) |
| Memory + IIe paging + RamWorks | `Memory.h/.cpp` (keyboard latch + paste FIFO → `Keyboard.h/.cpp`; game port → `PaddleInputs.h`; write/read watchpoints → `MemoryWatch.cpp`; beam-time video RAM for the display → `MemoryVideoLog.cpp`) | [§ Memory](DEV.md#memory) |
| Display (HGR / DHGR / 80-col) | `Apple2Display.h/.cpp` | [§ Display](DEV.md#display) |
| Composite NTSC shader (OpenEmulator-style) | `NtscPostProcessor.*`, `OpenGLShader.*` | [§ Composite NTSC shader](DEV.md#composite-ntsc-shader-colorcompositeoe) |
| AppleWin NTSC (CPU IIR-LUT) | `AppleWinNtsc.h/.cpp` | [§ AppleWin NTSC](DEV.md#applewin-ntsc-colorapplewin) |
| CRT glass pass (scanlines, mask, vignette, phosphor γ, glow) — its settings are **per monitor**: a built-in preset per display mode plus the fields the user changed on it (`crt_<monitor>_<field>`; absent = the preset). The **CRT Settings** window draws only the controls that act on the mode on screen: the rule is `CrtPanelPolicy.h` (pinned `crt_panel_policy`, `crt_panel_wiring`), the window `crtsettings/CrtSettings_ImGui.*`, load/save in `MainWindow_CrtPanel.cpp`; MIXED text is a three-way choice (`MixedTextChoice.h`, `ntsc_mixed_text`) | `CrtEffectStack.*`, `CrtPresets.h`, `CrtPanelPolicy.h`, `crtsettings/CrtSettings_ImGui.*`, `MixedTextChoice.h` | [§ CRT effect stack](DEV.md#universal-crt-effect-stack-crteffectstack), [§ per monitor](DEV.md#crt-settings-per-monitor-crtpresetsh) |
| Le Chat Mauve RGB — one catalog key `chatmauve`, five variants by the `chatmauve_variant` setting (Féline · Adaptateur //c · Eve with `$C0B0-$C0BF` + CPREG auto-write · RVB Graph with `$C0F0+S+U+K` + `$C70F-Bn` colour registers, from its manual · Video-7) | `LeChatMauveCard.h/.cpp` (state), `Apple2Display_ChatMauve.cpp` (painters), `LeChatMauve_ImGui.*`, `docs/chatmauve_plan.md` | [§ Le Chat Mauve](DEV.md#le-chat-mauve-lechatmauvecard) |
| Videx Videoterm 80-column card (][ / ][+, slot 3, ROM-gated) — catalog `videoterm`; HD6845S register file; its 720×216 picture replaces the Apple's while TEXT + AN0 (`DisplayState::an0`). **Dropped from the plan on every `iieMode` profile** (`SlotConfigurationCoordinator::resolve`, the saved key kept): a //e's 80 columns are built in, and the card's `$C0Bx` decode would cut the Chat Mauve's Eve window | `VidexVideotermCard.h/.cpp`, `Hd6845Crtc.h/.cpp`, `CardVideoSource.h` | [§ Videx Videoterm](DEV.md#videx-videoterm-videxvideotermcard) |
| Card Monitor — the monitor switch for a card with its own picture (soft video switch / Apple video / card video, setting `card_monitor_switch`) + a second monitor, opened as a tab beside the Apple II Screen when such a card is plugged (the screen stays in front and cannot be closed) | `MainWindow_CardMonitor.cpp`, `Apple2Display::CardMonitor` | [§ Videx Videoterm](DEV.md#videx-videoterm-videxvideotermcard) |
| VidHD — IIgs Super Hi-Res on a //e (any slot, no ROM) — catalog `vidhd`; latches eight write-only registers (`$C021 $C022 $C029 $C02B $C034 $C035 $C068 $C06E`: colours along the beam in the firmware's table, DHGR mono, the `$C06E` pause), SHR (NEWVIDEO bit 7) paints 640×1000 from the CPU's aux bank through `CardVideoSource`; Control Panel (Devices ▸ Graphics cards: `vidhd_*` preferences, colours = registers, `VDHD` v3). **Dropped on ][ / ][+ and //c** | `VidHDCard.h/.cpp`, `VidHDPreferences.h`, `MainWindow_VidHD.cpp` | [§ VidHD](DEV.md#vidhd-vidhdcard) |
| Speaker / Cassette / Audio bus (stereo; mono sources are pan-placed); the start-up runs WIDE then comes down (`AudioWarmup.h`: device ≥ 1024 frames and a 300 ms speaker lead until 3 s steady, the device back at a quiet moment; the speaker re-times a lead only in silence, `SpeakerDevice::setRealtimeLead`); the device buffer is a ladder climbed on late callbacks (`AudioBufferPolicy.h` + its state in `AudioBufferLadder.h`: 256 frames on a desktop, 1024 on a Linux ARM board, 2048/4096 in the browser; Audio panel ▸ Device buffer pins a rung); a lost or changed output device is re-opened (`AudioDeviceWatch.h`: reroute, unexpected stop, or 2 s without a callback) | `AudioDevice.*`, `AudioBufferPolicy.h`, `AudioBufferLadder.h`, `AudioDeviceWatch.h`, `SpeakerDevice.*`, `CassetteDevice.*`, `cassettedeck/CassetteDeck_ImGui.*`, `cassettedeck/Pom2CassetteDeck.*` | [§ Audio](DEV.md#audio), [§ Device buffer](DEV.md#device-buffer-a-ladder-climbed-on-late-callbacks-2026-11-01), [§ Stereo bus](DEV.md#stereo-bus-2026-08-01) |
| Mockingboard A/C + Sound II + Sound/Speech I (`mockingboard_i`, Votrax SC-01A, `Sc01a.h`) + the //c's 4c (one 6522) + the MEGA Audio's (`megaaudio`, FPGA 6522: IRQ a cycle late, `Via6522::Quirks`) | `Mockingboard.h/.cpp` + `Via6522.h` + `Ay3_8910.h` + `AyPsgSynth.h` | [§ Mockingboard](DEV.md#mockingboard), [§ Sound II](DEV.md#mockingboardcard-variantsoundii) |
| Phasor (2×VIA, 4×AY, 2×SSI263AP) | `PhasorCard.h/.cpp` + `AyPsgSynth.h` | [§ Phasor](DEV.md#phasor-applied-engineering) |
| AY PSG audio-thread synth (shared: generators, mixer, band-limiting, DC) | `AyPsgSynth.h` | [§ Mockingboard](DEV.md#mockingboard) |
| SSI263 speech chip — three voices: the 62 recorded phonemes, a register-driven formant synthesiser that follows the pitch and filter registers (port of Casso's, constants grade F), or the chip model computed from its parameter ROM `roms/ssi263a.bin` (port of AppleWin's `SSI263Synth`); the default `auto` is the chip model when that ROM is installed, else the recordings (Audio Mixer ▸ Speech chip voice, setting `ssi263_voice`) | `Ssi263.h/.cpp` + `Ssi263PhonemeData.h/.cpp`, `Ssi263Formant.h/.cpp`, `Ssi263Native.h/.cpp` | [§ SSI263](DEV.md#ssi263--echo-street-electronics) |
| Cricket / Echo (SSI263) — catalog `echoplus` | `EchoPlusCard.h/.cpp` | [§ EchoPlusCard](DEV.md#echopluscard-cricket--ssi263-class--catalog-echoplus) |
| Echo+ (TMS5220C LPC + 2×AY, single VIA) — catalog `echoplus_tms` | `EchoPlusTMS5220Card.h/.cpp` | [§ EchoPlusTMS5220Card](DEV.md#echoplustms5220card) |
| Grappler+ (Orange Micro, ROM-gated) — catalog `grappler` | `GrapplerCard.h/.cpp` | [§ Grappler+](DEV.md#grappler-orange-micro) |
| Grappler (1981) — `grappler1` · Apple Parallel Interface — `pic` (ROM-gated; their printer is a `CentronicsPrinter`) | `GrapplerClassicCard.*`, `AppleParallelCard.*`, `CentronicsPrinter.*` | [printer-detection §§ 8-9](docs/printer-detection.md#8-grappler-1981) |
| Printer side of a slot, read/set from outside (CLI, HTTP, library) + per-slot bus-access log + stream→PNG | `PrinterPortControl.*`, `SlotBus.h` (`enableAccessLog`), `PrinterRender.*`, `AiControlServer_Printer.cpp` | [printer-detection § 12](docs/printer-detection.md#12-pom2s-controls-cli-http-library) |
| Floppy mechanical sounds (MAME WAV samples; optional Virtual ][ bank, never packaged; optional 5.25" door + track-0 stop "extras" fetched locally by `tools/install_drive_extras.py` — OpenEmulator's, licence not stated, never packaged) | `FloppySoundDevice.h/.cpp`, `FloppySoundSink.h` (`bump`) | [§ Floppy sounds](DEV.md#floppy-mechanical-sounds) |
| Printer mechanical sounds (synthesised grains; a RECORDED ImageWriter II bank shipped in `roms/printer_samples/`, CC BY, default when present — setting `printer_sound_recorded`; optional user-supplied Virtual ][ loop) | `PrinterSoundDevice.*`, `PrinterSoundSink.h` | [§ Printer sound](DEV.md#printer-sound-printersounddevice) |
| TransWarp accelerator (Applied Engineering) — catalog `transwarp` | `TranswarpCard.h/.cpp` | [§ TransWarp](DEV.md#transwarp-applied-engineering) |
| Zip Chip — 6502-socket accelerator (not a slot) for the ][, ][+, //e and plain //c: speeds 0.67-4 MHz by `$C05D`, a 65C02 in the socket, setting `zip_chip`, Devices ▸ Accelerators; Memory's `$C0xx` slow path only | `ZipChip.h/.cpp`, `CpuSocketAccelerator.h` | [§ Zip Chip](DEV.md#zip-chip-cpu-socket-zipchip) |
| FASTChip //e — the other socket accelerator, //e only (0.2-16.6 MHz, `$C06A-$C06F`, from a2heaven's User's Guide), setting `fast_chip` + `fast_chip_speed`; one socket, so it and the Zip Chip exclude each other | `FastChip.h/.cpp` | [§ FASTChip](DEV.md#fastchip-e-cpu-socket-fastchip) |
| Memory Expansion "Slinky" (1 MB RAM disk, real 341-0344A ROM) — catalog `slinky` | `SlinkyCard.h/.cpp` | [§ Slinky](DEV.md#memory-expansion-card--slinky-slinkycard) |
| S.A.M. 8-bit DAC (speech) — catalog `sam`; the MEGA Audio's four DACs at `$C0n0-$C0n3` (L/R/L/R, `$C0n4-F` mirrored) — catalog `megaaudio_sam`, session kind 17 identity `01`; stamps on `StockTimeline.h` | `SamCard.h/.cpp`, `Dac8Audio.h/.cpp`, `StockTimeline.h` | [§ S.A.M.](DEV.md#sam-8-bit-dac-samcard-dac8audio), [§ four DACs](DEV.md#the-mega-audios-four-dacs-megaaudio_sam-samcardvariantmegaaudio) |
| A.L.F. Apple Music II / MC1 — three SN76489N at `$C0n0` left, `$C0n1` right, `$C0n2` middle, clocked by **Q3** (2 × phase 0: MAME's clock is an octave low and its ports 1/2 swapped — the schematic wins), no ROM, reads float; session kind 45 — catalog `alf` | `AlfMusicCard.h/.cpp`, `Sn76489.h` (registers), `Sn76489Synth.h` (generators) | [§ A.L.F.](DEV.md#alf-apple-music-ii-alfmusiccard-sn76489-sn76489synth) |
| Porte Parole (Ediciel / Matra & Hachette, French text-to-speech) — an MEA8000 at `$C0n0` data/status, `$C0n1` command, slot 4; Sébastien Pourcel's MEA8000 engine (`third_party/porteparole-mea8000/`, unchanged) behind POM2's adapter, timing and snapshots — catalog `porteparole` | `PorteParoleCard.h/.cpp`, `Mea8000.h/.cpp` | [§ Porte Parole](DEV.md#porte-parole-porteparolecard-mea8000) |
| Passport MIDI Interface — an MC6840 timer + an MC6850 ACIA (timed, 320 µs a byte at 31 250 baud), no ROM, slot 2 — catalog `passportmidi`; its bytes, stamped in slot-bus ticks (the machine's time, never an accelerator's), go to a host MIDI port (CoreMIDI + Apple's DLS synth / WinMM / ALSA seq) on a scheduling thread and to a `.mid` timed from those ticks (Audio Mixer ▸ MIDI out, setting `midi_out_port`) | `PassportMidiCard.h/.cpp`, `Mc6840Ptm.*`, `Mc6850Acia.*`, `MidiMessageAssembler.*`, `MidiFileWriter.*`, `MidiOutputCoordinator.*`, `HostMidiPort*.cpp`, `MainWindow_Midi.cpp` | [§ Passport MIDI](DEV.md#passport-midi-passportmidicard-mc6840ptm-mc6850acia) |
| Character-generator dump conventions (incl. Videx LOWER CASE CHIP) | `CharRomDump.h/.cpp` | [§ Character generators](DEV.md#character-generators-and-the-videx-lower-case-chip) |
| Slot bus + wire-OR IRQ + edge-triggered /NMI (pin 29) | `SlotBus.h`, `SlotPeripheral.h` | [§ Slot bus](DEV.md#slot-bus--irq-aggregation) |
| Hand-written slot ROMs — labels, bounded regions, resolved branches | `SlotRomAsm.h` | [§ Hand-written slot ROMs](DEV.md#hand-written-slot-roms-slotromasmh) |
| DiskImage / DiskIICard / Snapshot | `DiskImage.*`, `DiskIICard.*`, `SnapshotIO.*` | [§ Storage](DEV.md#storage) |
| Atomic **+ flushed** file commit (media images past the drive cache on macOS: `F_FULLFSYNC`) — every write-back goes through it, PDF exports included; `tempSiblingPath` makes the scratch name unique per process *and* per call, so two POM2s on one `$HOME` cannot truncate each other | `AtomicFileReplace.h` | [§ Write-back commit](DEV.md#how-a-media-write-back-commits-atomicfilereplaceh) |
| Two-phase media mount — keeps the file read off `stateMutex` | `MediaMount.h/.cpp` | [§ Two-phase mount](DEV.md#two-phase-media-mount-mediamounthcpp) |
| Machine snapshot + Rewind ring (MicroM8-style) | `MachineSnapshot.*`, `RewindBuffer.*` | [§ Rewind](DEV.md#rewind--time-travel) |
| 3D voxel view (MicroM8-style) + camera math | `Voxel3DRenderer.*`, `Mat4.h` | [§ 3D voxel](DEV.md#3d-voxel-view) |
| ProDOS block backing + HDV cards (the `hdv` card: drive 1 + drive 2) — SDK `attachHardDisk`, [docs/SDK.md](docs/SDK.md#hard-disk) | `Block512Backing.*`, `ProDOSHardDiskCard.*`, `CffaCard.*`, `AtaBlockDevice.*` | [§ HDV](DEV.md#prodosharddiskcard-hdv--synthetic-block-model), [§ CFFA](DEV.md#cffacard-cffa-20--mame-faithful-ide) |
| ProDOS host folder (a directory served as a volume) | `ProDOSVolume.*`, `ProDOSBlockCard.h` | [§ ProDOS host folder](DEV.md#prodos-host-folder) |
| **The host exchange convention** — `NAME[#TTAAAA]` (CiderPress), the extension↔type tables and the DOS 3.3↔ProDOS type map, in ONE file shared by the ProDOS host folder, `pom2_dos33` and the HGR Paint editor's `PIC#062000` | `HostFileTag.h/.cpp` | — |
| TNFS media (fetch a disk image from a TNFS server into a local cache) | `TnfsClient.*`, `TnfsMedia.*` | [§ FujiNet](DEV.md#fujinet-sp-over-slip-relay) |
| IWM (//c, //c+, Mac, IIgs) | `IWMDevice.*` | [§ IWM](DEV.md#iwm-c-on-board) |
| SmartPort 3.5" //c+ on-board (`.po`/`.2mg`/`.woz`) | `Disk35Image.*`, `Sony35Drive.*`, `Sony35Gcr.*`, `SmartPortHub.*` | [§ SmartPort 3.5"](DEV.md#smartport-35-stack) |
| SmartPort slot card (HLE of Apple's UniDisk 3.5 interface card, the Liron), 2 to 14 units (8 by default; Apple supports two UniDisk 3.5 per card); also the //e's **Apple II 3.5 Disk Controller Card** mode (the 1991 SuperDrive card: catalog `superdrive`, 1.44 MB block service) | `SmartPortCard.*`, `SmartPort*Unit.*` | [§ SmartPortCard](DEV.md#smartportcard-e-liron-class) |
| UniDisk 3.5 interface card (the Liron) at silicon level — real EPROM + IWM, boots over the SmartPort **bus** (its firmware speaks nothing else: it cannot run a plain Apple 3.5 Drive), 2 to 14 units (3.5" or HDV each) — catalog `liron` | `LironCard.h/.cpp` | [§ SmartPort 3.5"](DEV.md#smartport-35-stack) |
| SmartPort bus responder — an HLE UniDisk 3.5 answering INIT / STATUS / READ / WRITE at the byte level of the wire | `SmartPortBusDevice.h/.cpp` | [§ SmartPort bus](DEV.md#the-smartport-bus-smartportbusdevice) |
| UniDisk 3.5 drive processor — its 65C02 + 8 KB ROM (`roms/unidisk.bin`) + IWM + Sony mechanism, run only for CONTROL $05-$07 (EXECUTE / set address / download) on a `liron` 3.5" bay; reset by a bus reset and a power cycle; `LIR3` session record | `UniDiskProcessor.h/.cpp` | [scenarios](docs/audits/casso-peripheral-scenarios.md) |
| Apple II SCSI Card Rev C — real 341-0437-A over an NCR 5380 and a SCSI-1 bus (Casso port, MIT), two block targets: bay 0 = ID 6, bay 1 = ID 5; ROM-gated; session kind 46 — catalog `scsi-revc` | `scsi/AppleScsiCard.*`, `scsi/Ncr5380.*`, `scsi/ScsiBus.*`, `scsi/IScsiTarget.h` | [Rev C](docs/audits/casso-peripheral-scenarios.md) |
| Apple ProFile 5 / 10 MB — Apple's ROM over the drive's handshake; `pom2_headless --profile5/--profile10` only, no session record | `ProFileCard.h/.cpp` | [scenarios](docs/audits/casso-peripheral-scenarios.md) |
| Apple II 3.5 Disk Controller at silicon level, 800K GCR — real 341-0438-A on the card's 65C02; `pom2_headless --superdrive-800` only (the GUI's `superdrive` is the block service above) | `SuperDriveGcrCard.h/.cpp` | [scenarios](docs/audits/casso-peripheral-scenarios.md) |
| Portable tools for POM1, host adapters and isolated ImGui smoke test | `cmake/portable-tools/`, `tests/portable_tools_smoke.cpp` | [integration](docs/backlog/pom1-tools.md) |
| Disk Commander (File ▸ Disk Commander or Disk Library ▸ View contents) — catalogs of ProDOS (Apple /// SOS labelled), DOS 3.2/3.3, the 800 KB UniDOS / AmDOS / OzDOS pairs, CP/M, Pascal, RDOS, SmallDOS (Wilderness), Infocom and Gutenberg images — raw, 2IMG, WOZ, NIB, DiskCopy 4.2 or MacBinary-wrapped — and of ShrinkIt, Binary II, AppleSingle and BinSCII archives (a disk or archive found inside opens in place, read only; what archives expand to is bounded at 64 MiB across all levels), extraction (never over a disk a drive or an ADTPro server holds: `CommanderMediaGuard.h`; host names made safe: `GuestNameText.h`), extraction, Save as PNG / text / CSV, AY tunes handed to the AY Keyboard, and previews of text, document, picture, font and animation formats | `diskcommander/*` (`DiskCatalog.*`, `ArchiveCatalog.*`, `LegacyCatalog.*`, `DiskFilePreview.*`, `PreviewExport.*`, `CatalogTune.*`, `DiskCommander_ImGui.h`, `CommanderPreview.cpp`, `CommanderNested.cpp`, `CommanderExport.cpp`, `CommanderTools.cpp`, `CommanderTransfer.cpp`, `CommanderMediaGuard.h`, `DiskFileImport.*`), `BinaryII.*`, `BinSCII.*`, `Squeeze.*`, `NuFxArchive.*`, `DiskCopy42.*`, `MacBinary.h`, `GuestNameText.h`, `third_party/a2fc-readers/`, `third_party/casso-visicalc/` | [formats](docs/backlog/disk-contents-formats.md) |
| //c / //c+ external 3.5" port — bus responder behind `$C0E0-$C0EF` (own IWM register tracker on the //c, riding the shared IWM on the //c+), units from the slot-5 card; the Disk II keeps the 5.25" | `IIcExternalSmartPort.*`, `SmartPortBusPort.h` | [§ //c external port](DEV.md#the-c-external-35-port-iicexternalsmartport) |
| Super Serial + telnet | `SuperSerialCard.h/.cpp` | [§ SSC](DEV.md#super-serial-card-slot-2--telnet-bridge) |
| Zilog Z8530 SCC (Mac / IIgs / Workstation Card serial chip) | `Scc8530Device.h/.cpp` | [§ Z8530 SCC](DEV.md#zilog-z8530-scc-scc8530device) |
| Apple II Workstation Card (LocalTalk coprocessor: own 65C02 + RAM + SCC) — catalog `workstation` | `WorkstationCard.h/.cpp` | [§ Workstation Card](DEV.md#apple-ii-workstation-card-workstationcard) |
| Uthernet I (CS8900A NIC) | `UthernetCard.*`, `Cs8900aDevice.*` | [§ Uthernet I](DEV.md#uthernet-i-cs8900a) |
| Uthernet II (W5100 hardware TCP/IP) | `UthernetIICard.*`, `W5100Device.*` | [§ Uthernet II](DEV.md#uthernet-ii-w5100) |
| Ethernet host transport — libslirp where the build has it, else **POM2's built-in NAT** (no library: ARP, DHCP, ping, DNS answered from the host resolver, UDP + TCP relays; same 10.0.2.x numbering, same loopback fence — the gateway is the host's loopback only under `uthernet_allow_loopback`). Setting `ethernet_backend`: `slirp` = "the NAT, whichever the build has" · `builtin` · `loopback` · `none` | `NetworkBackend.h`, `SlirpNetworkBackend.*`, `BuiltinNatBackend.*`, `Nat*.{h,cpp}`, `NetworkCardSettings.*` (a card's host settings, Slot Config + session load) | [§ Network backends](DEV.md#network-backends), [§ built-in](DEV.md#the-built-in-virtual-network-builtinnatbackend) |
| Host sockets (POSIX / Winsock, one compat header) | `SocketCompat.h`, `SocketUtil.h` | [§ Host sockets](DEV.md#host-sockets-posix--winsock) |
| Host serial ports (POSIX termios / Win32 DCB) | `SerialPort.h/.cpp` | [§ Host serial](DEV.md#host-serial-ports-serialport) |
| POM2's ADTPro Server — the ADTPro client's transfers with a host folder, two VSDrive volumes and Speediboot, for a REAL Apple II on the host's serial port (`AdtServer` on a thread, `AdtHost`) or the Apple II inside POM2 (the engine as its serial card's transport, paced in machine cycles); Tools ▸ ADTPro Server, host tool `pom2_adt` (ports / serve / audio-devices / wav / unwav). Three links, each for a real Apple II and for the one inside POM2: serial; **Ethernet** (UDP 6502: a host socket bound to 127.0.0.1 unless told otherwise, and — the fence untouched — a virtual host at 10.0.2.65 on the emulated network); **cassette** (the Monitor's tape format: the host's sound card both ways, or the deck's jacks in machine cycles; ADTPro's audio bootstrap). Everything ADTPro in `src/adtpro/`. Not verified on real hardware | `adtpro/AdtEngine.*`, `adtpro/AdtNibble.*`, `adtpro/VsDriveProtocol.*`, `adtpro/AdtBootstrap.*`, `adtpro/AdtServer.*`, `adtpro/AdtHost.*`, `adtpro/AdtMachineTransport.*`, `adtpro/AdtLink.h`, `adtpro/AdtUdpEnvelope.h`, `adtpro/AdtUdpLink.*`, `adtpro/AdtGuestUdpBackend.*`, `adtpro/AdtAudioCodec.*`, `adtpro/AdtAudioLink.*`, `adtpro/AdtCassetteLine.*`, `adtpro/AdtAudioBootstrap.*`, `adtpro/AdtAutoStart.*` (the one button that starts ADTPro on the Apple II inside POM2), `CassetteLine.h`, `AudioCaptureDevice.*`, `AudioLineOutput.*`, `SampleRing.h`, `HostAddresses.*` (this computer's LAN addresses, shown as SERVER IP ADDR), `adtpro/AdtProServer_ImGui.*` + `adtpro/AdtProServer_Apple.cpp` + `adtpro/AdtProServer_Widgets.h` (the window: a status bar on top, one task of step 3 at a time), `MainWindow_AdtPro.cpp`, `adtpro/pom2_adt.cpp`, `adtpro/pom2_adt_audio.cpp`, `adtpro/AdtVolumeClaim.h` + `ServedMediaFiles.h` (a volume either server holds is a mounted file: no drive takes it, no second server either) | [plan](docs/adt_server_plan.md) |
| Helper-process supervision (POSIX fork / Win32 CreateProcess) | `ChildProcess.h/.cpp` | [§ FujiNet](DEV.md#fujinet-sp-over-slip-relay) |
| FujiNet relay (SP-over-SLIP; TCP + USB CDC) — catalog `fujinet` | `FujiNetCard.*`, `SpOverSlipLink.*`, `SpTransport.h`, `SpTcpTransport.cpp`, `SpSerialTransport.cpp`, `SlipFramer.h` | [§ FujiNet](DEV.md#fujinet-sp-over-slip-relay) |
| Printer card (synthetic → spool) | `PrinterCard.h/.cpp` | [§ Printer](DEV.md#printer-card-parallel-synthetic) |
| Grappler+ printer (ROM-gated) | `GrapplerCard.h/.cpp` | [§ Grappler+](DEV.md#grappler-orange-micro) |
| ImageWriter II printer + paper tray (host-side, fed by any printer card, the SSC tap or a FujiNet printer unit) + PDF export | `ImageWriter.*`, `ImageWriterRom.h` (generated), `ImageWriterPdf.*`, `imagewriter/ImageWriter_ImGui.*`, `PrinterFeedCursor.h` | [§ ImageWriter](DEV.md#imagewriter-ii-printer-host-side) |
| Screen dump → printer (synthesised `ESC G` stream) | `PrinterScreenDump.h/.cpp` | [§ Screen dump](DEV.md#screen-dump-printerscreendump) |
| PostScript → page, by DELEGATION to a host Ghostscript (LaserWriter) | `PostScriptRender.h/.cpp` | [plan 2 § 4](docs/printer_plan_2.md#4-the-laserwriter-palier-2--postscript-by-delegation-) |
| Print history (durable printouts, `printouts/history/`) | `PrinterHistory.h/.cpp` | [§ Print history](DEV.md#print-history-printerhistory) |
| ProDOS clock card | `ClockCard.h/.cpp` | [§ Clock](DEV.md#prodos-clock-card-slot-4) |
| No-Slot Clock (DS1216E, sits under a ROM — no slot used) | `NoSlotClock.h/.cpp` | [§ No-Slot Clock](DEV.md#no-slot-clock-noslotclock--ds1216e-smartwatch) |
| Mouse Card (MAME + AppleWin HLE) + //c IOU mouse (`iicmouse`) + host pointer capture | `MouseCard.*`, `MouseCardAppleWin.*`, `IIcMouse.*`, `MouseGrab.h` | [§ Mouse](DEV.md#mouse-card), [§ Pointer capture](DEV.md#pointer-capture-mouse-grab--mousegrabh) |
| Two-finger pinch zoom — every host's pinch (macOS magnify, Windows Ctrl-wheel + `WM_GESTURE`, browser) and ImGui's Ctrl+wheel become one event for the view under the fingers; `pinch_zoom_inverted` | `PinchZoom.h` (policy), `PinchZoom_ImGui.*`, `PinchZoomHost*.{cpp,mm}`, `wasm/pinch_zoom.js` | [§ Pinch zoom](DEV.md#two-finger-pinch-zoom-pinchzoomh) |
| Joystick / paddles | `JoystickInput.h/.cpp`, `joystickpanel/JoystickPanel_ImGui.*`, `MainWindow_Joystick.cpp` | [§ Joystick](DEV.md#joystick--paddles) |
| 4play — four digital joysticks — catalog `4play` | `FourPlayCard.h/.cpp` | [§ 4play](DEV.md#4play-fourplaycard) |
| SNES MAX — two SNES pads on a latch/shift protocol (Lukazi) — catalog `snesmax` | `SnesMaxCard.h/.cpp` | — |
| AI control server (HTTP on loopback, opt-in) | `AiControlServer.h/.cpp` | [§ AI control server](DEV.md#ai-control-server-aicontrolserver) |
| UI (ImGui) — `MainWindow.cpp` is the composition root only; each concern is a `MainWindow_<Area>.cpp` sibling, hard-capped at 2000 lines | `MainWindow.*`, `MainWindow_*.cpp`, `*_ImGui.*` | [§ UI](DEV.md#ui-imgui), [§ MainWindow family](DEV.md#the-mainwindow-family) |
| UI theme + DPI/zoom scaling; the UI fonts (DejaVu + FontAwesome + mono), loaded in one place for the app and the screenshot probes | `Pom2Theme.h/.cpp`, `UiFonts.h/.cpp` | [§ Theme](DEV.md#theme--ui-scaling-pom2theme) |
| Panel registry — the ONE list of panels (menus + palette + persistence derive from it) | `PanelCatalog.h`, `PanelRegistry.h/.cpp`, `MainWindow_Panels.cpp` | [§ Panel registry](DEV.md#panel-registry-panelcatalogh-panelregistry-mainwindow_panelscpp) |
| Command palette (Ctrl+Shift+P) | `commandpalette/CommandPalette_ImGui.*`, `commandpalette/QuickSlotCommands.h`, `MainWindow_Commands.cpp` | [§ Palette](DEV.md#command-palette-commandpalette_imgui) |
| Docking + layout presets; Previous layout + personal layouts (`layouts/*.pom2layout`, ImGui text loaded between frames by `MainWindow::beforeNewFrame`) | `MainWindow.cpp` (`renderDockSpace`/`applyDockLayout`), `MainWindow_Layouts.cpp`, `UserLayouts.h/.cpp` (policy, `user_layouts`), `imgui_pin.env` | [§ Docking](DEV.md#docking--layout-presets) |
| Speaker SFX editor (portable, shared w/ POM1): 1-bit beeper cues, live preview through its own audio source, assembler export | `sfxbeep/*`, `Pom2SfxHost.*` | [§ Debugger](DEV.md#debugger-debuggerhcpp-debugger_imgui) |
| AY Keyboard (Tools ▸ AY Keyboard, under "Creative tools"): a piano and a PT3 / VGM / YM player on three private AY chips through `AyPsgSynth.h` — no card, no running machine; timed in audio samples; registers live, notes lit; target clocks Mockingboard (default) · Atari ST · Spectrum · As written, each tune rescaled from its own source clock (YM5/VGM header, YM3/PT3 by convention; equal clocks pass bit-exact); LHA-packed YM unpacked by POM2's own -lh5- decoder (`LhaArchive`) | `aykeys/*`, `Pom2AyKeysHost.*`, `MainWindow_AyKeys.cpp` | [§ AY Keyboard](DEV.md#ay-keyboard-srcaykeys-pom2aykeyshost-mainwindow_aykeyscpp) |
| HGR/DHGR Paint editor + sprite editor (portable, shared w/ POM1) — edits only; no monitor mode since 2026-11-29; a page pick (in it or the Text editor) never changes the machine's display, only View ▸ Keep this page on screen does, and letting go puts back what the program set (`PaintDisplayHold.h`, `paint_editor_display`, 2026-12-22); Text tool fonts: built-in, the machine's characters, TTF, BDF, picture of characters, recent + system-font search + drop (`PaintFont.*`, `TrueTypeFace.*` = a bounded reader, never stb_truetype; `FontLibrary.*`; key rule `TextToolPolicy.h`; keys `hgr_paint_font`, `hgr_paint_font_recent`, `hgr_paint_font_dir`; `paint_font`) | `hgrpaint/*`, `hgrsprite/*`, `Pom2HgrPaintHost.*` | [§ Paint editor](DEV.md#hgr--dhgr-paint-editor-hgrpaint-shared-with-pom1) |
| Text editor (Tools) — TEXT pages 1/2, 40/80 columns, edited live with undo: click + type (with the Text tool selected a key types, placing the cursor if none is on; a full row goes on to the next; national letters on a national character set), Normal/Inverse/Flash (MouseText under ALTCHARSET), Pencil + 256-code character grid in the machine's glyphs, Fill, Eyedropper, Select/copy/paste, load/save NAME#06AAAA, never a screen hole; picture → text import (POM1's converter) against a chosen catalogued character set, inverse glyphs included; keys `text_editor_*` | `textpaint/TextEditor.*` + `_Layout.cpp` + `_Import.cpp` (portable window, `IHgrPaintHost` seam), `textpaint/TextPageModel.h` + `TextArt.*` (rules, `text_art`), `MainWindow_TextEditor.cpp` | [§ Text editor](DEV.md#text-editor-textpaint-mainwindow_texteditorcpp) |
| Disk Inspector (Tools ▸ Disk Inspector) — a 5.25" disk, or both sides of a 3.5" side by side, with the head and a fading trail (Memory Heatmap colours, ~3 s on the window's time: the disk turbo's frames count at the normal rate), an HLE unit's head derived from block access; a block device's block map over what its blocks hold (ProDOS structure, `BlockVolumeMap.*`; a 3.5" disc shows the same or its flux, `DiskSurface35.*`); Fade slider (`disk_inspector_fade`); "Drive in use" follows the device accessed | `diskinspector/DiskInspector_ImGui.*` (window), `DiskInspectorDevices.*` (inventory + per-frame gather, `disk_inspector_devices`), `diskinspector/DiskInspectorView.*` (rules, `disk_head_trail`), `diskinspector/DiskInspectorPaint.*`, `diskinspector/DiskInspector_BlockMap.cpp` (the Block map tab), `DiskInspectorPane.h`, `DiskSurfaceMap.h`, `DiskFormatMap.*` (5.25" Formats: what DOS 3.3's RWTS would read, the rest orange/red, `disk_format_map`), `HeadTrail.h`, probe `disk_inspector_ui_probe` | [§ Disk Inspector](DEV.md#disk-inspector-diskinspector_imgui-diskinspectorview-headtrailh) |
| PAL //e colour encoder (Sather Fig. 8.6: LS175 colour-word latch, summing resistors, TCA650) — the PAL //e palette in the OE and LUT pipelines; NTSC and the //c PAL untouched | `PalColourEncoder.h/.cpp` (`pal_colour_encoder`) | [§ PAL colour encoder](DEV.md#pal-colour-encoder-palcolourencoder) |
| Page Inspector (Tools) — the video pages live and READ-ONLY, split by default: the page on screen beside the page not displayed, or any HGR/GR/DHGR/DLGR/TEXT page; byte under the mouse; never writes memory or a soft switch, no bridge to the Paint editor; keys `page_monitor_*` | `hgrpaint/PageMonitorView.*` (portable window), `hgrpaint/PageMonitor.h` (rules, `page_monitor_policy`), `MainWindow_PageMonitor.cpp` | [§ Page Inspector](DEV.md#page-inspector-hgrpaintpagemonitorview-mainwindow_pagemonitorcpp) |
| Slot Config + Internal Disks & Media (2 windows) — Slot Config is built from the machine's own connector inventory, so a //c shows ports and not slots | `MainWindow_SlotPanel.cpp`, `MainWindow_SlotChanges.cpp` (Apply), `MainWindow_MediaPanel.cpp`, `MediaPanelPaths.h`, `MainWindow_Slots.cpp`, `SlotConnectors.h`, `MountableMediaCard.h`, `SlotCardCatalog.h` | [§ Host control](DEV.md#host-control-center-slot-configuration--floppy-emu) |
| Card shortcut menus — graphics-card palette rows (each Chat Mauve model, Videoterm, UltraTerm, VidHD, E-Z Color + the RGB monitor / Card Monitor switch; in Devices ▸ Graphics cards since 2026-11-29, the Display submenu removed) and Devices ▸ Z80 / CP/M cards (four slot cards + the Premium SoftCard //e), palette `gfx.…` / `z80.…`; a shortcut onto the slot plan: plugs through Slot Config's Apply (`applySlotChanges`), an occupied slot is never taken without asking | `cardshortcuts/CardShortcutMenu.h/.cpp` (policy, `card_shortcut_menu`), `cardshortcuts/CardShortcuts_ImGui.cpp` (`card_shortcut_ui`), `MainWindow_CardShortcuts.cpp` | [§ Slot Configuration](DEV.md#slot-configuration-two-interaction-models-made-visible) |
| ROM inventory panel (present / missing / identity) + ROM download (POM2's archive.org archive, RetroBIOS as the fallback) + import by SHA-256 (drop a dump or MAME `.zip` on the window) | `romstatus/RomStatus_ImGui.*`, `romstatus/RomInventory.*`, `RomCatalog.h`, `RomFetch.*`, `RomImport.*`, `MainWindow_RomOffer.cpp` (first-launch offer) | [§ ROM Status](DEV.md#rom-status-panel) |
| Abstraction levels panel (LLE/HLE per subsystem, live + switchable) | `AbstractionCatalog.*` (static catalog), `AbstractionLevels_ImGui.*` | [§ Abstraction Levels](DEV.md#abstraction-levels-panel-lle--hle) |
| Clickable Apple //e keyboard (photo + measured hotspots) | `Keyboard_ImGui.*`, `AppleIIeKeyboardLayout.*` (generated), `AppleKeyLatch.h`, `tools/gen_keyboard_layout.py` | [§ Keyboard panel](DEV.md#apple-e-keyboard-panel) |
| Floppy Emu (BMOW SD/OLED) | `FloppyEmuDevice.*`, `FloppyEmu_ImGui.*` | [§ Floppy Emu](DEV.md#floppy-emu-bmow) |
| Bank-aware debugger (breakpoints on the PC / a read / a write = BP / BPMR / BPMW, each with optional gates: beam window, byte value, passes to skip; a **Watch** window that only shows values; right-click menus; run-to-beam; **Step Back / Run Back** through the rewind ring (`EmulationController_TimeTravel.cpp`); step over/out, symbols, profiling + interrupt load per frame, source correspondence; instruction trace to a file + callgrind export, UI-017; fixed-pitch listing, wheel scroll + Go to, beam H/V, resettable cycle counter; **beam view** = the tube at this cycle, built in Memory as a synthetic frame; slow motion 50 %-0.1 %; Beam Inspector = mode/byte/address under the mouse + the hi-res page as fetched; **Memory Viewers** — up to eight (catalog rows `MemViewer`…`MemViewer8`), hex with banks/text/selection/pointer history or a code view that is the listing itself (`DisasmListing.h`, shared with the Debugger) standing still; one lock per frame for all, `DebugCoordinator`) | `memoryviewer/MemoryViewer_ImGui.*`, `memoryviewer/MemoryViewerPolicy.*`, `DisasmListing.*`, `DebugCoordinator.*`, `Debugger.h/.cpp`, `debugger/Debugger_ImGui*`, `debugger/Debugger_Assembler.cpp`, `debugger/DebuggerCommands.*`, `debugger/DebuggerWatchFrame.*`, `DebuggerWatchList.h`, `DebugAddressMenu.h`, `HostIoEpoch.h` (what no Step Back replays across), `DisasmNavigation.*`, `BeamPosition.h`, `MemoryBeamView.cpp`, `SlowMotion.h`, `screeninspector/ScreenInspector_ImGui.*`, `ScreenProbe.*`, `FetchedPagesFile.*`, `AppleIoNames.h`, `WindowCapture.*`, `InstructionTrace.*` (behind `InstructionTraceSink.h`), `ProfileExport.*`, `InterruptLoad.h`, `DebugAddress.h`, `DebuggerSymbols.h`, `DebuggerSourceMap.h`, `Cc65DebugInfo.h` (cc65 `.dbg` → map + labels), `AcmeReport.h` (ACME `-r` report → map), `MemoryWatchSink.h`, `MemoryWatch.cpp` | [§ Debugger](DEV.md#debugger-debuggerhcpp-debugger_imgui) |
| Memory heatmap — AppleWin FT's (fenarinarsa): every physical byte (MAIN, AUX + RamWorks, both $D000 banks, ROM & I/O) read / written / executed / DMA, fading, max-pooled below a pixel; FT's bank and video rails and its Monitoring-card bars (writes to $C066-$C069 time a section / the IRQ, observed only); zoom to the byte, minimap, status line with the screen position, Go to + history, inspector, range breakpoints by bank; free while closed (rides the watchpoint diversions); Tools ▸ Memory Heatmap, probe `heatmap_ui_probe` (fonts from `UiFonts.h`, shared with `main.cpp`) | `MemoryHeatmap.h/.cpp` (recording), `CycleMonitor.h` ($C066-$C069), `memoryheatmap/MemoryHeatmapView.h/.cpp` (drawing rules, pooling, screen spots, GL-free), `memoryheatmap/MemoryHeatmap_ImGui.*`, `memoryheatmap/MemoryHeatmap_ImGui_{Machine,Paint,Toolbar,Status,Panel,Grids,Show}.cpp` | [§ Memory heatmap](DEV.md#memory-heatmap-memoryheatmap-memoryheatmapview-memoryheatmap_imgui-ui-022) |
| OS-call trace — ProDOS MLI, SmartPort, Apple Pascal BIOS, Monitor (COUT/GETLN), Applecorn's BBC MOS, CP/M-65 (6502) + CP/M BDOS (card Z80, `Z80Observer`) + the cards' own lines (Disk II head: `CardTraceSink`, `SlotBus::setCardTrace`); Debugger panel, `pom2_headless --trace-*`, probe `os_trace_probe` | `OsCallTrace.h/.cpp`, `OsCallTrace_Guest.cpp`, `CardTraceSink.h` | [§ OS-call trace](DEV.md#os-call-trace-oscalltracehcpp) |
| Host input recording (`.pom2rec`: a session + every input at its CPU cycle, played back and checked against fingerprints; File ▸ Record input / Play a recording, drop, `POM2 file.pom2rec`) | `EmulationController_Input.cpp`, `InputRecording.*`, `InputEvent.h`, `HostClock.h`, `EmulationController_Reset.cpp` | [§ Recording host input](DEV.md#recording-host-input-pom2rec) |
| Resumable sessions (file v8 = v7 records in a zlib container, `ZlibStream.*`; every catalog card, ratchet `session_catalog`; automatic profile/firmware/card reconstruction, detached media and program tapes) | `SessionArchive.*`, `ZlibStream.*`, `SessionSnapshot.*`, `SessionMachine.*`, `SessionCards.*` (+ `SessionCardsNet.cpp`: network/serial cards, the cable unplugged at restore), `SessionLoadQueue.*`, `SessionFiles.*`, `CassetteDevice_Session.cpp` | [Session contract](docs/session-format.md) |
| Compatibility corpus — `pom2_corpus` boots `tests/corpus/corpus.manifest` through the SDK facade, hashes a frame per check against `corpus.expected` (firmware-fingerprinted; other dumps = skip), prints a pass rate; `--bless`, `--frames`, `--report`, `--video DIR` (every emulated frame as PNG + MP4 via ffmpeg, UI-021); ctest `corpus_ci` + `corpus_manifest` + `corpus_video` | `pom2_corpus.cpp`, `CorpusManifest.h/.cpp`, `tests/corpus/` | [README](tests/corpus/README.md) |
| Paravirtual test port — `pom2_headless --test-port N --load prog` runs 6502 unit tests (log/exit/assert at `$C0n0-2`, reads = floating bus); cc65/ca65 headers in `tools/testport/` | `TestPortCard.h/.cpp`, `pom2_headless.cpp` | [§ Host disk tools](DEV.md#host-disk-tools-pom2_disk-pom2_prodos-pom2_dos33-pom2_cpm) (test runner paragraph) |
| Music / audio capture — Mockingboard AY writes as VGM (exact, both chips) or YM5, the mixed bus as WAV (lock-free ring); Audio Mixer ▸ Recording, headless `--vgm/--ym/--wav` | `AyMusicExport.*`, `WavRecorder.*`, `MainWindow_Recording.cpp` | [§ Capture](DEV.md#music-and-audio-capture-vgm--ym--wav-aymusicexport-wavrecorder) |
| Clock & threading | `EmulationController.h/.cpp` | [§ Threading](DEV.md#clock--threading) |
| Thread exception barrier (every long-lived thread) | `ThreadGuard.h` | [§ Threading](DEV.md#thread-exception-barrier-threadguardh) |
| System profiles | `SystemProfile.h/.cpp` | [§ Profiles](DEV.md#profile-switching-internals) |
| CLI | `CliDispatcher.h/.cpp` | [§ CLI](DEV.md#cli-clidispatcher) |
| Windows start: no console window over POM2, a dialog when OpenGL is missing (`tests/windows_launch_test.ps1` opens the real window in CI and release) | `HostConsole.h/.cpp`, `.github/actions/windows-launch-test/` | [§ First launch on Windows](DEV.md#first-launch-on-windows-hostconsole-windows_launch_testps1) |
| Host open-file events (macOS Finder double-click / Dock drop → `onFileDrop`; GLFW's delegate has no `application:openFiles:`) | `HostOpenFiles.h/.cpp`, `HostOpenFiles_mac.mm` | — |
| WebAssembly build (per-drive `?sNdM=` links + Copy link, WASM-004: `wasm/setup_link.js`; `?embed=1` + `postMessage`, WASM-005; Chrome smoke `tools/wasm_links_smoke.mjs`) | `build_wasm.sh`, `wasm/shell.html`, `wasm/setup_link.js` | [§ WASM](DEV.md#webassembly-browser-build) |
| Browser persistence (IDBFS: where, when durable, who writes) | `PersistentFs.h`, `ResourcePaths.*` (`userConfigDir`), `BrowserSessionStore.*`, `MainWindow_Session.cpp` | [§ Browser persistence](DEV.md#browser-persistence-idbfs) |

## Memory map

```
$0000-$00FF  Zero page
$0100-$01FF  Stack
$0200-$03FF  Input buffer / user
$0400-$07FF  Text page 1 / Lo-res page 1 (interleaved row layout)
$0800-$0BFF  Text page 2 / Lo-res page 2
$0C00-$1FFF  User RAM
$2000-$3FFF  Hi-res page 1
$4000-$5FFF  Hi-res page 2
$6000-$BFFF  User RAM
$C000        Keyboard latch (low 7 = key, high = strobe)
$C000-$C00F  IIe paging (80STORE/RAMRD/RAMWRT/INTCXROM/ALTZP/SLOTC3ROM/
             80COL/ALTCHAR — ignored on II+)
$C010        Clear keyboard strobe
$C011/$C012  IIe language-card status (bank 2 on / RAM read on)
$C013-$C018  IIe paging status reads (bit 7 = on)
$C019        IIe vertical blanking (bit 7 = 0 in VBL); //c: VBL interrupt flag
$C01A-$C01D  IIe RDTEXT / RDMIXED / RDPAGE2 / RDHIRES
$C01E/$C01F  IIe RDALTCHAR / RD80COL
$C028        //c ROMBANK toggle (decoded across $C020-$C02F on any
             //c-class ROM; alt-firmware reads further require
             `IIcClassProfile::hasAltBank_`). Cassette on II/II+/IIe.
$C030-$C03F  Speaker toggle (any access)
$C050-$C057  Display mode pairs (text/gfx, mixed, page 1/2, lo/hi-res)
$C058/$C059  AN0 off/on (`DisplayState::an0`) — with TEXT on, a Videx
             Videoterm's 80 columns replace the Apple's picture
$C05E/$C05F  IIe DHGR enable/disable (AN3 pulses → Le Chat Mauve FIFO)
$C058-$C05F  //c with IOUDIS off: mouse / VBL interrupt switches instead
$C060        Cassette input; //c: 80/40 switch (bit 7 = 1 at 40)
$C061-$C063  Push-buttons (negative when pressed)
$C064-$C067  Paddle inputs (negative while RC discharging)
$C070        Paddle reset latch (mirrored $C070-$C07F)
$C071/3/5/7  RamWorks III aux-bank select (write `data & 0x7F`)
$C078-$C07D  //c mirrors of $C07E/F, //c-class only: a write SETs IOUDIS
             (even) or CLRs it (odd); a read gives RDIOUDIS (even) or
             RDDHIRES (odd)
$C07E/$C07F  IOUDIS SET/CLR (writes effective on //c/c+ only). The
             RDIOUDIS *read* at $C07E is likewise //c-class only
             (MAME's c000_iic_r has the case; a plain //e's c000_r
             does not) and carries the floating bus in bits 0-6
$C080-$C08F  Language card switches
$C0A8-$C0AB  SSC ACIA with an SSC in slot 2 (the //c modem port;
             $C098-$C09B for its printer port in slot 1)
$C0C0        ThunderClock+ uPD1990AC bit-bang with `clock` in slot 4
             (not the default — slot 4 holds the mouse)
$C0E0-$C0EF  Disk II soft switches (slot 6 — $C0EC=Q6L, $C0ED=Q6H)
$C0(8+s)X    Per-slot device select (e.g. Phasor mode soft-switch
             $C0(8+s)0..F when a Phasor sits in slot s; a whole
             CS8900A when an Uthernet I sits there; the W5100's
             4-register indirect window — mode / addr-hi / addr-lo /
             data — repeated 4× when it's an Uthernet II)
$C100-$C5FF  Slot ROMs (or IIe internal I/O ROM when INTCXROM=on).
             When MockingboardCard SoundII is in slot s, writes with
             address bit A6 set ($Cs40-$Cs7F, $CsC0-$CsFF) also land
             in the SSI263 (reads stay VIA); when
             EchoPlusCard is in slot s, $Cs00-$Cs04 routes to its
             SSI263.
$C300-$C3FF  IIe 80-col firmware (internal when SLOTC3ROM=off)
$C400-$C4FF  Slot 4 ROM — defaults to the AppleWin-HLE Mouse Card
             (`mouseaw`); the ProDOS clock card lives here only when
             the user plugs `clock` into slot 4
$C600-$C6FF  Disk II boot PROM (341-0027-A from roms/disk2.rom; without
             it POM2's own, DiskIIBootRom.h — boots DOS 3.3 and ProDOS)
$C700-$C7FF  Slot 7 ROM — `chatmauve` is the fresh-install default on
             every slotted profile, and the //c PAL forces it (a
             plain //c / //c+ starts without it: own key
             `iic_rgb_adapter`); the CLI still
             prefers slot 7 for FujiNet / the HDV auto-plug when the
             user has freed it
$D000-$F7FF  Applesoft BASIC ROM
$F800-$FFFF  Monitor ROM + 6502 vectors ($FFFA-$FFFF)
```

**An unclaimed slot read returns the floating bus, not `$FF`** — `$C080-$C0FF`,
`$C100-$C7FF` and `$C800-$CFFF` all end in MAME's `read_floatingbus()`.
`Memory` installs the source (`SlotBus::setFloatingBusSource`); a **standalone**
`SlotBus` with no source keeps `$FF`, which is what several harnesses rely on.
`$C800` is **first**-one-wins, and only a card that **takes** it claims it —
`SlotPeripheral::takesC800()` (MAME `a2bus.h:136` @ mame0289 `take_c800()`, default
**false**; `apple2e.cpp:2928 @ mame0289` gates the claim on it). A populated slot is not
enough: a card with no expansion ROM (Disk II, Mockingboard, mouse, 4play, Le
Chat Mauve) must not latch the window and starve the card that serves it — on
the fresh-install map the //e autostart scans `$C700` first and used to hand
slot 7 a window slot 5's SmartPort ROM needed. The overriding cards are:
`LironCard`, `WorkstationCard`, `CffaCard`, `SmartPortCard`,
`VidexVideotermCard`, `VidexUltratermCard`, `SuperSerialCard`,
`AppleScsiCard`, `ProFileCard` and `SuperDriveGcrCard` return true
(**fifteen** classes override `takesC800()` in all — `Cffa3000Card` inherits
`SmartPortCard`'s); `ClockCard`,
`GrapplerCard`, `GrapplerClassicCard` and `SlinkyCard` only while their
expansion ROM is loaded, and the cards built on `MegaAudioSlot` (the MEGA
Audio's Mockingboard and DACs, the A.L.F.) only while a panel ROM is installed (`SuperSerialCard` claims for parity
with `a2ssc.cpp:50` @ mame0289, and serves Apple's EPROM there when
`roms/ssc_341-0065-a.bin` is present — `$FF` without it). Released at `$CFFF`,
and RESET keeps the claim — the latch Apple recommends has no RESET input
([B] Apple II Reference Manual 1979, p. 85, Fig. 8, page image). **Both are per-card facts**, read
off each schematic (`SlotPeripheral::releasesC800At` / `releasesC800OnReset`):
the Super Serial Card lets go on any `$CFxx` and on RESET, the two Grapplers
on `$CFF0-$CFFF`, the Liron on `$CFFE-$CFFF` and on RESET, the CFFA 2.0 on
`$CFEF` as well as `$CFFF`, the Videoterm on `$CE00-$CFFF`. A card nobody read keeps the default. Pinned
`c800_release`; table in DEV § Super Serial Card.

In IIe mode the same map applies but most of `$0000-$BFFF` can route to aux 64 KB under paging switches — see table at top of `Memory.h`.

## System profiles

| Profile | CPU | iieMode | Main ROM probes | Built-in slots (locked in UI) |
|---|---|---|---|---|
| Apple ][ Original (1977)  | NMOS  | off | `apple2o.rom`, `apple2.rom` | — |
| Apple ][+ (1979)          | NMOS  | off | `apple2p.rom`, `apple2.rom` | — |
| Apple //e Unenh. (1983)   | NMOS  | on  | `apple2e_unenh.rom`, `342-0135-b.64.rom`, `apple2e.rom` | — (AUX = ext80) |
| Apple //e Unenh. PAL (50 Hz) | NMOS | on  | `apple2e_unenh.rom`, `342-0135-b.64.rom`, `apple2e.rom` | — (AUX = ext80) · **PAL timing** — the French Touch 6502-only corpus machine (OLDSKOOL: `LSR abs,X` = 7 cycles NMOS / 6 CMOS, rasters drift on a 65C02) |
| Apple //e Enh. (1985)     | 65C02 | on  | `apple2e.rom` | — (AUX = ext80) |
| Apple //c (1984)          | 65C02 | on  | `apple2c-32Kv0.rom`, `apple2c-16K.rom`, `3420033a.256` | sl1 SSC (printer port) · sl2 SSC (modem port) · sl4 IOU mouse (firmware at $C400 on ROM 255/0; $C700 from ROM 3) · sl5 SmartPort · sl6 Disk II |
| Apple //c Plus (1988)     | 65C02 | on  | `apple2cp.rom`, `apple2c-plus.rom`, `apple2c-32Kv0.rom` | sl1 SSC (printer port) · sl2 SSC (modem port) · sl4 IOU mouse (firmware at $C700) · sl5 SmartPort 3.5" (internal drive) · sl6 Disk II (IWM, rear port) |
| Apple //e Enh. PAL (50 Hz) | 65C02 | on  | `apple2e.rom` | — (AUX = ext80) · **PAL timing** |
| Apple //c PAL (Le Chat Mauve) | 65C02 | on  | `apple2c-32Kv0.rom`, `apple2c-16K.rom`, `3420033a.256` | same as //c **+ sl7 built-in Le Chat Mauve RGB** (Adaptateur IIc) · **PAL timing** |

Built-in slots force their listed card onto the SlotBus on profile load (overriding `slot_N_card` settings) and grey out their row in Slot Config. Detail → [DEV § Profile switching](DEV.md#profile-switching-internals).

**Fresh-install defaults** — no `system_profile` / `slot_N_card` / `hi_res_mode` keys in `state.cfg`:

| | |
|---|---|
| Profile | `Apple //e Enhanced PAL (50 Hz)` — falls back to `Apple ][+` if no //e ROM resolves, then to `Apple //c PAL` when only the //c firmware does (a //c dump and no //e one; a desktop package ships no ROM, and the browser bundle carries both) |
| Display | `Composite (OpenEmulator)` GPU pipeline |
| sl1 | `grappler` — Grappler+ parallel printer |
| sl2 | `mockingboard` — Mockingboard A/C (DIX **scans** $C7→$C1 for it — `boot_unidisk.a` `bdet`; titles that hard-code MB@4 must move it) |
| sl3 | *empty* — the //e's 80 columns are **internal** ($C300 firmware + AUX ext80 under `iieMode`), never a slot card |
| sl4 | `mouseaw` — Mouse, AppleWin HLE — **Apple's mouse slot**, and Extasie calls the $C4xx firmware entries with no scan |
| sl5 | `smartport35` — SmartPort 3.5" |
| sl6 | `diskii` — Disk II |
| sl7 | `chatmauve` — Le Chat Mauve RGB |

The map lives in `kDefaultCards[]` in `SlotConfigurationCoordinator.cpp`; `MainWindow::plugSlotsFromSettings` (now in `MainWindow_SlotConfig.cpp`) applies it. Any `slot_N_card` key in the settings file wins over it.

**//c-class CPU + Chat Mauve rules.** The //c/+/enhanced-//e (NTSC + PAL) and //c PAL profiles have a **65C02 soldered** (`defaultCpu = CMOS`); an `cpu_mode_override = nmos` is *ignored* there (`resolveCpuMode` clamp) — forcing NMOS made their 65C02 ROMs hit KIL opcodes and freeze. The **Unenhanced PAL //e** ships NMOS (like its NTSC sibling) and accepts overrides both ways. The **Le Chat Mauve RGB** card is one of two peripherals allowed on a `noPhysicalSlots` //c (it's the rear DB-15 "Adaptateur IIc", not a slot card; the other is the CPU-socket **Mockingboard 4c** on virtual slot 3, stored under its own key `iic_expansion_card` via `pom2::slotCardSettingKey`, dormant at $C400 until a program writes there, and ONE 6522 behind $C400 and $C480 with both AYs on its port A — `MockingboardCard::setMockingboard4c`, DEV § Mockingboard 4c; a missing `iic_expansion_card` is `mockingboard` on every //c profile, `pom2::adoptIicMockingboardDefault`; an empty one is a removal): user-pluggable on plain //c/+ via a `{empty, Le Chat Mauve}` Slot-Config combo, stored under the adapter's own key `iic_rgb_adapter` (a legacy `slot_7_card=chatmauve` is inherited once, from a //c's own configuration only — a //e's slot 7 is not a //c choice), and a **fixed sl7 built-in on the //c PAL profile**. Profile-forced slots are no longer persisted to `slot_N_card` on exit (quitting on //c used to clobber the user's //e card config).

**Video standard (NTSC/PAL).** Each profile carries a `VideoStandard` (`CpuClock.h`): NTSC (262 lines, 60 Hz, 1.0227 MHz) for US machines, **PAL (312 lines, ~50 Hz, ~1.0156 MHz)** for the three PAL profiles (//e Unenhanced PAL, //e Enhanced PAL, //c PAL). The European //c PAL is the machine that took the **Le Chat Mauve** RGB Péritel adapter on its DB-15 port; French Touch / DIX demos are PAL-timed, so their beam-raced effects and Mockingboard-T2 frame sync only land correctly under PAL. MAME references ([D]) for European PAL: **`apple2eefr`** (//e enhanced France) and **`apple2cfr`** / **`apple2c0fr`** (//c France, UniDisk variant) — all 312 vtotal, 50.146 Hz, 14.2375 MHz pixclock. Not the US `apple2ee` / `apple2c`. **But MAME is not the oracle for the PAL CPU clock**: it carries `// FIXME: some of these values are probably wrong` directly above `A2PAL_1M_CLOCK = 1016966` (`apple2e.cpp:222-224` @ 6676d572; at mame0289 a bare literal, :1485), and POM2's 1 015 625 (the PAL line rate, 15 625 × 65, exact) is within 25 ppm of a logic-analyser trace of a real PAL //e rev B (1 015 650 Hz, a 16-period long cycle every 65 cycles: AccurApple's captures, `CpuClock.h`) and **5× closer** than MAME to a counter reading on another (~1.0153 MHz). Expect ~0.13 % drift when diffing a DIX capture against `apple2eefr`, and do not move POM2's constant on the strength of it — the four candidates and what would settle them are in `CpuClock.h`. Note: MAME's //c FR still has no usable 3.5" media path for an 800K `.po`; DIX on MAME stays on `apple2eefr -sl5 superdrive`. `pom2::switchProfile` (step 10, called by `applyProfile`) calls `controller.setVideoStandard()`, which sets the worker's pacing (`frameIntervalNs`, one frame at the standard's clock: 50.08 / 60.05 Hz) and the 262/312-line geometry in `Memory` (`pushVideoEventLocked`) + `Apple2Display::frameCycleToPos`. The CPU budget `defaultCyclesPerFrame` is one video frame (17030 NTSC / 20280 PAL) paced at frame / clock, so the effective clock IS the standard clock. `setVideoStandard` calls `setCpuClock` on **every slot card plus speaker and cassette** — their emuCycles replay cursors and cycles→samples queues starve under a wrong clock, which is audible — and `setStandardClock` with the UN-accelerated bus clock: the Mockingboard / Phasor AYs and 6522s run from that one (`SlotBusClock.h`), so they follow PAL but never an accelerator (a TransWarp or the //c+ 4× used to make every note 3.5-4× sharp; bug hunt 2026-09-29). SSI263 phoneme lengths are counted against the machine's CPU clock (accelerator included, so a phoneme keeps its length; never the speed menu's pacing) — the speed menu reaches sound only through the host-pacing law above; the IWM stays at its own 7.16 MHz. Pinned by `pal_timing`. CLI: `--preset iie-u-pal|iie-pal|iic-pal` (aliases `frenchtouch`, `chatmauve`).

**ROM identity check**: when the generic `apple2.rom` fallback resolves, or the Enhanced `apple2e.rom` stands in for an Unenhanced //e (no profile-specific dump present), `switchProfile` warns the ROM may not match the selected machine.

Default `cyclesPerFrame` = one video frame: 17030 on the NTSC II/II+/IIe/IIc profiles and **20280 on the three PAL ones** (so 20280 on a fresh install); the **//c+ is 17030 too**: its 4 MHz is the built-in Zip-compatible accelerator (CGGA), a `ZipChip` seated by `EmulationController::installSocketAccelerator` and driven by the //c+ ROM at every reset ($C05A/$C05B; **Esc held at reset → 1 MHz**), with MAME's slot/speaker slow-downs. `$C036` is not modelled. `cpu_mode_override = auto|nmos|65c02` (Machine → CPU menu).

**//c+ MIG + IWM**: //c+ alt firmware (bank 1) drives the Apple MIG gate-array at `$CC00-$CCFF` / `$CE00-$CEFF` + IWM at `$C0E0-$C0EF`. The IWM state machine **is** ported (`IWMDevice`, from MAME `mame0289`, the write-destination latch from `c690a9ed43`, incl. the bit-cell read walker and write windows; deliberate divergences — FCLK timing, no-flux noise, the flux query, the async clear, the slow-8M window — in DEV § IWM) and the Sony GCR drives exist (`Sony35Drive`, `--35-disk1/2/3`), and the //c+ firmware's on-board 3.5" **boot** works through them: the ROM drives the MIG, the MIG selects the drive, the IWM walks the cells, ProDOS boots off the internal bay (pinned `iicplus_boot35`). It needed the IWM's state machine moved off the CPU clock onto the controller's own 7.16 MHz one — a Sony cell is 2.02 CPU cycles, too coarse to place a window edge in (`POM2_IWM_TICKS_PER_CPU_CYCLE`, `CpuClock.h`) — plus a flux query that asked one tick late. The Liron card and the plain //c boot through the OTHER half of that firmware, the SmartPort **bus** — see the next paragraph. The Liron controller ROM **has been publicly dumped** (BMOW/Yellowstone `LIRONALL.bin`, 4 KB, [github.com/steve-chamberlin/fpga-disk-controller](https://github.com/steve-chamberlin/fpga-disk-controller), with full disassembly; MAME still lists it *WANTED* only because it never ingested the dump) and POM2 catalogues it as `roms/liron.rom` (fetched like every dump, never tracked); the UniDisk 3.5's blocks are answered at the **protocol** level (`SmartPortBusDevice`), its own 65C02 running only for CONTROL $05-$07 (`UniDiskProcessor`). → [DEV](DEV.md#profile-switching-internals).

**//c-class SmartPort (3.5" + HDV)**: on the **32 KB //c** (rev 0/3/4) the machine's own firmware serves slot 5 — its bank-0 `$C500` page and its bank-1 `$C800` code are the Liron's controller firmware relocated (the same protocol, signature and routines at other addresses — so 222 of the page's 256 bytes differ from `liron.rom`'s `$C500` page: the Liron's `$CA8A` retry, `$CCCF` count check and `$CDED` scan are the rev 0's `$CB00`, `$CE3F` and `$CF90`) and it talks to the rear-port drive as an intelligent SmartPort device over the disk port. `IIcExternalSmartPort` answers that bus for the units of the built-in slot-5 card: its own IWM as a register tracker, claiming only bus accesses (PH1 + LSTRB high and PH2 low, the port enabled — on the plain //c with drive 2, the rear connector, selected — or a transaction in flight) and only while a unit holds media; `DiskIICard` keeps the 5.25" and never sees the bus traffic. So a 5.25" boot lists `S5,D1/D2` next to `S6`, `bootFromSlot(5)` / the GUI's Boot on the plain //c enters the real `$C500` and the firmware boots the 3.5" itself, and no `$C500` punch happens while media is mounted. The **//c+** probes the same connector at boot ($F215-$F237, bank 1: drive 1 enabled, fifty SENSE polls) and gets the same answer through its shared IWM, its external chain numbered from 2 behind the internal MIG drive; explicit slot-5 Boot uses the ROM reset scan rather than entering `$C500` directly — an empty internal bay boots the external 3.5", a full one lists both. Pinned `iic_external_smartport` (eight boots: four on the //c, four on the //c+). The host-served **stub** path remains for the **16 KB //c** — ROM 255 has no SmartPort firmware, its `$C500` is not a disk page, and its rear connector takes only a second 5.25" (`DiskIICard` drive 2): `Memory::memRead` punches `$C500-$C5FF` iff the slot is **armed** + holds media; `bootFromSlot` arms, every reset disarms — ROM 255's `$C5` page belongs to its mouse firmware: the `$C7` page calls `$C59B` / `$C5AC` (`$C7B6`-`$C7D2`, the decimal conversion behind the mouse's INPUT), and a stub must not shadow those routines. PR#7 never reaches `$C5` (`$C700` → `JMP $C60B` with drive 2 selected) and boots drive 2 with the stub armed. (The `JSR $C5F8` at `$FAC5` is ROM 0's reset, not ROM 255's.) Pinned `iic_onboard_smartport_smoke`. → [DEV § Storage](DEV.md#c-class-on-board-smartport-35--hdv-boot).

Profile switching is a full cold reset with strict ordering — `pom2::switchProfile` (`ProfileSwitch.cpp`, called by `MainWindow::applyProfile`) runs steps 0-12 (+6b, 7a), then `publishLocked`; detailed in [DEV](DEV.md#profile-switching-internals).

CLI `--preset` triggers the same path. Canonical keys: `ii`, `ii+`, `iie-u`, `iie`, `iic`, `iic+`, `iie-u-pal`, `iie-pal`, `iic-pal`; `parsePresetName` (`CliDispatcher.cpp`) carries the full alias table (`apple2`, `apple2plus`, `apple2e`, `apple2c`, `apple2cplus`, `//e`, `//c`, `//c+`, `chatmauve`, …).

## Reset architecture

Three classes of reset (+ one boot shortcut), mirroring MAME's split:

| POM2 verb | Trigger | Behaviour | MAME analogue |
|---|---|---|---|
| `softReset()` | F11, toolbar, AI `POST /reset` body `{"kind":"soft"}` | RAM survives. IIe-class wipes the MMU/IOU/LC except what Sather IIe p. 7-3 keeps (TEXT, MIXED, the key latch — full list in [DEV § Reset architecture](DEV.md#reset-architecture)); II/II+ leaves LC + display untouched, and the keyboard strobe and key byte survive too ([B] Sather, *Understanding the Apple II*, p. 7-14, Fig. 7.7: the RESET key never reaches the strobe flip-flop; p. 7-6, Fig. 7.2: the soft-switch latch F14's /CLR is tied high, so RESET clears no display switch; p. 5-30: "RESET performs no hardware function at the RAM card" — page images; `Memory::resetSoftSwitchesWarm`). CPU `SP -= 3`, I flag set, PC loaded from the `$FFFC/$FFFD` vector; on a **65C02** D is also cleared ([B] W65C02S data sheet Table 7-1 p. 30; [D] MAME `ow65c02.lst:893` @ mame0289), NMOS leaves it alone. | `reset_w(true→false)` |
| `hardReset()` | F12, toolbar, AI `POST /reset` (`{"kind":"hard"}`, or no body — the default; the query string is ignored), `applyProfile` step 11 | RAM survives; CPU additionally zeros A/X/Y, SP = $FF, P = $24 \| I. **II/II+**: display/LC preserved (same as soft reset). **IIe-class**: MMU wipe (the //c ROMBANK and the RamWorks bank survive); **TEXT and MIXED survive, the DHGR/AN3 latch does NOT** — Sather, *Understanding the Apple IIe* p. 7-3, note 1 to Fig. 7.1: "All soft switches except KEYSTROBE, TEXT, and MIXED are reset when the RESET' line drops low", and MAME `reset_w` clears `m_an3` citing the same figure. POM2 kept DHGR until 2026-11-01, citing both of them for the opposite rule. The ROM's RESET handler is what goes back to text. Pinned `video_scanner_sather`. | `reset_w` + register wipe |
| `coldBoot()` | Toolbar power, AI `POST /reset` body `{"kind":"cold"}`, MainWindow ctor, "Insert + boot" | Wipes user RAM + LC + aux with `00 FF 00 FF…` (MAME's fill — a deterministic stand-in, **not** a measured pattern: real machines differ from each other, DEV § Power-on RAM pattern); full reset; hard reset CPU. | `machine_start` + `machine_reset` |
| `bootFromSlot(N)` | HDV / SmartPort / Disk II Library "Boot" | coldBoot-equivalent (inlined; also arms the //c on-board SmartPort iff N=5, re-bases the cassette via `resetCpuSide()`, clears the debugger transient + resyncs the debug hook, and clears the rewind ring) then `PC = $C000 + N*256` after validating JSR-dispatch trio ($Cn01=$20, $Cn03=$00, $Cn05=$03 — [B] ProDOS 8 Technical Note #20, the boot scan's block-device signature; the 1979 Apple II Reference Manual predates ProDOS). $Cn07 NOT validated (SmartPort cards have $00, the //c block stub $01; the HDV card has $3C like AppleWin's). Mismatch → falls back to `coldBoot`. **Slot 5 on a //c+** is not entered directly: its `$C500` only finds the rear-port device from the ROM's own reset scan, so that case is a `hardReset` (`Memory::iicPlusBootsSlot5ByReset`). | Synthetic shortcut |

Keyboard wiring:

- **Left Alt = Open-Apple** → $C061 bit 7 (//e and //c only: a ][ / ][+ has no Apple keys, so Alt presses nothing there — `PaddleInputs.h`)
- **Right Alt = Solid-Apple** → $C062 bit 7 — both wires have **two** sources (host Alt + the on-screen //e keyboard's latches), held apart and OR'd in `AppleKeyLatch.h`; a source that assigned the wire directly released the other one. Pinned by `apple_key_latch`.
- **The Alt→Apple binding is a setting** — `keyboard_alt_apple_keys` (default **on**; Machine ▸ "Alt keys are the Apple keys"). Off, the Apple keys come only from the on-screen //e keyboard: on a macOS French layout Option is how `{ } [ ] |` are typed, and $C061/$C062 are the PB0/PB1 *fire buttons*, so writing those characters pressed fire. **Windows AltGr never drives them** — it arrives as `CONTROL|ALT` on the right Alt, where it is a text-entry modifier.
- **The keyboard POLICY is GLFW-free** (`KeyChord.h`, same shape and same reason as `MouseGrab.h`; `MainWindow_Input.cpp` static_asserts the mirrored GLFW tokens). It owns three decisions no test could reach while they lived in the callback: the layout letter behind a Ctrl-chord (`glfwGetKeyName`, with the US-positional fallback **only** when GLFW has no name — a key whose cap is punctuation is not the US letter at that position, which is how AZERTY's Ctrl+`,` arrived as `RETURN`), Windows AltGr (`CONTROL|ALT` — it must fire neither `Ctrl+Alt+F`/`Ctrl+Alt+G` nor a Ctrl-letter), and the Alt→Apple setting above. Pinned by `key_chord_policy`, which also **scans the sources** for the GLFW entry points Emscripten implements as `abort()` (`glfwGetKeyName`, `glfwSetWindowMonitor`, …) outside an `__EMSCRIPTEN__` guard — none of them is a compile error, and an `abort()` tears the whole WASM module down.
- **Host Shift → PB2 ($C063) only with the //e Shift-key mod** — setting
  `keyboard_shift_key_mod` (default **off**, as MAME's `kbd_shift_mod`;
  Machine menu, //e profiles). Active LOW: $C063 reads $80 with Shift UP,
  and the game port's button 2 is cut off (`PaddleInputs.h`). A ][ / ][+
  has its own: `keyboard_shift_key_mod_ii` (0 none, 1 SW2, 2 PADDL2 = Shift
  + PADDL3 = Ctrl, 3 SW0 = Shift + SW1 = Ctrl — MAME `apple2.cpp`'s
  wirings), host Ctrl feeding the Ctrl wire.
- **`game_port_connected`** (default **on**; Machine menu): off, every
  paddle reads 255 and a ][ / ][+'s PB0/PB1 read PRESSED (their pull-downs
  are in the joystick; MAME "polls high if not connected, unlike IIe").
- **Ctrl+Alt+F and F10 = full screen ⇄ windowed** (kiosk toggle, see CLI section). **Alt+Enter** does it with the pointer captured (`MouseGrab.h` `isFullscreenChord`). **F8** steps over in the focused Debugger, alongside Ctrl+Space.
- **Ctrl+Alt+G = capture / release the host pointer** for the Mouse Card (a middle click toggles it too; a left click never captures; policy in `MouseGrab.h`) → [DEV § Pointer capture](DEV.md#pointer-capture-mouse-grab--mousegrabh)
- **Quick save / load** (`QuickSlots.h`, chord policy `KeyChord.h` `quickSlotChord`): Ctrl+Alt+Shift+1…9 save slot N, Ctrl+Alt+1…9 load it, Ctrl+Alt+Shift+0 a new timestamped file, Ctrl+Alt+0 undo the last load. GLFW key POSITIONS (top row, so AZERTY too); never Windows AltGr, never with Super, never while ImGui `WantTextInput`. The top row is accessible on laptops and avoids both the function keys and guest Ctrl+digit chords (Ctrl+2 NUL, Ctrl+6 RS). Slots live beside the session last loaded by name (`part4-slotN.pom2session`), else `<user data>/quicksaves/`. Pinned `key_chord_policy`, `session_machine`.
- F1–F4 / F9–F12 / Ctrl+Alt+F / Alt+Enter / Ctrl+Alt+G / Ctrl+Alt(+Shift)+digit / Ctrl+Shift+P / Left Alt / Right Alt pass the ImGui keyboard-capture gate (`keyboard/KeyRouting.h`, `KeyChord.h` `routeFunctionKey`) — except F3-F8 while the Disk Commander has focus, which are its file keys. The digit chords pass only outside text fields. F5, F7 and F8 act in the focused Debugger, with F5 reserved for browser refresh in WASM. **A held Alt is no Apple key while the user TYPES TEXT** — an ImGui text field (`WantTextInput`) or an editor that declared its keys text (`layout::keysAreText`), never bare `WantCaptureKeyboard`, which a mouse button held on any other ImGui window also sets (`HostAltKeys.h`, 2026-12-05): on a Mac AZERTY layout Option types `[ ] { } |`, and typing them in an editor pressed PB0/PB1 in the guest. A level, not an edge: shown again when typing ends with the Alt held, shown for an F11/F12 reset whatever the typing (Open-Apple + Ctrl-Reset), released on focus loss; pinned `key_chord_policy`.

## CLI

`CliDispatcher` (parser, no `EmulationController` dep) + `CliRunner` (Phase-C runner). Three phases: parse → pre-boot (preset / ROM / display / speed) → post-boot Phase C (deferred actions: `--load [addr:]file`, `--snapshot-load`/`--snapshot-save`, `--session-load`/`--session-save`, tape ops, paste, run, `--break`, step). Actions are submitted in argument order; the first failure skips the remainder. `--step N` queues worker steps without waiting, so a following save is not a post-step checkpoint. **From the first session/snapshot/program load to the `--run`/`--step` after it the CPU worker is parked** (`ProgramLoad.h` `MachineHold`, shared with `POST /program/load`): before 2026-11-29 the restored code ran between `--session-load` and `--load` (measured under `--cpu-max`). The positional-boot gate also waits for `--mount`/`--blank-disk`/`--prodos-folder`, which used to land before or after a `--session-load` depending on the monitor's refresh rate. **A `--mount` written AFTER a `--session-load` is a deferred swap** (`CliAction::Kind::Mount`): the new image into the restored drive, its head/motor/phases kept, run on the UI owner through `SessionLoadQueue::mount` → `MainWindow::mountIntoDrive` (the drive rack's StorageCoordinator path); the replaced detached `(session disk)` is dropped without a write. `--35-disk1/2/3` after a `--session-load` are the same swap for the //c+ Sony drives (slot 0 in `SessionLoadQueue::mount`). **A session records each drive's source file path** (the optional `HOSTPATH` section of its core, `SessionMedia.h` — an older POM2 skips it) unless saved with `--session-save-no-paths` / the File-menu tick / `"omit_paths":true`; **`--session-reopen-disks`** (after a `--session-load`) swaps those files back in, held, a missing one keeping the embedded copy with a warning, an explicit later `--mount` winning; a path saved on the other OS is recognised from its text (`hostPathShape`) and never reaches a file call. Checkpoints, input recordings and tests record no path (`saveSessionFile`'s default). **A session also carries the debugger's working state** (the optional `DEBUGGER` core section, `SessionDebugger.h`: breakpoints with bank/condition/gate, watchpoints, Watch list, cycle mark, symbol/source-map PATHS re-read at restore; written only when non-empty, never in a `.pom2rec`). Restore rule: **replace only when asked (`--session-replace-debugger`, tick, `"debugger":"replace"`) or when the running debugger holds nothing; otherwise keep it and say so** (`--session-keep-debugger` never touches it); `--symbols`/`--source-map` always win. **Run state** (`RUNSTATE` section, 2026-11-30): saved stopped comes back stopped at its PC (the worker parked before the swap), saved running comes back running, an older session keeps the current mode; a held sequence applies it at its end (`MachineHold::settle`). **`--stop`** ends any sequence stopped with the Debugger open, wherever written (`--run` then only sets the PC); `"stopped"` on `/session/load` and `/program/load`. Pinned `session_machine`, `cli_runner`.

Flags: `-p`/`--preset ii|ii+|iie-u|iie|iic|iic+|iie-u-pal|iie-pal|iic-pal`, `--ii-plus` (alias `--ii+`), `--speed`, `--cpu-max`, `--ai-control[=PORT]`, `--display ntsc|chatmauve|mono-white|mono-green|mono-amber`, `--tape`, `--save-tape`/`--save-tape-format aci|wav`, `--35-disk1 path`/`--35-disk2 path`/`--35-disk3 path` (//c+ Sony 3.5": internal, external 1, external 2), `--blank-disk [1|2:]path`
(an UNFORMATTED diskette — no address fields, not an empty image),
`--prodos-folder dir`, `--mount sNdM:path` (a drive by slot+drive, after the boot; replaces a restored disk; remembered at quit like any mounted disk; written after a `--session-load`, an ordered swap into the session's drive), `--load addr:file` (or `--load file`: the address from the name's `#06AAAA` tag, `HostFileTag.h`; or `--load bank:[addr:]file`, bank = main, auxN, lcN or auxNlcN, docs/debugger-banks.md), `--run addr` (PC only, clears a WAI/STP halt), `--break addr`, `--stop` (end stopped, Debugger open), `--symbols file`/`--source-map file` (Debugger, loaded on the UI thread before the first frame), `--paste`, `--step N`, `--trace-brk` (BRK state + PC trace to the log), `--beam-view` (the Beam Inspector's "Beam view" box, from the command line), `--play`/`--rec`/`--rewind`, `--snapshot-save`/`--snapshot-load`, `--session-save`/`--session-save-no-paths`/`--session-load`/`--session-reopen-disks`/`--session-keep-debugger`/`--session-replace-debugger`, `--fujinet[=PORT]`/`--fujinet-serial[=DEV]`/`--fujinet-slot N`, `--rgb-card-invert-bit7[=on|off]`, `--slot N=KEY`, `--ezcolor[=N]` (`--slot N=ezcolor`, slot 4 when bare), `--printer-port N:k=v,…` (docs/printer-detection.md § 12), `--kiosk`, `--config-profile NAME`, `--tnfs-open-legacy`, `-h`/`--help`, `-v`/`--version`. `printUsage()` in `CliDispatcher.cpp` is the source of truth. **`--save-tape <path>` is honoured on clean shutdown** (`main.cpp`, next to `captureWindowGeometryNow()`), with `--save-tape-format aci|wav` picking the extension when the path has none. The flags that carry a value after `=` — `--ai-control`, `--fujinet`, `--fujinet-serial`, `--rgb-card-invert-bit7`, `--ezcolor` — **reject the space-separated form**: written that way the value used to fall through to the positional-disk branch, so `--ai-control 6503` armed the default port and then complained about a disk image called `6503`.

**Kiosk is a runtime mode, not just a flag**: `MainWindow::toggleKioskMode()`
(Ctrl+Alt+F, F10, View menu, `view.kiosk` palette command, or the in-kiosk menu's
EXIT KIOSK action) moves the GLFW window between exclusive full-screen and
its saved windowed geometry and flips `kiosk_`. The machine is untouched —
kiosk is only windowing + the chrome-free render path + suppressed settings
writes — so no snapshot round-trip is involved. A session LAUNCHED with
`--kiosk` stays settings-read-only for its whole life even after toggling to
the GUI (`settingsReadOnly()`), preserving the documented "a kiosk session
can't disturb your desktop setup" promise.

**Positional disk + kiosk**: `POM2 <disk-image>` mounts the image into the slot its type maps to (`classifyDiskForSlot`: 5.25" Disk II / 400K, 800K or 1.44 MB 3.5" / ProDOS HDV) under the saved profile + slot config, then cold-boots. `--kiosk` adds exclusive full-screen with a chrome-free render path. Kiosk suppresses settings writes; mounted disks still follow the normal media write policy. An HDV goes to a CFFA / HDV / SmartPort card already plugged, or to a card whose bays take a hard disk (Liron, DAN ][, Apple SCSI), else auto-plugs a `ProDOSHardDiskCard` into a free slot (7 preferred, never slot 3 on a //e-class machine); a //c-class profile only takes it on its built-in slot-5 SmartPort (`SlotProvisioningCoordinator`). Pinned: `cli_kiosk`.

The positional (and a dropped file, a drive's file picker, "Insert disk and
boot", File ▸ Open disk from URL) may also be an **http(s) URL, a `.zip`, a
`.7z` or a `.gz`** — `MediaSource.h` turns it into a local image in `<user
data>/media_cache` (curl for URLs, whose redirects POM2 follows itself and never to a local
host (nor the first host, unless the user named it local), the in-process inflater for archives, the first disk image of a zip or a 7z, or
its own .m3u playlist's first with the others unpacked beside it up to 100
disks / 128 MiB — `SevenZipArchive.h`, the LZMA SDK vendored
in `src/third_party/lzma/` behind a `pom2_lzma_` symbol prefix, because
RetroArch links its own copy; the libretro core opens a `.7z` through the
same reader), keyed on the source, so a second mount reuses it
and the guest's writes stay in that copy: the archive and the server are
never written to.

The positional may also be a **TNFS URL** — `tnfs://host[:port]/path/image.po`
— fetched into a local cache (`TnfsMedia.*`) and then booted like any other
image. The scheme is required there: a bare `host/path` is accepted by the
parser but is indistinguishable from a relative filename. Cached by host+port+path,
and a cache hit opens no socket, so a second run works offline.

## Version string locations

Current release: **v1.3.4** (in development). Latest published version: **v1.3.3**. **Single source of truth = `CMakeLists.txt`
`project(pom2_imgui VERSION x.y.z ...)`.** A `configure_file` expands it into
`build/generated/Version.h` (from `src/Version.h.in`); all C++ pulls the
version from there (`POM2_VERSION` / `POM2_VERSION_STRING` macros + `pom2::
kVersion[String]`). Consumers — `main.cpp` (banner + window title),
`MainWindow_Slots.cpp` and `MainWindow_Geometry.cpp` (runtime title), `MainWindow_Welcome.cpp` (About and the welcome panel), `MainWindow_Help.cpp` (bug-report URL and body),
`MainWindow_SessionFiles.cpp`, `MainWindow_Screen.cpp` (PNG screenshot metadata), `Pom2Core.cpp`, `pom2_headless.cpp` and `CliDispatcher.cpp` (`--version`) — no longer
hard-code it, and `packaging/windows/POM2.rc.in` / `packaging/macos/Info.plist.in`
expand the same numbers into the Windows VERSIONINFO resource and the macOS
bundle version. Bumping `project(VERSION)` re-runs CMake and rebuilds
them.

To bump a release, edit **`CMakeLists.txt`** then the prose-only files that
cannot `#include` the header:

- `CMakeLists.txt` (`project(... VERSION x.y.z ...)`) — **drives all code**
- `README.md` (the What's new line, and the package names in § Download) — manual
- `CLAUDE.md` (this line) — manual
- `vcpkg.json` (`"version-string"`) — manual, cannot `#include` anything
- `libretro/pom2_libretro.info` (`display_version`) — manual
- `docs/releases/v<x.y.z>.md` (or `v<x.y>.md`) — the release notes; the
  publish job tries both conventions, and says so loudly in the log when it
  finds neither before falling back to a generated commit list. They open with
  two short paragraphs for a stranger (what POM2 is, with the browser link;
  then what is new, in one sentence), because news sites copy the first
  lines, then the first-launch warning (macOS, `xattr`, Windows), which the README links to
  and no longer carries; copy it from the previous notes

**Archive updates follow catalogue/manifest changes, not release tags**
(`docs/backlog/release.md` § archive.org media, corrected 2026-11-01).
Add new ROM-catalogue entries to `pom2_firm.zip` (item `pom2_firm_202612` since 2026-12-17;
`kPom2RomArchiveUrl` moves with a new item), and new
`tools/test_media.sha256` entries to `pom2_media.zip` in a NEW item (`pom2_media_20261119_1827`
since 2026-11-19, `pom2_media_202611` before it) and `fetch_test_media.py`'s URL moves with it.
The strict CI fetch checks every manifest entry; unchanged archives need no
upload. Their first incarnations (`pom2_roms_202610`,
`pom2_testmedia_20261029`) went dark on 2026-10-31. A dump or disk only in a
local `roms/` is missing for every user and CI job.

`tools/check_version_strings.sh` (CI Linux job) fails when any of these
disagrees with `project(VERSION)`, or when the release-notes file is missing
— and when `pom2_libretro.info`'s `firmware_count`, its entries and their
optional flags disagree (every firmware entry is optional: the Automatic
machine runs with any one machine's ROMs).

## Package payload

**`packaging/bundle.manifest` is the single list of what ships inside a
package** — no firmware on the desktop (`roms/floppy_samples/` + `roms/printer_samples/` + `packaging/roms_README.txt` renamed to `roms/README.txt`; the //c + //e ROMs are `wasm` entries),
`fonts/`, named files from `pic/` (the ][+ photo, the //e keyboard, the //c keyboard from `packaging/images/`, two logos, `pic/credits/`, `pic/retro/` artwork, ~4 MB), ADTPro's Speediboot files (`adtpro/`)
and the curated `bundled_disks/` files, with `wasm floppyemu` and the
//c + //e ROMs as the browser-only extras, a `deny` list
(`disks_5.4`, `hdv`, `disks_3.5`, `snapshots`, `printouts`, `listings`, `cassettes`,
`prodos_folder`, `virtual_ii_sons`, `test_media_reference`, the design captures in `pic/`) that must never appear in one, and a `denyglob` archive filter
(`*.zip`, `*.7z`, …). **All three parsers enforce `deny` and
`denyglob`**, not just `--verify`: the CMake `install()` rules, the emcc
`--preload-file` arguments, and `packaging/stage_data.sh`'s `stage()`. Matching
is case-insensitive for a `denyglob` (a `deny` name is matched exactly) and applies to directories as well as files, at any depth
(a `foo.ZIP/` folder used to walk straight through, and `--verify` was blind
below `-maxdepth 4`). `--verify` is the guard the six release packaging jobs run
against their staged trees — a payload directory holding only notes *fails* it, and so does any
firmware dump in a desktop tree. `--self-test` runs in CI as
the `bundle_manifest` ctest, with negative controls. **Payload file names are ASCII**: a Finder copy rewrites an accented name
(NFC → NFD), which breaks the macOS seal and turns Gatekeeper's dialog into "POM2
is damaged", with no Open Anyway (2026-11-02). Adding an asset means
editing the manifest, nothing else. **A package carries `README.md`, `THIRD-PARTY.md` and `LICENSE`, no other
documentation** (no `CHANGELOG.md`, `DEV.md`, `TODO.md`, no `docs/`; owner,
2026-12-05: the README links to GitHub for the rest, the two others are the
licences' notices — the web zip has only those two, the libretro zip its own
README with them, beside the API header `libretro.h` and `SHA256SUMS`, which
are not documentation), and
those two are not the tree's: `packaging/package_docs.cmake` writes
copies whose relative links are absolute URLs on the release's tag
(2026-12-04; guard `tools/check_package_docs.sh`, ctest
`package_docs`). → [DEV § Package payload](DEV.md#package-payload--packagingbundlemanifest)
