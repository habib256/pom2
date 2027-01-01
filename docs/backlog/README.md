# Backlog — how it works

[Planning index](../../TODO.md) · [Scope decisions](../decisions/project-scope.md)

`TODO.md` is the action queue, sorted by what unblocks each task. The domain
files in this directory own every task's state, acceptance criterion and
evidence. [possibilities.md](possibilities.md) holds ideas that are not tasks.

## Task lifecycle

- **To verify:** reproduce or refute a dated report on current main; record the command, result and revision.
- **Ready:** confirmed scope, priority and acceptance test; dependencies resolved.
- **In progress:** record the branch and remaining validation in the domain entry.
- **Blocked:** name the missing dependency or decision and the condition that unblocks it.
- **Frozen:** schedule only for a named software need or an explicit request; define the acceptance tests before implementation.

Priorities are inherited from the original TODO. An older report is **To verify**,
not a confirmed defect: reproduce it on current main before implementing. If it is
already resolved, retire the entry and link its resolution in the changelog.

A task has one stable ID and one domain entry. Link to it from other domains
instead of duplicating it. Keep its title, priority, state, acceptance criterion
and evidence together. When shipped, remove it from the active backlog and
record the result and rationale in [CHANGELOG.md](../../CHANGELOG.md).
A ruled-out feature belongs in the scope decisions.

## Evidence and decisions

- [Backlog triage of 2026-10-28](../archive/backlog-triage-2026-10-28.md) — the verdicts behind this queue.
- [Emulation parity dashboard](../audits/emulation-parity.md) — fidelity references; revalidate the affected row after an implementation change.
- [Risk measurements from 2026-09-05](../archive/todo-risk-2026-09-05.md) — historical measurements, not today's coverage.
- [Original TODO snapshot](../archive/todo-2026-10-05.md) — full reports, completed tasks and their proof, preserved during this migration.
- [Integration corpus](../test_corpus.md) — real software and validation procedures.
- [Scope and standing decisions](../decisions/project-scope.md) — core/supported/frozen, intentional divergences and excluded projects.

## Maintenance

Recheck old source citations before acting. A migration is not proof of a
bug, a completed task, or a current CI result. Acceptance tests should fail
against the reverted defect; a successful command alone is insufficient.
Historical snapshots remain unchanged after migration. New audit evidence
belongs in `docs/audits/` and the task links to it.

## Already done — do not schedule again

The batches are in [the archived changelog](../archive/CHANGELOG-pre-1.3.0.md) under
their dates (2026-11-17, -18, -19, -23 and -24).
What they leave behind:

- **Looked at and not done:** Glutton by the true clock alone or by replaying its
  real flux (both fail; it boots from the platter's speed drift, STORAGE-018).
- **Looked at and rejected:** Tom Harte's `rockwell65c02` and `synertek65c02` sets:
  redundant on the shared opcodes, and describing chips no POM2 machine has where
  they differ (the Apple's CPU is the NCR65C02).
- VALIDATION-005 was not reproduced on A2FC 1.0. The `$C019` VBL edge was checked
  against Hectic: no change needed. DISPLAY-002's OE-GPU upload costs 0.1 ms a
  frame and is kept.
- The final locked host-folder flush after four captures (STORAGE-014) is an
  explicit, tested limit: [evidence and limits](../archive/core-priorities-2026-11-17.md).

Do not schedule these again: heap-backed DiskImage storage (STORAGE-003),
compatibility corpus (VALIDATION-006), input bindings/controllers, browser
file import, screen text/PNG/firmware guidance/CRT preview (UI-011–014),
Porte-Parole and E-Z Color integration. Closed domain anchors remain for
incoming links. The November 16 test-audit fixes include named ctest inventory,
Windows atomic-file coverage, stronger assertions, and the audio buffer ladder.
The round-2 skip detector is already broadened; its old blind spots are not
an instruction to implement another detector.

The [2026-10-28 triage](../archive/backlog-triage-2026-10-28.md),
[round-2 hunt](../audits/bug-hunt-2026-11-01-round2.md), and
[November 9 consolidation](../archive/core-consolidation-2026-11-09.md)
remain historical evidence. Missing media are separate from missing
implementation (the repaired Service Disk is in the test media since 2026-11-19). Gates G2–G5 and RELEASE-003–007
mostly call for a fresh candidate run, not new CI systems.
