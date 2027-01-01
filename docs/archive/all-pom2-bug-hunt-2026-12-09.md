# Bug hunts over all of POM2, code and docs — 2026-12-09

Six rounds of ten read-only reviewers, one slice each, under
`BRIEF-bug-hunt.md`. Rounds 2 to 6 are at the end (round 6 ran on
2026-12-10). Every
finding was read again against the code before it was fixed; each fix is
pinned by a test where one can reach it. The defects and their "why" are the
`CHANGELOG.md` entry of the same date.

## Slices

| # | Slice | Findings |
|---|---|---|
| 1 | ADTPro protocol and engine (`src/adtpro/AdtEngine`, `VsDriveProtocol`, `AdtServer`, `AdtHost`, UDP) | 4 |
| 2 | ADTPro links, cassette and sound-card paths, the window | 5 |
| 3 | AY Keyboard and its tune loaders (PT3, VGM, YM, LHA) | 2 |
| 4 | ImageWriter II and the printer chain | 2 |
| 5 | Video pipelines and screenshots | 2 |
| 6 | Media storage and drives | 1 |
| 7 | Guest file systems and host disk tools | 2 |
| 8 | Machine plumbing since 2026-12-04, sessions, settings, profiles | 2 |
| 9 | UI frontend, editors, font parsers | 2 |
| 10 | Slot cards and network not hunted on 2026-12-08 | 0 |

Slice 10 ran 400 000 random and biased frames through the NAT parsers under
ASan and UBSan with no error, and found the W5100, CS8900A, FujiNet, TNFS,
SoftCard family, Workstation Card and accelerators sound.

## Fixed, and what pins it

| Finding | Pin |
|---|---|
| Printer lock held across the Save dialog, PNG/PDF encoding and the history's file work | `printer_history` (`testQueuedPages`); the panel side has no headless test |
| Paper motion of a command's last parameter byte priced at nothing; unpaced ejects charged once a unit | `imagewriter_paper` (`testParameterMotionIsCharged`) |
| `AdtEngine::open/close` state written outside `mtx_` | none: a TSan-only race (the adt tests are not in the TSan subset) |
| Put onto a held `.guest-…` side file | `adt_volumes` |
| A real Apple II's VSDrive writes bumped the rewind fence | `vsdrive_protocol` |
| An interrupted send kept its image and bar | `adt_engine` |
| Cassette line: time jumps, host I/O, cancel race | `adt_cassette` (`lineUnits`) |
| Cassette line and UDP backend on the accelerated clock | none: the fix is in `MainWindow_AdtPro.cpp` |
| Sound-card link's Cancel cut an answer | `adt_audio_link` |
| VGM same-tick writes; absurd AY clocks | `ay_keys` (`testHostileTunes`) |
| TrueType scan work; BDF integer overflow | `paint_font` |
| DOS 3.3 put against a bitmap out of step | `dos33_disk_fs` (`testBitmapOutOfStep`) |
| Default host names that are paths (`C:X`, `A\..\X`) | `host_file_tag` |
| 3.5" flux transition lists outside the budget | `moof35_load` |
| `rescalePacingBudget` past the ceiling | `disk_turbo_speed` |
| CLI speed saved into a named profile | none: the path runs through `main.cpp` |
| Card display mode visible to `getHiResMode()` mid-render | none: a cross-thread window of one render |
| Beam Inspector on a 192-line card picture | none: an ImGui panel |

## Left open

- **One unit can retire more sheets than the page stack holds.** With the
  C. Itoh head, `ESC H 9999` on 1-inch paper makes one form feed cross about
  70 perforations; the earlier, inked sheet can fall off the 32-sheet stack
  inside that unit, before the archiver runs. Pricing now spaces such units
  out, but cannot split one.
- **The history panel's delete / clear / preview callbacks** still run under
  the printer's lock. They are single user clicks of short file work.
- **A saved Zip Chip / FASTChip slow-down deadline** is not bounded on restore
  (a hand-made file keeps the machine near 1 MHz until RESET); harmless.
- **A named profile's saved speed** is restored unscaled when its ROM is
  missing and the start falls back to a profile of the other video standard.

## What is not known

