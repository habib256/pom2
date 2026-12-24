# CLAUDE.md

Always loaded, so it stays short: the rules, and where to read the rest.
Open a page below only when the task touches it.

| Page | For |
|---|---|
| [docs/conventions.md](docs/conventions.md) | **The full text of every rule below**: reasons, exceptions, tests. Read the entry before changing code it covers |
| [docs/subsystem-map.md](docs/subsystem-map.md) | Files → subsystem → DEV section (search it) |
| [docs/machine-reference.md](docs/machine-reference.md) | Memory map, profiles, default slots, resets, keys, CLI |
| [docs/distribution.md](docs/distribution.md) | Pins, what the repo may hold, ROM and test-media sources, version bumps, package payload |
| `DEV.md` | Implementation detail, by subsystem (large: search it) |
| `docs/README.md` | Index of every other doc: sessions, debugger, SDK, printers, calibration disks, plans, audits |
| `TODO.md`, `docs/backlog/` | Open work. Reproduce an old report on current main first; archive completions in `CHANGELOG.md` |
| `docs/decisions/project-scope.md` | What is core, supported, frozen; an explicit request overrides it |
| `docs/PERFORMANCE.md` | Read before optimising anything on the hot path |
| `docs/test_corpus.md`, `docs/lle_vs_hle.md` | Real-software corpus (DIX is the priority benchmark); silicon or contract, per subsystem |

## Conventions

**Evidence.** The silicon is the reference, not MAME. Every hardware claim
carries its grade and source at the head of the comment:

