# Build, versions and packages

Dependencies and pins, what the repository may hold, version bumps, what a package carries.

## Build & run

```bash
./setup_imgui.sh             # one-time deps + clones imgui/ at the pinned commit
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 3 # → build/POM2
./run_emulator.sh            # cwd = repo root so roms/ probes resolve
```

**Dear ImGui is pinned** — `imgui_pin.env` is the single source of truth (repo + branch + commit), shared by `setup_imgui.sh`, `tools/fetch_imgui_pinned.sh` (the release + packaging path) and CI build jobs. POM2 requires the **`docking`** branch: the DockSpace that hosts the panels in `PanelCatalog.h` needs `ImGuiConfigFlags_DockingEnable`, which does not exist on `master`. The branch is force-pushed on every upstream rebase, hence the commit pin. Multi-viewport stays off. → [DEV § Docking](../DEV.md#docking--layout-presets)

`POM2_CPU_CLOCK_HZ = 1 022 727` (14.31818 MHz / 14). The UI draws at the display's refresh (vsync, `glfwSwapInterval(1)`); the CPU worker's `cyclesPerFrame` comes from the active profile (`CpuClock.h`: **one video frame**, 17030 NTSC / **20280 PAL — the default profile is PAL**), paced at `pom2FrameIntervalNs` = frame / clock (16.652 / 19.968 ms, so 60.054 / 50.080 Hz and the exact clock; a real NTSC machine gives 59.92 Hz, its long-cycle average clock being 1 020 484 Hz — `CpuClock.h`), each tick ending on a frame boundary; `EmulationController`'s bare initialiser (NTSC) only holds until the first `applyProfile`. Until 2026-11-07 the budget was 17045 / 20313 per 16.667 / 20 ms: the tick end walked through the frame and dropped one frame per 19 s / 12.3 s lap (CHANGELOG). Single `stateMutex` guards CPU + Memory.

**No copyrighted firmware or third-party disk in the repo or a desktop package** *(2026-10-29)* — **except system software the owner chose to ship** *(2026-12-08)*: ProDOS 8 2.4.3, the DOS 3.3 System Master and ADTPro 2.1.0's disks in `packaging/disks/` (→ `bundled_disks/`), ADTPro's Speediboot files in `packaging/adtpro/` (→ `adtpro/`); sources and licences in THIRD-PARTY.md. `roms/` tracks only `floppy_samples/` (MAME's, CC0 1.0: `samples/LICENSE` @ mame0289) and `printer_samples/` (CC BY, no version named upstream); the disk folders track only the author's own GPL software (A2FILECMD 1.0, pom2games titles incl. `DIRTBIKE.dsk`) and French Touch's GPL DIX (`DIX-fix.po` in `disks_3.5/`, and the same file in `floppyemu/` for the browser) — the demos left `disks_5.4/` (the two ctest opens, `DD.dsk` + `fastloader.woz`, are in the test-media archive); `pic/` is the author's own photos + MIT drive art + the pictures of Help ▸ Thank you (`pic/credits/`, each credited in the window, licences in THIRD-PARTY.md) and two logos: French Touch's (`french_touch_logo.png`, theirs: the group's original logo, sent by Grouik for the credits on 2026-11-29 — it replaced the DIX repository's 280x64 one) and the Apple II logo of 1977 (`apple_ii_logo.png`, Wikimedia Commons `File:Apple_II.png`, PD-textlogo there — and a trademark of Apple). Every dump and third-party disk the tests open is in **archive.org `pom2_media_20261119_1827`** — `tools/fetch_test_media.py` downloads it and checks each file against `tools/test_media.sha256` (CI runs it in every build/test job; run it once in a fresh clone). The scenario disks and card firmware of the guest-peripheral tests (UniDisk, SCSI Rev C, ProFile ROMs, several WOZ titles) are a second list, `tools/peripheral_test_media.json`, fetched by `tools/fetch_peripheral_test_media.py` from their own hosts (hash-pinned) into a cache and handed to the tests through `POM2_*` environment variables. Four dumps come from the ROM archive below instead of the media one (SC-01A, SSI-263A, UniDisk 3.5, SCSI Rev C: `tools/test_firmware.sha256`, read by the same `fetch_test_media.py` since 2026-12-23). `.gitignore` covers `roms/*`, `disks_5.4/`, `disks_3.5/`, `hdv/`, `floppyemu/`, `cassettes/`: a new disk of your own goes in with `git add -f` after checking its licence. Apple's Disk II boot + P6 PROMs are no longer embedded in `DiskIICard.cpp`: without `roms/disk2.rom` a card boots with **POM2's own boot PROM** (`DiskIIBootRom.h`, written from the boot protocol; its read routine sits on the grid ProDOS's block 0 copies and patches, so DOS 3.3 and ProDOS both boot; pinned `diskii_pom2_boot_prom`), and a test that needs Apple's loads it (`tests/DiskIIRoms.h`). Without `diskii_p6.rom`, .dsk/.po/.nib run the legacy gate (except a 13-sector image, and any image while a WOZ is mounted in either drive) and a WOZ is read by **POM2's own sequencer** (`DiskIICard::ownSequencerStep`, a data separator written from observable behaviour — the same nibble stream and hold windows as Apple's P6, and for RWTS-shaped writes the same flux; pinned `diskii_own_sequencer`). Desktop packages carry **no** ROM (`stage_data.sh --verify` fails one that does); the WASM bundle alone keeps the //c + //e base (`apple2c-32Kv0.rom`, `apple2e.rom`, `apple2e_char.rom`, `mouse_341-0270-c.bin` as `wasm` entries — neither Disk II PROM: POM2's own boot PROM and sequencer replace them) because a browser cannot fetch from archive.org (no CORS). A desktop install asks once, at the first launch that finds catalogued dumps missing, to download the rest (`MainWindow_RomOffer.cpp`, setting `rom_download_offered`; any time later: ROM Status → Download missing ROMs, or drop a dump on the window, `RomImport.h`). **Source order** (`RomFetch.h`): POM2's archive on archive.org (`pom2_firm_202612/pom2_firm.zip`, one download), then — per entry it cannot supply — RetroBIOS at a **pinned** commit (`441d4129` since 2026-11-06, the merge of RetroBIOS PR #86: its `main` serves the whole catalogue again, after three weeks in which 22 dumps existed only at the old pin — `docs/audits/retrobios-gap-2026-10-29.md`; a pin all the same, because `main` has moved under the catalogue once). Every file SHA-256-gated whatever its source. Default profile is **`Apple //e Enhanced PAL`**, then `Apple ][+` when no //e ROM is found, then **`Apple //c PAL`** when only the //c firmware is (a tree with a //c dump and no //e one — a desktop package ships no ROM at all, the browser bundle carries both); see [System profiles](machine-reference.md#system-profiles) for ROM probe order and the default slot map.

## Version string locations

Current release: **v1.3.5**. **Single source of truth = `CMakeLists.txt`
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
- `CLAUDE.md` (§ Version string locations) — manual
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
editing the manifest, nothing else. The Windows ZIP is made by CMake's archiver, and the release runs
`tools/check_zip_paths.py` on it (relative names, `/` only). **A package carries `README.md`, `THIRD-PARTY.md` and `LICENSE`, no other
documentation** (no `CHANGELOG.md`, `DEV.md`, `TODO.md`, no `docs/`; owner,
2026-12-05: the README links to GitHub for the rest, the two others are the
licences' notices — the web zip has only those two, the libretro zip its own
README with them, beside the API header `libretro.h` and `SHA256SUMS`, which
are not documentation), and
those two are not the tree's: `packaging/package_docs.cmake` writes
copies whose relative links are absolute URLs on the release's tag
(2026-12-04; guard `tools/check_package_docs.sh`, ctest
`package_docs`). → [DEV § Package payload](../DEV.md#package-payload--packagingbundlemanifest)
