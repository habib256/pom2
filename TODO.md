# POM2 — TODO

Action queue reconciled **2026-11-23**, re-ordered **2026-12-05** around
stabilisation (§ 0; the leftovers of the 2026-12-04
[bug hunts](docs/audits/bug-hunt-2026-12-04.md) added since), after the three-way round against MAME
and AppleWin ([protected WOZ](docs/audits/protected-woz-three-way-2026-11-23.md))
and the [ROM gap audit](docs/audits/rom-gaps-vs-mame-2026-11-23.md). Current
release: **v1.3.2**. The index covers active domain entries, release items
and frozen entries. Each task's acceptance criterion
and evidence live in its domain entry, not here. The Apple IIgs is not
POM2's: it is the separate **pom2gs** program
([scope](docs/decisions/project-scope.md#out-of-scope)).

The [scope ruling](docs/decisions/project-scope.md#the-scope-ruling) still
applies: core correctness is proactive; supported devices are fixed on report;
no new card without a named piece of software or an explicit request.
How a task moves and what must not be scheduled again:
[docs/backlog/README.md](docs/backlog/README.md). Ideas that are not tasks:
[docs/backlog/possibilities.md](docs/backlog/possibilities.md).

## 0. Chosen direction — stabilise POM2

**Owner, 2026-12-05: the work is on stabilising what exists, not on adding
to it.** The next release is not before mid-December; commits go on as they
come. Until that release:

- **Nothing new is started** — no card, no pipeline, no tool — except what
  a user asks for by name (an issue, a report, GROUiK's requests, which the
  next release was promised to take when they are not too complex).
- **A defect found is fixed with its test**, and its comment and doc in the
  same change; a claim about hardware keeps its grade.
- **`main` stays green**: a red CI job is the next task, whatever else is
  open.

In this order:

| Order | What | Closed when |
|---|---|---|
| 1 | **CI green on every job** — met on 2026-12-09: CI run 48291793851 on `e394f315` (main) passed every job, including Line coverage (floor), the Windows and macOS suites and both sanitizer jobs. The instrumented `debugger` test hit its 120 s limit in the shared suite on 2026-12-05 and passed in 67 s by itself on the same runner. The Step Back case now starts just past a saved frame and checks the full machine state at the boundary. Local macOS Debug coverage went from 87 s to 6.8–7.5 s across three runs. | Confirm the full GitHub Actions run on `main`, including the Linux coverage suite with the 120 s limit. |
| 2 | **The owner's eyes on what 2026-12-05 changed**, in the real window: CRT Settings (new layout, the window back in its place in a kept layout), AppleWin TV text in 80 columns (now soft), the MIXED text choice in an NTSC (MAME) mode, the VidHD settings. Everything there was judged on offscreen stills only. | Each looked at once; what is wrong filed or fixed. |
| 3 | **Done 2026-12-05** (`147144af`, issue #28 closed the same day). **Defects already known in shipped features.** The Paint editor's Text tool (issue #28's review, 2026-12-05): keys falling through to the tool shortcuts, Ctrl+Z after a stamp, strokes lost in an HGR colour, the font folder shared with pictures, the caret after a page change, GR pages. With them the usability asked for: recent fonts, a search of the system fonts, dropping a font. | Fixed with `paint_font` cases and probe steps; the issue answered and closed. |
| 4 | **The "Correctness and internals" list of § 1**, in its order. | Each entry's own gate. |
| 5 | **The full suite, the guards and the sanitizers before the release**: the whole ctest run, every `tools/check_*.sh`, the nightly ASan/UBSan + TSan job read, `tools/coverage.sh` with the linked-sources list refreshed. | All green on the release candidate. |
| 6 | **Done 2026-12-10: v1.3.2 released** at the owner's word (tags `v1.3.2` + `libretro-v1.3.2` on `7b8f5060`, notes cut to the warning, profiles + F4, ADTPro Server and Display). Left from the gate: each package launched once on its platform (§ 3 "Another platform"). The colour-burst work is not announced. | Packages launched once each. |

**CI follow-up (2026-12-07).** Linux coverage passed on `9ec4e1d5`.
The Windows portable suite reported a `vidhd_card` segfault and an
intermittent `atomic_file_replace` failure with two concurrent writers.
The VidHD test now allocates its machine and display fixtures on the heap.
With MinGW stack slot reuse disabled, its `main` frame drops from 4,650,928
to 16,832 bytes. Windows atomic replacements now serialize publication
within a POM2 process. The concurrent-writer test reports the OS error on
failure. The [Windows MSVC job](https://github.com/habib256/pom2/actions/runs/47861421827/job/146776233001)
on `20de8e89` passed all 30 portable tests, including both regressions.

**Left open by the 2026-12-08 bug hunt**
([write-up](docs/audits/archives-ai-server-cards-sound-bug-hunt-2026-12-08.md)):
the Echo / Phasor / Sound II session records carry the SSI263's audio-thread
cursor (host-sample state; fix = a session form with a fallback for old
records, as the Echo+ TMS5220 has); the MEA8000 snapshot validator accepts
an unreachable filter state; the TNFS cache key is a 64-bit FNV-1a (moving to
SHA-256 needs an owner decision on the existing cached copies).

**GROUiK's requests (2026-12-05):**

- [UI-027](docs/backlog/ui-debugger.md#ui-027) — Implemented on 2026-12-07
  (`c0be43c5`): Machine → Save configuration profile as… / Open configuration
  profile…, and `--config-profile NAME` at launch.
- [UI-028](docs/backlog/ui-debugger.md#ui-028) — Implemented on 2026-12-07.
  F4 toggles between normal speed and the last non-normal speed.

**Set aside until after that release** — chosen earlier, still wanted, not
now:

**Silicon parity: POM2 runs everything the iron runs** (owner, 2026-11-23).
On 37 protected disks POM2 now boots every title MAME and AppleWin boot. It is
the only one of the three that boots both The Newsroom and the FLUX images,
and Lady Tut on a ][. One at a time, each closed by its own acceptance test:

| Order | Task | What closes it |
|---|---|---|
| 1 | [AUDIO-015](docs/backlog/audio.md#audio-015) — Votrax SC-01A | A Mockingboard Sound/Speech I title speaks and its A/R handshake advances. |
| 2 | [VALIDATION-007](docs/backlog/validation.md#validation-007) — wide three-way corpus | ≥ 200 titles on ][+, //e, //c and PAL with a pass count per emulator; each POM2-only failure filed. |

Done on 2026-11-24: Glutton, the one protected title POM2 alone failed,
boots since the platter's speed drifts (STORAGE-018's first half; the
true-clock half is frozen again until a title needs it).

The developer-tooling track chosen on 2026-11-18 comes next:
[UI-015](docs/backlog/ui-debugger.md#ui-015) MCP + debugger verbs, then
[UI-018](docs/backlog/ui-debugger.md#ui-018) DAP for VS Code (needs UI-015).
Then [UI-016](docs/backlog/ui-debugger.md#ui-016) expression conditions,
access counters and code-data log. [UI-019](docs/backlog/ui-debugger.md#ui-019)
shipped on 2026-11-27 with Step Back and Run Back.

Done and kept here as the record of the previous direction:
[UI-022](docs/backlog/ui-debugger.md#ui-022), the memory heatmap (owner,
2026-11-27; GROUiK's request, fenarinarsa's tool from French Touch's
AppleWin fork), landed 2026-11-28. Left: the map across the rewind history.

## 1. Doable alone, now

**Stabilisation first** (§ 0): the list below is the standing queue of
correctness and internals work. The feature lists that follow it are open
again after the release.

**Correctness and internals** — recommended order (durability and testable
correctness before cleanup):

| Order | Task | Concrete next action / completion gate |
|---|---|---|
| 1 | [AUDIO-003](docs/backlog/audio.md#audio-003) | Re-record isolated AY and speaker streams through one output mapping; compare with the 0.30 stereo setting. |
| 2 | [ARCH-003](docs/backlog/architecture-tooling.md#arch-003), [ARCH-009](docs/backlog/architecture-tooling.md#arch-009) | Extend the existing replug/ImGui harness to another card panel and screenshot/`demodMutex`; collect Linux TSan evidence. No second concurrency framework. |
| 3 | [ARCH-016](docs/backlog/architecture-tooling.md#arch-016) | Typed references for ctest names/card keys before extending the documentation guard. |
| 4 | [ARCH-010](docs/backlog/architecture-tooling.md#arch-010) | Env vars are in `--help` (2026-11-19); next: design one precedence chain. |
| 5 | [ARCH-004](docs/backlog/architecture-tooling.md#arch-004) | Split the remaining Apple2Display responsibility and lower slack ceilings (`Apple2Display.cpp`, `DiskIICard.cpp`, `ProDOSVolume.cpp` and `W5100Device.cpp` are under theirs; `Memory.cpp` sits exactly at its ceiling, and `HgrPaintEditor.cpp` left the budget file on 2026-11-28). |

The non-stock `--speed` clock-domain residue (SSI263, hybrid speech/PCM,
serial timing — [2026-11-09 follow-up](docs/audits/core-bug-hunt-2026-11-09.md))
was addressed on 2026-11-30 by the host-pacing law (DEV § Clock & threading;
CHANGELOG 2026-11-30); reproduce at normal/x2/x4 before closing it. The
whole machine is under the law since (`pacing_invisible`): the ImageWriter's
mechanism, the keyboard's auto-repeat, VSDrive and the cassette deck too. A
card that `pacing_invisible` names is a leak left: fix it at its root, never
by an allow-list (the outside-world exceptions are named in the test).

**Gated on a measurement or on other work:**

| Task | Gate and next action |
|---|---|
| [CPU-001](docs/backlog/cpu-memory.md#cpu-001) | Optional cycle-stepped core: design only. Harte's per-cycle bus data is the ready oracle; establish a concrete DIX differential first. |
| [MEMORY-002](docs/backlog/cpu-memory.md#memory-002) | Profile the ROM-condition share; proceed only with ≥10 % share and ≥3 % repeatable gain. |
| [AUDIO-006](docs/backlog/audio.md#audio-006) | After ARCH-003, measure actual mutex wait before changing the audio handoff. |
| [ARCH-013](docs/backlog/architecture-tooling.md#arch-013), [ARCH-012](docs/backlog/architecture-tooling.md#arch-012) | Only alongside related work: M6502 comment cleanup with unchanged goldens; namespace migration one directory at a time. |

**After the release — reach and users**, each small, independent:


| Task | Concrete next action |
|---|---|
| [AUDIO-009](docs/backlog/audio.md#audio-009) | Passport MIDI is implemented: run Ultima V with the card in slot 2 and record a song; then run the WinMM and ALSA backends (both compile in CI). The WinMM SysEx fix of 2026-12-04 compiles under MinGW and has **never run**: a Windows machine, one SysEx longer than a buffer. |
| [RELEASE-013](docs/backlog/release.md#release-013) | Personal Homebrew tap, AUR `pom2-bin`, Scoop and winget manifests. |
| [RELEASE-018](docs/backlog/release.md#release-018) | The AppImage catalogue's tips (POM2 is listed since 2026-09-29): update information + `.zsync` for AppImageUpdate, an AppStream metainfo with a chosen screenshot; the glibc floor (2.27, bionic) and a donation link are decisions, not defaults. |
| [STORAGE-017](docs/backlog/storage.md#storage-017) | Left: A2R 3 checked on a real capture (A2R 2/3, ShrinkIt, DiskCopy and multi-disk archives shipped 2026-11-24). |
| [UI-020](docs/backlog/ui-debugger.md#ui-020) | Speak what changes on screen, from the existing screen-text decoder. |
| [UI-023](docs/backlog/ui-debugger.md#ui-023) | Partly built as Tools ▸ Disk Inspector (head, platter, read/write trail, 3.5" sectors, block maps); left: a 5.25" disk's address/data fields and sectors as they are read. |
| [UI-029](docs/backlog/ui-debugger.md#ui-029) | Study A2FileCMD's file viewers and extend **Disk contents** with Apple II previews, PT3 playback, and host-readable export for formats such as Extasie. |
| [UI-030](docs/backlog/ui-debugger.md#ui-030) | Import a host file into the selected disk from **Disk contents**, reusing the DOS 3.3 and ProDOS writers. |
| [UI-009](docs/backlog/ui-debugger.md#ui-009) | Decided 2026-11-25: hover preview from libretro's Apple II thumbnails. First the woz-a-day DAT (libretro-database), then the thumbnail set; a disk with no picture shows nothing (no fallback capture). |
| [CARDS-017](docs/backlog/cards.md#cards-017) | Hayes AT layer on the SSC for ProTERM BBS dialling. |

### Follow-up from the sources research of 2026-12-10

Reports in [`docs/audits/sources-research-2026-12-10/`](docs/audits/sources-research-2026-12-10/); what was applied is in the CHANGELOG
entry of 2026-12-10. Doable alone:

| Item | Concrete next action / completion gate |
|---|---|
| SmartPort: the error for a unit that left the chain | POM2 answers `$11`; the Liron ROM suggests `$28` past the count (`$CCCF`) and `$06` when the exchange fails (`$CD5C`), or a re-boot through `$CDED`. Step through `$CA67` with a silent unit on the real EPROM (`smartport_liron_parity`'s harness), then fix `SmartPortBusDevice` / `SmartPortCard` with a case. ([storage](docs/audits/sources-research-2026-12-10/storage_report.md)) |
| Zip Chip `$C05D` speed table | The manual's Table 3 (pp. 22-23) only read through OCR, and its rows do not add up (19 listed, "twenty"/"eighteen" in the text, a Clk/4 row missing). Fetch the page image, then port it with a test. ([cpucards](docs/audits/sources-research-2026-12-10/cpucards_report.md)) |
| //c Technical Reference Table 5-8 p. 102 | Prints RDIOUDIS / RDDHIRES with the polarity inverse of POM2, MAME and its own Table B-6 p. 318 (OCR). Read the page image; record the erratum or the fix. ([cpucards](docs/audits/sources-research-2026-12-10/cpucards_report.md)) |
| VidHD's PSoC program | `CreatorProgramBytes_dat` in firmware 1.15 holds the slot ROM (the `$Cn05` question) and the bus-packet format (is the reset packet /RESET?). Disassemble it; it settles the VidHD reset below. ([rgbcards](docs/audits/sources-research-2026-12-10/rgbcards_report.md)) |
| VidHD reads of `$C022/$C029/$C02B/$C034/$C035/$C068` and the SHR remap by NEWVIDEO bit 6/7 | Medium-confidence firmware readings, comment only; settled with the packet type bit from the PSoC program. |
| AY-3-8910 die netlist | Simulating `ay_model.v` (lvd2 @ cf8d14db, third-party GPL) would settle the first envelope step after an R13 write for the 8910 — only an input to the owner's decision below, not to the 8913. |
| Pascal area end | TN #25 builds the area down from the volume's end; a check could refuse a malformed area, but may refuse volumes that pass today — try it against the test media first. |

### Follow-up from the recovered research and assets

The 2026-11-18 report and its five research notebooks are local references
in `reports/` and `research_notes/`. Start with the checks below. Keep the
order in § 0 for stabilisation and the release candidate.

| When | Task | Next action and completion gate |
|---|---|---|
| Next audio validation | [AUDIO-014](docs/backlog/audio.md#audio-014) | Reproduce the recovered Digidream A/B from its register trace. Compare the long envelope hold with a real AY-3-8913 capture at a known write cycle. Record the match or discrepancy with the hardware evidence. |
| After the release | [VALIDATION-009](docs/backlog/validation.md#validation-009) | Check the candidate Applesauce and izapple2 WOZ fixtures for provenance, permitted use and coverage gaps. Add a case only if it exercises a behaviour the corpus lacks. |
| After the release | [RELEASE-017](docs/backlog/release.md#release-017) | Test one ES-DE or LaunchBox launch and exit with an installed POM2 and a disk path containing spaces. Document the working command. |
| After the release, owner decision | [UI-025](docs/backlog/ui-debugger.md#ui-025) | Pick an About POM2 image from the recovered comparison and check it in the actual dialog at normal and high DPI. |
| After the release, feasibility check | [UI-026](docs/backlog/ui-debugger.md#ui-026) | Check keyboard access to host controls and whether guest typing still works. Record contrast problems and the smallest change worth making. |

The report's remaining work on debugger automation, screen narration,
raw A2R validation and distribution already has entries in this queue.
See the [completed work record](docs/backlog/README.md#already-done--do-not-schedule-again)
for the corpus additions, cc65 import, trace export, test port and web links.

**A new `pom2_firm` item is due on archive.org** (owner, 2026-11-29), for the
Mockingboard speech chip's ROM: the SSI-263A parameter ROM that `RomCatalog.h`
lists (`Ssi263NativeVoice::kRomPath`, 2 KiB) is not in the archive, so no
user can download it and the speech chip's synthesised voice stays out of
reach. Rebuild `pom2_firm.zip` from the current catalogue, upload it as a NEW item, and move
`kPom2RomArchiveUrl` to it in the same commit
([how](docs/backlog/release.md#archiveorg-media--not-a-per-release-chore-ci-says-when)).

**ROMs MAME has and POM2 lacks** ([audit](docs/audits/rom-gaps-vs-mame-2026-11-23.md)), each from
RetroBIOS at the pinned commit; a new catalogue entry also goes into `pom2_firm.zip`:

| Task | Concrete next action |
|---|---|
| [DISPLAY-013](docs/backlog/display.md#display-013) | The nine Videoterm character sets (French among them): catalogue + a setting per socket. |
| [INPUT-008](docs/backlog/input.md#input-008) | The //e and //c encoder ROMs as the test oracle for the key map. |
| [DISPLAY-014](docs/backlog/display.md#display-014) | Serve Apple's 342-0133-A instead of the clone file; settle the `$60-$7F` question. |
| [CARDS-019](docs/backlog/cards.md#cards-019) | Explain why AppleWin's parallel printer PROM differs from MAME's, then run the real one. |

## 2. Waiting for the owner

**Uploads and authorisations:**

| Task | What is needed |
|---|---|
| [RELEASE-012](docs/backlog/release.md#release-012) | POM2's own archives serve the corrected `apple2p.rom` since 2026-11-19; only the RetroBIOS report remains, deferred by the owner. |
| [RELEASE-016](docs/backlog/release.md#release-016) | libretro buildbot PR and RetroAchievements hardcore request (public steps); the shader presets are done. |

**Decisions:**

| Task | Decision / recommended treatment |
|---|---|
| [RELEASE-011](docs/backlog/release.md#release-011) | Windows signing: **SignPath Foundation** (free for open source) is the recommended route. macOS notarisation stays deferred. |
| [RELEASE-014](docs/backlog/release.md#release-014) | Whether POM2 offers third-party disks (Total Replay) by download at all. |
| [STORAGE-002](docs/backlog/storage.md#storage-002) | Whether a slot+bay `/media` API is needed (fold into UI-015's verbs if so). Secondary-bay boot refusal is a safeguard, not a bug. |
| [ARCH-011](docs/backlog/architecture-tooling.md#arch-011) | Close Apply's lock as intentional unless ARCH-003 finds a concrete problem. |
| [NETWORK-001](docs/backlog/network.md#network-001), [NETWORK-007](docs/backlog/network.md#network-007) | Name a use case for native FujiNet phases 2–4 or //c support, or freeze them. |
| [NETWORK-014](docs/backlog/network.md#network-014) | FujiNet peer's MODEM and `N:` dial from the host: keep the setting's fence as final, or require a token on the relay. |
| [STORAGE-019](docs/backlog/storage.md#storage-019) | ADTPro's own client was implemented for whole disks and the bootstrap (2026-12-03/09, `src/adtpro/`): confirm it as the choice, or still ask for an A2FILECMD transfer mode. |
| [VALIDATION-008](docs/backlog/validation.md#validation-008) | Confirm or move the ×16 sound ceiling (`kHostPacingSoundCeiling`, a judgement). |
| [ARCH-004](docs/backlog/architecture-tooling.md#arch-004) | `DiskImage.cpp`'s ceiling can come down after the hunts; the budget file is the owner's to edit. |
| [NETWORK-004](docs/backlog/network.md#network-004) | Name a live delayed TNFS peer, or close the extra validation under the Supported rule. |
| [RELEASE-010](docs/backlog/release.md#release-010) | A pre-push check and GL-call guard beyond the existing CI guards — implement one concrete guard or close. |
| AY envelope (sources 2026-12-10) | The 8910 die makes envelope period 0 act as 1 and resets the envelope counter on any R13 write; POM2 follows MAME (period 0 twice as fast, counter left running). Every card carries 8913s and French Touch's buzz basses depend on it: keep MAME's until a real 8913 is recorded (with [AUDIO-014](docs/backlog/audio.md#audio-014)). ([sound](docs/audits/sources-research-2026-12-10/sound_report.md)) |
| ImageWriter II quality byte | ROM [C] + TR Table A-2 [B]: the Print Quality button and `ESC a/m/M` share one byte, the lights follow the escapes, `ESC c` sets draft. POM2 keeps them apart. (`ESC c` moving no paper stays decided.) ([printers](docs/audits/sources-research-2026-12-10/printers_report.md)) |
| ImageWriter II self-test | Sams [B] + ROM [C]: a ripple, each line one character further, 80 at 10 cpi; POM2 prints 30 lines of 95. |
| ImageWriter II CTRL-X | ROM [C], medium: cancels the line's records and head position, not the settings changed inside it; POM2 restores all. A real printer settles it (`ESC E ABC CAN DEF CR`). |
| ImageWriter II bytes while deselected | ROM [C], medium: may be stored; POM2 refuses them (the buffer itself is now kept, 2026-12-10). |
| VidHD Ctrl-Reset | Firmware 1.15 [C] + Manual 1.2 [B]: reset also restores white-on-black text and a black border, clears `$C02B`'s language, and is ignored while paused; the `onReset` change is written out in [`rgbcards_applied.md`](docs/audits/sources-research-2026-12-10/rgbcards_applied.md) — apply, or wait for a real card (`POKE 49186,214`, Ctrl-Reset). |
| VidHD `$C021` and the panel | On the card one field: a program writing `$C021 = 0` cancels the panel's "Hi-Res and DHGR". POM2 combines them, panel settings being host preferences (2026-12-05). Keep or follow the card. |
| Zip Chip unlocked writes | Manual p. 24 [B]: while unlocked and running from cache, annunciator/DHGR writes do not act. The //c+ ROM writes them unlocked from its uncached reset path, so "running fast" is the wrong stand-in; needs a cache model or a skip flag from `CpuSocketAccelerator::ioWrite`. |
| Green monochrome | Real P31 is about #3DFF6F with ~32 ms to 0.1 % ([B]); POM2 paints #33FF33 with a long afterglow, a chosen look (comments now say so). Keep, or move toward P31; and the menu's "Green (P31)" label (`CrtPanelPolicy.h:175`). |
| TNFS back-off cap | 5 s in POM2, 3 s in FujiNet's own client ([C]). Align or keep. |
| FujiNet unit 0 parameter count | The Liron checks it ($04) before `$11`; not copied, it could refuse fujinet-lib's 4-parameter network STATUS. Read fujinet-lib's `sp_init` / `sp_find_device`, then decide. |
| DAN ][ queued reply | The real card's ATmega cannot queue a second reply ([C]); POM2 queues it. A safe stand-in; changing it changes what a guest sees. |
| TransWarp `$C074 = 3` | Manual v1.1 (OCR): off until a cold boot; POM2 (like MAME) turns it back on at any reset. Follow the manual, or wait for a card. |

Set aside by the owner and not proposed as next steps:
[RELEASE-001](docs/backlog/release.md#release-001) (history distribution),
[RELEASE-002](docs/backlog/release.md#release-002) (photograph terms).

## 3. Waiting for a machine or a real measurement

### Another platform

Release obligations: rerun the candidate checklist for each real release.

| Task | What remains |
|---|---|
| [UI-010](docs/backlog/ui-debugger.md#ui-010) | Open 5.25", 3.5" and HDV images from installed packages on macOS/Windows/Linux without stealing other defaults; confirm the Windows registry test ran in CI. |
| [UI-002](docs/backlog/ui-debugger.md#ui-002) | Interactive open/save/cancel on each desktop, manual-entry fallback, overwrite checks. |
| [NETWORK-009](docs/backlog/network.md#network-009) | Uthernet I over the built-in NAT on a Windows build. |
| [RELEASE-008](docs/backlog/release.md#release-008) | Launch the ARM/Pi packages on target hardware, or document the limitation. |
| [RELEASE-009](docs/backlog/release.md#release-009) | Execute the Intel macOS slice (boot/render smoke), or document the limitation. |

### A real Apple II, card or recording

| Task | Missing evidence |
|---|---|
| [STORAGE-019](docs/backlog/storage.md#storage-019) | The ADT / VSDrive server on a real //e or //c: the checklist of `docs/adt_server_plan.md` § 4. Only a pseudo-terminal so far. |
| [NETWORK-014](docs/backlog/network.md#network-014) | FujiNet against a real peer: a TNFS mount, the MODEM unit, the USB serial transport with a real device. |
| [VALIDATION-008](docs/backlog/validation.md#validation-008) | Half-track write width, the //c drive with no disk, the motor-off write-protect latch, ALTCHAR in HBL; SoftCard DIP switches and the ALS PROM U26 (a dump). |
| [VALIDATION-001](docs/backlog/validation.md#validation-001) | Real //c head movement for PH1→PH3 gaps of 4…512 cycles during motor coast. |
| [VALIDATION-003](docs/backlog/validation.md#validation-003) | Gameplay-level protected checks against hardware (Captain, Prince, Bandits, Phantasie, Prisoner 2, Mr. Do, Lady Tut, Cyclod boot/entry exist). |
| [VALIDATION-004](docs/backlog/validation.md#validation-004) | DOS 3.1/3.1.1 on a ][+ with 13-sector PROMs, or an independent setup. |
| [MEMORY-003](docs/backlog/cpu-memory.md#memory-003) | Real Language Card power-on bank with distinct bytes in both banks. |
| [DISPLAY-001](docs/backlog/display.md#display-001) | Real VidHD SHR 320/640/fill and `$C022`/`$C034` captures (Total Replay 6.x's SHR art makes it more pressing); the owner questions of DEV § VidHD. |
| [DISPLAY-011](docs/backlog/display.md#display-011) | Eve Leonard, for a third Eve frame. |
| [DISPLAY-016](docs/backlog/display.md#display-016) | The VidHD's text firmware protocol: the code at `$CnC0`, or a bus capture of `PR#3` / `ESC 1` on a real card; then 80×45 / 120×67 / 240×135. |
| [DISPLAY-015](docs/backlog/display.md#display-015) | Colour-burst constants: a scope on CLRGATE', PAL monitor photos of 2/3-state and isolated burst-less lines; **the colour's return measured on other monitor models** (one model so far — a monitor setting waits for two or three). |
| [AUDIO-011](docs/backlog/audio.md#audio-011) | Real SSI263 inflection/rate/articulation/level recordings. |
| [AUDIO-012](docs/backlog/audio.md#audio-012) | Electrical capture across the //e speaker before any physical model. |
| [AUDIO-014](docs/backlog/audio.md#audio-014) | The AY-3-8913 voicing shipped 2026-11-29 on a grade-F comparator: a scope on one 8913 channel, tone and envelope period lowered below the running count at a known cycle. Also settles the envelope decision of § 2 (period 0, the R13 write). |
| Sources 2026-12-10: printers | ImageWriter II: lines printed after SELECT, the dot against the 1/6-inch line, the CR on the wire after `ESC ?`, the hex-dump separator, a self-test photo; the //c port-2 DSR strobe length; the printer-sound spectrum (the bundled recordings may settle it). ([printers](docs/audits/sources-research-2026-12-10/printers_report.md)) |
| Sources 2026-12-10: storage | Sony /READY spin-up and step-settle times, the speed-zone settle time (≤ 152 ms bound); a plain //c's IWM reset wiring (pin 23); a Disk II controller reading the floating write-protect line, drive off; the Liron's `JMP $FABA` on an original ][; UniDisks' numbers across Ctrl-Reset; the volume header access byte from Apple's formatter. ([storage](docs/audits/sources-research-2026-12-10/storage_report.md)) |
| Sources 2026-12-10: video | The UltraTerm's exact line-drawing code set (U27/U28/U34) and address mirroring; whether a write latches the Videoterm/UltraTerm memory page; a TMS9918 sprite pair overlapping only in the border; 7M LORES on a //c; the PAL //e's LS175 and Q9 levels. ([video](docs/audits/sources-research-2026-12-10/video_report.md)) |
| Sources 2026-12-10: CPU and cards | The CCS 7710's /DCD and /CTS with nothing on the DB-25 (manual + SN75154 suggest high, which blocks TDRE); whether the //c IOU sets IOUDIS by itself; power-on RAM and card DRAM; an absent RamWorks bank's read; the `$C800` release of the ThunderClock+, Slinky, Workstation Card and UltraTerm; the TransWarp's 65C02 vendor; the Euro ][+'s AN2 to the character ROM. ([cpucards](docs/audits/sources-research-2026-12-10/cpucards_report.md)) |
| Sources 2026-12-10: network | CS8900A LineST 10BT/AUI bits with the cable out, the IA across a reset; W5100 partial over-allocation, LISTEN on a socket not in INIT, `Sn_RX_RSR` after a timeout, a pulled cable under an idle socket. ([network](docs/audits/sources-research-2026-12-10/network_report.md)) |
| Sources 2026-12-10: sound | Early Mockingboards with no AY reset wiring (CALL-A.P.P.L.E. 12/1983, cited second-hand) — POM2 resets the AYs on every variant; 6522 PB7 at T1 latch 0; the Cricket/Echo reset wiring; SN76489 divider 0. ([sound](docs/audits/sources-research-2026-12-10/sound_report.md)) |
| Sources 2026-12-10: cassette and ADTPro | The Apple's TAPE IN hysteresis and band (an Applefritter thread reports scope readings, machine unconfirmed: kept [F]); the first edges after silence on a real line with the 400-cycle leader. ([adtcassette](docs/audits/sources-research-2026-12-10/adtcassette_report.md)) |

## 4. Waiting for a report or a named need

| Task | Reopen condition |
|---|---|
| [NETWORK-005](docs/backlog/network.md#network-005) | A reported delayed FujiNet need → an atomic in-flight indicator outside the machine lock. |
| [NETWORK-010](docs/backlog/network.md#network-010) | A named need for LAN inbound mapping. |
| [DISPLAY-010](docs/backlog/display.md#display-010) | F6 luminance-neutral row dim, on report. |
| [ARCH-008](docs/backlog/architecture-tooling.md#arch-008) | Paint editor test seam, on a concrete report. |
| [DISPLAY-018](docs/backlog/display.md#display-018) | VidHD SHR raster effects (an aux video log armed only under SHR), on a named raster program; the `$C02B` language-font stand-in and the Video Modes' rules, on a request or an HDMI capture. |

## 5. Frozen — no implementation scheduled

All **31** formal frozen entries. Each needs its domain's reopening condition
(named software or an explicit request), not an attractive estimate.

| Domain | Frozen entries |
|---|---|
| Storage | [STORAGE-005](docs/backlog/storage.md#storage-005) multi-partition; [STORAGE-007](docs/backlog/storage.md#storage-007) half-track NIB; [STORAGE-008](docs/backlog/storage.md#storage-008) Floppy Emu modes; [STORAGE-010](docs/backlog/storage.md#storage-010) NIB revolution; [STORAGE-018](docs/backlog/storage.md#storage-018) bit tracks on the true LSS clock (the speed drift shipped). |
| Audio/cassette | [AUDIO-004](docs/backlog/audio.md#audio-004) resampling; [AUDIO-005](docs/backlog/audio.md#audio-005) analog stage; [AUDIO-008](docs/backlog/audio.md#audio-008) DAC; [AUDIO-016](docs/backlog/audio.md#audio-016) Vista Music Machine 9 (`COMPOSE` and `PLAY`); [CASSETTE-001](docs/backlog/cassette.md#cassette-001) enriched playback. |
| Display | [DISPLAY-003](docs/backlog/display.md#display-003) analog composite; [DISPLAY-008](docs/backlog/display.md#display-008) smooth interpolation; [DISPLAY-012](docs/backlog/display.md#display-012) 80-column colour phase; [DISPLAY-017](docs/backlog/display.md#display-017) VidHD on a ][ / ][+. |
| Cards | [CARDS-002](docs/backlog/cards.md#cards-002) Workstation/LocalTalk; [CARDS-006](docs/backlog/cards.md#cards-006) SCSI (MAME reference since 2026-08, no named software); [CARDS-007](docs/backlog/cards.md#cards-007) VGA; [CARDS-008](docs/backlog/cards.md#cards-008) UDC; [CARDS-010](docs/backlog/cards.md#cards-010) IWM-level controller; [CARDS-018](docs/backlog/cards.md#cards-018) SuperSprite (disks + manual found 2026-11-19; frozen on value, the overlay is display work). |
| Interface | [UI-004](docs/backlog/ui-debugger.md#ui-004) tutorials; [UI-005](docs/backlog/ui-debugger.md#ui-005) voxel polish; [UI-006](docs/backlog/ui-debugger.md#ui-006) layout refresh; [UI-008](docs/backlog/ui-debugger.md#ui-008) virtual joystick. |
| Network/browser | [NETWORK-008](docs/backlog/network.md#network-008) in-process FujiNet; [NETWORK-012](docs/backlog/network.md#network-012) browser Ethernet; [WASM-002](docs/backlog/wasm.md#wasm-002) mobile touch; [WASM-003](docs/backlog/wasm.md#wasm-003) AudioWorklet. |
| Architecture/projects | [ARCH-007](docs/backlog/architecture-tooling.md#arch-007) Z80 cleanup; [PARKED-001](docs/backlog/parked.md#parked-001) further card ports (PC Transporter has a MAME reference since 2026-09, no named software); [PARKED-003](docs/backlog/parked.md#parked-003) bare-metal Raspberry Pi. |

<a id="backlog"></a>

## Backlog by domain

| Domain | Details |
|---|---|
| CPU and memory | [cpu-memory.md](docs/backlog/cpu-memory.md) |
| Display | [display.md](docs/backlog/display.md) |
| Audio | [audio.md](docs/backlog/audio.md) |
| Storage | [storage.md](docs/backlog/storage.md) |
| Slot cards and peripherals | [cards.md](docs/backlog/cards.md) |
| Cassette | [cassette.md](docs/backlog/cassette.md) |
| Network and FujiNet | [network.md](docs/backlog/network.md) |
| Input | [input.md](docs/backlog/input.md) |
| UI and debugger | [ui-debugger.md](docs/backlog/ui-debugger.md) |
| WebAssembly | [wasm.md](docs/backlog/wasm.md) |
| Architecture and tooling | [architecture-tooling.md](docs/backlog/architecture-tooling.md) |
| Integration validation | [validation.md](docs/backlog/validation.md) |
| Release and distribution | [release.md](docs/backlog/release.md) |
| Parked projects | [parked.md](docs/backlog/parked.md) |
| How the backlog works · already done · evidence | [README.md](docs/backlog/README.md) |
| Possibilities (not tasks) | [possibilities.md](docs/backlog/possibilities.md) |
