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
| [VALIDATION-007](#validation-007) | 🟠 | Boot survey complete | A wide three-way corpus: POM2, MAME, AppleWin — //e, //c, PAL |
| [VALIDATION-009](#validation-009) | 🟢 | Verify after the release | Additional WOZ fixtures |

<a id="validation-006"></a>

## VALIDATION-006 — Headless compatibility corpus with a published pass rate

**State:** Done 2026-11-06: `pom2_corpus` ([README](../../tests/corpus/README.md), [first pass rate](../audits/corpus-2026-11-07.md)). **Limits:** a change detector, each frame judged by eye when blessed; audio is not compared; `docs/test_corpus.md` titles with no media in the tree or the archive are not covered.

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

**State:** Closed 2026-11-19: not reproduced in six GUI runs of A2 File Cmd 1.0. `/screen.ppm` is the CPU render, so a fault of the GPU window alone would not show. Reopen on a new sighting with the window captured.

<a id="validation-007"></a>

## VALIDATION-007 — A wide three-way corpus: POM2, MAME, AppleWin — //e, //c, PAL

**Priority:** 🟠 · **State:** Boot survey complete (2026-12-15).

The [200-title audit](../audits/woz-matrix-2026-12-15.md) extends the
[37 protected disks](../audits/protected-woz-three-way-2026-11-23.md).
It covers 50 disks per profile and records text-page checks and screenshots
at 30, 60 and 120 seconds. AppleWin lacks a //c profile. Across the other
150 titles at 120 seconds, POM2 displayed a screen on 149, MAME on 148
and AppleWin on 147. POM2 and MAME each displayed 50/50 on //c.

No POM2-only missing screen at 120 seconds required a domain entry.
The audit records the other differences and cases where the screen
asks for another disk or waits for input. Playability remains unmeasured.
The [runner and regression check](../../tests/corpus/README.md#three-emulator-woz-matrix)
use disk and frame hashes to compare the same software across builds.

<a id="validation-008"></a>

## VALIDATION-008 — Disk II and Z80-card facts the 2026-12 hunts left at grade F

**Priority:** 🟡 · **State:** Open. Each is marked `[F]` in the code with
what would settle it ([audit § 5](../audits/bug-hunt-2026-12-04.md)).

Needs a real machine:

- **what is left after a half-track write**: the width is documented (Shugart
  ES 30172-0: about 73 % of each neighbour's is rewritten or erased; see
  `DiskImage::betweenTracks`), not whether the rest of a neighbour still
  decodes, nor what the half track itself reads back;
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
- the **ALS CP/M Card's bank-0 window end** ($E000 or $F000): U26 has been
  dumped and confirms the map, not the end; it takes a real card (DEV § ALS).

Not a measurement: the **×16 sound ceiling** (`kHostPacingSoundCeiling`) is
a judgement, the owner's to confirm or move.

**Acceptance criterion:** each line either raised from F with its source in
the code comment, or kept with the reason it cannot be.

Test idea, `cpu_real_chip_trace`: replay a cut of real 6502 / 65C12 / R65C02 bus captures through the core, a grade A gate.
Origin: [hoglet67/6502Decoder](https://github.com/hoglet67/6502Decoder) @ `c32dd600`, `test/*/reset.bin.gz` and release `test_data`, `extended_tests.zip`.
Open first: the licence of the captures. They hold BBC ROM bytes, so fetch them, never commit them.

<a id="validation-009"></a>

## VALIDATION-009 — Additional WOZ fixtures

**Priority:** 🟢 · **State:** Verify after the release.

Two sets, found by the research of 2026-11-18 and not opened yet: "a set of
test disk images", linked from [Applesauce's WOZ page](https://applesaucefdc.com/woz/)
(`http://evolutioninteractive.com/applesauce/woz_images.zip`), and izapple2's
"tricky woz images beyond the official test suite"
([notes](https://git.applefritter.com/Apple-2-Tools/izapple2/src/branch/master/woz_test_images/notes.txt)).
Record their revision and usage terms, and compare the documented edge cases
with the current WOZ tests and [protected corpus](../test_corpus.md).

**Acceptance criterion:** For each usable sample, record the expected
behaviour and its source. Add the smallest fixture that fills a documented
gap. Record the outcome if the search yields no usable new case.
