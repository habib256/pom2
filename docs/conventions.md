# Conventions — the full text

The rules of [CLAUDE.md](../CLAUDE.md) with their reasons, exceptions and pinning tests. CLAUDE.md states each one in short; this page decides when the two seem to differ. Moved out of it on 2026-12-24.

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
- **Seen from inside the machine, nothing distinguishes a ×2 universe from a normal one** *(owner's ruling, 2026-11-30)*. **Host pacing** — the speed menu, `--speed`, slow motion, MAX / `--cpu-max`, pause — scales (or stops) the time of the whole emulated universe: the 6502, every card, timer and crystal, the drives, the beam, the printer, every sound in tempo AND pitch (a tape played fast); the same program reaches the same state after the same emulated cycles at any pacing, and nothing saved depends on it. An **accelerator** (Zip Chip, FASTChip, TransWarp, the //c Plus's 4×) is machine state and speeds the 6502 only; the two multiply (×4 inside ×2: a 6502 at ×8, everything else at ×2). Guest-visible timers count the MACHINE clock (`setMachineCpuClock`), never the paced one; a sound source renders emulated time and k enters only at the conversion to host samples, through `pom2::hostPacing(setCpuClock, setMachineCpuClock)` (`HostPacing.h`) and nowhere else. A host-side peripheral the guest can see runs on the machine's time too: the ImageWriter is a `MachineTimeDevice` (`PrinterMechanism.h`) the CPU thread advances by beam cycles, the keyboard repeats a held key itself on the beam's clock (`Keyboard.h`; never `GLFW_REPEAT`), VSDrive is a `SerialMachinePeer` paced by the SSC in machine cycles, the tape counts beam cycles; an accelerator's change of speed ends the CPU slice at the instruction that makes it (`Memory::requestSliceEnd`), so it takes effect there whatever the tick. A card's SESSION record holds no host-sample state (the Echo+'s PSG synthesis: `appendSessionState`). Host time only for what lies outside the machine (the real calendar date, a real network peer, a host synth's pitch, the hand) and host-side plumbing (DC blockers, ramps, backlog leads, autosave delays; under MAX — and past x16, `kHostPacingSoundCeiling` — k is 1.0 and the machine is silent (`AudioDevice::setMachineMuted`); the disk turbo never reaches k, and sound drops what it cannot play). Pinned by `host_pacing_law` and `pacing_invisible` (every card, the same program, the same cycles at every pacing: byte-identical). → [DEV § Clock & threading](../DEV.md#clock--threading)
- **A path held as text is UTF-8, and crosses to the OS only through
  `src/Utf8Path.h`** *(2026-11-29)* — `pom2::fsPath(text)`, `pom2::utf8(path)`
  (never `path.string()`), `pom2::fopenUtf8`, `pom2::envPath`; every `main`
  starts with `pom2::Utf8Args` (`Utf8Args.h`). On Windows the narrow forms read
  the ANSI code page, which the libretro core (RetroArch's process), the host
  tools and the tests do not control — POM2.exe's UTF-8 manifest is not the
  fix. Never call `u8path`/`u8string` yourself: on Windows they throw on text
  that is not UTF-8 or on a lone surrogate; the helpers never do. Guard
  `tools/check_utf8_paths.sh`; proof `utf8_paths` (Windows CI) and
  `pom2_libretro_utf8`. → [DEV § Paths are UTF-8](../DEV.md#paths-are-utf-8-utf8pathh)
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
- **A card CPU gets a `Memory::ForeignBus`, never a branch in `M6502`** — POM2 has one 6502 core and it reaches memory through `Memory`. A coprocessor card (`WorkstationCard`) runs that core over its own map by putting a private `Memory` in foreign-bus mode. The rule this obeys is `docs/PERFORMANCE.md` §§ 8.2/8.5: a branch on the bus path costs 13-16 %, testing a flag there 7.2 %. So nothing was added — `flatBus_` *replaces* the `testMode` test both slow paths already made, and `foreignBus_` folds into the derived read gates the way `readDivert_` does. Measured at no cost, hashes identical (§ 9). → [DEV § Foreign bus](../DEV.md#foreign-bus-memoryforeignbus)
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
  → [DEV § Uthernet II](../DEV.md#uthernet-ii-w5100)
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
  → [DEV § AI control server](../DEV.md#ai-control-server-aicontrolserver)
- **A Disk II only grows IWM hooks on an IWM machine** — `$C0nE`/`$C0nF`
  (mode register) and the `$C0nC` write handshake exist because the //c and
  //c+ put an IWM behind those switches; a real Disk II controller has no mode
  register. (What a drive sees of the phase latch at enable and select is not
  one: it is the same on both, `driveSeesPhases`.)
  `DiskIICard::setIwmHost(bool)` gates them and `SlotCardFactory`
  sets it from `profileConfig(...).noPhysicalSlots`. It **defaults to true**,
  so a hand-built card in a test keeps the old behaviour (`iicplus_boot35`
  relies on that); only the factory path (and the SDK's `Core::attachDiskII`,
  Pom2Core.cpp:288) narrows it.
- **`cmake --build build --target probes` builds the manual tools** deliberately excluded from
  ctest tests (`EXCLUDE_FROM_ALL`; they assert nothing reproducible and some
  need untracked media). Run it before concluding a capability is missing —
  the 2026-09-07 sweep said "no built binary can boot an HDV" while
  `hdv_boot_dump` compiled fine. Probes write under `pom2test::probeOutDir()`
  (`tests/ProbeOutDir.h`: `--out` → `$POM2_PROBE_OUT` →
  `$TMPDIR/pom2_probes`), never the cwd.
- **Docs in English** — English is the reference language for all Markdown docs (README, CLAUDE, DEV, TODO, CHANGELOG, `docs/`). Write new docs and edits in English; the historical snapshots under `docs/archive/` are unmaintained and may still be French.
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