The ADTPro audio constants (turnaround, slicer hysteresis, quiet gap, leader
length, settle margins) are grade F and need a real Apple II on a real line;
nothing in the ADTPro server has met real hardware. `kMaxAyClockHz` (40 MHz)
is a host bound, not a datasheet maximum. The 3.5" WOZ cell timing at INFO
+39 is accepted from 1 to 255 (MOOF is held to 8..64); the WOZ 2.1 reference's
valid range was not re-read.

## Round 2

| # | Slice | Findings | Doc corrections |
|---|---|---|---|
| 1 | Review of round 1's fixes | 4 | 1 |
| 2 | CPU, memory, slot bus | 2 | 1 |
| 3 | Drives and controllers, storage coordination | 2 | 7 |
| 4 | Sound cards and audio | 1 | 2 |
| 5 | Sessions, rewind, debugger, `docs/session-format.md` | 1 | 6 |
| 6 | AI server, CLI, SDK, libretro, browser | 2 | 5 |
| 7 | README and the user guide | 0 | 11 |
| 8 | CLAUDE.md and DEV.md, first half | 0 | 14 |
| 9 | DEV.md, second half, and docs/ | 0 | 39 |
| 10 | TODO, backlog, source comments | 1 | 41 |

The review of round 1 is the one that paid most: of its four findings, two
were regressions the fixes had introduced (a paper-motion debt forgiven at an
empty queue; a 65-sheet LaserWriter job past the history queue's bound), one
a `-Wshadow` error a -Werror CI leg would have hit, one a pinned test the VGM
fold changed (`testVgmRoundTrip`, now folded the same way).

| Finding | Pin |
|---|---|
| Paper-motion debt forgiven when the queue empties | `imagewriter_paper` |
| LaserWriter job past `kMaxQueued` | none: the per-sheet lock is in `MainWindow_DevicePanels.cpp` |
| VIA counters from an SDK / libretro state | `mockingboard_smoke` (`testSnapshotTimerBounds`) |
| Key repeat due before a strobe-clearing store | none: a beam-timed path through `Memory` |
| Eject committing during a rebuild | none: needs the AI thread and a profile switch |
| Disk II save refusal naming drive 1 | none |
| SDK `setCpuState` on a halted CPU | `pom2_core_api` |
| `--snapshot-load` rebuild gate | none: a race with a UI profile switch |
| MacBinary II / III headers | `disk_macbinary_smoke` |
| Quick load that replaced the machine and failed | none: needs an install failure after the candidate passed |

Left open from round 2:

- **A torn (paced, machine) clock pair on the audio thread** (plausible, not
  reproduced): on an accelerator change, `setCpuClock` and
  `setMachineCpuClock` move both clocks by the same factor in two calls, and
  the Mockingboard, Phasor and Echo renders read the two atomics after their
  snapshot lock, so one buffer can render at k = 4 or 1/4. The fix (publish
  k from one store) touches four cards' audio paths and is left for a
  change of its own, with a test that drives the transient.

## Round 3

| # | Slice | Findings | Doc corrections |
|---|---|---|---|
| 1 | Review of round 2's fixes | 2 | 10 |
| 2 | Z80 / CP/M cards | 2 | 3 |
| 3 | Video cards, card monitor, card shortcuts | 2 | 4 |
| 4 | Input and host integration | 2 | 5 |
| 5 | Network and serial state machines | 1 | 8 |
| 6 | Build, packaging and CI tooling | 7 | 6 |
| 7 | Browser build and libretro core | 3 | 1 |
| 8 | Profiles, slots, ROMs, settings | 3 | 12 |
| 9 | Plans, decisions, THIRD-PARTY, SDK header | 3 | 29 |
| 10 | Interface header comments | 1 | 18 |

Pins: `ay_keys` (the fold), `wasm_setup_link` (relative paths). The rest
are paths through the GUI, the CI YAML or a race; they are fixed and
listed in the CHANGELOG without a test of their own.

Closed after round 3 (the four items left open, fixed the same day):

- **The torn (paced, machine) clock pair** (round 2): the Mockingboard,
  Phasor and Echo publish k in one store from `setMachineCpuClock`, the
  call that completes the pair, and `StockTimeline` (A.L.F., S.A.M.)
  moves its k there too. Pinned by `host_pacing_law`
  (`testPacingMovesWithThePair`).
- **A slot rebuild in a loaded session**: refused while a disk with no
  file behind it is mounted ("save the session, or eject that disk"), and
  the user's media keys are put back exactly as they were when the
  rebuild ends (`UserMediaKeys` in `MainWindow_Slots.cpp`): the resync
  still names the session's disks for the rebuild to mount.
- **The skip guard** reads "skipped" anywhere in a line and "name: skip",
  zero counts excepted; the lines that now match and are no missing
  fixture are allow-listed by name (no IPv6, symlinks or file modes,
  root, the browser build, three success messages, Tom Harte's skip
  list). Checked against a full local log (592 tests): no unexpected
  skip. New negative controls in its `--self-test`.
- **More than 32 sheets in one unit**: the stack drops its oldest BLANK
  sheet first, then its oldest. Pinned by `imagewriter_paper`
  (`testLongFormKeepsThePrintedSheet`).

- **Released wires re-published**: `releaseHostLevels` counts each forced
  release (`EmulationController::hostLevelsReleased`), and the UI, on the
  next frame, publishes the Apple keys, Shift and Ctrl the host really
  holds. Pinned by `input_recording` (`testReleaseHostLevelsCounts`).

Round 1's three other open items, closed after round 4: the history
panel's delete, clear and preview run after the printer's lock is released
(the preview decoded off the lock and shown the next frame); a restored
Zip Chip / FASTChip slow-down deadline is bounded to a second past the
restored counter (`CpuSocketAccelerator::boundRestoredDeadline`, pinned by
`zip_chip`); a named profile's speed is rescaled to the standard it starts
on (`profile_frame_cycles`, else the profile it names). Nothing from the
four rounds is left open.

## Round 4

| # | Slice | Findings | Doc corrections |
|---|---|---|---|
| 1 | Review of round 3 and of the items closed after it | 6 | 2 |
| 2 | Debugger, symbol and map parsers | 2 | 6 |
| 3 | Corpus, headless, test quality | 3 | 3 |
| 4 | Host services (downloads, archives, caches) | 2 | 3 |
| 5 | GL rendering and capture | 5 | 8 |
| 6 | Media user interface | 6 | 5 |
| 7 | Cassette and speaker | 4 | 6 |
| 8 | //c and //c+ hardware claims | 1 | 24 |
| 9 | Documentation of the newest features | 0 | 14 |
| 10 | Robustness sweep | 1 | 2 |

All 30 fixed. The review again paid for itself: round 3's blank-first
eviction had broken the history archiver's arithmetic (already-archived
sheets stored again) and the tray's texture keys — both now key on a
per-sheet ejection serial (`ImageWriter::Page::serial`) — and its
case-insensitive CP/M match merged two files that differ only in case
(the exact bytes now win, an ambiguous match is refused).

