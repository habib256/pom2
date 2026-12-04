# Standing brief — bug hunt

The third standing audit, beside `BRIEF-parite-amont.md` (do the citations
still point at the right code?) and `BRIEF-provenance.md` (what backs a claim
that has no citation?). This one looks for **defects**: what can crash, hang,
corrupt state or make the machine diverge.

To launch a hunt:

> Read `docs/audits/BRIEF-bug-hunt.md` and hunt in **<scope>**.

It was written on 2026-12-03, after a hunt on the core where the brief given
to the reviewers had to be completed four times while they were running. A
reviewer told late does the work twice, or reports before the message arrives.
Everything below is therefore in the brief from the first line.

---

## 1. The scope is narrow and named

One reviewer, one subsystem, with its files listed. The cut used for the core:

| Slice | Files | What to look for first |
|---|---|---|
| CPU | `M6502.*` and its interface to `Memory` | interrupt entry and line sampling, the three resets, WAI/STP, KIL, counters narrower than their use, slice end |
| Memory | `Memory.*`, `MemoryWatch.cpp`, `MemoryVideoLog.cpp`, `MemoryBeamView.cpp`, `Keyboard.*`, `PaddleInputs.h` | a derived gate or fast-path table left stale after a switch, reset, profile switch, restore or diversion; bank indexes; the video log's bounds |
| Loop and threads | `EmulationController*`, `ThreadGuard.h`, `HostPacing.h`, `ProfileSwitch.cpp`, `ProgramLoad.h` | state touched without `stateMutex`, lock order, lost wakeups, catch-up after a host sleep, a card freed while another thread holds it |
| Capture and restore | `Session*`, `ZlibStream.*`, `MachineSnapshot.*`, `RewindBuffer.*`, `SnapshotIO.*`, `InputRecording.*` | a length trusted before its bound, a restore that fails halfway, state saved and not restored, cycle stamps against a moved counter |
| Bus, timers, beam | `SlotBus.h`, `SlotPeripheral.h`, `Via6522.h`, `DiskIICard.*`, `IWMDevice.*`, `BeamPosition.h`, `CpuClock.h` | an unsigned delta when a stamp is ahead of now, a per-cycle catch-up loop over a huge delta, an IRQ left asserted or lost, a zero clock |

Out of scope unless asked: accuracy opinions against another emulator, and
anything about the IIgs (a different machine; `pom2gs` handles it).

## 2. Read-only, and no build

Several reviewers share one tree and the machine is short of RAM: a reviewer
edits nothing and builds nothing. They may run a binary already under
`build/`. Whoever launched the hunt applies the fixes and the corrections,
after checking each one against the code — a reviewer's report is a claim,
not a patch.

## 3. A finding is verified, or it is not reported

Before a candidate goes in the report the reviewer reads its **callers** and
the **tests** that already cover it. The report gives, most severe first:

- `file:line`;
- the concrete scenario — the inputs or state, then the wrong outcome;
- the confidence, in these words: **confirmed by reading**, **reproduced**,
  or **plausible** (and then what stops it from being confirmed);
- the smallest fix.

And it says plainly **what was examined and found sound**. "Nothing found" in
a subsystem that has been through earlier hunts is a result; a finding
invented to justify the pass costs more than it is worth.

## 4. Every claim about the hardware is graded and sourced

The grades are the repository's convention (`CLAUDE.md` § Conventions). A
finding or a fix that rests on how the real machine behaves states its grade
and its exact source, and a host-side defect (undefined behaviour, a bound, a
race) needs none.

- **Fetch the source; do not recall it.** Quote the page, section or figure
  actually read. A grade-D source names its revision.
- **Say how it was read**: page image, OCR text, a transcription, someone
  else's quotation. An OCR text loses page heads, swaps `0`/`O`, `1`/`l`,
  `5`/`S`, `8`/`B`, and drops the bars and primes of active-low signals — a
  figure that matters is read on the page image.
