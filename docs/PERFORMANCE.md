# POM2 core performance — profile, optimisations, build recipe

What was optimised, what each change paid for, and how to measure a new one.
Read it before touching a hot path, so that nobody re-optimises by guesswork
or undoes a change without knowing what it bought.

| § | For |
|---|---|
| [1](#1-the-measurement-subject-pom2_bench) | The bench, the identity rule, the profiling recipe |
| 2–4 | First campaign (x86-64): flux lookup, inline bus reads |
| [5](#5-the-build-recipe-pgo--lto) | PGO + LTO, and two silent traps |
| 6, 7.4 | What was left alone, and why |
| 7 | Second campaign (Apple M1): //e ROM reads, writes, `advanceCycles`, HGR cache |
| 8 | Debugger hooks: what a branch on the bus path costs (7–16 %) |
| 9 | A second CPU on a foreign bus |
| 10 | One epilogue in `M6502::step()` |
| [11](#memread-2026-11-07) | `memRead` alternatives, measured and rejected |
| 12 | Heap-backed disk tracks |

Timings, host throughput and suite counts belong to their recorded campaign,
not to the current checkout. Current functional contracts live in
[DEV.md](../DEV.md).

**Non-negotiable**: POM2's output is deterministic, cycle count included, and
no optimisation here changes a single value it produces. Each was validated by
the full `ctest` suite *and* by `pom2_bench`'s output hashes — RAM and
framebuffer, byte-identical before and after on every workload measured here.

---

## 1. The measurement subject: `pom2_bench`

Use `pom2_bench` (`src/pom2_bench.cpp`) for reproducible core profiling: the
CPU/bus/video workload alone, with no audio device, network setup or controller
worker. (`pom2_headless --frames`/`--screenshot` is also finite and runs without
its CPU worker, TCP listener or wall-clock pacing; its interactive mode starts
the worker and listens for input.)

    one invocation → N frames, each executing at least its requested cycle budget

The CPU runs in chunks of at most 4096 requested cycles and finishes the
current instruction, so executed cycles can exceed the frame budget. Compare
the reported `cycles`, not `frames × cyclesPerFrame`. With identical inputs,
cycle totals and guest state are reproducible; wall time varies with the host.
The output always includes an FNV-1a hash of **main RAM `$0000–$BFFF`**; it
does not hash auxiliary RAM, Language Card RAM or all device state. The final
framebuffer hash is shown for integer rendering pipelines. OE-CPU and AppleWin
use host floating point and print `fb=<fp-dependent>` unless `--hash-frame`
forces a hash. Treat these hashes as workload checks, not a complete machine
state comparison.

The RAM half of this identity check is a ctest, `bench_identity`
(`tools/check_bench_identity.sh`, golden in `tests/bench_golden.txt`): four
workloads, cycle count and main-RAM hash. The framebuffer hash stays outside
that gate; floating-point pipelines need a comparison on a matching
host/toolchain. A change that is meant to move emulation regenerates the golden
with `--update` and says so in its commit.

```sh
# Run from the repository root; protect the bundled benchmark media.
export POM2_MEDIA_WRITE_DEFAULT=protected
cmake --build build --target pom2_bench --parallel 3
./build/pom2_bench --frames 3000 --quiet
./build/pom2_bench --disk packaging/disks/MICRO-SOKOBAN.dsk --frames 900 --quiet
./build/pom2_bench --disk packaging/disks/MICRO-SOKOBAN.dsk --mode oecpu --frames 400 --quiet
./build/pom2_bench --rom roms/apple2e.rom --iie --frames 3000 --quiet
```

These are sample workloads on a curated disk, not the historical measurements
below: to compare with a recorded campaign, use its disk and firmware.

⚠ `--hash-all` accumulates a hash over every rendered frame instead of the last.
It is for identity checks only: hashing 560×192×4 bytes per frame costs more than
the emulation does (17 % of the very first profile taken here). Never combine it
with callgrind or PGO training.

⚠ Run a workload once with `--dump-text` (text page 1 and the PC after the run)
before profiling it, to see that it does what you think (§ 7.0).

⚠ Rebuild `pom2_bench` before believing it: a binary older than its sources
compares the wrong tree, and the answer looks like noise.

### Redoing the profile

```sh
# Profiling binary: release optimisations, minus LTO (so functions keep their
# identity in the profile), plus symbols.
cmake -S . -B build-prof -DCMAKE_BUILD_TYPE=Release -DPOM2_ENABLE_TESTS=OFF \
      -DCMAKE_INTERPROCEDURAL_OPTIMIZATION=OFF \
      -DCMAKE_CXX_FLAGS="-g -fno-omit-frame-pointer"
cmake --build build-prof --parallel 3 --target pom2_bench

POM2_MEDIA_WRITE_DEFAULT=protected valgrind --tool=callgrind --callgrind-out-file=boot.out \
    ./build-prof/pom2_bench --disk packaging/disks/MICRO-SOKOBAN.dsk --frames 1200 --quiet

callgrind_annotate --threshold=80 boot.out                      # by function
callgrind_annotate --auto=yes --include=$PWD/src boot.out       # by LINE (most useful)
```

> Use **Ir (instructions retired)** to compare two versions, but **wall time**
> to judge a change that trades instructions for memory traffic or branches (a
> lookup table, branchless code). They do not say the same thing — an integer
> division is *one* instruction and 20-40 cycles.

Profile **two shapes at least**: POM2's hot spots are not the same with the
drive spinning and without it, and a lot of real use (a game loading, a
cabinet) has it spinning most of the time.

---

## 2. The starting profile

`pom2_bench --frames 600` (ROM banner, ][+, NTSC LUT) — 1 315 M instructions:

| Item | % of instructions | Cause |
|------|-------------------|-------|
| `Memory::memRead` | **23.3 %** | out-of-line call around what is usually one array index |
| `M6502::executeOpcode` | 17.7 % | the interpreter itself |
| `Memory::languageCardRead` | **11.7 %** | *every opcode fetch* of Applesoft/Monitor goes through it |
| `Memory::advanceCycles` | 10.1 % | once per emulated instruction |
| `M6502::step` | 7.9 % | |
| `SlotBus::advanceCycles` | 4.0 % | |

`pom2_bench --disk … --frames 1200` (5.25" boot then run) — 6 014 M instructions:

| Item | % of instructions | Cause |
|------|-------------------|-------|
| `DiskIICard::lssSync` | **21.5 %** | the LSS state machine, 2 steps per CPU cycle while the motor runs |
| `DiskImage::getNextTransition` | **28.4 %** (incl. inlined STL) | a full binary search over the track's flux array, per call |
| `Memory::memRead` | 9.9 % | |
| `M6502::executeOpcode` | 8.5 % | |

---

## 3. The optimisations, and what each pays for

### 3.1 Flux lookup — resume the search instead of redoing it

`DiskImage::getNextTransition` answers "next flux transition at or after this
angular position" over the quarter-track's event array, tens of thousands of
events. `DiskIICard::lssSync` calls it once per flux event while the motor
turns; a full `std::lower_bound` paid ~16 probes per call.

The LSS walks a revolution **strictly sequentially**, so the image remembers the
last index (`lbHintQt_` / `lbHintIdx_`) and resumes from it: a bounded forward
walk first, full binary search only on a genuine jump (revolution wrap, track
step, seek).

The hint is **verified, never trusted**: the fast path re-checks that the index
really *is* the lower bound (`flux[i-1] < pos <= flux[i]`). A stale hint — a
write splice that rebuilt the array, an eject, a snapshot restore — fails that
test and falls back. Nothing has to invalidate it, and that is the design point:
an invalidation you can forget at one call site is a latent correctness bug.

**−33 % wall time on every disk-active workload**, output hash unchanged.

### 3.2 Bus reads — decide the hot cases in the header

`Memory::memRead` is the most-executed function in the emulator (once or twice
per emulated cycle). Out of line, it and the `languageCardRead` it tail-calls
were **35 % of the banner profile**, mostly the call itself around one array
index. It is now inline in `Memory.h`, decides the hot cases and delegates the
rest to `memReadSlow`:

* `$0000-$BFFF` → main RAM (on a //e, the shared `iieReadFromAux` helper
  picks aux vs main inline);
* `$D000-$FFFF` with the language card mapped to ROM → ROM.

> **The trap.** The first instinct is to fast-path RAM only. That misses where
> the code runs: with no LC RAM mapped, every opcode fetch of Applesoft and the
> Monitor is a ROM read. The ROM window is half the traffic, not an extra case.

The fast path's conditions are the exact negation of `memReadSlow`'s own guards
(the precise NoSlotClock window included), so behaviour is identical by
construction. `Memory::iieReadFromAux` is the one aux-vs-main table, shared with
`iieMemRead`: two copies would be a divergence waiting to happen.

**−18 % on the banner workload**, output hashes unchanged.

---

## 4. Result of the code optimisations

Same compile flags before and after (`-O3` + LTO), same machine
(x86-64, GCC 13):

| Workload | Before | After | Gain |
|----------|--------|-------|------|
| ROM banner, 3000 frames | 0.425 s | **0.350 s** | −18 % |
| 5.25" boot, 900 frames | 0.566 s | **0.361 s** | −36 % |
| 5.25" boot + OE-CPU demod, 400 frames | 0.332 s | **0.217 s** | −35 % |
| Instructions, banner 600 frames | 1 315 M | **972 M** | −26 % |
| Instructions, disk 1200 frames | 6 014 M | **4 635 M** | −23 % |

---

## 5. The build recipe: PGO (+ LTO)

The **largest single gain of the first campaign**, and it touches no emulation
code.

The hot loop is the 6502 interpreter (an indirect branch on the opcode, then a
great many rarely-taken conditionals) plus the Disk II LSS, which steps a state
machine per bit-cell. With no profile, GCC assumes both sides of every branch
are equally likely; with one, the frequent case falls through: fewer taken
jumps, less predictor pressure, and above all a better-used instruction cache.
That counts double on a **Cortex-A72** (32 KB L1i and a modest predictor next to
a desktop x86 core), which is why this lives in `packaging/raspberry/`.

| Variant | Banner, 3000 fr. | 5.25" boot, 900 fr. |
|---------|------------------|---------------------|
| `-O3` + LTO | 0.350 s | 0.361 s |
| `-O3` + LTO + PGO | **0.212 s (−39 %)** | **0.255 s (−29 %)** |

Output hashes identical across all variants — that is the check that says the
faster binary is still the same emulator.

> **LTO on its own measures ~0 %** on these workloads: § 3.2 inlined by hand
> the cross-TU call LTO used to recover. Keep it anyway; it guards against
> future cross-TU calls on the hot path.

**Nothing about this requires compiling on the Pi.** The
`Raspberry Pi packages` workflow (`.github/workflows/pi400.yml`) runs both
passes and the training on GitHub's native ARM64 runner, in a `debian:bookworm`
container, and uploads an AppImage + a tarball built for one core:

```sh
gh workflow run pi400.yml -f mcpu=cortex-a72     # Pi 4 / Pi 400
gh run download <run-id> -n POM2-pi400-aarch64
```

On the Pi itself — for iterating on the source — the same recipe is:

```sh
packaging/raspberry/build_native_pi.sh --pgo                 # 2 passes + LTO
sudo packaging/raspberry/build_native_pi.sh --pgo --install  # + /opt/POM2 (hard-fails without root)
```

The two scripts (`build_native_pi.sh` on the Pi, `build_in_bookworm_pi.sh` in
the container) close the same two traps below, deliberately in duplicate: each
has to be correct on its own, and the failure mode of a shared helper is silent.

The training run is `packaging/raspberry/pgo_train.sh`. It deliberately covers
several families of load — ][+ and //e banners, PAL and NTSC, every video
pipeline (NTSC LUT, mono, OE signal, OE-CPU demod, AppleWin IIR), a 5.25"
boot, and a no-render run: **a too-narrow profile is worse than no profile**,
because it marks as "cold" code that is not.

### ⚠ Two PGO traps, both of which cost the entire gain in silence

1. **GCC names each `.gcda` after the ABSOLUTE PATH of the object it belongs
   to.** Instrument in `build-A`, read back from `build-B`, and no profile is
   found — and `-Wno-missing-profile` (which is needed anyway, for the
   ImGui/GLFW TUs that are never trained) makes that failure *completely
   silent*: the binary comes out with zero gain and zero diagnostics. Both
   passes therefore share one build directory.

2. **POM2-specific, and worse.** The training driver is `pom2_bench`; the
   shipped binary is `POM2` (target `pom2_imgui`). CMake compiles each
   target's sources into its own object directory, so the emulator core exists
   twice on disk — `CMakeFiles/pom2_bench.dir/src/Memory.cpp.o` and
   `CMakeFiles/pom2_imgui.dir/src/Memory.cpp.o` — and the profile is named
   after the first only. Pass 2 would rebuild POM2 with **no profile at all**
   for exactly the files that matter. `build_native_pi.sh` copies each `.gcda`
   across (GCC mangles the object path into the file name with `/` → `#`, so
   it is a string substitution), and then **fails the build** if any of
   `M6502`, `Memory`, `DiskIICard`, `DiskImage`, `Apple2Display` has no
   profile under the `pom2_imgui` objects.

---

## 6. What is left on the table

In order of weight in the final profile, with the reason it was left alone:

| Item | Share | Why it stayed |
|------|-------|---------------|
| `DiskIICard::lssSync` | 28 % (disk) | the LSS runs 2 steps per CPU cycle while the motor turns; cutting it means leaving the per-bit-cell model, i.e. the thing that makes WOZ protections work |
| `DiskImage::getNextTransition` | 13 % (disk) | after §3.1 what remains is one 64-bit division (angular reduction) per call. Cacheable in principle — `fullRevs` only ever changes at a revolution boundary — but the anchor moves on motor-on/off and track steps, so it needs care |
| `M6502::executeOpcode` | 24 % (banner) | the interpreter. PGO is the lever here, not source changes |
| `Memory::advanceCycles` | 14 % (banner) | already incremental (the `% scanlinesPerFrame` division was removed in 2026-07); the rest is the per-instruction VBL edge, which is the model |
| `SlotBus::advanceCycles` | 5 % | already dispatches through a cached active-card array; the cost is the virtual calls themselves |

§ 7 has since reshaped `Memory::advanceCycles`; the `lssSync` /
`getNextTransition` entries stand. The cassette hop is gated too (2026-07-30
callgrind pass: 4.1 % of the core even with no tape loaded): `if (cassette)` in
`Memory::advanceCycles`, then an inline fast path
(`CassetteDevice::advanceCycles`) that goes out of line only while the deck
moves.

---

## 7. Second campaign — 2026-08-20, Apple M1, `sample`

No valgrind on macOS/arm64, so the profiles are `sample <pid> 5 1 -mayDie` over
a long `pom2_bench` run of the profiling build (`build-prof`, § 1 recipe), and
the comparisons are wall time (best of 5) on the release build. Every change
below left both `pom2_bench` hashes byte-identical on every workload, and
`ctest` green.

### 7.0 The bench's //e workload was a BRK loop

**Trap: call `setIIEMode(true)` before `loadAppleIIRom()`.** The loader only
splits a 16/32 KB //e dump into the internal `$C100-$CFFF` I/O ROM when
`iieMode` is already on (`pom2::switchProfile` sets it first,
`ProfileSwitch.cpp`). In the other order the //e boots into an empty `$C300` and
executes `BRK` forever, which is what every "//e" figure before this campaign
measured, three PGO training runs included. The tell was `M6502::BRK` at 13 % of
a banner profile; the real //e banner is ~2× slower than the BRK loop (0.403 s
in § 7.3; a 0.187 s figure in an old note is the loop).

### 7.1 What the profiles said

| Shape | Top of stack | Share | Cause |
|---|---|---|---|
| //e banner | `Memory::memReadSlow` | **33 %** | the //e's keyboard loop, 80-col firmware and Monitor glue execute from the internal `$C100-$CFFF` ROM, which `memRead()`'s fast path did not cover — the exact "ROM window" trap of § 3.2, one machine later |
| 5.25" boot + game (Lode Runner in HGR, 20 000 frames) | `Apple2Display::renderHiRes` | **34 %** | three lookups + a `rotl4b` per sub-pixel, an `avgRgb` per pixel, 560 × 192 per frame, every frame, even when the screen has not changed |
| ][+ banner | `Memory::advanceCycles` | 15 % | the whole VBL/frame-publication body ran once per emulated instruction, including a 64-bit division with a runtime divisor (`cycleCounter / frameCycles`) that had been added after the 2026-07 `%` removal |
| ][+ banner | `pthread_mutex_lock` + unlock | ~5 % | `softSwitchAccess` took `kbMutex` on **every** `$C000-$C07F` access — speaker, paddles, display switches included — and the Monitor's `KEYIN` loop reads `$C000` continuously |
| //e banner | `Memory::memWrite` + `iieMemWrite` | 8 % | entirely out of line; the //e routing ran as a second call |

### 7.2 The changes, and what each pays for

**//e internal-ROM read fast path** (`Memory.h`, `memRead`). Returns
`internalIORom[addr - 0xC000]` inline in exactly the cases where `memReadSlow()`
would do so *with no side effect*: no //c-class profile, no NoSlotClock, no
TransWarp, not `$CFFF`, and either INTCXROM on (except a `$C3xx` read that would still latch
INTC8ROM) or INTCXROM off with the latch already set. The latch edge, `$CFFF`
and everything //c-shaped still take the slow path, so the side effects live in
one place. **−33 % on the //e banner.**

> **The trap: bound it with `addr < 0xD000`.** Everything above `$C000` that is
> not the ROM window falls through to this block, including a `$D000+` read with
> the language card mapping RAM. CP/M maps LC RAM and the //e banner does not, so
> without the bound the bench hashes are identical and `softcard_cpm_boot_iie`
> fails: a hash check only covers the states the bench visits.
> `tests/bus_fastpath_test.cpp` is the differential answer: over **every address
> × every paging state** that feeds the fast-path conditions (INTCXROM /
> SLOTC3ROM / INTC8ROM / LC RAM / RAMRD / RAMWRT / ALTZP / 80STORE / PAGE2 /
> HIRES, 1024 states), `memRead(a)` must equal `memReadSlow(a)` and leave no side
> effect for the slow call to perform; `memWrite` must land in the same bank as
> `memWriteSlow`. It seeds main, aux and both LC banks with **distinct patterns**:
> with all banks zero, the wrong bank reads the same bytes. A pin test never seen
> to fail has not been shown to pin anything.

**Inline `memWrite` fast path** (`Memory.h`). Mirrors `memRead`: writable RAM
below `$C000` is handled inline, on the //e through `iieWriteToAux()`, which
`iieMemWrite()` shares — one routing table, not two. Everything else, and writes
to `$0400-$0427`, which carry an opt-in trace hook, goes to `memWriteSlow()`.

**`advanceCycles` split** (`Memory.h` / `Memory.cpp`). The inline part does only
what happens per instruction: `cycleCounter += cycles`, the cassette and slot
fan-outs (the latter skipped on an empty bus via `SlotBus::hasActiveCards()`).
The video-timing body — VBL edge, frame rollover, per-video-frame event
publication — is `advanceCyclesVideo()` and runs only when `cycleCounter` reaches
`vblNextEventCycle_`: the VBL edge of the current frame, then its end. It
recomputes that threshold every time it runs, and finds the frame boundary as
"`vblFrameBase_` moved", without a division. **Anyone moving `cycleCounter` or
the frame period behind its back must zero the threshold** —
`setCycleCounter()`, `setVideoStandard()` and the snapshot restore do; the slow
path self-heals from any jump, the gate just has to let it run.

**Keyboard latch mirror** (`pom2::Keyboard`, `Keyboard.h`, `mirror_`). `lastKey |
keyReady << 7` is republished into one `std::atomic<uint8_t>` by every writer,
through `publish()`, under the keyboard mutex (`mtx_`); the `$C000-$C01F` read
takes a relaxed load (`keyboard_.latchMirror()`) instead of the lock, and
non-keyboard soft switches never touch it. A reader that lands between a
writer's member stores and its publish sees the previous pair, as it would have
had it taken the lock a moment earlier.

**`renderHiRes` tables + row cache** (`Apple2Display.cpp`/`.h`). The NTSC-LUT
branch folds artifact LUT + `rotl4b` phase select + palette into
`phaseIdx[row][w & 0x7F][absX & 3]`, and `avgRgb` of two palette entries into
`pairAvg` — both tables computed once *with the original functions*, which is why
the framebuffer hash does not move. `hgrRowCache_[192]` remembers each row's 40
doubled words, the decode flavour and its 280 output pixels: an unchanged row
costs an 80-byte compare and a 1 KB `memcpy`. The cache maps *input → output*
(never "the framebuffer already holds this"), so it stays correct whatever else
painted the row since — mixed-mode text, a beam-raced column split, a capture
demod. Partial-column writes decode the full row and clip only the write-back.

**Diagnostic switches are namespace-scope constants** (`M6502.cpp`,
`DiskIICard.cpp`: `POM2_TRACE_HANG`, `POM2_TRACE_ILLEGAL`, `POM2_TRACE_PC`,
`POM2_DEBUG_DISK`, `POM2_TRACE_LSS`), resolved at load. As function-local statics
each cost an initialisation-guard check (an acquire load and a branch) per
instruction or per LSS sync: ~3 % of a banner profile for switches that are off.

**Idle Disk II early-out** (`DiskIICard::advanceCycles`). With the motor off and
the spin-down elapsed it returns right after bumping `cpuCycleTotal`; it is
called once per instruction for as long as a Disk II is plugged. **−6 % on the
disk shapes.**

> **A negative result worth keeping.** Caching `memRead()`'s ROM-window
> condition (`!lcReadRam && !iicProfile_ && !noSlotClock_`) in one bool measured
> **4 % slower** on the M1, reproducibly, and was removed: the three members are
> adjacent loads the compiler already schedules well. Measure, do not assume.

### 7.3 Results (release build, `-O3` + LTO, Apple M1, best of 5)

| Workload | Before | After | Gain |
|----------|--------|-------|------|
| ][+ ROM banner, 3000 frames | 0.266 s | **0.216 s** | −19 % |
| 5.25" boot, 900 frames | 0.254 s | **0.188 s** | −26 % |
| 5.25" boot + OE-CPU demod, 400 frames | 0.139 s | 0.134 s | −4 % |
| //e banner (corrected workload), 3000 frames | 0.403 s | **0.261 s** | −35 % |
| //e PAL, no render, 3000 frames | 0.460 s | **0.290 s** | −37 % |
| 5.25" boot + game in HGR, 20 000 frames (profiling build) | 3.93 s | **2.80 s** | −29 % |
| same, release build, after the Disk II early-out | — | **1.96 s** | |

RAM and framebuffer hashes identical on all six, before and after each step.

### 7.4 What is left on the table, second look

| Item | Share (after) | Why it stayed |
|---|---|---|
| `M6502::executeOpcode` + `step` | ~30 % (banner) | the interpreter and its two indirect calls per instruction — PGO's job, not source changes (§ 5) |
| `Memory::memRead` condition chain | ~15 % (banner) | four loads and branches before the ROM-window hit. The next step is the per-page dispatch table in [MEMORY-002](backlog/cpu-memory.md#memory-002), which trades them for one indexed load at the price of an invalidation at every paging-state writer — the class of bug § 3.1 was designed to avoid. Not worth it below ~10 % |
| `DiskIICard::lssSync` | ~15 % (disk, motor on) | unchanged from § 6 — the per-bit-cell model |
| `SlotBus::advanceCycles` fan-out | ~4 % (disk) | one virtual call per plugged card per instruction; a "needs ticking" mask would save the idle ones at the cost of every card having to keep it honest |
| `renderText` + `glyphRows7` | ~3 % (banner) | the full-frame static-text skip already covers the static case |


---

## 8. Debugger hooks — 2026-08-22

The run-control debugger (`Debugger.h`, DEV § Debugger) needs a per-instruction
hook (breakpoints) and a per-access hook (watchpoints). The first is free
(§ 8.1). The naive form of the second cost 13-16 % and was thrown away (§ 8.2);
watchpoints exist in two shapes that add nothing to the hot path: writes § 8.3,
reads § 8.5.

Method: `pom2_bench`, best of seven per workload, three series, RAM hash checked
identical on every run, baseline taken on the unmodified tree immediately before
the change, same host and build flags.

| Workload | Baseline | With the CPU hook | With the memory tap too |
|---|---|---|---|
| `--frames 30000` (][+ banner) | 1.968 s | 1.94 s | 2.231 s |
| `--rom apple2e.rom --iie --frames 30000` | 2.241 s | 2.24 s | 2.610 s |
| `--disk … --frames 6000` (Disk II LSS) | 0.990 s | 0.99 s | 1.081 s |

### 8.1 The CPU hook is free, and why

`M6502::run` picks between two loops **once per call**, not once per
instruction:

```cpp
if (debugHook_) { /* loop with the per-instruction check */ }
while (running && cyclesExecuted < maxCycles) { step(); ... }   // unchanged
```

The chunk is 4096 cycles, so the un-armed cost is one predictable branch per few
thousand instructions, below the noise floor. The fast loop is byte-for-byte the
code without a debugger, which is what makes that claim safe.

`EmulationController::syncDebugHook()` holds it: the hook is attached only while
`Debugger::armed()`, and clearing the last breakpoint detaches it. Pinned by the
`debugger` test, which asserts on `M6502::getDebugHook() == nullptr`.

### 8.2 The naive watchpoint tap costs 13–16 %, so it was reverted

The obvious shape — wrap `memRead`/`memWrite`, test one pointer, call a sink when
it is set — measured **+13.4 %**, **+16.5 %** and **+9.2 %** on the three
workloads: an order of magnitude above the budget every other item here is held
to, for a feature that is off by default.

Forcing the wrapped body inline with `always_inline` made it **worse** (2.416 s
on the ][+ banner, against 2.231 s for the plain wrapper). The cost is the extra
branch and the code growth around the hottest function in the emulator, not an
inlining regression.

### 8.3 The free design, shipped — 2026-08-23

Nothing tests for a watchpoint on the hot path. `memWrite`'s fast path already
consults a per-address `writable[]` byte; arming a watch CLEARS that byte, so the
existing test fails for the address and the write falls into `memWriteSlow`. The
slow path reports the access and performs the write from a shadowed copy of the
real permission. The table (`Memory::writeWatch_`) is empty and unallocated until
the first watch is armed.

Host: Intel i7-10700F, Linux, the ordinary `build/` release configuration. The
two binaries were run **interleaved**, best of 9 each, pinned to one core with
`taskset`. RAM hash identical on every workload.

| Workload | Before | With write watchpoints (none armed) | Δ |
|---|---|---|---|
| `--frames 30000` (][+ banner) | 2.011 s | 1.968 s | −2.1 % |
| `--rom apple2e.rom --iie --frames 30000` | 2.283 s | 2.266 s | −0.7 % |
| `--disk … --frames 6000` (Disk II LSS) | 0.702 s | 0.701 s | −0.1 % |

The honest reading is **no measurable cost**, not "faster": the only code added
near the write path is one `writeWatch_.empty()` test inside `memWriteSlow`, and
the spread is this host's noise floor plus code-layout luck. An unpinned
best-of-7 series agrees (1.999 → 1.991, 2.314 → 2.295, 0.711 → 0.706). Another
was discarded: it read −23 % on the //e workload from a baseline drifted to
3.086 s. That is a loaded host, not a speedup; throw such a number away.

While a watch IS armed, the CPU uses the debug loop (a virtual call per
instruction, § 8.1's other branch) and the watched address's writes take the slow
path. Only the session that armed it pays.

### 8.4 What this section is really for

A hot-path feature that measures badly is usually not too expensive but in the
wrong shape, and the measurement gives the budget it has to fit into. Hide the
new test *inside one that is already being paid for*, rather than adding one
beside it.

### 8.5 Read watchpoints — the flag that is not tested, 2026-08-23

`memRead`'s fast path has no per-address table, so the design is one level
coarser: one flag, `readDivert_`, true while ANY read watch is armed, sends every
read through `memReadSlow`, which reports the watched ones after performing the
read.

**First shape, rejected: test the flag.** One byte load and one predictable
branch at the top of each of `memRead`'s two halves. Apple M1, the ordinary
`build/` release configuration, the two binaries interleaved, best of 9, RAM
hash identical:

| Workload | Before | Flag tested | Δ |
|---|---|---|---|
| `--frames 30000` (][+ banner) | 2.139 s | 2.294 s | **+7.2 %** |
| `--rom apple2e.rom --iie --frames 30000` | 2.595 s | 2.704 s | **+4.2 %** |

Half the cost of the naive tap in § 8.2, for a *predictable* branch: what costs
is the instruction count and code growth around the hottest function, not the
misprediction.

**Second shape, shipped: fold the flag into tests already being made.** The fast
path already decided three things: `!iieMode || testMode` on the ][+ path,
`!bankTrace_` on the //e path, `!iicProfile_` on the ROM window and the //e
internal I/O ROM. Each is now a derived byte with `readDivert_` folded in
(`plainRead_`, `iieFastRead_`, `romFastRead_`; `refreshReadFastFlags()`
recomputes them at every writer of a source flag). Arming a read watch closes all
three gates, and the reads fall into `memReadSlow` on branches that were already
there. The ][+ path went from two tests to one in the process.

| Workload | Before | Folded (none armed) | Δ |
|---|---|---|---|
| `--frames 30000` (][+ banner) | 2.170 s | 2.171 s | **+0.0 %** |
| `--rom apple2e.rom --iie --frames 30000` | 2.593 s | 2.514 s | −3.0 % |
| `--disk … --frames 6000` (Disk II LSS) | 0.863 s | 0.859 s | −0.5 % |

One trap: the report wraps the original slow-path body (`memReadSlowBody`), and
the compiler kept that large body out of line, which cost the ][+ banner a
reproducible **+1.0 %** across three best-of-15 series — its keyboard poll lives
on the slow path. `always_inline` on the body gives the +0.0 % above.

**What it costs while a read watch IS armed**, measured with
`pom2_bench --read-watch 00FF` (the diversion with no sink, so nothing stops),
best of 5:

| Workload | Un-armed | Armed | Δ |
|---|---|---|---|
| ][+ banner | 2.221 s | 3.055 s | +37.6 % |
| //e banner | 2.563 s | 3.978 s | +55.2 % |
| Disk II LSS | 0.864 s | 0.962 s | +11.3 % |

That is every bus read out of line again (the pre-§ 3.2 profile), paid only while
a read watch is armed. The machine still runs at well over 100× real time under
the bench. The panel's tooltip says so, and defaults to a write watch, which
stays free in both states.

## 9. A second CPU on a foreign bus — 2026-08-31

The Apple II Workstation Card is a coprocessor: its own 65C02, RAM, I/O and
banked ROM. POM2 has one 6502 core and `M6502` reaches memory through `Memory`,
so the card needed that core over a completely different map.

§ 8 ruled out the obvious shapes: `if (bus_)` inside `M6502`'s memory helpers
(+13-16 %, § 8.2) and a flag tested at the top of `memRead` (+7.2 %, § 8.5).
Templating `M6502` on the bus type is zero-cost for the Apple II path, but
duplicates the whole core (2159 lines then) next to the hottest function in the
emulator — the code-growth risk § 8.2 located.

**The shipped shape folds into tests already made.** Both slow paths
(`memReadSlowBody`, `memWriteSlow`) and `memWrite`'s fast path began with a
`testMode` test. That test became `flatBus_` (`testMode || foreignBus_ !=
nullptr`) — **one byte load for another** — and `foreignBus_` folds into
`plainRead_` / `iieFastRead_` / `romFastRead_` the way `readDivert_` does, so
`memRead` is not touched. A Memory with a foreign bus fails every fast-path gate
and takes the slow path for everything, which is free: nothing else in POM2
shares that instance.

Host: Apple M1, the ordinary `build/` release configuration, the two binaries run
interleaved, best of 5 each, two passes. **RAM and framebuffer hashes
byte-identical on every run.**

| Workload | Before | With the foreign bus (none attached) | Δ |
|---|---|---|---|
| `--frames 30000` (][+ banner), pass 1 | 2.170 s | 2.130 s | −1.8 % |
| `--frames 30000` (][+ banner), pass 2 | 2.180 s | 2.130 s | −2.3 % |
| `--rom apple2e.rom --iie --frames 30000`, pass 1 | 2.510 s | 2.460 s | −2.0 % |
| `--rom apple2e.rom --iie --frames 30000`, pass 2 | 2.520 s | 2.490 s | −1.2 % |

Again **no measurable cost**, not "faster": nothing was removed from either path,
and the sub-2 % is this host's layout luck.

**While a card IS attached** it runs a second 6502 at the Apple II's own rate,
which roughly doubles the emulation work. Only the session that plugs one pays.

**One trap.** `Memory::advanceCycles` runs the Apple II's scanline bookkeeping
once the cycle counter passes `vblNextEventCycle_`. A card's Memory has no beam
and no display, so `setForeignBus` parks that threshold at the end of time;
otherwise every emulated instruction of the card would pay for video events
nobody reads.

## 10. One epilogue in `M6502::step()` — 2026-09-07

**Rule: a correctness commit is a performance commit when it lands in `step()`,
`memRead`, `advanceCycles` or `lssSync`.** Run the bench on any diff that touches
those four: a branch on the bus path costs 13-16 % and a flag *test* there 7.2 %
(§ 8), and the same order of magnitude applies inside the interpreter loop.

**What was measured.** An interrupt-entry fix (`CHANGELOG`, 2026-09-07 round 2: an
*idle* debug hook must not perturb the sub-instruction phase every lazily-synced
peripheral derives from) first added three things to the per-instruction path: a
**second inlined `advanceCycles`**, a **second function exit**, and a
**per-instruction load of `debugHook_`**, null in every session that is not
debugging. `pom2_bench`, Apple M1, release build, two binaries interleaved,
paired runs rather than best-of-N (the paired form is what makes a 2 % claim
survive this host's layout noise):

| | |
|---|---|
| Effect | **+2.46 %** wall clock, every workload |
| Evidence | 32 of 33 paired runs slower; p = 0.00003 |
| Control | two variants **without** the hunk land at baseline, hashes identical |

`--no-render` regressed as much as the rendering workloads, which identifies the
CPU loop rather than the display.

**The shape that keeps both.** One epilogue, and `interruptCycles` tested *first*
so `debugHook_` is never loaded on the common path. As measured, back at baseline
with RAM + framebuffer hashes byte-identical:

```cpp
if (POM2_UNLIKELY(interruptCycles != 0 && debugHook_ != nullptr)) {
    cycles = 0;
} else {
    executeOpcode();
}
cycles += interruptCycles;
if (memory != nullptr) memory->advanceCycles(cycles);
```

Since `5b8d1f9` the interrupt's seven cycles are published *before* the handler's
first opcode, inside the `interruptCycles != 0` branch, and `cycles +=
interruptCycles` comes after the epilogue's `advanceCycles` (the end of
`M6502::step`). The properties above survive: one exit, one `advanceCycles` on
the common path, `debugHook_` loaded only inside that branch. The current shape
has not been re-benched here (unverified).

<a id="memread-2026-11-07"></a>

## 11. memRead revalidation, 2026-11-07

**Two smaller alternatives to a page table were measured and rejected; the bus
code stays unchanged.** MEMORY-002 remains open. The August ~15 % figure in § 7.4
is historical, not a current measurement of the ROM guards.

A five-second macOS `sample <pid> 5 1 -mayDie` of the release `pom2_bench
--frames 300000 --quiet` found 972 / 4226 main-thread samples (23.0 %) with **the
whole `Memory::memRead` at the top of the stack**; `memReadSlow` had 276 (6.5 %)
self samples. That establishes a hotspot, not the share of the ROM condition
chain: instruction offsets in the named `memRead` of the ARM64 LTO build identify
its entry and its ROM guards, but there was no source-line attribution, and no
percentage of removable work is inferred.

The A/B builds were isolated copies of the source at `826bbba0`: Apple Clang
17.0.0, macOS 15.8.1, ARM64, Release `-O3 -DNDEBUG` and thin LTO, no PGO, one
variant at a time in `Memory::memRead`:

- **Variant 1**: the existing ROM shortcut (`addr >= 0xD000 && !lcReadRam &&
  romFastRead_ && !(noSlotClock_ && !iieMode && addr >= 0xF800)` → `mem[addr]`)
  moved first, before the RAM branch.
- **Variant 2**: RAM stays first; only the flat-test shortcut (`testMode &&
  plainRead_` → `mem[addr]`) moved after the ROM shortcut.

Both keep every guard, add no state and avoid the page-table invalidation
problem; `otool -tvV` confirmed the changed instruction order.

To repeat it, from the repository root (the worktree needs the untracked `imgui/`):

```sh
git worktree add --detach /tmp/pom2-memread-roi 826bbba0
ln -s "$PWD/imgui" /tmp/pom2-memread-roi/imgui
cmake -S /tmp/pom2-memread-roi -B /tmp/pom2-memread-roi/build \
    -DCMAKE_BUILD_TYPE=Release -DPOM2_ENABLE_TESTS=OFF
cmake --build /tmp/pom2-memread-roi/build --target pom2_bench --parallel 2
cp /tmp/pom2-memread-roi/build/pom2_bench /tmp/pom2-memread-baseline
# Apply ONE variant to the worktree's src/Memory.h, then build again:
cmake --build /tmp/pom2-memread-roi/build --target pom2_bench --parallel 2
```

Run both binaries from the original repository root so firmware and media resolve to the same files, with
`POM2_MEDIA_WRITE_DEFAULT=protected`. For each variant, five pairs per row,
alternating A/B then B/A order (A = baseline), `--frames 30000 --quiet` appended
to the row's arguments, with no other build or test running. Both banners use the
bench's simple NTSC reset configuration, not a saved user profile; the default
ROM is `roms/apple2p.rom`, rendering enabled.

| Arguments | Variant 1 paired median Δ | Variant 2 paired median Δ |
|---|---:|---:|
| none (][+ banner) | −6.11 % | −4.50 % |
| `--rom roms/apple2e.rom --iie` | **+1.35 %** | **+1.64 %** |
| `--disk packaging/disks/MICRO-SOKOBAN.dsk` | **+1.95 %** | +0.30 % |
| `--no-render` (][+ CPU/bus) | −6.40 % | −4.56 % |

Δ is `median(100 × (B_i / A_i − 1))` over the five adjacent pairs, not a ratio of
independent best runs; negative means faster. Variant 2's //e pairs all regressed
1.46–1.72 % (A 2.738–2.742 s, B 2.782–2.785 s); its disk pairs ranged −0.47 to
+0.85 %, treated as noise. Variant 1 regressed //e and disk in all five pairs; its
baseline drifted (][+ 2.512 down to 2.391 s), so its exact gain is less portable
than its rejection. There is no claim about other hosts or compilers.

All 80 measured invocations matched their paired cycle totals and main-RAM
hashes, and framebuffer hashes when rendered; variant 2 also passed the four
`tools/check_bench_identity.sh` workloads. These checks do not cover aux/LC RAM
or every side effect (§ 1), and no full correctness qualification of a rejected
prototype is claimed.

The retention threshold, chosen beforehand: a repeatable gain of at least 3 % on
a target workload with no repeatable regression above 1 % on the other shapes,
then `bus_fastpath`, `bench_identity` and relevant device gates. Both prototypes
fail the regression condition. A page table is still only a hypothesis: it must
preserve read-watch diversion, bank tracing, foreign bus, INH, aux-card and
NoSlotClock hooks, plus invalidate on paging writes, PAGE2/HIRES reads, LC
switches, INTC8ROM latch edges and snapshot restore. The next experiment should
isolate the guard share with a symbol-rich optimized profile (§ 1) first; the
≥10 % guard-share floor from § 7.4 still applies, and the 23 % whole-function
sample alone does not justify a broad table implementation.


## 12. Heap-backed DiskImage tracks, 2026-11-09

STORAGE-003 moves 35 × 6656 bytes from the object into a fixed-count vector.
On this ARM64 build `sizeof(DiskImage)` falls from 253624 to 20688 bytes;
copy remains deep and move transfers the buffers. The motivation is stack
safety and avoiding a 228 KiB track-buffer copy during media installation.

[The consolidation audit](archive/core-consolidation-2026-11-09.md) records
nine paired runs over three workloads, followed by five longer ABBA/BAAB
disk blocks. All 74 timed runs preserve the compared cycle/RAM/frame
identities. Host load caused large drift; an initial apparent disk slowdown
did not reproduce in four of five confirmation blocks. No throughput gain
is claimed, and these noisy results cannot certify a sub-percent effect.
The constrained-stack, storage-writeback and writable-session gates pass.