New pins: `imagewriter_paper` (serials), `cpm_disk_fs`
(`testCaseOfNames`), `cassette_hostile` (`testPalCaptureTimebase`),
`wasm_setup_link` (normalised paths); `iicplus_accelerator` covers the
IWM's crystal time. The UI, CI and host-I/O fixes have no headless test.

## Round 5

| # | Slice | Findings | Doc corrections |
|---|---|---|---|
| 1 | Review of round 4 and of the items closed after it | 2 | 8 |
| 2 | Disk II in depth | 2 | 6 |
| 3 | 6522, AY and interrupt fidelity | 3 | 10 |
| 4 | //e paging | 0 | 9 |
| 5 | SmartPort and block devices | 6 | 20 |
| 6 | Paint, Text and Sprite editors | 4 | 6 |
| 7 | Keyboard, paste, character sets | 5 | 7 |
| 8 | Printer cards and printer detection | 3 | 11 |
| 9 | DEV.md / CLAUDE.md on the machine core | 0 | 12 |
| 10 | Migrations | 2 | 4 |

26 of the 27 were fixed in the round; the last one on 2026-12-10:

- **The SmartPort card's ProDOS path ran with interrupts as the caller
  left them.** Its `$CE00` SmartPort handler brackets the call with
  PHP / SEI / CLD and PLP, as the Liron does ($CBFF, $CBE6); the ProDOS
  driver in the slot page had no room for the same bracket. Closed
  2026-12-10: `$Cn50` is now `BIT $CFFF / JMP $CF20`, and the dispatch
  runs at `$CF20` inside the bracket, in the real Liron bank's `$FF` fill
  (`$CF1C-$CFDA`); the carry is recomputed from A after the PLP. Pinned by
  `smartport_rom_layout` § 6.