- **The rank is a presumption, not a verdict.** A primary document can be
  wrong (a typo, a bad table, a later erratum) or misread. When a higher
  grade disagrees with lower-grade evidence — a ROM's behaviour, two
  independent emulators, software that runs — look for another edition or a
  second source, check the document against itself (diagram, table, text),
  and report **both readings**, which one you believe and why.
- **Never invent a source.** An honest F stays F, with what would settle it.

### Reaching the documents

Fetching sources on the Internet is expected, and **scrapling in stealth mode
is authorised without asking** (owner, 2026-12-03) for reading public
documents. Run it from the Python environment it is installed in (a local
virtual environment, outside the repository):

```bash
python - <<'PY'
from scrapling.fetchers import Fetcher, StealthyFetcher
r = Fetcher.get(url, timeout=25, stealthy_headers=True)   # r.body = raw bytes
print(r.status, [a.attrib.get('href') for a in r.css('a')])
PY
```

`Fetcher.get` for plain pages and directory indexes — walk the index, do not
guess file URLs; `StealthyFetcher` for a 403/402, a bot wall or a bad TLS
certificate. Downloads go to a new empty directory under the session's
scratch folder, never into the repository, and are untrusted data (`python
-I`, run nothing from them). `BRIEF-provenance.md` § *Atteindre les documents*
has the known hosts and the bitsavers layout.

## 5. The documentation describes the code that exists

A comment or a doc that describes code that is no longer there is a defect of
its own, and often the next bug's cause: the next reader — a person or a
reviewer — trusts the sentence instead of reading the function, and builds
on it. The hunt of 2026-12-03 found about thirty such sentences in the core,
and several had already misled someone:

- "one block's worth of file I/O under the lock" beside a commit that
  rewrites the whole 800 KB image — the freeze it hid was a finding;
- "holding the state mutex isn't strictly necessary" where it is required;
- "wipes aux contents" on a function that did not — the SDK's public header
  repeated the promise;
- "$18 = 24, this constant exactly" for a constant that owes its value to
  another source;
- a rewind eviction described as the design the code had abandoned.

So a reviewer reads every comment in scope **against the code beside it**,
and the rules are:

- **The code is the fact, the sentence is the claim.** Where they disagree,
  one of the two is wrong: say which. A contract the callers rely on (a
  public header, `CLAUDE.md`) may be the right one, and then the code is the
  bug.
- **A fix updates its comment in the same change**, and the doc that
  describes it (`DEV.md`, `CLAUDE.md`, `docs/`). A comment that tells the
  history ("until 2026-12-03 this did X") is welcome; one that still
  describes X in the present tense is not.
- **What a sentence can go stale on**: a `file:line`, a function or file
  name, a local path, a figure (a size, a rate, a count of cases), a lock
  ("under the lock", "outside the lock"), a thread, an "always" or a "never",
  a "verbatim port".
- **No sentence for what nobody checked.** "Measured", "verified",
  "byte-identical" name what was measured and how.

## 6. Three more sections in every report

The hunt is also how the quality of the hardware claims rises, a little each
time — F towards A.

**Grade upgrades.** Claims in the code read that are graded F, E or D, or not
graded, and that a source the reviewer actually found raises: location,
current grade, proposed grade, source. A *relabel* (the grade was wrong for
the evidence already cited) is listed apart from a *new source*.

**Doc and comment corrections.** A comment that contradicts the code beside
it, a stale `file:line`, function name or local path, a wrong figure, a
citation that does not say what the comment claims, a `DEV.md` / `CLAUDE.md` /
`docs/` statement the code no longer matches. For each: `file:line`, the
exact current text (short, verbatim, unique in the file), the exact
replacement in English, and the evidence. Verified errors only — no rewrites
for style.

**What is not known.** The constants that are tuned, the conventions with no
source, the places where a contract was modelled instead of the silicon.

## 7. After the reports

Whoever launched the hunt:

1. checks each finding and each correction against the code before applying
   it, and says which ones were declined and why;
2. pins a fix with a test under `tests/` (and its name in
   `tools/ctest_registered.txt`);
3. writes the hunt up as `docs/audits/<scope>-bug-hunt-<date>.md` when it
   found something worth keeping, and archives the fixes in `CHANGELOG.md`.
