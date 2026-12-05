# Backlog — Integration validation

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
| [VALIDATION-001](#validation-001) | 🟡 | Needs hardware oracle | Disk II opposing-magnet response on a real //c |
| [VALIDATION-003](#validation-003) | 🟡 | Partial: automated boot/gameplay checks | Spiradisc / RWTS18 |
| [VALIDATION-008](#validation-008) | 🟡 | Needs hardware, or a dump or a manual | Disk II and Z80-card facts the 2026-12 hunts left at grade F |
| [VALIDATION-004](#validation-004) | 🟢 | Needs oracle: hardware or MAME romsets | DOS 3.1 / 3.1.1 `]` anomaly |
| [VALIDATION-005](#validation-005) | 🟢 | Unknown: GUI-only, retest on the current release | A2 File Cmd one-in-three GUI-only DHGR failure |
| [VALIDATION-007](#validation-007) | 🟠 | Ready | A wide three-way corpus: POM2, MAME, AppleWin — //e, //c, PAL |
| [VALIDATION-009](#validation-009) | 🟢 | Verify after the release | Additional WOZ fixtures |

<a id="validation-006"></a>

## VALIDATION-006 — Headless compatibility corpus with a published pass rate

**Priority:** ✅ · **State:** Done 2026-11-06, removed from the active task index on
2026-11-13 — `pom2_corpus`
([tests/corpus/README.md](../../tests/corpus/README.md)); first pass rate
recorded in [corpus-2026-11-07](../audits/corpus-2026-11-07.md). Retained
here for stable incoming links.

**Delivered.** `pom2_corpus` runs `tests/corpus/corpus.manifest` through the
SDK facade (`pom2::Core`): a profile, the devices and media, a script of
`run` / `key` / `type` / `check`, a frame hash per check compared with
`tests/corpus/corpus.expected`, a pass rate over titles and over checks,
`--bless`, `--frames`, `--report`. Media are copied before they are mounted;
absent media, absent firmware and firmware other than the recorded run's are
skips with the reason. ctest runs the `ci` titles (`corpus_ci`: DIX's menu and
its first part) and the grammar (`corpus_manifest`). The first manifest is
DIX in automatic mode (16 checks, one per part over 26.5 emulated minutes, in
~22 s), DIX's menu, the author's four tracked titles and A2 File Cmd's two
media, and Digidream from the test-media archive: 8 titles, 24 checks, 100 %
on `5a3bbefd`. Reverting the Mockingboard's `syncToCpuCycle()+1` (the
OLDSKOOL fix, 2026-09-02) fails 15 of DIX's 16 checks, so the corpus sees a
one-cycle device-timing regression.

**Left for later, by name:** the `docs/test_corpus.md` titles whose media are
not in the tree or the archive (DROL, the Purplesoft and Extasie disks); the
remaining protected titles beyond the optional protected corpus; and the check
itself stays a *change detector*. Whether a frame is right was decided by eye
when it was blessed, and audio is not compared at all.

**Acceptance criterion:** One command boots every title of a declared
manifest headless on its profile, records a screen hash after a fixed number
of frames (plus optional scripted keys), compares with the stored expectation
and prints a pass percentage. It runs from CI or by hand on a release
candidate, and the result for each version is recorded in `docs/audits/`.
Titles whose media are not tracked are skipped with a reason, not failed.

**Evidence:** today compatibility is shown title by title (`docs/test_corpus.md`,
`docs/audits/protected-disks-2026-10-12.md`, the DIX probes); there is no
number to compare between versions, and VALIDATION-003's captures live in a
scratch directory.

- Start with **DIX** (Core), then `docs/test_corpus.md`, then the
  protected-disks set once VALIDATION-003 records its WOZ SHA-256s.
- Reuse what exists: `pom2_headless`, `hdv_boot_dump` and the DIX probes
  (`cmake --build build --target probes`), the AI control server's
  `/screen` hash.
- Copy any tracked image before booting it with writes enabled (CLAUDE.md,
  media write default).

<a id="validation-001"></a>

## VALIDATION-001 — Disk II opposing-magnet response on a real //c

**Priority:** 🟡 · **State:** Needs a hardware oracle ([triage 2026-10-28](../audits/backlog-triage-2026-10-28.md)): a real //c, PH1→PH3 gaps of 4…512 cycles while the motor coasts.

**Acceptance criterion (after revalidation):** Record whether a real //c head moves under the cited opposing-magnet sequence while the internal motor coasts.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-131). Original dates and estimates are retained below.

Closed the same day (CHANGELOG, "The hunt's leftovers"). One thing only real
hardware can settle: POM2 now cancels a Disk II step whose opposing magnet
comes on within 256 CPU cycles, which is what keeps the //c's SmartPort
addressing pattern (`$CA80`: PH1, then PH3 four cycles later) from moving the
internal head. A real //c with the internal motor still coasting would show
whether its head moves there; if it does, the cancel is the divergence to
remove (`DiskIICard::seekPhaseW`, `kStepperResponseCycles`).

**2026-10-27 research.** MAME moves the head at once on PH1 and leaves it
there when PH3 joins (`floppy.cpp` `seek_phase_w`: an opposing pair is
`default: return`), so in MAME the //c's SmartPort addressing does step the
coasting internal head — MAME has no mechanical inertia. AppleWin defers
every step 10 cycles and then evaluates the magnets as they stand
(`Disk.cpp` `ControlStepper` / `ControlStepperDeferred`, GH#1110 citing
Sather UTAIIe pp. 9-12/13), so PH1 then PH3 four cycles later moves
nothing, as POM2's cancel does. BMOW confirms the phase lines are shared by
every drive on the port and that SmartPort enable is PH1+PH3 with PH2 low.
No source gives a measured minimum on-time; the cancel stays, pending a
real //c.

<a id="validation-003"></a>

## VALIDATION-003 — Spiradisc / RWTS18

**Priority:** 🟡 · **State:** Partial ([triage 2026-10-28](../audits/backlog-triage-2026-10-28.md)): milestones reached on 2026-10-27; since 2026-11-09 `tests/corpus/protected.manifest` pins Captain, Prince and Bandits with their SHA-256s; later levels and a hardware comparison remain.

**Acceptance criterion (after revalidation):** Run the named protected titles on real WOZ images and record weak-bit/spiral behavior against their expected boot result.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-2299). Original dates and estimates are retained below.

- 🟡 **Spiradisc / RWTS18** (*Captain Goodnight*, *Prince of Persia*) — spiral
  tracking + weak bits to validate on real WOZ images. → `Gap #9/#10`. The
  **model** landed 2026-09-07: a flux gap past MAME's 16 µs
  amplifier-freakout time now produces one hash-drawn blip per zone per
  revolution, so a weak-bit protection is a coin toss instead of a constant,
  and a track with no flux at all answers read-amplifier noise instead of
  hanging the guest's `LDA $C08C,X / BPL`.

The [protected-disk report](../audits/protected-disks-2026-10-12.md) records
Captain Goodnight side A/B reaching gameplay and Prince of Persia side A
reaching its first dungeon room on WOZ captures. The Captain capture includes
half-track positions; the selected PoP capture has whole tracks only, so its
boot does not validate quarter-track behavior. Later levels/PoP side B,
completion, other captures and physical-hardware comparison remain unverified.
These are dated manual observations, not automated protection goldens.
Rerun on 2026-10-27 after the Disk II stock-time change: the same
milestones reproduced (audit, "Rerun 2026-10-27").

**2026-11-09:** [protected.manifest](../../tests/corpus/protected.manifest)
records these media's SHA-256s and replay scripts, including Captain's side-B
swap. Three titles / nine visually reviewed checks pass (Captain, Prince,
and Bandits); Bandits adds a real INFO-v3 FLUX capture, with reads observed
on all 19 FLUX positions during boot. [Evidence and scope](../audits/core-consolidation-2026-11-09.md).
Later gameplay and hardware comparison remain outside these checks.


<a id="validation-004"></a>

## VALIDATION-004 — DOS 3.1 / 3.1.1 `]` anomaly

**Priority:** 🟢 · **State:** Needs an oracle ([triage 2026-10-28](../audits/backlog-triage-2026-10-28.md)): real ][+ hardware, or MAME once `apple2p` romsets are installed locally.

**Acceptance criterion:** Boot both masters on an oracle; record whether the `]` loop with the head swept to half-track 66 is the disk (an Integer-BASIC HELLO on an Applesoft ][+) or POM2.

**Evidence:** [original report](../archive/todo-2026-10-05.md), bug hunt #3 (2026-09-07). Every DOS 3.2 image boots. `DOS13SEC.DSK` is separately known to carry a hand-modified boot0 — a disk defect. Recovered 2026-10-07.

<a id="validation-005"></a>

## VALIDATION-005 — A2 File Cmd: one-in-three GUI-only DHGR failure

**Priority:** ✅ · **State:** Closed 2026-11-19 — not reproduced on A2 File Cmd 1.0 (six runs); removed from the active index.

**Acceptance criterion:** Reproduce or refute `DHGR.RAW: not an image` followed by a corrupt HGR in the GUI with A2 File Cmd 1.0, on a copy of `hdv/A2FILECMD-PRODOS-XL-65C02-enhanced-1.0.2mg` (the 0.9.5 image is no longer in the tree).

**Evidence:** [original report](../archive/todo-2026-10-05.md), "Retour A2FC 2026-09-09": seen in the GUI only, once in three, on 0.6.8; never headless, card or not; same bytes in RAM. Points after `Apple2Display::render` or at GUI timing. Recovered 2026-10-07.

**Closed 2026-11-19 — not reproduced.** The GUI (`build/POM2 --preset iie`,
an isolated `HOME`, fresh-install settings: Composite OpenEmulator GPU) was
driven six times through the AI control server on a fresh copy of the 1.0
image: `DEMO/PICTURES/CARDS/DHGR.RAW` opened by RETURN, the load (~12 s)
waited for, the screen taken with `/screen.ppm`. All six: no `not an image`,
the sixteen-colour double hi-res card, the same frame hash
(`9c58f47f4b1e74c2`). **Limit:** `/screen.ppm` is POM2's CPU render, not the
GPU-presented window — the stage the 2026-09-09 report pointed at — so a
presentation-only fault would not show in this test; the report itself was
against A2FC 0.6.8. Reopen on a new sighting with the window captured.

<a id="validation-007"></a>

## VALIDATION-007 — A wide three-way corpus: POM2, MAME, AppleWin — //e, //c, PAL

**Priority:** 🟠 · **State:** Ready (2026-11-23).

The [three-way round of 2026-11-23](../audits/protected-woz-three-way-2026-11-23.md)
covered 37 protected woz-a-day titles on //e and ][+, judged by eye at 45-90 s.
The tooling now exists:
- `tools/libretro_corpus.py` drives POM2 and AppleWin's libretro cores;
- a MAME runner takes a snapshot at a given emulated second;
- a Lua debugger probe logs a loader's branches in MAME.

**Work:**
- Hundreds of titles (woz-a-day by machine, with each item's own boot
  notes).
- A //c MAME set assembled from POM2's //c dump plus `342-0132-c.e12` from
  RetroBIOS `apple2e.zip`.
- The PAL machines.
- An automatic verdict (text-page witness plus a per-title expected screen)
  instead of the eye.

Every title POM2 alone fails gets a domain entry. Every title MAME or
AppleWin alone fails is recorded there as evidence.

**Acceptance criterion:** a published table of at least 200 titles across
][+, //e, //c and PAL, with a pass count per emulator. The tool lives in
`tools/`, and each POM2-only failure is filed.

<a id="validation-008"></a>

## VALIDATION-008 — Disk II and Z80-card facts the 2026-12 hunts left at grade F

**Priority:** 🟡 · **State:** Open. Each is marked `[F]` in the code with
what would settle it ([audit § 5](../audits/bug-hunt-2026-12-04.md)).

Needs a real machine:

- the **written width of a half-track write** on a sector image (the SA400
  manual gives the straddle-erase geometry, not what a neighbouring track
  reads back);
- the **//c's own drive with no disk** — what the write-protect sense
  reads (the Disk II card case is settled: AppleWin issue #1433);
- the **write-protect latch with the motor off**;
- where an **ALTCHAR change thrown during HBL** takes effect.

Settled from documents on 2026-12-05: **which flip-flops** Sather's
"DRIVES OFF forces the control flip-flops to clear" names — the 74LS174's
six (sequencer state + read-pulse synchroniser), whose clear is the 556's
MOTOR ON output, on page images of Apple's drawing 050-0005-01 and Sather's
Fig. 9.8; the phase latches are not on that net ([A] AppleWin issue #926).
Now [B] in `DiskIICard_Sequencer.cpp` (`clearSequencerFlipFlops`), pinned by
`diskii_drives_off`; DEV.md § Flux-event view has it.

The owner's decision it left: the card's data register **holds** its byte
into the enable (Sather p. 9-13 item 4, the drawing's gated clock), and POM2
still zeroes it at enable and at RESET, as MAME does. Holding it was tried:
every disk test passed, but the corpus's `deater-hectic` raster checks moved
(the demo runs, its disk timing shifts a few cycles). Adopting it means
re-recording those two frames — the owner's call, not a test's
(`lssStart`, `src/DiskIICard.cpp`). Also open: the //c's IWM at enable ([F]).

Needs a dump or a manual:

- **SoftCard DIP switches** are not modelled;
- the **ALS CP/M Card's bank-0 map**: PROM U26 is not dumped.

Not a measurement: the **×16 sound ceiling** (`kHostPacingSoundCeiling`) is
a judgement, the owner's to confirm or move.

**Acceptance criterion:** each line either raised from F with its source in
the code comment, or kept with the reason it cannot be.

<a id="validation-009"></a>

## VALIDATION-009 — Additional WOZ fixtures

**Priority:** 🟢 · **State:** Verify after the release.

The 2026-11-18 report points to an Applesauce test set and izapple2's
tricky WOZ samples. Its community notebook could not confirm the first
set's location. Locate the originals, record their revision and usage
terms, and compare the documented edge cases with the current WOZ tests
and [protected corpus](../test_corpus.md).

**Acceptance criterion:** For each usable sample, record the expected
behaviour and its source. Add the smallest fixture that fills a documented
gap. Record the outcome if the search yields no usable new case.
