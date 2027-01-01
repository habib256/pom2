# Backlog — Architecture and tooling

[Planning index](../../TODO.md) · [Scope decisions](../decisions/project-scope.md)

States, the recheck before acting and the rule for frozen work: [README.md](README.md#task-lifecycle).

## Task index

| Task | Priority | State | Subject |
|---|---|---|---|
| [ARCH-016](#arch-016) | 🟡 | Partial: links and task identities | Documentation drift checker |
| [ARCH-004](#arch-004) | 🟠 | Partial | Six file-size ceilings were raised by the two hunt rounds, and the owed splits are still owed |
| [ARCH-009](#arch-009) | 🟠 | Partial: Uthernet panel only | Remaining ImGui panel concurrency coverage |
| [ARCH-003](#arch-003) | 🟡 | Partial | ThreadSanitizer: the GUI half is still open. |
| [ARCH-008](#arch-008) | 🟡 | Partial: both seams landed, the three DLGR sites not driven yet | `hgrpaint/` has no headless harness |
| [ARCH-010](#arch-010) | 🟡 | Confirmed open (not a release blocker) | Scattered config |
| [ARCH-011](#arch-011) | 🟡 | Needs decision | `stateMutex` shared CPU+UI |
| [ARCH-007](#arch-007) | 🧊 | Frozen — triage 2026-10-28 (won't do) | Z80/SoftCard cleanup backlog |
| [ARCH-012](#arch-012) | 🟢 | Confirmed open (not a release blocker) | Inconsistent `pom2::` namespace |
| [ARCH-013](#arch-013) | 🟢 | Confirmed open | Legacy M6502 style |

<a id="arch-016"></a>

## ARCH-016 — Documentation drift checker

**Priority:** 🟡 · **State:** Partial — explicit links and task identities checked in CI.

`tools/check_doc_refs.sh` runs with its negative-control `--self-test` in the Linux
CI job, before build dependencies. It scans root
Markdown plus `docs/backlog/`, `docs/decisions/` and `docs/audits/` recursively, fenced
examples excluded, and checks local links and fragments, unknown task IDs and duplicate
definitions; no other `docs/` page is scanned. A leading task ID in
a backlog heading defines that task; index rows and mentions do not. Removing an
active entry requires retaining its ID in CHANGELOG. `--root` permits isolated
fixtures without modifying the working tree.

**Remaining scope, deferred:** Typed references to registered ctest names and
`SlotCardCatalog` keys need an explicit document convention before enforcement.
Backticks in prose also name executables, source symbols and abstraction-catalog
keys, and audits intentionally record historical names. Inferring their types
would introduce false positives. A future ctest check should consume configured
CTest JSON and account for platform-conditional tests, rather than parse CMake.

**Limits:** This is a reference guard, not a semantic prose audit. It does not
infer whether the same ID was historically used for two different subjects,
whether index/body status agrees, or whether hardware descriptions agree.
CHANGELOG citations preserve closed IDs; they are not canonical definitions.

<a id="arch-004"></a>

## ARCH-004 — Six file-size ceilings were raised by the two hunt rounds, and the owed splits are still owed

**Priority:** 🟠 · **State:** Partial ([triage 2026-10-28](../archive/backlog-triage-2026-10-28.md); revalidated 2026-11-13): Memory and ImageWriter splits landed, and the DiskImage WOZ writer is out (2026-11-05 — see below). Owed: `Apple2Display.cpp` (`hgrpaint/HgrPaintEditor.cpp` was split on 2026-11-28 — layout and dialogs into `HgrPaintEditor_Layout.cpp` / `HgrPaintEditor_Dialogs.cpp` — and left the budget file); ceilings with slack to lower on 2026-12-09: `Apple2Display.cpp`, `DiskIICard.cpp`, `ProDOSVolume.cpp`, `W5100Device.cpp`.

**Acceptance criterion (after revalidation):** Split the identified responsibilities without increasing file-size ceilings; preserve the affected printer, media and snapshot tests.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-925).

<a id="file-size-debt"></a>The ceilings in `tools/file_size_budget.txt` were raised to the
exact sizes of the day instead of splitting (ruling
[R4](../decisions/project-scope.md#standing-rulings); not a release blocker), so the
ratchet fails on the next line a file gains. Passing a ceiling does not prove the
architectural debt is resolved. `M6502.cpp` was raised too and has no seam named here.

Already split: the `Memory.cpp` snapshot trailer (`MemorySnapshot.cpp`); the WOZ
writer (`DiskImage_WriteBack.cpp`, flux writes in `DiskImageWozFlux.cpp`), where only
the phase-1 capture (`saveDirty` / `takeWriteBack`) stays in `DiskImage.cpp`.

<a id="arch-009"></a>

## ARCH-009 — Remaining ImGui panel concurrency coverage

**Priority:** 🟠 · **State:** Partial ([triage 2026-10-28](../archive/backlog-triage-2026-10-28.md)): only `Uthernet_ImGui` runs under the replug harness.

**Acceptance criterion (after revalidation):** Run headless ImGui frames during card replug and coordinator capture, detecting recursive-lock deadlocks without timeouts.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-2228).

`stateMutex` is non-recursive: a coordinator capture must not be nested inside an
existing machine lock (`tools/check_coordinator_locks.sh`).

`tests/frontend_device_panel_concurrency_test.cpp` renders real `Uthernet_ImGui`
frames from `DevicePanelCoordinator` snapshots while a second thread swaps Uthernet
I/II cards: a snapshot rendered after its card is destroyed, and captures racing with
slot changes. It passed in
[Linux run 39063373838](https://github.com/habib256/pom2/actions/runs/39063373838).

**Left:** direct `MainWindow` panel routes and the other card panels, separate from
the release Ethernet gate. `session_file_picker` and `drive_rack_interaction` drive
ImGui interactions; they do not prove panels race-free.

<a id="arch-003"></a>

## ARCH-003 — ThreadSanitizer: the GUI half is still open.

**Priority:** 🟡 · **State:** Partial (2026-11-09): headless ImGui panel/replug and drive-rack tests are included in nightly TSan; Linux execution evidence and screenshot/`demodMutex` coverage remain open.

**Acceptance criterion (after revalidation):** Drive ImGui panels, screenshots, slot replug and rewind under TSan without races or deadlocks.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-883).

**In the nightly:** `.github/workflows/ci.yml` selects `frontend_device_panel_concurrency`
and `drive_rack_interaction` in both the TSan test filter and the executable build
list. The drive-rack harness is single-threaded: it does not establish a concurrent
mount/eject contract. Both pass locally under AppleClang 21 TSan (macOS arm64,
RelWithDebInfo, `POM2_SANITIZE=thread`, `POM2_TEST_TIMEOUT_SCALE=6`, `halt_on_error=1`,
`tests/tsan.supp`; 2/2 in 3.46 s, 2026-11-09); the Ubuntu run is not recorded.

**The controller half is done and clean** (2026-08-17): a harness drove the real
thread shape without a GUI: CPU worker; a UI thread running the transport verbs
(rewind scrub/seek/resume, cassette, 3.5" mount/eject, speed, mode toggles, a
`lockState()` read per frame); an AI-server thread doing `lockState()` reads, snapshot
capture/restore and key injection through `kbMutex`; the live miniaudio callback; and
a Mockingboard in slot 4 fed by a guest loop, so the emuCycles AY queue (the one real
CPU-to-audio producer/consumer) is exercised. Zero races. **Caveat:** TSan instruments
the interpreter's hot loop, so the CPU manages ~400-1 400 emulated cycles/s: the *lock
protocol* is covered thoroughly, *emulated execution* thinly.

**What remains:** ImGui panels, `demodMutex` and slot re-plug under load, with the AI
server polling `/screen.ppm`, slot reconfiguration and rewind. [G5-10](release.md#g5)
is what makes a GUI harness possible. ASan+UBSan cannot stand in for it: it returned zero
diagnostics on a tree where code reading found a UI deadlock, two use-after-frees and three
unlocked cross-thread reads
([analysis](../archive/todo-2026-10-05.md#open-and-known-to-be-open)). It would also
retire the two findings that could not be pinned: `saveScreenshot`'s `demodMutex`
ordering, and the threaded half of `disk_path_snapshot`.

<a id="arch-008"></a>

## ARCH-008 — `hgrpaint/` has no headless harness

**Priority:** 🟡 · **State:** Partial ([triage 2026-10-28](../archive/backlog-triage-2026-10-28.md)): the sprite seam landed (`HgrSpriteEditorTestAccess`, `135051ff`); the paint-editor seam too (`HgrPaintEditorTestAccess`, `6be2046d`, 2026-11-28), and the headless ctest `hgr_paint_editor` drives the real editor (`4723e744`, 2026-12-16) — it does not yet drive the three DLGR shadow sites below, nor `clipUsableHere`.

**Acceptance criterion (after revalidation):** Drive editor tools through a headless host stub; share an additive test seam with the sprite editor and POM1.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-2210).

`dhgr_paint_model` pins the free functions of `HgrPaintModel.h`, not `HgrPaintEditor`,
whose state (mode flags, shadow buffer, tools) is private: that is how three
out-of-bounds accesses on the DLGR shadow survived a month with a green suite. Those
three sites are what the harness still has to drive. `hgrpaint/` is shared verbatim
with POM1, so any seam must be additive. For `hgrsprite/`, the byte layer is pinned by
`hgr_sprite_blit`, including the two helpers of the ca65 DHGR export's clipping
(`dhgrExportRowBytes`, `extractDhgrPlanes`), which read past the pair buffer at the UI
maxima without it.

<a id="arch-010"></a>

## ARCH-010 — Scattered config

**Priority:** 🟡 · **State:** Step 1 done 2026-11-19 (variables in `--help`); step 2, one precedence chain, open.

**Acceptance criterion (after revalidation):** Resolve env, CLI, settings and defaults through one documented precedence chain with equivalent behavior on each entry path.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-2245).

- 🟡 **Scattered config** — ruling [R3](../decisions/project-scope.md#standing-rulings): one `Config`
  (env → CLI → Settings → defaults), env vars listed in `--help`. *1 d.*
  Not a release blocker.

**Step 1:** `POM2 --help` ends with an Environment section naming every `POM2_*`
variable the sources read. `cli_kiosk` scans every `getenv("POM2_…")` under `src/` and
fails on one the help does not name. **Step 2 remains:** the precedence is not one rule
today: the token's variable (`POM2_AI_CONTROL_TOKEN`) beats its setting
(`ai_control_token`), while most settings have no variable at all. A single documented
chain is still to be designed, not described.

<a id="arch-011"></a>

## ARCH-011 — `stateMutex` shared CPU+UI

**Priority:** 🟡 · **State:** Needs decision ([triage 2026-10-28](../archive/backlog-triage-2026-10-28.md)): the lock is held across Apply, but the CPU worker is stopped there — close as by-design, or wait for ARCH-003.

**Acceptance criterion (after revalidation):** Demonstrate reduced CPU/UI lock contention under GUI TSan while preserving slot-rebuild and audio synchronization.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-2248).

`MainWindow::plugSlotsFromSettings` (`MainWindow_SlotConfig.cpp`, which takes a
`const pom2::StateAccess&`) holds the lock across plug/unplug, an audio-jitter risk.
Partition long-term, and only after the GUI TSan half above.

<a id="arch-007"></a>

## ARCH-007 — Z80/SoftCard cleanup backlog

**Priority:** 🧊 · **State:** Frozen — [triage 2026-10-28](../archive/backlog-triage-2026-10-28.md). Closed as won't-do: `project-scope.md` classes this list as quality, not correctness, "do not schedule it". Reopen only when someone edits those files for another reason.

**Acceptance criterion (after revalidation):** Choose one cleanup seam at a time and preserve Z80 differential, CP/M boot and snapshot behavior.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-2169).

- 🟢 **Z80/SoftCard cleanup backlog** (2026-07-12 bug-hunt survivors — quality,
  not correctness): SoftCardZ80 SFZ2 blob → `pom2::byteio` putU16/Reader like
  every other card (3 hand-synced layout copies today);
  `softcard_cpm_boot_test` → `pom2::findResource` + `Apple2Display::
  textRowAddress` instead of private copies (6th in-repo transcription of the
  text-row interleave); Z80.cpp decoder dedup: rp-selector switch pasted 8×
  (readRP/writeRP helpers), JR cc's inline condition test vs `ccTest`,
  `memEA` body re-inlined twice for special timings (chargeless
  `indexedEA()` split); drop the per-instruction `mem_` null tests in the
  dmaRun hot loop (guard once at entry). *Done 2026-10-24:* `xlate` is a
  16-entry page table, checked against MAME's chain on all 64 K addresses
  in `softcard_toggle`. Boot test could also pump a public
  controller slice hook instead of re-implementing arbitration.

<a id="arch-012"></a>

## ARCH-012 — Inconsistent `pom2::` namespace

**Priority:** 🟢 · **State:** Confirmed open ([triage 2026-10-28](../archive/backlog-triage-2026-10-28.md)): 375 of 484 `src/` files and 23 of 424 tests used `namespace pom2` then; 459 of 621 and 43 of 505 on 2026-11-13. Not a release blocker.

**Acceptance criterion (after revalidation):** Migrate the selected namespace scope without changing exported API or test behavior.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-2254).

- 🟢 **Inconsistent `pom2::` namespace** — mechanical migration, ruling [R3](../decisions/project-scope.md#standing-rulings). Not a release blocker.

<a id="arch-013"></a>

## ARCH-013 — Legacy M6502 style

**Priority:** 🟢 · **State:** Confirmed open ([triage 2026-10-28](../archive/backlog-triage-2026-10-28.md)); a comment/declaration-only pass, verified by unchanged Harte/Klaus and `display_golden_hash`.

**Acceptance criterion (after revalidation):** Apply targeted style modernization with no CPU timing or semantic changes.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-2257).

- 🟢 **Legacy M6502 style** — FR/EN comments, C-style casts,
  `void(void)`. Targeted `clang-format` + `clang-tidy modernize-*`.

<a id="arch-014"></a>

## ARCH-014 — No getter to assert every clock-bearing device was retuned

**State:** Done 2026-11-17, pinned `device_standard_clock` ([core priorities](../archive/core-priorities-2026-11-17.md)).

<a id="arch-015"></a>

## ARCH-015 — The window's slot hooks are not covered by the slot-config tests

**State:** Done 2026-11-17, pinned `slot_configuration_build` ([core priorities](../archive/core-priorities-2026-11-17.md)). Per-card panel and host-transport wiring stays with ARCH-003/ARCH-009.

<a id="arch-017"></a>

## ARCH-017 — Paravirtual test port: pom2_headless as a 6502 unit-test runner

**State:** Done 2026-11-19: `TestPortCard`, `pom2_headless --test-port`; headers in `tools/testport/`, pinned `testport_card` and `headless_test_port_*`.