| Grade | Evidence |
|---|---|
| **A** | Real hardware, including code timed on it (French Touch's DIX, on real Mockingboards) |
| **B** | Primary document: datasheet, Sather, Apple reference, specification, patent |
| **C** | ROM disassembly: what the software expects, not the silicon |
| **D** | Another emulator (MAME, AppleWin…), all equal; **names its revision** |
| **E** / **F** | Asserted with no source / admitted unknown, with what would settle it |

```
// [B] MC6845 datasheet (Motorola) § 4.2 — R1 reloads at the line end.
// [D] MAME mc6845.cpp:237-252 @ mame0287 — same, as MAME reads it.
```

- A higher grade is presumed right, not proved right: on a conflict, read the
  page image, find a second source, write both readings down.
- Never invent a source, never hide an F. Do not "align on MAME" against a
  better-graded divergence. Raise a grade when you can.
- **The documentation describes the code that exists**: a fix updates its
  comment and its doc in the same change. Pin every port with a test in `tests/`.
- Standing audits: `docs/audits/BRIEF-*.md`.

**Time and threads.**

- **`emuCycles` everywhere**: CPU → audio/UI events carry a CPU-cycle stamp, never wall-clock.
- **Host pacing** (speed menu, slow motion, MAX, pause) scales the whole
  emulated universe, sound included, and must be invisible to the guest; an
  **accelerator** speeds the 6502 only. Guest timers count the machine clock;
  pacing reaches sound only through `pom2::hostPacing` (`HostPacing.h`).
- **Reach the emulated state through the lock**: `controller->lockState()`.
  `stateMutex` is non-recursive; bare `stateMutex()` only for exclusion that
  touches neither `Memory` nor the CPU.
- **Never hold `stateMutex` across file I/O**: mount, eject and flush use the
  phased forms (`MediaMount.h`, `prepareEjectBay` / `prepareFlushBay`).
- **Every long-lived thread wears an exception barrier**: `pom2::guardedThread` or `runGuarded`.
- **A card CPU gets a `Memory::ForeignBus`, never a branch in `M6502`** or on the bus path.

**The user's files.**

- **Media write by default**; write-protect is the image file's host read-only
  bit (`MediaNotch.h`), never a per-drive or per-card setting.
- All mounted images autosave. Saves go through `takeWriteBack` /
  `commitWriteBack`; `POST /disk/sync` before reading a file for certainty.
- **A commit never replaces a file it does not recognise, and never saves half
  a track**; a medium that dies dirty is rescued (`MediaRescue.h`).
- **A rewind may never cross an irreversible write**: such a path bumps `pom2::mediaWriteEpoch()`.
- **A test or probe that boots a tracked image copies it first.** ctest sets
  `POM2_MEDIA_WRITE_DEFAULT=protected`; a hand-run binary does not.
- **A file leaving a guest volume says its own type**: `NAME[#TTAAAA]`, only through `HostFileTag.h`.
- **A setting the machine has to take leaves nothing behind on a refusal**
  (`SettingRebuild.h`; an absent key stays absent).

**Host boundary.**

- **Paths are UTF-8** and cross to the OS only through `src/Utf8Path.h`
  (`fsPath`, `utf8`, `fopenUtf8`, `envPath`); every `main` starts with `Utf8Args`.
- **The guest is inside the loopback perimeter**: guest traffic to the host's
  loopback, link-local and cloud-metadata addresses is refused by default. The
  one opt-in is `uthernet_allow_loopback`; keep all the fences in step.
- **`--ai-control` honours the configured token**; the `Host` fence always applies, no CORS header.
- **A Disk II only grows IWM hooks on an IWM machine** (`DiskIICard::setIwmHost`).

**Code and docs.**

- **One concern per file**; no business logic in `MainWindow.cpp`, a panel gets
  its own `*_ImGui.cpp`; `src/MainWindow*.cpp` stay under 2000 lines.
- Docs are written in English (the archive and two audit briefs are in French).
- Manual tools: `cmake --build build --target probes`; they write under
  `pom2test::probeOutDir()`, never the cwd. Look there before saying a capability is missing.
- Ratchets: a new test's name goes in `tools/ctest_registered.txt` in the same
  commit; coverage may not fall (`tools/coverage.sh`); file sizes in
  `tools/file_size_budget.txt`. Run the text guards listed in `CONTRIBUTING.md` before a push.

## Build & run

```bash
./setup_imgui.sh                     # once: dependencies + pinned Dear ImGui
python3 tools/fetch_test_media.py    # once: ROMs + test disks
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 3     # → build/POM2
./run_emulator.sh                    # cwd = repo root so roms/ probes resolve
```

**No copyrighted firmware or third-party disk in the repo or a desktop
package**, except the system software the owner chose to ship
(`packaging/disks/`, `packaging/adtpro/`). A new disk needs its licence checked,
then `git add -f`. → [distribution](docs/distribution.md#build--run)

## Memory map

→ [machine reference](docs/machine-reference.md#memory-map). Two traps: an
unclaimed slot read returns the **floating bus**, not `$FF`; only a card that
overrides `SlotPeripheral::takesC800()` may claim `$C800`.

## System profiles

Default: `Apple //e Enhanced PAL` (20280 cycles a frame; NTSC 17030). Order,
ROM probes and slot plan → [machine reference](docs/machine-reference.md#system-profiles).
Fresh-install slots: 1 Grappler+, 2 Mockingboard, 4 mouse, 5 SmartPort 3.5",
6 Disk II, 7 Le Chat Mauve. PAL runs at 1 015 625 Hz: do not move it to MAME's value.

## Reset architecture

`softReset` (F11), `hardReset` (F12), `coldBoot` (wipes RAM), `bootFromSlot(N)`.
What each keeps, and the keys → [machine reference](docs/machine-reference.md#reset-architecture).

## CLI

`printUsage()` in `CliDispatcher.cpp` is the source of truth; ordering rules →
[machine reference](docs/machine-reference.md#cli).

## Version string locations

Current release: **v1.3.4** (in development). Latest published version: **v1.3.3**.
`project(VERSION)` in `CMakeLists.txt` drives all code; the prose files to bump
by hand → [distribution](docs/distribution.md#version-string-locations).

## Package payload

`packaging/bundle.manifest` is the single list of what ships; adding an asset
means editing it, nothing else. ASCII names only.
→ [distribution](docs/distribution.md#package-payload)
