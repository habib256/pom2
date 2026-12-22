# POM2 — TODO

Active queue reconciled **2026-12-11**. Current release **v1.3.3**. Development version **v1.3.4**.
The [CHANGELOG](CHANGELOG.md) records completed work, including peripheral changes on main since that tag. Domain entries hold the acceptance criteria. Apple IIgs work belongs to [pom2gs](docs/decisions/project-scope.md#out-of-scope).

The [scope ruling](docs/decisions/project-scope.md#the-scope-ruling) still
applies: core correctness is proactive; supported devices are fixed on report;
no new card without a named piece of software or an explicit request.
How a task moves and what must not be scheduled again:
[docs/backlog/README.md](docs/backlog/README.md). Ideas that are not tasks:
[docs/backlog/possibilities.md](docs/backlog/possibilities.md).

## 0. Chosen direction — stabilise POM2

Stabilise existing features first. Fix a reproduced defect with its regression and record the hardware evidence grade. The owner’s exception for a named request still applies.

| Order | Next action | Completion gate |
|---|---|---|
| 1 | Verify full Linux, Windows, macOS, coverage and sanitizer CI on the source-audit revision. | Record the passing SHA or isolate the next failing job. |
| 2 | Check CRT Settings, 80-column AppleWin TV text, MIXED NTSC text and VidHD settings in the real desktop window. Check switching the SSI-263 voice back to Automatic. | Record the platform and observed result for each interaction. |
| 3 | Launch the v1.3.4 packages on their target platforms (§ 3). | Record boot and render per package, including Intel macOS and ARM/Pi. |
| 4 | Run the correctness queue (§ 1) and the release-candidate checks. | Full ctest, guards, coverage and sanitizer results tied to the candidate revision. |

Desktop check, 2026-12-11, macOS 15.8.3 arm64, local build based on
`356bcce2`, enhanced NTSC //e. CRT Settings opened and identified the
AppleWin TV decoder. A numbered 80-column pattern displayed rows 01–24.
With NTSC (MAME) in MIXED mode, the same bottom four rows showed colour
fringes with `ntsc_mixed_text=coloured` and white text with `crisp`.
In the slot 3 VidHD panel, clearing Wide Borders unchecked the box and
saved `vidhd_wide_borders=false`. Dragging CRT brightness from 0.00 to
+0.37 raised the mean grayscale level of the same text crop from 0.259 to
0.625 (normalized 0–1). The headless `ssi263_voice_picker` test clicks
Formant then Automatic in the mixer's ImGui control, checks the resolved
voice both without a ROM and with a synthetic ROM, and reloads the saved
preference. The desktop check with the ROM
reached Formant; the return to Automatic remains open on that path.

**Post-release feature queue**, after the stabilisation gates above:

**Silicon parity: POM2 runs everything the iron runs** (owner, 2026-11-23).
On 37 protected disks POM2 now boots every title MAME and AppleWin boot. It is
the only one of the three that boots both The Newsroom and the FLUX images,
and Lady Tut on a ][.

[VALIDATION-007](docs/backlog/validation.md#validation-007) measured
[200 titles on four profiles](docs/audits/woz-matrix-2026-12-15.md).
POM2 displayed a screen on 199 at 120 seconds. The one remaining disk
requires its parent program. The survey measures screen presence only.

[AUDIO-015](docs/backlog/audio.md#audio-015) and
[CARDS-017](docs/backlog/cards.md#cards-017) passed the
[vendor media checks](tests/corpus/README.md#vendor-media) with Sweet Micro
Sound/Speech Generator, Berzap! and ProTERM 3.1.

[UI-015](docs/backlog/ui-debugger.md#ui-015) and
[UI-018](docs/backlog/ui-debugger.md#ui-018) share the HTTP debugger.
The [VS Code adapter](tools/vscode-pom2/README.md) passed the VS Code
extension API checks in Cursor and the headless DAP tests.
[UI-016](docs/backlog/ui-debugger.md#ui-016) adds breakpoint expressions,
range watches and a code/data export. [UI-022](docs/backlog/ui-debugger.md#ui-022)
restores counters and access marks while scrubbing recorded Rewind frames.

## Editor and AY proposals — 2026-12-13

- [x] **Paint Editor** — Preview the exact HGR bytes affected by a stroke,
  including neighbours sharing the phase bit. Offer a phase lock and a
  before/after composite preview. Check orange over blue across a byte
  boundary, undo on both pages and paste at all seven horizontal offsets.
- [x] **Sprite Editor** — Store a pivot and collision rectangle per frame,
  align playback and stamping, export assembly offsets and preview sheet
  imports in row or column order. `hgr_sprite_undo` checks both pages,
  clipping, old projects, geometry, PNG decoding and grid slicing.
- [ ] **AY hardware validation** — Compare the corrected Digidream replay
  with a real 8913 recording. Check the first step following a shape
  write, writes close to counter matches and retention at $0E/$0F.
- [x] **AY Inspector** — Select slot, card and chip on Mockingboard and
  Phasor. Show a read-only register grid with last-write cycle, decoded
  A/B/C periods, mixer gates, volume, noise LFSR and envelope phase.
  Add a bounded write timeline with filters, freeze, CSV export and
  optional solo/mute for listening. Take a consistent snapshot at the
  audio boundary. Mark the difference between queued and rendered writes.
  Verify that opening the panel leaves audio, replay and guest state unchanged.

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
| 5 | [ARCH-004](docs/backlog/architecture-tooling.md#arch-004) | Split the remaining Apple2Display responsibility and lower slack ceilings (`Apple2Display.cpp`, `ProDOSVolume.cpp` and `Memory.cpp` are under theirs; `W5100Device.cpp` sits exactly at its ceiling, and `HgrPaintEditor.cpp` left the budget file on 2026-11-28). |
| — | ATA unknown commands | List the ATA commands the CFFA 2.0 firmware issues (it passes the opcode in A through the stack: trace `$C08F,X` writes with `POM2_TRACE_CFFA=1` over a boot, a format and CFFA.UTIL), then answer every other opcode and SET FEATURES subcommand with ABRT, as [B] ATA-2 rev 4c § 7.20 / § 7.29 require. Gate: `cffa_card_smoke` and `ata_block_device` pass. |
| — | LIBRETRO-SSI263-STATE | The SSI263's audio cursor (`playbackOffset_`, `resampleAccum_`) is in every snapshot, and only the recorded voice advances it: a state saved with `ssi263a.bin` present (chip-model voice) and one saved without it differ, so netplay peers need the same `system/pom2` (libretro README § Netplay says so). Dropping the two fields breaks run-ahead and rollbacks (a state is restored every frame and the recorded voice would restart its phoneme each time). The fix: advance the recorded cursor the same way under every voice (Ssi263.cpp fillAudio's three paths), then the bytes no longer depend on the voice. |
| — | Auto-repeat bound to an injected key | A key held that typed nothing (a ][+ Delete, AZERTY's `²`, a dead key) takes the auto-repeat of the next INJECTED character (on-screen keyboard, AI server), which then repeats until that key is released (`Keyboard::queueKey`, `pressCodeValid_`). A fix needs either a new recorded input kind (the `.pom2rec` Key event carries no source) or a time window that races the CPU worker; neither is a minimal change. |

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
| TransWarp: the board's own stalls | [B] AE TransWarp User's Manual v1.1 pp. 2, 7 and Apple Assembly Line 6:6 (March 1986, txbobsc.com/aal/1986/aal8603.html): the card runs from 256 KB of its own RAM; writes to $400-$BFF and $2000-$5FFF go through at 1 MHz, every $C000-$CFFF access costs one 1 MHz cycle, a refresh stall every 16th 1 MHz cycle caps the peak at 53/16 = 3.3125x (measured ~3.3); AAL gives the slot window as "about 1/2 second" against MAME's 20 µs guess. Also: a //e's internal-ROM reads of $C100-$C7FF (INTCXROM, or $C3xx with SLOTC3ROM off) never reach `TranswarpCard::busSnoop` (`Memory.cpp` internal-ROM branches; MAME's `dma_r` sees them). POM2 models none of this (3.5x, 20 µs). Needs a per-access stall hook, and a second source or a real-card measurement for the window. |

**After the release — reach and users**, each small, independent:


| Task | Concrete next action |
|---|---|
| [AUDIO-009](docs/backlog/audio.md#audio-009) | Passport MIDI is implemented: run Ultima V with the card in slot 2 and record a song; then run the WinMM and ALSA backends (both compile in CI). The WinMM SysEx fix of 2026-12-04 compiles under MinGW and has **never run**: a Windows machine, one SysEx longer than a buffer. |
| [RELEASE-013](docs/backlog/release.md#release-013) | Personal Homebrew tap, AUR `pom2-bin`, Scoop and winget manifests. |
| [RELEASE-018](docs/backlog/release.md#release-018) | The AppImage catalogue's tips (POM2 is listed since 2026-09-29): update information + `.zsync` for AppImageUpdate, an AppStream metainfo with a chosen screenshot; the glibc floor (2.27, bionic) and a donation link are decisions, not defaults. |
| [STORAGE-017](docs/backlog/storage.md#storage-017) | Left: A2R 3 checked on a real capture (A2R 2/3, ShrinkIt, DiskCopy and multi-disk archives shipped 2026-11-24). |
| [UI-020](docs/backlog/ui-debugger.md#ui-020) | Speak what changes on screen, from the existing screen-text decoder. |
| [UI-023](docs/backlog/ui-debugger.md#ui-023) | Partly built as Tools ▸ Disk Inspector (head, platter, read/write trail, 3.5" sectors, block maps, a 5.25" disk's fields by format); left: its sectors as they are read. |
| [UI-029](docs/backlog/ui-debugger.md#ui-029) | **Disk contents** navigates, previews, opens archives and nested disks, plays AY tunes and saves previews as PNG / text / CSV; left: MB1 and Electric Duet music. |
| [UI-009](docs/backlog/ui-debugger.md#ui-009) | Desktop cache and hover implemented. Verify the online path when Libretro publishes the Apple II pictures. |

### Follow-up from the sources research of 2026-12-10

Reports in [`docs/audits/sources-research-2026-12-10/`](docs/audits/sources-research-2026-12-10/); what was applied is in the CHANGELOG
entry of 2026-12-10. Doable alone:

| Item | Concrete next action / completion gate |
|---|---|
| SmartPort: the bus responder's `$11` for an HDV unit that left the chain | The firmware's path is settled (2026-12-22, `smartport_liron_parity`: `$28` past the count; inside it, a re-send to the last drive left, or `$06` with none). POM2's `SmartPortBusDevice` still answers BADUNIT for an unknown destination on a chain with HDVs, where a real device probably stays silent [F]. Owner decision: make it silent (`smartport_bus_device` and `smartport_bus_blob_compat` pin today's answer). Also open: where drives remain, the HLE card answers `$28` instead of the firmware's redirection to the last drive (a firmware defect, kept out on purpose — to confirm); the HLE ProDOS register path answers `$28` where the firmware gives `$27` with no drive left. |
| Zip Chip in a plain //c | The manual documents it (1987 pp. 9-11; ZIP CHIP II manual p. 11), but `activeAccel` and `Core::setAccelerator` refuse it. Research the //c IOU's `$C058-$C05F` (mouse and DHIRES under IOUDIS) first. |
| Zip Chip on a real chip | `$C05D` is implemented (2026-12-22). Left for hardware: what `$80-$83` selects, a slow-down window under a set speed below 1 MHz, a read of `$C05D`, and whether a plain RESET keeps the registers (manual p. 15). The ZIP CHIP II manual p. 16 says a reset without Space restores the defaults (the 1987 p. 15 sentence may describe older firmware). On a ][+: `$C05E` bits 4-7, the reset keys without Open-Apple, a 48K machine without a language card. `$C05B` cache-size bits: Table 1 lists an 8K cache (code 00), POM2 and MAME read 64K (11). No grade-A report of a Zip in a ][+ exists. |
| VidHD's PSoC program | `CreatorProgramBytes_dat` in firmware 1.15 holds the slot ROM (the `$Cn05` question) and the bus-packet format (is the reset packet /RESET?). Disassemble it; it settles the VidHD reset below. ([rgbcards](docs/audits/sources-research-2026-12-10/rgbcards_report.md)) |
| VidHD reads of `$C022/$C029/$C02B/$C034/$C035/$C068` and the SHR remap by NEWVIDEO bit 6/7 | Medium-confidence firmware readings, comment only; settled with the packet type bit from the PSoC program. |
| AY-3-8910 die netlist | Simulating `ay_model.v` (lvd2 @ cf8d14db, third-party GPL) would settle the first envelope step after an R13 write for the 8910 — only an input to the owner's decision below, not to the 8913. |
| Disk Commander: an ambiguous CP/M catalog | `CpmDisk::open` reads all three sector orders since 2026-12-22 and refuses writes on a disk that reads two ways; the Commander lists such a disk with no warning. Show `CpmDisk::ambiguityNote()` in the catalog header. |
| Pascal area end | TN #25 and the Pascal ProFile Manager manual (pp. 18-19) put the area at the end of the disk; that it still ends at TOTAL_BLOCKS-1 after PPM expands, contracts or Krunches it is unstated [F]. No volume at hand has a `$4` entry (39 surveyed, 2026-12-22). Needs a PPM-written ProFile image before any write check. |
| MediaSource: the first URL's host | Redirects are checked since 2026-12-22 (`mediaHostIsLocal`, a resolved name pinned with `--resolve`); the URL the user types is not, so a rebinding DNS answer can still aim the first hop at loopback. Check and pin it too; needs an address-family parameter on `resolveBounded` (`SocketUtil.h`) so IPv6-only hosts keep working — today a redirect to one is refused. |
| MediaSource: an extensionless archive link | A link like `…/download?id=12` that serves a zip keeps the 34 MiB disk ceiling (`mediaDownloadCeiling` decides from the URL). Deciding from the body's first bytes would need the cap set after curl starts. |
| `configureUthernetII` has no direct test | `src/NetworkCardSettings.cpp` is linked by no test target; `setW5100HostAccess`, which it calls, is pinned by `session_cards_net`. Link the file into a test and pin `uthernet_slirp_restricted` both ways through the function itself. |
| Graceful client close for the other listeners | The AI control server closes clients with `finishSendingAndDrain` since 2026-12-22 (Microsoft's cure for the SO_EXCLUSIVEADDRUSE re-bind); the SSC telnet listener (`SuperSerialTcpTransport.cpp`) and `SpTcpTransport.cpp` still close accepted clients without it. Same helper, same 200 ms bound, never on the CPU thread. |
| //c ROM 255 stub vs PR#7 | The 16 KB //c's `$C500` stub is disarmed at every reset because ROM 255's `$C7` page calls `$C59B` / `$C5AC` (its PR#7 second-drive boot), not because of a `JSR $C5F8` (that is ROM 0's reset, CLAUDE.md corrected 2026-12-22). Untested: with the stub armed and media mounted, does PR#7 still boot drive 2? Needs a Disk II boot harness on the 16 KB ROM (`iic_onboard_smartport` drives Memory only). |

### Follow-up from the recovered research and assets

The 2026-11-18 report and its five research notebooks are local references
in `reports/` and `research_notes/`. Start with the checks below. Keep the
order in § 0 for stabilisation and the release candidate.

| When | Task | Next action and completion gate |
|---|---|---|
| Next audio validation | [AUDIO-014](docs/backlog/audio.md#audio-014) | Compare the corrected Digidream replay with a real AY-3-8913 capture at a known write cycle. Record the match or discrepancy with the hardware evidence. |
| After the release | [VALIDATION-009](docs/backlog/validation.md#validation-009) | Check the candidate Applesauce and izapple2 WOZ fixtures for provenance, permitted use and coverage gaps. Add a case only if it exercises a behaviour the corpus lacks. |
| After the release | [RELEASE-017](docs/backlog/release.md#release-017) | Test one ES-DE or LaunchBox launch and exit with an installed POM2 and a disk path containing spaces. Document the working command. |
| After the release, owner decision | [UI-025](docs/backlog/ui-debugger.md#ui-025) | Pick an About POM2 image from the recovered comparison and check it in the actual dialog at normal and high DPI. |
| After the release, feasibility check | [UI-026](docs/backlog/ui-debugger.md#ui-026) | Check keyboard access to host controls and whether guest typing still works. Record contrast problems and the smallest change worth making. |

The report's remaining work on debugger automation, screen narration,
raw A2R validation and distribution already has entries in this queue.
See the [completed work record](docs/backlog/README.md#already-done--do-not-schedule-again)
for the corpus additions, cc65 import, trace export, test port and web links.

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
| A save onto an empty mount point | Linux static mount points (`/mnt/usb` from fstab): the volume drops, the empty directory stays, the "gone" rule of 2026-12-17 rewrites the floppy there (on the root filesystem) and reports it saved; when the volume returns its file no longer matches and the mount diverts to `.guest-…`. The hard-disk path's whole `.guest-` copy has the same shape (`Block512Backing.cpp`). Options: (a) record the parent directory's `st_dev` at mount and treat the file as gone only while it matches, else fail and retry — recommended, on both paths; (b) `st_dev` + `st_ino`; (c) wait and retry before rewriting. Also: should a diversion made by the LAST save write a next-launch notice? ([hunt](docs/audits/bug-hunt-2026-12-22.md)) |
| SSI-263A firmware archive | Publish a new `pom2_firm.zip` item including the 2 KiB ROM and update the archive URL and fetch test. Manual import of the verified Appletini table is available. [Archive procedure](docs/backlog/release.md#archiveorg-media--not-a-per-release-chore-ci-says-when) |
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
| ImageWriter II quality byte | ROM [C] + TR Table A-2 [B]: the Print Quality button and `ESC a/m/M` share one byte, the lights follow the escapes, `ESC c` sets draft. POM2 keeps them apart. (`ESC c` moving no paper stays decided.) ([printers](docs/audits/sources-research-2026-12-10/printers_report.md)) |
| ImageWriter II CTRL-X | ROM [C], medium: cancels the line's records and head position, not the settings changed inside it; POM2 restores all. A real printer settles it (`ESC E ABC CAN DEF CR`). |
| ImageWriter II bytes while deselected | ROM [C], medium: may be stored; POM2 refuses them (the buffer itself is now kept, 2026-12-10). |
| VidHD Ctrl-Reset | Firmware 1.15 [C] + Manual 1.2 [B]: reset also restores white-on-black text and a black border, clears `$C02B`'s language, and is ignored while paused; the `onReset` change is written out in [`rgbcards_applied.md`](docs/audits/sources-research-2026-12-10/rgbcards_applied.md) — apply, or wait for a real card (`POKE 49186,214`, Ctrl-Reset). |
| VidHD `$C021` and the panel | On the card one field: a program writing `$C021 = 0` cancels the panel's "Hi-Res and DHGR". POM2 combines them, panel settings being host preferences (2026-12-05). Keep or follow the card. |
| Zip Chip unlocked writes | Manual p. 24 [B]: while unlocked and running from cache, annunciator/DHGR writes do not act. The //c+ ROM writes them unlocked from its uncached reset path, so "running fast" is the wrong stand-in; needs a cache model or a skip flag from `CpuSocketAccelerator::ioWrite`. |
| Green monochrome | Real P31 is about #3DFF6F with ~32 ms to 0.1 % ([B]); POM2 paints #33FF33 with a long afterglow, a chosen look (comments now say so). Keep, or move toward P31; and the menu's "Green (P31)" label (`CrtPanelPolicy.h:175`). |
| TNFS back-off cap | POM2 returns EAGAIN above its 5 s wait budget. FujiNet caps the wait at 3 s ([C]). The local wait budget remains a policy choice. |
| DAN ][ queued reply | The real card's ATmega cannot queue a second reply ([C]); POM2 queues it. A safe stand-in; changing it changes what a guest sees. |
| Uthernet II slot IRQ | The W5100's /INT reaches the slot IRQ through a 1G07 ([B] Uthernet II manual p. 47 schematic, pp. 44-45 "Uthernet II Interrupts"; W5100 data sheet v1.2.8 § 4.1 IR/IMR pp. 21-23); POM2 latches IMR and drives nothing. Wire IRQ = (IR & IMR) != 0 once an Apple II program that arms IMR is found to test it (a mask armed with no handler hangs ProDOS on an unclaimed interrupt), or a real card with IMR=$EF, a UDP datagram and the IRQ line on a scope. |
| AI control server: `Host: localhost.` | Still accepted (pinned). Safari does not treat it as trustworthy and sends no Sec-Fetch-* there, so a page can reach the server as a native client; since 2026-12-22 its refusals no longer arm the 429 brake. Refusing the trailing dot would close the probe entirely and break clients that type it (`hostHeaderIsLoopback`). |
| IWM odd-address reads | [B] IWM spec rev 19 pp. 5, 7: A0 is /READ, an odd read drives nothing (the CPU sees the floating bus); POM2 and MAME return the register. No Apple firmware uses the value. Model it if a title needs it (`IWMDevice::read`, the //c Plus caller). |
| IWM async write load in slow mode | [B] IWM spec rev 19 p. 2: "seven CLK periods", CLK = FCLK/2 in slow mode (14 ticks); POM2 and MAME use 7. Unused by every Sony write (fast mode). |
| //c Plus 3.5" per-call MotorOn delay | Measure a real //c Plus at 1 MHz (Esc held at reset) and at 4 MHz: /TACH and /READY across a block boundary (does the platter coast? [F] in `Sony35Drive::monW`), and the time of a 1600-block read (POM2 now: 298 s at 4:1, 260 s at 2:1, at 1 MHz). |
| Sony: no flux while the motor is stopped | [D] MAME floppy.cpp:1177-1178 @ mame0289. Tried 2026-12-22 (`Sony35Drive::nextTransition` returning no flux when `!motorOn_`): every firmware boot stayed green, but `sony35_iwm_read_path` reads without a MotorOn strobe. Make that bench strobe MotorOn, then gate. |
| CFFA multi-partition images | A CFFA 2.0 CompactFlash image over 32 MiB is refused at mount (`Block512Backing::kMaxBlocks`, 64 MiB read cap), while the firmware serves up to 13 partitions of 32 MB (manual 2.11 Table 7). Options: a per-consumer cap for `AtaBlockDevice` (LBA28), which touches the read cap, memory (the image is held whole) and the session's 32 MiB archive ceiling (`appendSessionMedia`); or keep the limit, documented in DEV § CffaCard. ([hunt](docs/audits/bug-hunt-2026-12-22.md)) |
| Cassette STOP then PLAY | `CassetteDevice::playTape` restarts the program tape from its start (`resetPlaybackState`), where a real deck continues from where it stopped: after STOP, the second program of a multi-program tape can only be reached with PAUSE. Keep (POM1's arming design), or make PLAY resume at `playbackIndex` and leave REW to rewind? ([hunt](docs/audits/bug-hunt-2026-12-22.md)) |
| Letter chords on non-QWERTY layouts | Ctrl+Alt+F, Ctrl+Alt+G, Alt+Enter and the quick-slot digits match the GLFW key POSITION; Ctrl+V and Ctrl+Shift+P the layout's letter. Same keys on QWERTY, QWERTZ and AZERTY; on Dvorak, Colemak or Bépo the cap labelled F or G is not the chord (`keyboard/KeyRouting.h`, `MouseGrab.h`). Owner: letters or positions for the letter chords? |
| libretro firmware entries marked required | `libretro/pom2_libretro.info` marks `firmware0`/`firmware1` (`apple2e.rom`, `apple2e_char.rom`) as required (`_opt = "false"`). With RetroArch's "Check for Missing Firmware Before Loading" on (off by default), a user who has only ][+ or //c ROMs cannot start the core, although the Automatic machine would run them (RetroArch `core_info.c` marks `missing_bios` for a non-optional entry; `task_content.c` refuses the load under that setting). Mark both `"true"` (the core's own message already names what is missing), or keep them required. |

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
| AI control Stop/Start re-bind on Windows | The graceful client close (`finishSendingAndDrain`, 2026-12-22) follows Microsoft's documented cure for SO_EXCLUSIVEADDRUSE but has never run on Windows. A Windows test that accepts, serves, closes the listener and re-binds the same port settles it. |
| [RELEASE-008](docs/backlog/release.md#release-008) | Launch the ARM/Pi packages on target hardware, or document the limitation. |
| [RELEASE-009](docs/backlog/release.md#release-009) | Execute the Intel macOS slice (boot/render smoke), or document the limitation. |

### A real Apple II, card or recording

| Task | Missing evidence |
|---|---|
| Rev C and SSC expansion-ROM contention | Find an independent capture for slot 7 Rev C and slot 2 SSC, both selection orders, with and without $CFFF. Compare the 68 disagreeing bit positions against the probe. |
| Physical printing and drive timing | Compare the guest Print Shop page to a print with known switch settings. For ProFile and 800 KiB drives, seek published spin-up, seek and transfer timings for the exact mechanism. |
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
| [AUDIO-011](docs/backlog/audio.md#audio-011) | Compare multiple inflections, articulation and levels against traceable recordings. For native timbre, reproduce the second resonance across analysis windows; for D7, isolate writes that change RATE or DUR. [Existing measurements](docs/audits/casso-peripheral-scenarios.md#ssi-263-phrase-recordings). |
| [AUDIO-012](docs/backlog/audio.md#audio-012) | Electrical capture across the //e speaker before any physical model. |
| [AUDIO-014](docs/backlog/audio.md#audio-014) | Capture an 8913 channel with a live period write near a match. Check the 524,912-cycle plateau in the corrected Digidream replay. |
| Sources 2026-12-10: printers | ImageWriter II: lines printed after SELECT, the dot against the 1/6-inch line, the CR on the wire after `ESC ?`, a self-test photo; the //c port-2 DSR strobe length; the printer-sound spectrum (the bundled recordings may settle it). ([printers](docs/audits/sources-research-2026-12-10/printers_report.md)) |
| Sources 2026-12-10: storage | Sony /READY spin-up and step-settle times, the speed-zone settle time (≤ 152 ms bound); a plain //c's IWM reset wiring (pin 23); a Disk II controller reading the floating write-protect line, drive off; the Liron's `JMP $FABA` on an original ][; UniDisks' numbers across Ctrl-Reset; the volume header access byte from Apple's formatter. ([storage](docs/audits/sources-research-2026-12-10/storage_report.md)) |
| Sources 2026-12-10: video | The UltraTerm's exact line-drawing code set (U27/U28/U34) and address mirroring; whether a write latches the Videoterm/UltraTerm memory page; a TMS9918 sprite pair overlapping only in the border; 7M LORES on a //c; the PAL //e's LS175 and Q9 levels. ([video](docs/audits/sources-research-2026-12-10/video_report.md)) |
| Sources 2026-12-10: CPU and cards | The CCS 7710's /DCD and /CTS with nothing on the DB-25 (manual + SN75154 suggest high, which blocks TDRE); whether the //c IOU sets IOUDIS by itself; power-on RAM and card DRAM; an absent RamWorks bank's read; the `$C800` release of the ThunderClock+, Slinky, Workstation Card and UltraTerm; the TransWarp's 65C02 vendor; the Euro ][+'s AN2 to the character ROM. ([cpucards](docs/audits/sources-research-2026-12-10/cpucards_report.md)) |
| Sources 2026-12-10: network | CS8900A LineST 10BT/AUI bits with the cable out, the IA across a reset; W5100 partial over-allocation, LISTEN on a socket not in INIT, `Sn_RX_RSR` after a timeout, a pulled cable under an idle socket. ([network](docs/audits/sources-research-2026-12-10/network_report.md)) |
| Sources 2026-12-10: sound | Early Mockingboards with no AY reset wiring (CALL-A.P.P.L.E. 12/1983, cited second-hand) — POM2 resets the AYs on every variant; 6522 PB7 at T1 latch 0; the Cricket/Echo reset wiring; SN76489 divider 0. ([sound](docs/audits/sources-research-2026-12-10/sound_report.md)) |
| Sources 2026-12-10: cassette and ADTPro | The Apple's TAPE IN hysteresis and band (an Applefritter thread reports scope readings, machine unconfirmed: kept [F]); the first edges after silence on a real line with the 400-cycle leader. ([adtcassette](docs/audits/sources-research-2026-12-10/adtcassette_report.md)) |
| Phasor native-mode AY clock | [D] AppleWin and MAME double the AYs' clock in Phasor mode; [B] the Phasor Owner's Manual (ReactiveMicro v1.4) p. 26 gives Sound Builder's formulas with the 1 020 484 Hz clock. A scope on an AY CLOCK pin (pin 20) of a Phasor in native mode, or one Sound Builder note measured, settles it (`PhasorCard.h`, Clock scaling). |
| 6522 PB7 with DDRB7 = 0 | [B] MOS 1977 p. 7: ACR7 = 1 alone makes PB7 the T1 output (POM2, MAME); [B] Rockwell R6522 p. 9: DDRB7 must be 1 too. Read ORB bit 7 with ACR = $C0, DDRB = $00 on a real Rockwell and a real WDC 6522 (`Via6522.h`, `t1Pb7`). |
| AY volume table, levels 3-5 | `ay::kVolumeTable` levels 3-5 sit 0.0007 above Westcott's renormalised voltages, origin unrecorded ([F], `AyPsgSynth.h`). Westcott's original post, or a measurement of an 8913's DAC, settles it; correcting the values moves every pinned render. |

## 4. Waiting for a report or a named need

| Task | Reopen condition |
|---|---|
| [NETWORK-005](docs/backlog/network.md#network-005) | A reported delayed FujiNet need → an atomic in-flight indicator outside the machine lock. |
| [NETWORK-010](docs/backlog/network.md#network-010) | A named need for LAN inbound mapping. |
| [DISPLAY-010](docs/backlog/display.md#display-010) | F6 luminance-neutral row dim, on report. |
| [ARCH-008](docs/backlog/architecture-tooling.md#arch-008) | Paint editor test seam, on a concrete report. |
| [DISPLAY-018](docs/backlog/display.md#display-018) | VidHD SHR raster effects (an aux video log armed only under SHR), on a named raster program; the `$C02B` language-font stand-in and the Video Modes' rules, on a request or an HDMI capture. |
| SESSION-REOPEN-RO | `--session-reopen-disks` mounts the files a session names writable, as any mount. On a named need (a session handed over by someone else): reopen read-only unless the session was saved on this computer, or ask before the first write. Today every reopened path is named before the machine runs (2026-12-22). |

## 5. Frozen — no implementation scheduled

All **31** formal frozen entries. Each needs its domain's reopening condition
(named software or an explicit request), not an attractive estimate.

| Domain | Frozen entries |
|---|---|
| Storage | [STORAGE-005](docs/backlog/storage.md#storage-005) multi-partition; [STORAGE-007](docs/backlog/storage.md#storage-007) half-track NIB; [STORAGE-008](docs/backlog/storage.md#storage-008) Floppy Emu modes; [STORAGE-010](docs/backlog/storage.md#storage-010) NIB revolution; [STORAGE-018](docs/backlog/storage.md#storage-018) bit tracks on the true LSS clock (the speed drift shipped). |
| Audio/cassette | [AUDIO-004](docs/backlog/audio.md#audio-004) resampling; [AUDIO-005](docs/backlog/audio.md#audio-005) analog stage; [AUDIO-008](docs/backlog/audio.md#audio-008) DAC; [AUDIO-016](docs/backlog/audio.md#audio-016) Vista Music Machine 9 (`COMPOSE` and `PLAY`); [CASSETTE-001](docs/backlog/cassette.md#cassette-001) enriched playback. |
| Display | [DISPLAY-003](docs/backlog/display.md#display-003) analog composite; [DISPLAY-008](docs/backlog/display.md#display-008) smooth interpolation; [DISPLAY-012](docs/backlog/display.md#display-012) 80-column colour phase; [DISPLAY-017](docs/backlog/display.md#display-017) VidHD on a ][ / ][+. |
| Cards | [CARDS-002](docs/backlog/cards.md#cards-002) Workstation/LocalTalk; [CARDS-006](docs/backlog/cards.md#cards-006) High-Speed SCSI and CHD; [CARDS-007](docs/backlog/cards.md#cards-007) VGA; [CARDS-008](docs/backlog/cards.md#cards-008) UDC; [CARDS-010](docs/backlog/cards.md#cards-010) IWM-level controller; [CARDS-018](docs/backlog/cards.md#cards-018) SuperSprite (disks + manual found 2026-11-19; frozen on value, the overlay is display work). |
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
