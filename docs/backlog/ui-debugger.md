# Backlog — UI and debugger

[Planning index](../../TODO.md) · [Scope decisions](../decisions/project-scope.md)

Reorganised 2026-10-05. Priorities are inherited from the original TODO;
older reports are **To verify**, not confirmed defects on current main.
Before implementation, reproduce the described behavior on current main and
record the result. If already resolved, remove the active entry and link its
resolution in the changelog. Frozen work requires a named software need or
an explicit request before scheduling.

<a id="historical-findings"></a>

## Task index

| Task | Priority | State | Subject |
|---|---|---|---|
| [UI-002](#ui-002) | 🟡 | Integrated: cross-platform GUI checks pending | Native picker integration and platform verification |
| [UI-004](#ui-004) | 🧊 | Frozen — triage 2026-10-28 | Deeper guided tutorials |
| [UI-006](#ui-006) | 🧊 | Frozen — triage 2026-10-28 | Airier default layout |
| [UI-005](#ui-005) | 🧊 | Frozen | MicroM8-style 3D voxel view ("Voxel Cube") |
| [UI-008](#ui-008) | 🧊 | Frozen | On-screen touchscreen / virtual joystick |
| [UI-009](#ui-009) | 🟢 | Decided 2026-11-25: hover preview | Disk Library miniatures |
| [UI-010](#ui-010) | 🟢 | Implemented: installed-package checks pending | OS file associations for disk images |
| [UI-015](#ui-015) | 🟠 | Ready — chosen next | MCP facade and debugger verbs on the AI control server |
| [UI-016](#ui-016) | 🟢 | Ready | Debugger: expression conditions, range watches, access counters, code/data log |
| [UI-018](#ui-018) | 🟢 | After UI-015 | Debug Adapter Protocol server (VS Code) |
| [UI-020](#ui-020) | 🟢 | Ready | Speak the screen (accessibility) |
| [UI-023](#ui-023) | 🟢 | Partly built | Disk view: where the head is, what it reads |
| [UI-024](#ui-024) | 🟢 | Designed, not built | Text editor: a click on the Apple II Screen places its cursor |
| [UI-025](#ui-025) | 🟢 | Owner decision after the release | About POM2 artwork |
| [UI-026](#ui-026) | 🟢 | Verify after the release | Keyboard navigation and contrast |
| [UI-029](#ui-029) | 🟢 | Previews done; music and archives left | Apple II file viewers and host formats in Disk contents |
| [UI-030](#ui-030) | 🟢 | Implemented | Import a host file into the disk from Disk contents |

<a id="ui-002"></a>

## UI-002 — Remaining native file picker integration and platform checks

**Priority:** 🟡 · **State:** Integrated (2026-11-17); interactive cross-platform verification pending.

**Acceptance criterion (after revalidation):** Use the native open/save dialog and verify cancellation, chosen paths and fallback behavior on supported hosts.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-905). Original dates and estimates are retained below.

`NativeFileDialog` provides AppKit, Win32 and external zenity/kdialog
backends, with ImGui fallback when unavailable. Integrated into drive
insertion, HGR/DHGR paint/sprite open/save and debugger-symbol selection.
Desktop session open/save also uses the native chooser, with overwrite
confirmation and a manual-path fallback when the backend is unavailable.
Cancellation is distinguished from backend unavailability.

**2026-11-17:** SmartPort, Disk II/HDV/Sony dialogs, Media panel bays,
cassette load/save, VSDrive, paste-from-file and text-printer paths now offer
native browsing through `FilePathPicker.h`. ImageWriter single-sheet PNG and
PDF exports offer a save chooser; batch sheets retain their generated names.
Cancelled or unavailable browsing preserves manual input. Fixed buffers reject
oversize selections instead of truncating; string fields retain long UTF-8
paths. The shared chooser interaction is exercised with fake backend results
in `file_path_picker`.

**Local validation 2026-11-17:** full macOS ARM64 Release build passed.
The 492-test registered suite yielded 491 passes and one optional-media skip
(`arekkusu_disks`), after rerunning the 20 network/GL cases blocked by the
sandbox with local sockets/graphics permitted. `file_path_picker` passed; a
fault injection that replaced the remembered path on cancellation failed its
assertion. File-size, version, settings-key, documentation-reference, workflow,
coordinator-lock and include guards passed. No native OS-dialog interaction or
Windows execution is established by those fake-backend tests.

Remaining: obtain interactive cancel/open/save evidence on every OS. Windows
is not validated by a macOS build.

UI-001 (inline-argument step-over) was corrected on 2026-10-17; see CHANGELOG
and the expanded `debugger` regression suite.

<a id="ui-004"></a>

## UI-004 — Deeper guided tutorials

**Priority:** 🧊 · **State:** Frozen — [triage 2026-10-28](../audits/backlog-triage-2026-10-28.md). Reopen when one or two tutorials are named with an acceptance walk-through.

**Acceptance criterion (after revalidation):** Provide and walk through the chosen tutorials from a fresh profile.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-2065). Original dates and estimates are retained below.

- 🟢 **Deeper guided tutorials** — the Welcome / no-ROM panel covers a first
  launch without a ROM; step-by-step tutorials do not exist.

<a id="ui-006"></a>

## UI-006 — Airier default layout

**Priority:** 🧊 · **State:** Frozen — [triage 2026-10-28](../audits/backlog-triage-2026-10-28.md). "Airier" has no measurable criterion. Reopen with a concrete window size and the panel that misbehaves there.

**Acceptance criterion (after revalidation):** Check the proposed default layout at supported window sizes while preserving user-saved layouts.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-2101). Original dates and estimates are retained below.

ImGui docking and Emulation, Debug, Audio and Reset layout presets are
implemented by `MainWindow::applyDockLayout`. The remaining proposal is to
review their default spacing and behavior at supported window sizes while
preserving saved layouts. It is not a request to introduce docking.

<a id="ui-005"></a>

## UI-005 — MicroM8-style 3D voxel view ("Voxel Cube")

**Priority:** 🧊 · **State:** Frozen.

**Scheduling condition:** a named software requirement or an explicit request; define acceptance tests before implementation.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-2082). Original dates and estimates are retained below.

- 🧊 **MicroM8-style 3D voxel view ("Voxel Cube")** — screen **stood up**
  (monitor, XY plane) as a 4:3 slab of **uniform-depth** cubes + per-color "pop"
  relief, orbital camera. NB: the initial luminance extrusion gave flat
  stalactites — fixed after scraping MicroM8 (cf. `CHANGELOG.md` + `DEV.md` § 3D
  voxel view). **Phases 0→3 done** (2026-05-31, `CHANGELOG.md`): `Mat4.h`
  (Vec3+Mat4+OrbitCamera, pinned `voxel3d_math`), `Voxel3DRenderer` (instanced
  cubes, FBO+depth, per-vertex color texture-fetch, derivative shading,
  **anti-moiré supersampling** + contiguous `cubeFill=1`), **native resolution**
  (1 voxel/pixel, 280|560×192), tap **before** `CrtEffectStack` (independent of
  CRT effects), *(P2)* left-drag orbit + middle-button **pan** + wheel zoom,
  *(P3)* View ▸ "3D voxel settings…" panel (depth/pop/fill/AA/ambient/mono/
  per-colour, persisted `voxel_*`), *(P4)* **WASM perf guard** (`ss≤2`+FBO≤2048²+
  `gridW≤280` under Emscripten), *(bonus)* **Mono mode** + **depth by color
  index** (snap lo-res palette `kVoxelPalette`). **WASM build OK** (+ browser
  wheel fix: `emscripten_set_wheel_callback` → `io.MouseWheel`, cf. `main.cpp`).
  **Remaining**: *(P5, deferred on request)* rewind tie-in "freeze + orbit a
  rewound frame" — already works for free (the view samples the live framebuffer
  that rewind restore updates), so doc + polish rather than plumbing; *(option)*
  alternative heightfield-mesh mode. Detail → `DEV.md` § 3D voxel view. *P5≈0.5 d.*

<a id="ui-008"></a>

## UI-008 — On-screen touchscreen / virtual joystick

**Priority:** 🧊 · **State:** Frozen.

**Scheduling condition:** a named software requirement or an explicit request; define acceptance tests before implementation.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-2105). Original dates and estimates are retained below.

- 🧊 **On-screen touchscreen / virtual joystick** — ImGui virtual
  joystick for mobile WASM builds (separate from raw touch routing). Two
  thumb-sticks + Open/Solid Apple buttons. Inspired by microM8 / A2TS.
  *2 d.*

<a id="ui-009"></a>

## UI-009 — Disk Library miniatures

**Priority:** 🟡 · **State:** Decided 2026-11-25 (owner): a preview **on hover**, from libretro's thumbnails. Waits for an Apple II thumbnail set at libretro (none exists; the woz-a-day DAT for libretro-database comes first, `tools/wozaday_dat.py`, because a thumbnail is named after the database's game name).

**Decision (2026-11-25).** Hovering a row of the Disk Library shows the
game's picture. The disk is identified by its CRC-32 against the libretro
"Apple - II" names (TOSEC plus the woz-a-day DAT), or by a WOZ's META title;
the name gives `thumbnails.libretro.com/Apple - II/Named_Titles/<name>.png`
(libretro's character substitution: `&*/:`<>?\|` become `_`), fetched on
first hover through the curl path `MediaSource` already uses and cached in
the user data folder. Nothing is packaged: no picture of a third-party game
enters the tree or a package (the 2026-10-29 rule); whether the name table
may ship depends on libretro-database's licence, else it is fetched too. A
disk libretro has no picture for shows nothing, for now (owner, 2026-11-25:
no capture of POM2's own as a fallback). The browser build is not promised: the
thumbnail server must allow it (CORS), not checked.

**Acceptance criterion:** hovering a known disk shows its title picture
within a frame of the download finishing, without loading the disk or
blocking the library's scan; a disk with no picture shows nothing and its
row stays readable; no network request happens until a row is hovered.

<a id="ui-010"></a>

## UI-010 — OS file associations for disk images

**Priority:** 🟢 · **State:** Implemented (2026-11-17); installed-package platform verification pending.

**Acceptance criterion:** Register supported image extensions in each desktop
package, open a disk from the host file manager into the correct drive, and
verify behavior on macOS, Windows and Linux without overriding another app's
default association.

**Code reconciliation 2026-10-19:** `packaging/macos/Info.plist.in` declares
`.dsk`, `.do`, `.po`, `.nib`, `.woz`, `.d13`, `.2mg` and `.hdv` (and `.moof`
since).
`HostOpenFiles_mac.mm` receives Finder/Dock open events and `main.cpp` drains
the queue into the normal file-drop path. Linux installs `POM2.desktop`
(`Exec=POM2 %f`) and `pom2-disk.xml`; `.po` has a lower MIME weight to avoid
winning against gettext files. Linux/Windows positional disk arguments are
handled by the CLI. This is implemented plumbing, not proof of an installed
package's association behavior. **2026-11-17:** macOS uses `LSHandlerRank=Alternate`. The Windows ZIP ships
`FileAssociations.ps1` to register/remove a per-user `POM2.DiskImage` ProgID
and `OpenWithProgids` entries, with a quoted executable and file argument.
Registration is explicit, needs no elevation, and does not change extension
defaults or UserChoice. The release workflow runs an isolated-registry test of
registration, quoting, repeated registration/removal and preservation of other
handlers/defaults. Instructions live in the user guide.

Remaining: clean-host open/default-association checks on macOS, Windows and
Linux; no interactive Explorer validation is claimed from a macOS build.

<a id="ui-011"></a>

## UI-011 — Screen text capture integrations (completed 2026-11-06)

File → Copy screen text, GET `/screen/text` and headless `--screen-text`
now share the RAM decoder. Decoder and HTTP regressions pass, desktop/headless
builds pass, and local DOS 3.3 BASIC runs validate 40/80 columns, mixed-mode
text and empty output in pure graphics. `--text-dump` remains an alias.
See [CHANGELOG](../../CHANGELOG.md) and the
[usage and limitations](../USER-GUIDE.md#copy-and-inspect-screen-text).

<a id="ui-012"></a>

## UI-012 — PNG screenshots with capture metadata (completed 2026-11-06)

F9, the toolbar and command palette now export native RGB PNG with machine,
monitor and resolved CRT metadata, explicitly labelled before GL post-effects.
Numbering includes legacy PPMs. Encoding and atomic file writes run outside
machine locks. Pixel/UTF-8/CRC/numbering/error tests pass, macOS ImageIO decodes
identical pixels, and the desktop build passes. Interactive F9 and browser
execution were not exercised. See [CHANGELOG](../../CHANGELOG.md) and the
[screenshot guide](../USER-GUIDE.md#screenshots-and-settings).

<a id="ui-013"></a>

## UI-013 — Missing firmware guidance on the machine screen (completed 2026-11-06)

The screen shows the active profile and recovery actions while its system
ROM is absent. Desktop buttons open the existing downloader/status panel and
reload the system ROM after re-probing paths. Welcome shares that reload path:
file reads occur outside the controller lock, installation uses staged bytes.
Kiosk offers an exit to setup; the browser explains bundled profiles/sessions
without offering a download. Loaded firmware/session state removes the notice.
Guest mouse ownership is cleared while the notice is shown.

Desktop build and the five existing ROM/profile/kiosk/input regressions pass.
Interactive screen/kiosk/browser behavior was not exercised. See
[CHANGELOG](../../CHANGELOG.md) and the [user guide](../USER-GUIDE.md).

<a id="ui-014"></a>

## UI-014 — See the picture while adjusting CRT sliders (completed 2026-11-06)

Floating CRT panels use 25% alpha during a mouse slider drag, preserving the
active label/slider row. The draw list is rebuilt on release, so no transient
opacity can be saved or left behind. Docked panels and numeric text input
are excluded; global style and popups are unaffected. Desktop build and diff
checks pass; visual mouse/keyboard/browser interaction was not exercised.
See [CHANGELOG](../../CHANGELOG.md) and the
[display guide](../USER-GUIDE.md#the-glow-of-the-screen).

<a id="ui-015"></a>

## UI-015 — MCP facade and debugger verbs on the AI control server

**Priority:** 🟠 · **State:** Ready; chosen as the next large task on 2026-11-18 (research of 2026-11-18).

The loopback HTTP server (`AiControlServer`) already does screen, keys,
memory, disks and snapshots. Missing: (1) **debugger verbs** — breakpoints
(bank-qualified), step / step over / run until / continue with a timeout,
registers, symbol lookup (incl. the cc65 `.dbg` import), wait-for-screen-text;
(2) an **MCP endpoint** (`POST /mcp`, Streamable HTTP) exposing them and the
existing routes as tools, behind the same token and `Host` fence. Read the
current spec revision before writing it (2026-07-28 at the time of writing:
per-request metadata, the `initialize` handshake only for older revisions).
Prior art: AppleWin [PR #1519](https://github.com/AppleWin/AppleWin/pull/1519)
(2026-09, unmerged), apple2-mcp (Bobbin), vice-mcp, mesen-agent; microM8
announced one on 2025-08-03.

**Acceptance criterion:** an MCP client connected over HTTP
boots a disk, sets a bank-qualified breakpoint, runs to it, reads registers
and memory and waits for a screen string, in a ctest that drives `/mcp` over
loopback; the fence and token tests pass unchanged for `/mcp`.

<a id="ui-016"></a>

## UI-016 — Debugger: expression conditions, range watches, access counters, code/data log

**Priority:** 🟢 · **State:** Ready (research of 2026-11-18).

What Mesen, Altirra and MAME offer and POM2's debugger does not: breakpoint
conditions as **expressions** (registers, memory, symbols; today one
register comparison per address), **range** watches, per-address **read /
write / execute counters** shown as a bank-aware heat map (the existing
Memory Map shows page occupation, not accesses), and a **code/data logger**
that marks bytes executed vs read, exportable for a disassembler.

**Acceptance criterion:** each feature pinned in `debugger` with a
bank-switched case (the same address in main and aux counted apart), and no
cost when off (`bus_fastpath` and `pom2_bench` unchanged within noise).

<a id="ui-017"></a>

## UI-017 — Trace log to a file and a callgrind export of the profiler

**Priority:** ✅ · **State:** Done 2026-11-19; removed from the active index.

An instruction trace written to a file (format string, bank, registers,
cycles), and the profiler's per-address cycles exported as a callgrind file
for KCachegrind — what a2trace builds by post-processing MAME traces.

**Acceptance criterion:** a trace of a known 6502 loop matches its expected
lines byte for byte; KCachegrind (or `callgrind_annotate`) reads the export
of a profiled run with the cc65 `.dbg` symbols.

**Done 2026-11-19:** `InstructionTrace` (behind the header-only
`InstructionTraceSink`, so no other binary's link line changed): one line
per instruction, registers read going IN, format tokens `%PC %BANK %BYTES
%DIS %A %X %Y %P %SP %FLAGS %CYC %TOTAL %LABEL`. `callgrindProfile`
(`ProfileExport.h`): Cycles and Visits per address, `ob=` the physical
bank, `fn=` the nearest symbol (cc65 `.dbg` or symbol file) else the page.
Debugger panel ▸ Profiler: Trace to file / Export callgrind; headless
`--trace-file`, `--trace-format`, `--profile`, `--symbols`. Pinned by
`instruction_trace` (a known loop byte for byte; callgrind read back) and
`headless_trace_profile` (the cc65 program with its `.dbg`: `fn=_main`,
`fn=_add`). **Limit:** not opened in KCachegrind / `callgrind_annotate`
(neither on the dev machine); flat costs only, no call graph.

<a id="ui-018"></a>

## UI-018 — Debug Adapter Protocol server (VS Code)

**Priority:** 🟢 · **State:** Blocked on UI-015 (its debugger verbs).

Source-level debugging in an IDE: a DAP server mapping breakpoints and
stepping onto the debugger, with source lines from `.p2map` / cc65 `.dbg`
(`Cc65DebugInfo.h`, 2026-11-18). No Apple II emulator offers one (research of 2026-11-18);
VS64 does it for the C64 over VICE's binary monitor.

**Acceptance criterion:** VS Code stops on a breakpoint set in a `.s` file
of a cc65 program, steps by source line and shows registers, in both banks.

<a id="ui-019"></a>

## UI-019 — Reverse debugging over the rewind ring

**Priority:** ✅ · **State:** Done 2026-11-27.

Step Back restores the previous instruction's state. Run Back lands at the
last matching breakpoint during replay. The `debugger` tests check the
restored CPU-visible state and rewind boundaries. See the 2026-11-27
debugger entry in [CHANGELOG.md](../../CHANGELOG.md) for replay limits.

<a id="ui-020"></a>

## UI-020 — Speak the screen (accessibility)

**Priority:** 🟢 · **State:** Ready (research of 2026-11-18).

Dear ImGui exposes nothing to screen readers (ocornut/imgui #8022, #7131).
The realistic route: feed the existing screen-text decoder (Copy screen
text, `GET /screen/text`) to the OS speech engine on the desktop and to a
hidden `aria-live` region in the browser, speaking what changed.

**Acceptance criterion:** with the option on, typing `CATALOG` on DOS 3.3
speaks the new lines once, not the whole screen every frame; off by default.

<a id="ui-021"></a>

## UI-021 — Video capture (GIF/MP4) of the screen

**Priority:** ✅ · **State:** Done 2026-11-19 (in `pom2_corpus`); removed from the active index.

POM2 has PNG screenshots only; MAME has `-aviwrite`/`-mngwrite`. Frames from
the emulated video frame (not the host refresh), so a capture under x4 or a
stall has the program's timing. Pairs with AUDIO-013's WAV.

**Acceptance criterion:** a 5 s capture of a corpus title has 250 (PAL) or
300 (NTSC) frames whose hashes match `pom2_corpus --frames` for the same run.

**Done 2026-11-19:** `pom2_corpus --video DIR` writes every video frame of
each title as `DIR/<title>/NNNNN.png` + `frames.txt` (index, hash), and an
MP4 at the standard's exact rate when `ffmpeg` is on the PATH (560x384,
nearest-neighbour). Frames come from the emulated beam: the new SDK call
`Core::lastVideoFrameStart()` changes once per finished frame, polled after
each 4096-cycle slice. The acceptance is enforced on every recording run:
a check whose hash differs from the last frame written fails the title.
Pinned by `corpus_video` (DIX's menu: 2803 frames for 56 s at 50.08 fps,
both checks equal to their frames). **Not done:** a recorder in the GUI
(the screen as the user sees it, with the CRT pass), and GIF.

<a id="ui-022"></a>

## UI-022 — Memory heatmap

**Priority:** first (owner, 2026-11-27) · **State:** DONE 2026-11-28 —
phases 1 and 2 (`MemoryHeatmap`, `MemoryHeatmapView`, `MemoryHeatmap_ImGui`,
DEV § Memory heatmap, CHANGELOG 2026-11-28, test `memory_heatmap`, probe
`heatmap_ui_probe`), then finished the same day on the owner's second pass
("exhaustive against FT, easier, calm, one byte findable"): FT's Monitoring
Card protocol ($C066-$C069, `CycleMonitor.h`) and its two bars, every other
FT item re-read at commit 52ddd021 with the differences tabled in DEV, FT's
exact palette as an option, a max-pooled alias-free map with a glow, one
toolbar row + a View popup, a status line with the screen position of a
byte, Go to / hottest jumps that zoom to readable with Back / Forward, the
debugger's labels on the map, a minimap, F / C keys. Left open: the map
across the rewind history (a rewind clears it). FT's split-view page pane is
not here: the Page Inspector (Tools, since 2026-11-29; the Paint editor's Monitor box before it) does that job. Built from the source itself: github.com/Fr3nchT0uch/AppleWin,
branch `extended_debugger`, `source/Debugger/Debugger_Heatmap.cpp` and
`source/CPU/cpu_heatmap.inl` (Cyril Lambin / fenarinarsa, 2020) — upstream
AppleWin carries only the empty stubs of `cpu_heatmap.inl`, not the tool.
Requested by GROUiK (French Touch) on 2026-11-27. The bank of an access is
`Memory::debugBank`'s, asked on every access while the window is open (not
precomputed per page: the open window's cost is measured in DEV and stays
~49x real time).

A live map of every address: one pixel per byte, 256 x 256 per bank, red
for a write, blue for a read, green for an execution, fading with the age
of the access; the byte's value as a faint background. It answers "what
does this program touch, right now" and "does my code write where it must
not". AppleWin FT draws it only in its debugger mode, for MAIN and AUX,
fades on executed instructions, and files language-card bank 1 under
`$C000-$CFFF`.

POM2's design: a Tools ▸ Memory Heatmap window, live while the machine
runs. **No cost while closed** — the accesses are diverted the way a read
watchpoint diverts them (`Memory::readDivert_`, folded into the fast-read
gates; `docs/PERFORMANCE.md` §§ 8.2/8.5), never a new test on the bus path.
Recorded per PHYSICAL byte (`Memory::debugBank`, precomputed per page on
each paging change), with the age in emulated frames so it reads the same
at 0.1 % and at x4. A card processor's DMA accesses in their own colour;
the debugger's own writes not counted.

Phase 1: the recording, the window for MAIN and AUX, fade, hover (address,
bank, last access of each kind, the instruction that made it), click → the
listing / Memory viewer, the usual right-click (BP, BPMR, BPMW, Watch).
Phase 2: language card banks, ROM, the I/O page, RamWorks banks; a region
selected on the map becomes a write breakpoint (the "writes where it must
not" case stops at the first faulty write); PNG export; freeze, and the map
across the rewind history.

**Acceptance criterion:** with the window closed, `pom2_bench` is unchanged
(hashes identical, time within noise); open, a program that clears HGR page
1 lights exactly `$2000-$3FFF` red in the bank `80STORE`/`RAMWRT` selects,
and the cost of the open window is measured and written in DEV.md.


<a id="ui-023"></a>

## UI-023 — Disk view: where the head is, what it reads

**Priority:** 🟢 · **State:** Partly built since 2026-12-01: Tools ▸ Disk Inspector (DEV § Disk Inspector) draws the platter, the head and a fading read/write trail, a 3.5" disc's sectors and a block device's map. The 5.25" fields are drawn by format since (`DiskFormatMap`). Not built: the per-sector lighting below.

A window that shows a mounted disk the way the drive sees it, live: the
platter as a disk (tracks as rings, quarter-tracks for a 5.25"; the 80
tracks × 2 sides of a 3.5", their five speed zones), the head's position on
it (phase / quarter-track, side), the angular position under the head as the
disk turns, and what passes under it — the nibble / bit-cell stream, the
address and data fields as they are recognised (D5 AA 96 / D5 AA AD, volume,
track, sector), sync runs, and which sectors were read or written and when
(fading, as the memory heatmap does). Reads and writes in different colours;
a damaged or unreadable field marked. Useful for following a loader (a
fast-loader's track order, a protection's half-tracks, a spiral), and for
saying why a disk does not boot.

Sources it would read, all present: `DiskIICard` (phases, quarter-track,
motor, LSS read/write state), `DiskImage` (WOZ bit streams, the angular
position — STORAGE-018's drifting platter), `IWMDevice` + `Sony35Drive`
(3.5" side, zone, head), the floppy-sound stamps for seeks. Same cost rule
as the heatmap: nothing on the hot path while the window is closed.

**Acceptance criterion:** to be written with the design — at least: booting
DOS 3.3 shows the head go to track 0 then 17 (the catalog), and the sectors
of each read light in the order RWTS reads them.

<a id="ui-024"></a>

## UI-024 — Text editor: a click on the Apple II Screen places its cursor

**Priority:** 🟢 · **State:** Designed, not built (2026-12-05: the Text
editor's changelog entry of that date says "not built, a backlog entry
holds the design" — this is that entry).

Today a click on the Apple II Screen window gives the keyboard to the Apple
II, by design (DEV § Text editor, "To type to the Apple II, click its
screen"). The idea: an opt-in mode in which that click instead puts the
Text editor's cursor on the character cell under the pointer, so text can
be edited by pointing at the screen itself.

**Design.**

- A setting **`text_editor_screen_bridge`**, default **off** (a click on
  the screen keeps its meaning unless the user asks), with a tick in the
  Text editor's top bar and a palette command.
- Active only when the setting is on, the Text editor window is open and
  the **Text tool is armed** (`TextEditor` tool `Type`). Not on the 3D Voxel
  view, not when a card's own picture is on the monitor (a Videoterm, an
  UltraTerm, a VidHD: `Apple2Display::cardVideoOnScreen`), not on a Card
  Monitor tab, and not when the screen shows no text (graphics without
  MIXED, or a MIXED click above row 20) — those clicks keep today's meaning.
- The **left** click on the Apple II Screen picture is mapped through the
  screen rectangle (`screenRectMin` / `screenRectMax`) to a cell: 24 rows,
  as the FujiNet configuration click already maps rows
  (`MainWindow_Screen.cpp`, `activateFujiNetConfigHost`), and 40 or 80
  columns as the screen shows them (`textpaint::ScreenText`: the page and
  width on screen). The bezel margin is outside the rectangle, so a click
  there maps to nothing.
- It calls a new **`TextEditor::placeCursorFromScreen(int x, int y)`**: the
  editor switches to the page and width on screen (the same rule as a true
  open, `pageToOpenOn`, and only with an empty undo history or after
  saying so — the switch clears it), places its cursor there
  (`placeCursor`), and **focuses its window** by its identity
  (`ImGui::SetWindowFocus("###TextEditor")` — the window title is
  `<catalog title>###TextEditor`), so the next key types into the page.
- `MainWindow::onMouseButton` **skips the Mouse Card routing** for that
  press (and its release), so the guest's mouse sees no click; the
  pointer-capture rules (`MouseGrab.h`: no capture on a left click, the
  middle click and Ctrl+Alt+G) are unchanged, and a captured pointer
  (mouse grabbed) disables the bridge: the click is the guest's.

**Acceptance criterion:** with the setting on and the Text tool armed, a
left click on cell (x, y) of a 40- and an 80-column text screen puts the
editor's cursor on (x, y) of the page on screen, the window focused, and
the next key writes that cell's byte; the guest's mouse sees no button
event; with the setting off, or the Voxel view, a card picture or a
graphics screen, the click behaves exactly as today. A pure mapping
function (screen point + rectangle + `ScreenText` → cell or none) pinned in
`text_art`; the routing decision pinned beside `MouseGrab.h`'s policy test.

<a id="ui-025"></a>

## UI-025 — About POM2 artwork

**Priority:** 🟢 · **State:** Owner selection after the release.

Review the local `pic/propositions-about/comparatif.jpg` in the context of
the existing Help → About POM2 dialog. The sheet shows *Archive restaurée*,
*Catalogue rétro*, *Lueur du moniteur*, *Sérigraphie* and *Pixel art*.
The folder also holds four alternatives to the archive image, including
the ADT crops. Preview the shortlist at the dialog's current 220-unit
image width before choosing a variant and crop.

**Acceptance criterion:** Record the selected image, crop and credit.
Check that the photo and attribution remain legible alongside the about
text at normal and high DPI. Verify the asset is present in any package
that adopts it.

<a id="ui-026"></a>

## UI-026 — Keyboard navigation and contrast

**Priority:** 🟢 · **State:** To verify after the release.

Recheck the accessibility notes from the 2026-11-18 report against the
current build. Walk through opening a disk, changing a setting and closing
a dialog using the keyboard. Check focus visibility in the existing
theme and whether normal Apple II typing resumes when the screen takes
focus. The screen narration work is tracked in [UI-020](#ui-020).

**Acceptance criterion:** Record which controls are unreachable or hard
to see, which keys reach the guest, and whether a navigation binding, a
contrast adjustment or both would resolve the observed problems.

<a id="ui-027"></a>

## UI-027 — Named configuration profiles selectable at launch

**State** implemented on 2026-12-07 for GROUiK (French Touch), who requested
it on 2026-12-05 (`c0be43c5`); the acceptance run below is not recorded.

Save all current emulator settings under a name, including the Apple II
model, expansion cards, display settings, emulation speed and active layout.
Load a profile from the UI or select it at launch with one command-line
option. GROUiK uses PAL for everyday development, a very slow setup for
some development tasks, and a mouse-equipped setup for *Blazing Paddles*.
He also suggested shipping a few simple profiles with common cards and a
minimal layout.

The [current desktop settings](../USER-GUIDE.md#screenshots-and-settings)
store preferences and docking in `state.cfg` and `imgui.ini`. A launcher can
select a separate configuration directory and pass `--speed` explicitly.

**Named configurations.** Use Machine → Save configuration profile as… to save a
configuration, and Machine → Open configuration profile… to restart with it.
The same dialog can reopen the default configuration. Each named profile
has its own settings and docking files and can be selected at launch with
`--config-profile NAME`.

**Acceptance criterion.** Save distinct profiles from the UI and launch POM2
with each name. Verify that machine, cards, display, active layout and speed
match the selected profile. Verify that the UI can also load a saved profile.

<a id="ui-028"></a>

## UI-028 — Shortcut to toggle normal and last non-normal speed

**State** implemented on 2026-12-07 for GROUiK (French Touch).

F4 switches between 1× and the last non-normal speed selected since launch.
A developer can run a load at normal speed and switch back to slow motion at
the right moment. Ctrl+S remains available to Apple II programs. The
`disk_turbo_speed` test covers slow motion, fast pacing, MAX and the disk
turbo override.

**Acceptance criterion.** Select a slow speed and press the shortcut twice
while the machine is running. The first press restores 1× and the second
restores the selected speed. Repeat at a faster speed and after selecting
a different non-normal speed to verify that the shortcut recalls the latest one.

<a id="ui-029"></a>

## UI-029 — Apple II file viewers and host formats in Disk contents

**State** Navigation and file previews implemented. See the format inventory for verified examples, fidelity limits and remaining qualifications. Music playback and archive browsing are separate increments.

Use the existing **Disk contents** window. Its [graphics and document format inventory](disk-contents-formats.md) records the viewer targets. The reference is the
[A2FileCmd 1.0 manual](https://github.com/habib256/a2filecmd/blob/70d60f4449857016d14150433fe7f2e652250b23/docs/MANUAL.md)
shipped with the same version as POM2's XL disk. Track navigation, native
preview and extraction individually for each profile in the manual. A file
that opens in hex still needs its own native preview qualification.

| Increment | User-visible result | Acceptance example |
|---|---|---|
| Directory navigation | Browse ProDOS directories. Extract a disk-image file to the host and open it directly in POM2. | `disk_catalog_navigation` extracts and opens six images individually and checks DiskCopy checksums. |
| Text, programs and office files | Add AppleWorks WP, DB and SS, Business BASIC, LISA, PFS, VisiCalc and the other documented readers. | Show saved fields and cell coordinates, verify a known listing, and exercise a malformed record. |
| Pictures, animation and fonts | Cover Extasie, Arlequin, Print Shop, Newsroom, HGR/DHGR variants and the other XL profiles. | Use the original renditions as pixel references. Test a Purplesoft pair with its companion present and missing. |
| Music | Play the documented MB1, PT3/TurboSound and Electric Duet profiles. | Verify a known passage against its channel events and preserve the original module on extraction. |
| Archives | Navigate and extract supported ShrinkIt, Binary II, BinSCII, Squeeze/ACU, AppleSingle and MacBinary members. | Check member bytes against an independent extractor and identify omitted forks and unsupported compression. |

The manual distinguishes direct DOS viewing from files first extracted to
ProDOS. Preserve those limits in the reference matrix. The
[seven additional profiles](https://github.com/habib256/a2filecmd/blob/70d60f4449857016d14150433fe7f2e652250b23/docs/V1-FORMATS.md)
also distinguish a static preview from full playback or recalculation.

- Reuse POM2's PT3 decoder and playback from AY Keyboard so a module can
  play from the selected disk. Check representative Extasie files to
  identify their data and the formats that host software can open.
- Offer host-readable versions through **Extract to…** when a conversion is
  available. Keep the original bytes available as an extraction choice.

**Acceptance criterion.** A PT3 module plays from **Disk contents**. A
representative Extasie file has an in-app preview and an export that opens
in the corresponding host software. Check each added format against a
reference file and verify that original-byte extraction still round-trips.

<a id="ui-030"></a>

## UI-030 — Import a host file into the disk from Disk contents

**State** implemented 2026-12-14.

**Import file…** uses the disk tools' file-type handling and filesystem
writers on raw and 2IMG disks with one DOS 3.3 or ProDOS filesystem. The
current catalogue directory is the ProDOS destination. Successful writes
refresh the catalogue and reload eligible mounted media.

**Acceptance criterion.** Import a file, find it in **Disk contents** and
open it from the Apple II. A read-only disk, insufficient space or a refused
replacement leaves the existing files intact.
