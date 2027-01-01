# Backlog — Releases and distribution

[Planning index](../../TODO.md) · [Scope decisions](../decisions/project-scope.md)

POM2 ships: v1.3.6 is the current release. The gates below are the bar
**every** release candidate meets, and the checklist at the end is rerun for
each tag — a box ticked for an earlier release is not sign-off for the next.
Past gate completions remain in the
[historical report](../archive/todo-2026-10-05.md#the-road-to-10).
Old estimates and CI claims require revalidation against the candidate build.
Recorded CI results below are dated evidence, not a claim that the current
candidate or local changes have passed those remote jobs.

## What every release must meet

1. README, Welcome and the card catalog describe the shipped build accurately.
2. The core, supported and frozen scope is explicit, with deliberate limits recorded once.
3. The release builds reproducibly from a clean checkout and its payload can be distributed under the recorded decisions.
4. No known defect silently loses media, settings or snapshots; the named durability regressions pass.

Fidelity refinements and new card ports are scheduled on their own merits
(scope ruling), never as release blockers. The original rationale remains in
the [historical report](../archive/todo-2026-10-05.md#what-10-means).

## Remaining gates

| Gate | State from existing evidence | Acceptance criterion |
|---|---|---|
| [G1](#g1) — Distribution | Partial; decisions remain | Record the history-distribution decision and provenance/terms for all three shipped photographs. |
| [G2](#g2) — Data durability | Closed in the original report | Keep the named storage, snapshot and reset regressions green on the candidate. |
| [G3](#g3) — Accurate claims | Closed in the original report | Reconcile the candidate README, Welcome and card catalog with shipped behavior. |
| [G4](#g4) — Repeatable packaging | Closed in the original report | A current rehearsal builds all seven packages; build_dist and payload checks pass. |
| [G5](#g5) — Test coverage | Checks implemented and passing in CI; candidate rerun pending | Rerun alert, software GL/UI, Chrome persistence/session and libslirp checks on the candidate. |
| [G6](#g6) — Platform evidence | Windows subset and package smoke recorded; ARM/Pi and Intel macOS remain | Record package smoke tests or limitations for ARM/Pi and Intel macOS; rerun the Windows checks on the candidate. |

<a id="g1"></a>

## G1

<a id="release-001"></a>

### RELEASE-001 — Tracked media, repository history and distribution decision

**Priority:** 🟠 · **State:** To verify / decision pending.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-153).

**Acceptance criterion:** Record an explicit decision on tracked and historical media distribution and align the repository and release payload with it.

- ◔ **Historical removal report, 2026-09-05; blobs remain in history.**
  The original report records 907 files (286 MB) moved to
  `/Volumes/TEST/pom2-media/`, each copy verified by SHA-256 before the
  original was deleted, with a `MANIFEST.tsv` and a `RESTORE.sh` alongside:
  the whole 4am/Asimov WOZ collection (`disks_5.4/woz`, 757 titles), the
  personal game collection (`disks_5.4/gist`, 109), the commercial half of
  `disks_5.4/dsk` (31), four `hdv/` volumes (**Nox Archaist**, AppleWorks,
  Total Replay II, Wizard Replay) plus three volumes of unestablished
  provenance, five `disks_3.5/` (Oregon Trail, both
  Print Shop, Multiscribe, TheBestGames) and `floppyemu/Total Replay
  v6.1.hdv`. Kept deliberately: the French Touch demos with their sources,
  the Purplesoft / Chat Mauve preservation disks (the `purplesoft_eve_screens`
  oracle), Apple system software, and the author's own projects.
  Full suite re-run after the move: **240/240 green**.
  **What is left, and it is the larger half**: the blobs are still in the
  packfile, so GitHub still serves every one of them to anyone who clones.
  A tip-only deletion does not undo that. *~1 d to rewrite history (306 MB
  packfile), or accept it and document the risk.*
  The three `hdv/` volumes whose contents were never established
  (`2018-01-23 - ProDOS8.2mg`, `Bad.Apple.hdv`, `Mouseapps Apple2.hdv`, 96 MB)
  were also recorded as removed that day. **910 files, 382 MB** in that
  historical manifest.

The current tracked inventory differs from that historical report. On
2026-12-23, `hdv/` holds one image, the author's own
`A2FILECMD-PRODOS-XL-65C02-enhanced-1.0.2mg`, and `floppyemu/` holds
`DIX-fix.po` (French Touch, GPL-3.0) and a README.
Review `git ls-files hdv floppyemu` when making the distribution decision; the
old removal report does not establish the current contents or their rights.
The release manifest excludes the development `hdv/` directory; this does not
resolve the separate repository/history decision.

<a id="release-002"></a>

### RELEASE-002 — Provenance for the three shipped photographs

**Priority:** 🟠 · **State:** To verify / decision pending.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-194).

**Acceptance criterion:** Record origin, rights holder and redistribution terms for all three shipped photographs in THIRD-PARTY.md.

The original report covered `pic/Apple_II_plus.jpg` and
`pic/Keyboard_AppleIIe.jpeg`. The current manifest also ships
`pic/Keyboard_AppleIIc.png`, added on 2026-10-13. The changelog calls it a
supplied photo but does not establish the photographer or redistribution
terms. All three require the provenance record described in THIRD-PARTY.md.
The separately bundled `pic/retro/` illustration license and notice are
already present; those do not establish rights for these photographs.
THIRD-PARTY.md § Photographs records the owner's statement of 2026-10-29 that the
About photo and the keyboard photos are his own; the redistribution terms are not
spelled out there.

<a id="g2"></a>

## G2

Closed: [original gate report](../archive/todo-2026-10-05.md#g2--the-three-defects-that-reach-a-users-data--2026-09-06). Validate with the candidate checks below.

<a id="g3"></a>

## G3

Closed: [original gate report](../archive/todo-2026-10-05.md#g3--make-the-words-true-). Validate with the candidate checks below.

<a id="g4"></a>

## G4

Closed: [original gate report](../archive/todo-2026-10-05.md#g4--a-release-that-can-be-rehearsed-). Validate with the candidate checks below.

<a id="g5"></a>

## G5

<a id="release-003"></a>

### RELEASE-003 — G5-9 · Notify on a red nightly

**Priority:** 🟠 · **State:** Shipped; acceptance evidence recorded, to close.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-450).

**Acceptance criterion:** Attach evidence that a scheduled sanitizer failure creates an issue and a later failure updates the existing issue.

`ci.yml` job `sanitizers-alert` (`needs: sanitizers`, `if: failure()` on `schedule`,
`issues: write`) opens an issue titled "Nightly sanitizers are red", or comments on the
open one, naming the failed jobs/steps with test or sanitizer excerpts and the run URL.

**Acceptance evidence:** both paths have run. Issue
[#12](https://github.com/habib256/pom2/issues/12) was opened by `github-actions[bot]` on
2026-09-17, and the bot commented on it after the red nightlies of 2026-09-28, 09-29,
10-01 and 10-04. No CHANGELOG entry records the first firing; the 2026-09-16 entry
covers the implementation.

<a id="release-004"></a>

### RELEASE-004 — G5-10 · A CI leg with software GL

**Priority:** 🟠 · **State:** Verified for the Ethernet panel seam.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-457).

**Acceptance criterion:** Record a green Linux software-GL run without skipped rendering checks and drive panel frames while cards are replugged.

The CI `gl-software` job runs `crt_barrel_view` and `crt_glass_resample` under Xvfb +
Mesa llvmpipe and fails on any `Skipped` line.

**CI evidence 2026-10-17:** the
[software-GL job at `0243edc`](https://github.com/habib256/pom2/actions/runs/39061181410/job/117479619496)
passed with its skip check enabled. In
[run 39063373838](https://github.com/habib256/pom2/actions/runs/39063373838) the Mesa/Xvfb job passed
without skips and the full Linux job ran `frontend_device_panel_concurrency` (120
frames while Uthernet cards are replugged). Other panel routes belong to
[ARCH-009](architecture-tooling.md#arch-009).

<a id="release-006"></a>

### RELEASE-006 — G5-13 · The transports at 0 %

**Priority:** 🟠 · **State:** Verified in Linux CI without skip.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-480).

**Acceptance criterion:** Run libslirp transport checks in a CI environment that installs libslirp; skips do not count as passes.

`ssc_tcp_transport` covers the Super Serial Card's real listener and
`sp_serial_transport` the FujiNet serial transport through a pty. `slirp_loopback_fence`
covers `SlirpNetworkBackend`: the push CI Linux job and the release `quality` job both
install `libslirp-dev` and `libglib2.0-dev`, check the pkg-config module, and reject
either CTest skip shape for it.

**CI evidence 2026-10-17:** [run 39063373838](https://github.com/habib256/pom2/actions/runs/39063373838)
installed libslirp and GLib, then ran `slirp_loopback_fence` in 2.04 seconds.

<a id="release-005"></a>

### RELEASE-005 — G5-12 · Browser persistence and session CI evidence

**Priority:** 🟢 · **State:** Verified in CI (2026-10-23); candidate rerun via the checklist.

**CI evidence 2026-10-23:** the WASM verification job of [run
39962547856](https://github.com/habib256/pom2/actions/runs/39962547856/job/120443924646)
at `070c0b8` ran `tools/wasm_persistence_smoke.mjs` in headless Chrome and
passed: disk import/boot, text upload, //c Mockingboard, tab pause/resume,
persistence and exact cross-profile //c/floppy/HDV checkpoint reload. This
meets the acceptance criterion; the same job reruns on every push, so each
release candidate's own run is the remaining check (candidate checklist).

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-473).

**Acceptance criterion:** Boot the browser module, write a setting, persist it, reload and recover the value in an automated check.

The smoke builds on `tools/wasm_persistence_smoke.mjs`: it serves the built bundle to
headless Chrome, writes a setting to `state.cfg`, waits for the IDBFS flush, reloads and
reads it back. It also checks reconstruction of a saved //c from a different startup
profile, and byte-identical writable floppy/HDV checkpoints after deleting source files.
Canvas file drops: [WASM-001](wasm.md#wasm-001).

<a id="g6"></a>

## G6

<a id="release-007"></a>

### RELEASE-007 — Windows portable core tests and candidate package validation

**Priority:** 🔴 · **State:** Verified in CI (2026-10-23); candidate rerun via the checklist.

**CI evidence 2026-10-23:** the twelve-case subset passed under MSVC,
**12/12, no skips** (`session_machine` included), in the [Windows job of
run 39962547856](https://github.com/habib256/pom2/actions/runs/39962547856/job/120443924440)
at `070c0b8`. The shipping package was checked by the [Windows job of the
v0.9.8 release run 39665565853](https://github.com/habib256/pom2/actions/runs/39665565853/job/119449704365)
at `28700c3`: self-contained `POM2.exe` (no DLL), `--help` launch, payload
verification, and the boot smoke (`pom2_headless.exe --version`, then 300
frames of an Apple II with a screenshot). Both run on every push / tag, so
each release candidate's own runs are the remaining check (candidate checklist,
§ Platform truth and § Tag). Interactive use on a real Windows desktop is
not covered by either.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-516).

**Acceptance criterion:** Record a passing MSVC core test subset, or accurately document Windows as build-verified only.

`POM2_ENABLE_TESTS=ON` with `POM2_PORTABLE_TESTS_ONLY=ON` builds the subset
(`tests/cmake/Pom2PortableTests.cmake`, 20 cases now; the 12/12 above predates eight of
them). The release packaging job builds the shipping
binary with tests off, so each release package needs its own candidate smoke check.

<a id="release-010"></a>

### RELEASE-010 — "It builds here" is a macOS-only statement, and it has now turned CI red twice.

**Priority:** 🟠 · **State:** To verify / decision pending.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-530).

**Acceptance criterion:** Verify the fast Linux build and define whether a pre-push check and GL-call guard are still needed.

Development happens on macOS, where libc++ pulls in transitive includes the other two
standard libraries do not, and Apple's `gl3.h` declares desktop GL entry points POM2
otherwise reaches through its own loader (a direct `glDeleteProgram` instead of
`pom2::deleteShaderProgram` builds clean locally and breaks Linux, Windows and
coverage). The class is narrow enough to grep for: GL names outside `OpenGLShader.h`,
POSIX-only calls, missing transitive includes.

**In place:** the `linux-quick` CI job (GCC, `-Werror`, the three application targets, no
tests) answers in minutes; `tools/check_includes.sh` covers the transitive-include class.
**Not done:** a pre-push hook (a Linux container build before pushing costs minutes), and a
grep for GL calls outside `OpenGLShader.h`.

<a id="release-008"></a>

### RELEASE-008 — ARM64 / Raspberry Pi package launch and rendering evidence

**Priority:** 🟡 · **State:** To verify / decision pending.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-524).

**Acceptance criterion:** Record launch and rendering results for the ARM/Pi packages on the target hardware.

ARM64, Raspberry Pi and Pi 400 artifacts are built by the release workflow,
including rehearsals. Regular Linux CI also configures `POM2_GLES=ON`, builds
that rendering tier and verifies GLES linkage. This runs on the Linux CI
host; it is not execution of the ARM64 packages on Pi hardware. Actual
package launch/rendering evidence on the target devices remains the gate.

<a id="release-009"></a>

### RELEASE-009 — macOS x86_64 slice is never executed

**Priority:** 🟡 · **State:** To verify / decision pending.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-528).

**Acceptance criterion:** Execute and smoke-test the Intel macOS slice; document any remaining verification limitation.

- 🟡 **macOS x86_64 slice is never executed** — no Rosetta on the runner, so
  the universal binary gets a structural `lipo` check only.

<a id="release-011"></a>

### RELEASE-011 — Notarization / signing.

**Priority:** 🟢 · **State:** macOS deferred by decision (2026-11-02); Windows undecided.

**Decision (2026-11-02):** no Apple Developer account for now. The maintainer
will reconsider in one to two years, once there is enough software to justify the
$99/yr. Until then the macOS package stays ad-hoc signed and every release's
notes open with the first-launch warning. v1.1.2 gets the "Apple could not verify" dialog, so
**Open Anyway** in System Settings works without Terminal.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-547).

**Acceptance criterion:** Record a platform signing decision and test first launch on a clean machine under the chosen distribution policy.

- 🟢 **Notarization / signing.** Both macOS and Windows refuse the first launch;
  the warning at the top of each release's notes documents the workaround (it
  left the README on 2026-11-02; keep it there until this is settled). A
  release where two of three desktop platforms show a security warning reads
  as unfinished. *~1 d + $99/yr Apple, $200-400/yr Windows EV.*
- **Windows, recommended route (research of 2026-11-18):** SignPath
  Foundation signs open-source projects for free
  ([signpath.org](https://signpath.org/), listed by
  [Microsoft Learn](https://learn.microsoft.com/en-us/windows/apps/package-and-deploy/code-signing-options)).
  OV level: the publisher shows as "SignPath Foundation" and SmartScreen
  reputation still builds over time, but the "unknown publisher" dialog goes.
  Needs the project's application and a CI signing step; no cost.

<a id="release-012"></a>

### RELEASE-012 — Fix the ][+ dump's IRQ vector at the source

**State:** Done 2026-12-30. The ROM archive and the test media carry the corrected
`apple2p.rom` since 2026-11-19 (`$FFFE/$FFFF` = `$40 $FA`, sha256 `a0598e89…`; the old dump
is `92c4bef6…`), RetroBIOS since its PR #90 (CHANGELOG 2026-11-19 and 2027-01-01).

`src/RomErrata.h` (pinned `rom_errata`) holds the evidence and stays: a tree with the old
file keeps working, ROM Status shows it red and "Download missing" replaces it, with a
backup. **Trap for the next corrected dump:** the catalog digest, the archive URL and the
test media move in ONE commit, else `rom_fetch`, `rom_fetch_archive_down` and
`rom_import` fail.

<a id="release-013"></a>

### RELEASE-013 — Package channels without notarisation: Homebrew tap, AUR, Scoop, winget

**Priority:** 🟢 · **State:** Ready (research of 2026-11-18).

The official Homebrew cask repo disables casks that fail Gatekeeper since
2026-09-01 ([discussion 6334](https://github.com/orgs/Homebrew/discussions/6334)),
so a personal tap is the Homebrew route. An AUR `pom2-bin` and Scoop / winget
manifests point at the existing release archives. macOS notarisation stays
deferred (standing decision).

**Tried 2026-12-31** on GitHub's Windows runners with local manifests and the
v1.3.5 ZIP. Scoop installs it, starts it from the Start menu and removes it;
settings stay. ROM downloads go to the per-user folder since. Left for its
manifest: guest saves on `bundled_disks/` go with the version's folder.
winget (1.11.510) refused the ZIP: "Archive scan detected malware". It is no
antivirus: a local manifest's ZIP goes through a check of its structure
(`PureLib` in microsoft/winget-cli, `pure_zip`). Compiled and run here on
2027-01-01, it returns `PURE_E_ZIP_FILE_NAME_BACKSLASH` for the v1.3.5 ZIP
(220 names with a backslash) and accepts a ZIP from the corrected packaging;
`tools/check_zip_paths.py` refuses such names at the release. Left before a
submission: one install with winget itself, from a published ZIP.

**First launch, left open (2027-01-01).**

- With no GPU (Mesa llvmpipe) the first picture still holds the window about
  2 s, 12 s before the glass shader was split. The log line "Display: first
  use" gives the time on any machine; a real PC has not been measured.
- MAME's `apple2ee.zip` is not assembled by the ROM import: its two 8 KB chips
  are the upper half of POM2's 32 KB `apple2e.rom`, and the first 8 KB of that
  file are in no chip of the set. A lone `apple2.zip` has no $D800 chip; a
  merged one imports.

**Acceptance criterion:** each manifest installs the current release on a
clean machine of its platform; the release checklist updates their versions.

<a id="release-014"></a>

### RELEASE-014 — Total Replay offered for download

**Priority:** 🟡 · **State:** Needs a scope decision (research of 2026-11-18).

Total Replay 6.1 (2026-08-11): 519 games on a 32 MB HDV, MIT code, the
games third-party. A one-click download into the media cache, SHA-256
gated like the ROM offer, would give a new user a library at once.

**Decision needed:** whether POM2 offers third-party disks at all, even by
download from their own host. Until then, not scheduled.

<a id="release-016"></a>

### RELEASE-016 — libretro: buildbot inclusion, RetroAchievements hardcore, shader presets

**Priority:** 🟡 · **State:** Waiting for the owner for the public steps (2026-11-23).

The core ships from `.github/workflows/libretro.yml`. The libretro GitLab
recipe (`.gitlab-ci.yml`) is ready. Public steps, each the owner's decision:
- the core info, as a PR to `libretro/libretro-super` `dist/info`
  (libretro/libretro-super#2223, merged 2026-12-13). `libretro/libretro-core-info` is a
  mirror — its description reads "Submit changes to libretro-super instead"
  (checked 2026-11-25);
- the build: libretro's guide (docs `development/cores/developing-cores.md`)
  asks for the `.gitlab-ci.yml` at the repository root and no recipe line;
  the team then mirrors the repository on its GitLab. Asked in
  libretro/libretro-super#2224 (open; a libretro member built and ran the
  core on Linux on 2026-11-25 and asked the admins to go ahead; no mirror
  yet, checked 2026-12-17). The two armhf recipe
  lines in #2223 are an extra, not the route;
- a RetroAchievements hardcore approval request, with the rcheevos memory
  map already proven (main RAM at 0, aux at `$10000`).

- [x] **RetroArch shader presets** (2026-11-24): the desktop's CRT glass
  pass ported to slang, `libretro/shaders/`, four presets plus the core
  preset RetroArch loads by itself, shipped in the release ZIP, named in
  `libretro/README.md` and rendered by `tools/check_libretro_package.py`
  on the three desktop runners (CHANGELOG 2026-11-24).

**Acceptance criterion:** the two public steps are done, or recorded as
declined.

<a id="release-015"></a>

### RELEASE-015 — Test-media archive update: deater's demos (pom2_media_20261119)

**State:** Done 2026-11-19; `tools/test_media.sha256` holds the hashes. Each disk carries Apple's DOS 3.3, so it stays in the archive and never enters the repository.

<a id="release-017"></a>

### RELEASE-017 — Document launching POM2 from a desktop frontend

**Priority:** 🟢 · **State:** Verify after the release.

The research of 2026-11-18 proposed an ES-DE or LaunchBox recipe using the
existing `--kiosk` and `--preset` options. Try one frontend with an
installed package and a disk image whose path contains spaces.

**Acceptance criterion:** The chosen preset boots the disk and exiting
returns control to the frontend. Document the tested OS, command quoting
and exit key in the user guide.

<a id="release-018"></a>

### RELEASE-018 — The AppImage catalogue's tips: updates, AppStream, glibc

**Priority:** 🟢 · **State:** Open, after the release.

POM2 is in the AppImage catalogue since 2026-09-29
([appimage.github.io/POM2](https://appimage.github.io/POM2/), added by
probonopd in AppImage/appimage.github.io#7287; the entry points at the
GitHub repository, so new releases need no PR). The catalogue page lists
what would make the entry better. Against `packaging/linux/build_appimage.sh`
and `release.yml` on 2026-12-09:

- [ ] **Update information + `.zsync`** (AppImageUpdate): `appimagetool` is
      called with no `-u`, and no `.zsync` is published. One update string
      per published AppImage (x86_64, aarch64, raspberry-aarch64,
      pi400-aarch64), e.g. `gh-releases-zsync|habib256|pom2|latest|POM2-*-x86_64.AppImage.zsync`
      — the file names must keep a stable pattern for it to match — and the
      four `.zsync` files uploaded beside the AppImages.
- [ ] **AppStream metainfo** in `usr/share/metainfo/` (none today): the
      catalogue then shows POM2's own description and a chosen screenshot
      instead of the one its automated test took. Validate it with
      `appstreamcli validate`; a `packaging/` file listed in
      `packaging/bundle.manifest`.
- [ ] **glibc**: decide, do not drift. Today the x86_64 AppImage is built in
      a pinned bionic container so its floor is glibc 2.27 (measured, and the
      verify step asserts it). The catalogue suggests bundling the C library
      and its loader, or a static runtime: worth it only if a user reports a
      distribution the 2.27 floor does not reach.
- [ ] **Donation link** in the AppStream data: an owner decision, not a
      default (a paid side activity needs the employer's approval).

**Acceptance criterion:** an AppImage from the release updates itself with
AppImageUpdate, and the catalogue page shows the metainfo's description and
screenshot.

## Candidate release checklist

Checks previously completed on a September build are not current candidate
sign-off. Re-run them and attach evidence; checking these boxes never rewrites
the historical completions.

### Legal — all must be YES before tagging

- [ ] No commercial disk images in the work tree AND none
      reachable in git history, or the history risk accepted in writing
- [ ] The web demo boots a disk that exists and is freely licensed; its name and
      licence are recorded in THIRD-PARTY.md
- [ ] The bundled-firmware decision (2026-10-29: none in a desktop package, the
      //c + //e base in the browser's; docs/distribution.md) still holds, and README + RomStatus_ImGui +
      MainWindow_Welcome + packaging/roms_README.txt all agree with the candidate payload
- [ ] THIRD-PARTY.md exists (MAME, AppleWin, Dear ImGui, GLFW, DejaVu,
      Font Awesome, the three pic/ photos — RELEASE-002)
- [ ] fonts/ ships its two license files

### Version

- [ ] CMakeLists.txt `project(... VERSION x.y.z ...)` bumped
- [ ] docs/releases/v<x.y.z>.md (or v<x.y>.md) written, opening with two
      short paragraphs for a stranger, then the first-launch warning copied
      from the previous notes
- [ ] All [version locations](../distribution.md#version-string-locations) and vcpkg.json agree with the
      release; tools/check_version_strings.sh passes (it also checks README's
      "What's new" link)

### archive.org media — NOT a per-release chore; CI says when

An upload is needed when, and only when, the **manifest or the ROM catalogue gains an
entry the published zip does not have**. For the test media the machine detects it:

- Every CI build/test job runs `tools/fetch_test_media.py --strict`
  (`.github/actions/fetch-test-media`), which checks every manifest entry
  against the downloaded zip and fails the job with
  `<file>: missing from the archive`. A needed upload is therefore a RED CI
  run on the commit that added the file, not something to remember at tag
  time.
- The Actions cache is keyed on the hash of `tools/test_media.sha256`, so a
  manifest that did not change is not even re-fetched: archive.org is
  contacted once per manifest change, not once per job or once per release.
- Everything is SHA-256 gated in `fetch_test_media.py` and `RomFetch.h`, so a
  substituted or corrupted file cannot be used silently either.

So the release check for the TEST-MEDIA item is just: **is CI green?**

The ROM archive (`pom2_firm.zip`) is read by no CI job. After adding a
`RomFetch.cpp` entry, check the item's member list:
`https://archive.org/download/pom2_firm_202612/pom2_firm.zip/` lists it
without downloading the zip. Every catalogue destination must be there as
`roms/<name>` (all 61 were on 2026-12-23).

The guest-peripheral tests take their scenario disks and card firmware
from a second list, `tools/peripheral_test_media.json`, fetched by
`tools/fetch_peripheral_test_media.py` from each file's own host
(mirrors.apple2.org.za, archive.org's wozaday items, GitHub), hash-pinned.
A host that goes dark turns CI red the same way.

What *does* need a human, and only then:

- [ ] A commit that adds a dump to `RomCatalog.h` → add it to `pom2_firm.zip`
      (`kPom2RomArchiveUrl`, DEV.md). RetroBIOS has no copy of most card ROMs.
- [ ] A commit that adds a disk or dump to `tools/test_media.sha256` → add it
      to `pom2_media.zip`. A test that SKIPs in CI because its medium is
      missing verifies nothing.

**The standing risk is the item going DARK, not the upload cadence.** Both
first-generation items (`pom2_roms_202610`, `pom2_testmedia_20261029`) were
darkened without notice on 2026-10-31 and took CI down with them; no takedown
e-mail is ever sent, so the failure arrives as a red build. `pom2_media.zip`
cannot simply move into the repo or into GitHub Releases, because POM2
deliberately distributes no copyrighted firmware or third-party disk
(CLAUDE.md, 2026-10-29) and Releases are POM2's own channel — archive.org is
the arm's-length host, which is the whole point of using it.

- [ ] **Mitigation worth having: a second URL.** `fetch_test_media.py` takes
      one `--url` / `$POM2_TEST_MEDIA_URL`. A *list*, tried in order, would
      mean one dark item cannot stop the build — and the SHA-256 gate makes a
      mirror safe by construction. Needs a second host to point at.

### Build repeatability

- [ ] Release rehearsal green within the last 7 days (attach a current run URL)
- [ ] emsdk pinned; debian:bookworm pinned by digest; actions/* pinned by SHA (tools/check_workflow_pins.sh)
- [ ] `packaging/stage_data.sh --verify` green on the extracted DMG, ZIP, AppImages, tarball and
      .deb in the candidate's release jobs (`release.yml` runs it on each)
- [ ] ghcr.io/habib256/pom2-bionic-builder (pom2's own mirror) pulled by the rehearsal
- [ ] ./build_dist.sh (.deb + tarball) builds on the release candidate
- [ ] packaging/stage_data.sh --self-test passes

### Platform truth

- [ ] Windows: core ctest subset green under MSVC, OR README says
      "build-verified only"
- [ ] libslirp/Uthernet I: README's per-platform claim matches each package
- [ ] Raspberry Pi packages launched on real hardware, or the limitation recorded (G6)
- [ ] The README's stated limits reconciled against this file

### First run

- [ ] Fresh profile + empty roms/ on each platform: Welcome opens, no crash
- [ ] A roms/ holding only apple2p.rom resolves to a working ][+
- [ ] Every internal README anchor resolves
- [ ] The live demo serves the candidate build

### Tag

- [ ] 7 packages + SHA256SUMS.txt attached; body is the hand-written docs/releases notes, not generated ones
- [ ] Download one package per platform and launch it