Settled by the real EPROM, not by reading: `smartport_liron_parity` sent
unit 0 three wrong parameter counts and the Liron answered `$04` to all
three (READ before its `$11`); the HLE card now checks the count against
the table at `$CDE3` first. The `$2F` for a drive with no disk is the
ROM's own (`$CD93-$CD9A`: `LDA $45 / AND #$10 / BNE / LDA #$2F`).

The first full run of the round's fixes caught three of them wrong, fixed
before the commit: one byte of the new `$CE00` prologue's stack offsets
(the high byte of the return address was stored at `$0106`, an operand
split across two source lines); the IWM's round-4 crystal-time conversion
lost the span since its last tick on every restore, and on a //c it drifted
ahead, because its callers tick a few cycles out of order (an access inside
an instruction, then the frame's tick) — the //c corpus titles changed. It
is now the CPU's count minus a lead that only an accelerator grows, so with
none it is the CPU's count exactly, as before round 4, and the snapshot
carries the anchor and the lead;
and two tests that pinned the old answers (`$28` for a drive with no disk,
a held level refused as too long for a WAV). Two more surfaced only in the
//c corpus titles, which stopped booting (a bisection against a build of
`main`): the `$C800` bank around POM2's stubs and the `$CE00` handler IS the
real Liron firmware, which the //c's own SmartPort code runs — a new
routine placed at `$CDA0` overwrote its ProDOS path, and the longer handler
overwrote the bytes after it. The `$2F` / `$28` choice moved into the card
(a side-effect-free read of `$C0n7`, each stub within the bytes it always
took) and the handler saves `$42-$45` with a loop, so it is two bytes
SHORTER than before (both now `static_assert`ed). The handler's extra
cycles shifted two //c titles' frames by a phase, nothing else (checked
against `main`'s frames, side by side), and those five checks were
re-recorded in `tests/corpus/corpus.expected`.

New pins: `via_t2_timing` (a restore re-derives the IRQ hold; pulse mode
from 0), `smartport_liron_parity` (a decimal-mode call; unit 0 with wrong
counts), `paste_smoke` (CR LF is no truncation; the UTF-8 tail),
`key_chord_policy` (the learnt shifted character), `cli_kiosk`
(`--printer-port` after `--session-load`), `slot_configuration_coordinator`
(a //e's slot 7 is not a //c choice).

## Round 6 (2026-12-10)

| # | Slice | Findings | Doc corrections |
|---|---|---|---|
| 1 | Review of round 5 | 5 | 4 |
| 2 | Display painters and colour pipelines | 1 | 14 |
| 3 | Network cards and host networking | 1 | 6 |
| 4 | Z80 cards and CP/M | 0 | 8 |
| 5 | Speech and music chips, MIDI | 1 | 11 |
| 6 | AI control server and SDK | 3 | 4 |
| 7 | Rewind and recording | 2 | 1 |
| 8 | Browser build | 5 | 0 |
| 9 | User documentation | 2 | 10 |
| 10 | Build, CI and the guards | 6 | 6 |

All 26 fixed (the first, the `$CE00` store, had already been caught by the
full test run). The round-5 review found two more of round 5's own: the
NMI hold covered `run()` only, and the block autosave's wait could be held
off by a read. New pins: `wasm_setup_link` (flag-like values), the
self-tests of `check_probe_outputs.sh`, `check_coordinator_locks.sh` and
`check_ctest_inventory.sh` (each with the shape it missed),
`headless_until_budget_exit` (exit 4 exactly). The browser, AI-server,
MIDI and race fixes have no headless test.

Nothing is left open: the SmartPort card's ProDOS path, the last item
(round 5, above), masks interrupts since 2026-12-10.
