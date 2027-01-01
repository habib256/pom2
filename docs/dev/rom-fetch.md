# ROM download and import

Where POM2 gets missing ROM dumps, how each is checked and installed, how a dump
with any file name is recognised, and what the command line does with no ROM.

Files: `src/RomFetch.cpp`, `src/RomFetch.h`, `src/RomImport.cpp`, `src/RomImport.h`, `src/ZipMember.cpp`, `src/ZipMember.h`, `src/MainWindow_FileInput.cpp`, `src/main.cpp`

The mapping is `romFetchCatalog()`; every `destRel` is a path `SystemProfile` /
`RomCatalog` / `CharRomCatalog` already looks for (pinned by `rom_fetch`).
Rules for packages and releases: [distribution](../distribution.md). The panel:
[ROM Status](rom-status.md).

## Sources

1. **Primary**: POM2's own archive, `kPom2RomArchiveUrl` =
   <https://archive.org/download/pom2_firm_202612/pom2_firm.zip>, one zip, downloaded
   once per run, each dump at `roms/<probed name>` (`romArchiveMember`). Not trusted,
   only checked: every member passes the same size / CRC32 / SHA-256 gate.
2. **Fallback**, per entry, when the archive is unreachable or a member is absent or
   wrong: [Abdess/retrobios](https://github.com/Abdess/retrobios/tree/main/bios) at
   the pinned commit (`bios/Apple/Apple II` plus the MAME card zips under
   `bios/Arcade/MAME` and `bios/Arcade/Arcade`).

| archive.org item | Since |
|---|---|
| `pom2_roms_202610` (ROMs), `pom2_testmedia_20261029` (test media) | the first items; both went dark on 2026-10-31, rebuilt from the tree |
| `pom2_firm` | 2026-11-01 |
| `pom2_firm_202611` | 2026-11-19, with the corrected ][+ dump (RELEASE-012) |
| `pom2_firm_202612` | 2026-12-17: SC-01A, SSI-263A, UniDisk 3.5 and SCSI Rev C dumps added |
| `pom2_media_20261119_1827` (test media, `tools/fetch_test_media.py`) | 2026-11-19, after `pom2_media_20261119` the same day |

| RetroBIOS pin | Why |
|---|---|
| `f71b0061`, until 2026-11-06 | the last commit before RetroBIOS dropped 26 of the dumps; from 2026-10-20 the only place 22 of them existed |
| `441d4129`, until 2027-01-01 | the merge of PR #86, which restored them once POM2 1.1.0 shipped no firmware |
| `af046aa5`, since 2027-01-01 | the merge of PR #90: the corrected ][+ dump, `ssi263a.bin`, `unidisk.bin`; the 16-sector Disk II PROM is `disk2-16boot.rom` there |

Each pin is a commit of RetroBIOS's `main` line. Paths move between pins
(`a2mouse.zip`, `a2ssc.zip`: `bios/Arcade/MAME` → `bios/Arcade/Arcade`).

- **Archive down** (403 + an HTML page, which curl 8 reports as exit 56): the
  summary says "POM2's ROM archive on archive.org is unavailable (…); RetroBIOS was
  used instead", and a page served as the zip is deleted with the run's scratch dir,
  never reused (pinned by `rom_fetch_archive_down`, whose
  `RomFetchSources::download` plays the servers).
- `fetchMissingRoms(..., RomFetchSources)` can restrict a run to one source;
  `rom_fetch_live_probe` downloads the whole catalogue from each ALONE (2027-01-01:
  61/61 from each). Run it before moving `POM2_RETROBIOS_COMMIT`.
- **Archive-only** (`romArchiveOnly`: the entry's `url` IS the archive): no fallback
  is asked; with the archive down each fails as "only POM2's ROM archive has it", and
  the summary's last sentence gives the archive's error. None today.
- **Import-only** (null `url`, `romDownloadable` false): identified by RomImport,
  listed in ROM Status, never planned by `romsToFetch()`. None today.

Names that look redundant but are what the code probes: `apple2e_char_us.rom` (the
char-ROM picker's "US Enhanced" row) and `apple2e_char_2k.rom` (the //e
**Unenhanced** profile's first char probe).

Traps in the mapping: RetroBIOS's `apple2.rom` has the same 12 KB length as POM2's
generic fallback but is different firmware (POM2's is `apple2-asoft-auto.rom`);
`AppleIIe.rom` is a different 16 KB //e dump from `apple2e_unenh.rom`, which is
MAME's two chips concatenated, 342-0135-B ($C000-$DFFF) then 342-0134-A
($E000-$FFFF), assembled by `zipConcat` out of `apple2e.zip`.

## Transport

HTTPS is the system `curl`. MAME zips are unpacked in-process (`ZipMember.h`: stored
and deflated members, stb_image's inflater, CRC and size checked). No host `unzip` /
`tar`: a member that reader cannot handle (another method, encrypted) is an error,
because a fallback would let the downloaded archive choose to run a host tool whose
output is not size-capped. Nineteen entries come from a RetroBIOS zip, pinned by name
in `rom_fetch`; the rest are loose files. Disabled under Emscripten (no helper processes).

## Where dumps land: `writableRomsDir()`

- POM2's own `roms/`, the first one in the search roots outside the per-user data dir
  (beside the binary, `./roms` in a checkout), when `romsDirTakesDownloads` accepts
  it: writable, **not inside a macOS `.app`** (a file added under `Contents/` breaks a
  notarized bundle's seal, and updating the app replaces the bundle, ROMs included)
  **nor in a folder Scoop installed** (its manifest lies beside the program; an
  uninstall deletes the folder).
- Otherwise (AppImage, `/usr/share`, any `.app`, Scoop): the per-user `roms/`, the
  FIRST search root, so the download is still what the machine loads; on macOS
  `~/Library/Application Support/POM2/roms`.
- It creates nothing; the fetch does. Messages print the folder with `displayPath`
  (`~` for the home).
- After each save the fetch checks that `findResource` now resolves to the file it
  wrote, and reports a shadowing file in an earlier root instead of a success.

## A present file

Files that pass the gate are skipped (`localDumpAcceptable`). **One that is not the
expected dump is replaced, never destroyed**: it may be damaged or a legitimate
variant without a digest, and the planner cannot tell them apart.

- `installFetchedRom` copies the old file to `userDataDir()/roms-replaced/` (outside
  `roms/`) before the atomic replace, refuses the replacement if that copy fails, and
  leaves an already-identical file alone.
- **`RomFetchEntry::altPresentSize`**: a local file of that size counts as present
  even though a download must match `expectedSize`. On the II+ entry it names the
  12 KB six-chip image, legitimate II+ firmware that must not be overwritten, while
  RetroBIOS serves the 20 KB dump. It skips the digests, which describe the fetched
  dump, not the alternate.
- Each run works in its own `.retrobios-fetch-<pid>-<n>` directory (a shared one
  would let a second POM2 delete the first one's downloads); day-old leftovers are
  swept.

Pinned in `rom_fetch` (no network: the install path is exercised directly, under a
sandboxed HOME).

## Import by content (`RomImport`)

A dump the user already has rarely carries the name POM2 probes (MAME's
`341-0270-c.4b`, a forum's `AppleMouse.rom`, a romset `.zip`).

- `identifyRom` matches bytes against every `romFetchCatalog()` SHA-256, **all**
  matches: the catalogue names some dumps twice (`apple2e_char.rom` =
  `apple2e_char_us.rom`).
- `importRoms` hashes loose files (≤ 256 KB) and every member of a zip
  (`listZipEntries` + `readZipEntry`, zip-bomb gate first), plus the multi-chip images
  the catalogue assembles (`zipConcat`) and the six-chip ][ and ][+ sets of MAME's
  `apple2.zip` / `apple2p.zip` (`kChipSets`, by file name, whatever the folder in the
  zip).
- Each match goes through `installFetchedRom`, the download's own gate, into
  `writableRomsDir()`. Bytes the machine already resolves are reported "already
  present" and not rewritten; an unidentified file is never installed.
- Wired to `MainWindow::onFileDrop` (after the disk-image classifier declines; before
  it while no ROM is loaded) and to the panel's **Import ROM file...** button.
- A machine with no ROM starts at once (`startMachineAfterRomImport`); a running one
  picks the file up at the next profile switch or restart.

Pinned by `rom_import`; `rom_fetch` checks in the source that the start is wired.

## The command line with no ROM

The ROM's arrival replaces the machine, so `main.cpp` holds the actions meant for it
(`waitsForRom`) and runs them in the usual order: `--tape`, `--35-disk*` and
`--rgb-card-invert-bit7`, the frame-30 step (folder, blank disk, `--mount`), then the
deferred actions. A session or a recording brings its own machine and waits for
nothing, nor does `--ai-control` once its server is up, whose client may load its own
program (the log warns). A session the user loads meanwhile drops them.
